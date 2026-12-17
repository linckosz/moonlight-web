/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 */
#include "test_framework.h"
#include "common/Logger.h"
#include "common/ZipWriter.h"
#include "server/ClientLogLines.h"
#include "server/LogArchive.h"
#include "server/LogScrubber.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QTemporaryDir>
#include <QThread>

namespace {

quint32 le32(const QByteArray& b, qsizetype at)
{
    return quint32(quint8(b[at])) | quint32(quint8(b[at + 1])) << 8 |
           quint32(quint8(b[at + 2])) << 16 | quint32(quint8(b[at + 3])) << 24;
}

quint16 le16(const QByteArray& b, qsizetype at)
{
    return quint16(quint8(b[at]) | quint8(b[at + 1]) << 8);
}

quint32 adler32(const QByteArray& data)
{
    quint32 a = 1, b = 0;
    for (const char c : data) {
        a = (a + quint8(c)) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

struct Entry
{
    quint16 flags = 0;
    quint16 method = 0;
    quint32 crc = 0;
    quint32 size = 0;
    QByteArray raw;
};

// Every entry of an archive, read the way an unzip tool finds them: from the
// end record to the central directory, then to each local header. Empty when
// any signature is not where it should be.
QMap<QString, Entry> readZip(const QByteArray& zip)
{
    QMap<QString, Entry> out;
    if (zip.size() < 22) return {};
    const qsizetype eocd = zip.size() - 22;
    if (le32(zip, eocd) != 0x06054b50) return {};
    const int count = le16(zip, eocd + 10);
    qsizetype cd = le32(zip, eocd + 16);
    for (int i = 0; i < count; ++i) {
        if (le32(zip, cd) != 0x02014b50) return {};
        Entry e;
        e.flags = le16(zip, cd + 8);
        e.method = le16(zip, cd + 10);
        e.crc = le32(zip, cd + 16);
        const quint32 csize = le32(zip, cd + 20);
        e.size = le32(zip, cd + 24);
        const quint16 nlen = le16(zip, cd + 28);
        const quint32 local = le32(zip, cd + 42);
        const QString name = QString::fromUtf8(zip.mid(cd + 46, nlen));
        if (le32(zip, local) != 0x04034b50) return {};
        const qsizetype body = local + 30 + le16(zip, local + 26) + le16(zip, local + 28);
        e.raw = zip.mid(body, csize);
        out.insert(name, e);
        cd += 46 + nlen + le16(zip, cd + 30) + le16(zip, cd + 32);
    }
    return out;
}

// Whether @p e holds exactly @p expected: stored as is, or deflated so that
// zlib inflates it to those bytes. qUncompress wants the zlib wrapper and its
// Adler-32, which only the expected bytes can give; zlib refuses the stream
// unless its output matches that checksum, and the CRC is checked on top.
bool holds(const Entry& e, const QByteArray& expected)
{
    if (e.size != quint32(expected.size()) || e.crc != ZipWriter::crc32(expected)) return false;
    if (e.method == 0) return e.raw == expected;
    if (e.method != 8) return false;
    QByteArray z;
    for (int i = 3; i >= 0; --i)
        z.append(char((e.size >> (8 * i)) & 0xFF));
    z.append(char(0x78));
    z.append(char(0x9C));
    z.append(e.raw);
    const quint32 adler = adler32(expected);
    for (int i = 3; i >= 0; --i)
        z.append(char((adler >> (8 * i)) & 0xFF));
    return qUncompress(z) == expected;
}

void touch(const QString& path, const QByteArray& data, const QDateTime& when)
{
    QFile f(path);
    CHECK(f.open(QIODevice::WriteOnly));
    f.write(data);
    f.close();
    QFile g(path);
    CHECK(g.open(QIODevice::ReadWrite));
    g.setFileTime(when, QFileDevice::FileModificationTime);
    g.close();
}

} // namespace

void run_log_scrubber_tests();

void run_log_archive_tests()
{
    SECTION("LogArchive / ZipWriter");

    // The check value every CRC-32 implementation is held to.
    CHECK_EQ(ZipWriter::crc32(QByteArray("123456789")), quint32(0xCBF43926));
    CHECK_EQ(ZipWriter::crc32(QByteArray()), quint32(0));
    CHECK(ZipWriter::rawDeflate(QByteArray()).isEmpty());

    // An archive read back as an unzip tool would: names (a Chinese one among
    // them) flagged UTF-8, bodies inflated to the same bytes, CRCs right; a
    // log compresses, an empty file is stored.
    {
        QByteArray log;
        for (int i = 0; i < 2000; ++i)
            log += "[2026-09-30 10:00:00.000] [INFO] [NETWORK] poll serverinfo — 日志 " +
                   QByteArray::number(i) + "\n";
        ZipWriter zip;
        CHECK(zip.addFile(QStringLiteral("about.txt"), "MoonlightWeb test\n",
                          QDateTime::currentDateTime()));
        CHECK(zip.addFile(QStringLiteral("服务器日志.log"), log, QDateTime::currentDateTime()));
        CHECK(zip.addFile(QStringLiteral("empty.log"), QByteArray(), QDateTime()));
        CHECK(!zip.addFile(QString(), "x", QDateTime::currentDateTime()));
        CHECK_EQ(zip.count(), 3);
        const QByteArray bytes = zip.finish();
        CHECK(bytes.size() < log.size() / 4); // deflate did its work
        const QMap<QString, Entry> entries = readZip(bytes);
        CHECK_EQ(entries.size(), qsizetype(3));
        for (const Entry& e : entries)
            CHECK(e.flags & (1 << 11)); // names flagged UTF-8
        CHECK(holds(entries.value(QStringLiteral("服务器日志.log")), log));
        CHECK_EQ(entries.value(QStringLiteral("服务器日志.log")).method, quint16(8));
        CHECK(holds(entries.value(QStringLiteral("about.txt")), "MoonlightWeb test\n"));
        CHECK(holds(entries.value(QStringLiteral("empty.log")), QByteArray()));
        CHECK_EQ(entries.value(QStringLiteral("empty.log")).method, quint16(0));
    }

    // Kinds: a log's archives are that log, every worker's file is one kind.
    CHECK_EQ(LogArchive::kindOf("moonlightweb.log"), QString("moonlightweb.log"));
    CHECK_EQ(LogArchive::kindOf("moonlightweb.log.20260930-101010"), QString("moonlightweb.log"));
    CHECK_EQ(LogArchive::kindOf("moonlightweb.log.20260930-101010-2"), QString("moonlightweb.log"));
    CHECK_EQ(LogArchive::kindOf("moonlightweb-worker-13372.log"),
             QString("moonlightweb-worker-*.log"));
    CHECK_EQ(LogArchive::kindOf("moonlightweb-worker-service.log"),
             QString("moonlightweb-worker-service.log"));
    CHECK_EQ(LogArchive::kindOf("moonlightweb-client.log.20260930-101010"),
             QString("moonlightweb-client.log"));
    // A bench's traces, one file per run: three kinds, not one per file.
    CHECK_EQ(LogArchive::kindOf("click-trace-13372-1793000000000.csv"),
             QString("click-trace-*.csv"));
    CHECK_EQ(LogArchive::kindOf("relay-frames-13372-1793000000000.csv"),
             QString("relay-frames-*.csv"));
    CHECK_EQ(LogArchive::kindOf("relay-audio-13372-1793000000000.csv"),
             QString("relay-audio-*.csv"));
    // Numbers that do not end the name, or no separator before them: its own name.
    CHECK_EQ(LogArchive::kindOf("internet-access-audit.log"), QString("internet-access-audit.log"));
    CHECK_EQ(LogArchive::kindOf("h264-capture.log"), QString("h264-capture.log"));
    CHECK_EQ(LogArchive::kindOf("trace2.csv"), QString("trace2.csv"));

    // Only the newest non-empty file of each kind, never the directory.
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    const QString dir = tmp.path();
    const QDateTime now = QDateTime::currentDateTime();
    touch(dir + "/moonlightweb.log", "live\n", now.addSecs(-10));
    touch(dir + "/moonlightweb.log.20260929-080000", "yesterday\n", now.addDays(-1));
    touch(dir + "/moonlightweb-worker-100.log", "old stream\n", now.addSecs(-3600));
    touch(dir + "/moonlightweb-worker-200.log", "last stream\n", now.addSecs(-60));
    touch(dir + "/moonlightweb-worker-300.log", "", now); // started, wrote nothing
    touch(dir + "/moonlightweb-probe.log", "probe\n", now.addDays(-3));
    touch(dir + "/moonlightweb-vdisplay.log", "", now.addDays(-2));
    {
        const QList<QFileInfo> picked =
            LogArchive::latestPerKind(QDir(dir).entryInfoList(QDir::Files));
        QStringList names;
        for (const QFileInfo& f : picked)
            names << f.fileName();
        CHECK_EQ(names, QStringList({"moonlightweb-probe.log", "moonlightweb.log.20260929-080000",
                                     "moonlightweb-worker-200.log", "moonlightweb.log"}));
    }

    // A log that rotates: its last kGenerationsKept generations, the live one
    // first among them, an empty one skipped. A kind named after each run is
    // other runs, not generations: still only the last (issue #48, a morning's
    // attempts rotated out of the archive by a host with Debug on).
    {
        QTemporaryDir rot;
        CHECK(rot.isValid());
        const QString d = rot.path();
        touch(d + "/moonlightweb.log", "live\n", now);
        touch(d + "/moonlightweb.log.20261109-081300", "gen 1\n", now.addSecs(-60));
        touch(d + "/moonlightweb.log.20261109-080500", "", now.addSecs(-90)); // empty
        touch(d + "/moonlightweb.log.20261109-075500", "gen 2\n", now.addSecs(-120));
        touch(d + "/moonlightweb.log.20261109-074000", "gen 3, too old\n", now.addSecs(-180));
        touch(d + "/moonlightweb-client.log", "client live\n", now.addSecs(-5));
        touch(d + "/moonlightweb-client.log.20261109-080000", "client gen 1\n", now.addSecs(-70));
        touch(d + "/moonlightweb-worker-100.log", "stream 1\n", now.addSecs(-300));
        touch(d + "/moonlightweb-worker-200.log", "stream 2\n", now.addSecs(-200));
        touch(d + "/moonlightweb-worker-300.log", "stream 3\n", now.addSecs(-100));
        const QList<QFileInfo> picked =
            LogArchive::latestPerKind(QDir(d).entryInfoList(QDir::Files));
        QStringList names;
        for (const QFileInfo& f : picked)
            names << f.fileName();
        CHECK_EQ(LogArchive::kGenerationsKept, 3);
        CHECK_EQ(names,
                 QStringList({"moonlightweb.log.20261109-075500", "moonlightweb-worker-300.log",
                              "moonlightweb-client.log.20261109-080000",
                              "moonlightweb.log.20261109-081300", "moonlightweb-client.log",
                              "moonlightweb.log"}));
    }

    // The whole job, on its thread: about.txt plus those four, nothing else.
    {
        LogArchive archive;
        CHECK_EQ(archive.status().state, QString("idle"));
        CHECK(archive.start(dir, QString(), "about\n", "logs.zip"));
        QElapsedTimer t;
        t.start();
        while (archive.status().state == QLatin1String("running") && t.elapsed() < 10000)
            QThread::msleep(10);
        const LogArchive::Status s = archive.status();
        CHECK_EQ(s.state, QString("done"));
        CHECK_EQ(s.files, 4);
        CHECK_EQ(s.doneBytes, s.totalBytes);
        CHECK_EQ(s.fileName, QString("logs.zip"));
        const QMap<QString, Entry> entries = readZip(archive.result());
        CHECK_EQ(entries.keys(),
                 QStringList({"about.txt", "moonlightweb-probe.log", "moonlightweb-worker-200.log",
                              "moonlightweb.log", "moonlightweb.log.20260929-080000"}));
        CHECK(holds(entries.value("moonlightweb.log.20260929-080000"), "yesterday\n"));
        CHECK(holds(entries.value("moonlightweb-worker-200.log"), "last stream\n"));
        CHECK(holds(entries.value("about.txt"), "about\n"));

        // A server logging elsewhere (--log): its file stands for the server's.
        QTemporaryDir other;
        touch(other.path() + "/dev-run.log", "the running server\n", now);
        CHECK(archive.start(dir, other.path() + "/dev-run.log", "about\n", "logs.zip"));
        t.restart();
        while (archive.status().state == QLatin1String("running") && t.elapsed() < 10000)
            QThread::msleep(10);
        const QMap<QString, Entry> again = readZip(archive.result());
        CHECK(again.contains("dev-run.log"));
        CHECK(!again.contains("moonlightweb.log"));
    }

    // A folder a bench has filled: the last trace of each sort goes in, and the
    // others are not even read (1.5 GB in 6,000 files on the machine that showed it).
    {
        QTemporaryDir bench;
        CHECK(bench.isValid());
        const QString d = bench.path();
        touch(d + "/moonlightweb.log", "server\n", now);
        for (int i = 0; i < 50; ++i) {
            const QString run = QStringLiteral("-%1-%2.csv").arg(1000 + i).arg(1793000000000LL + i);
            const QDateTime when = now.addSecs(-3600 + i);
            const QByteArray last = i == 49 ? "newest\n" : "older\n";
            touch(d + "/click-trace" + run, last, when);
            touch(d + "/relay-frames" + run, last, when);
            touch(d + "/relay-audio" + run, last, when);
        }
        LogArchive archive;
        CHECK(archive.start(d, QString(), "about\n", "logs.zip"));
        QElapsedTimer t;
        t.start();
        while (archive.status().state == QLatin1String("running") && t.elapsed() < 10000)
            QThread::msleep(10);
        const LogArchive::Status s = archive.status();
        CHECK_EQ(s.state, QString("done"));
        CHECK_EQ(s.files, 4);
        const QMap<QString, Entry> entries = readZip(archive.result());
        CHECK_EQ(entries.size(), qsizetype(5)); // about.txt too
        const QString lastRun = QStringLiteral("-1049-%1.csv").arg(1793000000049LL);
        CHECK(holds(entries.value("click-trace" + lastRun), "newest\n"));
        CHECK(holds(entries.value("relay-frames" + lastRun), "newest\n"));
        CHECK(holds(entries.value("relay-audio" + lastRun), "newest\n"));
    }

    // A log still open for writing, as the client log always is: on Windows
    // the directory listing says 0 bytes until its writer closes it, and the
    // archive left it out (issue #48: a Tesla's console, never in the zip).
    {
        QTemporaryDir live;
        CHECK(live.isValid());
        QFile writer(live.path() + "/moonlightweb-client.log");
        CHECK(writer.open(QIODevice::WriteOnly | QIODevice::Append));
        const QByteArray lines = "[Caps] browser {}\n[Life] visibility hidden\n";
        CHECK_EQ(writer.write(lines), qint64(lines.size()));
        CHECK(writer.flush()); // written, as the Logger does: no FlushFileBuffers
        const QList<QFileInfo> picked =
            LogArchive::latestPerKind(QDir(live.path()).entryInfoList(QDir::Files));
        CHECK_EQ(picked.size(), qsizetype(1));
        if (!picked.isEmpty()) CHECK_EQ(picked.first().size(), qint64(lines.size()));

        LogArchive archive;
        CHECK(archive.start(live.path(), QString(), "about\n", "logs.zip"));
        QElapsedTimer t;
        t.start();
        while (archive.status().state == QLatin1String("running") && t.elapsed() < 10000)
            QThread::msleep(10);
        CHECK_EQ(archive.status().state, QString("done"));
        CHECK_EQ(archive.status().doneBytes, qint64(lines.size()));
        CHECK(holds(readZip(archive.result()).value("moonlightweb-client.log"), lines));
        writer.close();
    }

    // Two directories read as one: the server's own, and the one a worker run
    // as SYSTEM (or a server run elevated) writes to. A kind is judged across
    // both, a name goes in once (the newest), and --log's file is left out of
    // neither.
    {
        QTemporaryDir own, host;
        CHECK(own.isValid() && host.isValid());
        const QString a = own.path();
        const QString b = host.path();
        touch(a + "/moonlightweb.log", "user run\n", now.addSecs(-10));
        touch(a + "/moonlightweb.log.20261114-090000", "user gen 1\n", now.addSecs(-500));
        touch(a + "/moonlightweb-worker-100.log", "user worker\n", now.addSecs(-300));
        touch(a + "/moonlightweb-client.log", "client\n", now.addSecs(-20));
        touch(b + "/moonlightweb.log", "elevated run\n", now.addSecs(-400));
        touch(b + "/moonlightweb-worker-200.log", "system worker\n", now.addSecs(-100));
        touch(b + "/click-trace-200-1700000000000.csv", "t,ms\n", now.addSecs(-90));

        QList<QFileInfo> listed = QDir(a).entryInfoList(QDir::Files);
        listed += QDir(b).entryInfoList(QDir::Files);
        QStringList names;
        for (const QFileInfo& f : LogArchive::latestPerKind(listed))
            names << f.fileName();
        names.sort();
        CHECK_EQ(names, QStringList({"click-trace-200-1700000000000.csv", "moonlightweb-client.log",
                                     "moonlightweb-worker-200.log", "moonlightweb.log",
                                     "moonlightweb.log.20261114-090000"}));

        LogArchive archive;
        CHECK(archive.start(QStringList{a, b}, QString(), "about\n", "logs.zip"));
        QElapsedTimer t;
        t.start();
        while (archive.status().state == QLatin1String("running") && t.elapsed() < 10000)
            QThread::msleep(10);
        CHECK_EQ(archive.status().state, QString("done"));
        CHECK_EQ(archive.status().files, 5);
        const QMap<QString, Entry> entries = readZip(archive.result());
        CHECK_EQ(entries.size(), qsizetype(6)); // about.txt and those five
        CHECK(holds(entries.value("moonlightweb.log"), "user run\n"));
        CHECK(holds(entries.value("moonlightweb-worker-200.log"), "system worker\n"));
        CHECK(holds(entries.value("click-trace-200-1700000000000.csv"), "t,ms\n"));

        // The server's own log in the second directory (an elevated run):
        // it is one of the listed files, not an extra one.
        LogArchive again;
        CHECK(again.start(QStringList{a, b}, b + "/moonlightweb.log", "about\n", "logs.zip"));
        t.restart();
        while (again.status().state == QLatin1String("running") && t.elapsed() < 10000)
            QThread::msleep(10);
        CHECK_EQ(again.status().files, 5);
        CHECK(holds(readZip(again.result()).value("moonlightweb.log"), "user run\n"));

        // No directory at all (a process that could have none): about.txt alone.
        LogArchive none;
        CHECK(none.start(QStringList(), QString(), "about\n", "logs.zip"));
        t.restart();
        while (none.status().state == QLatin1String("running") && t.elapsed() < 10000)
            QThread::msleep(10);
        CHECK_EQ(none.status().state, QString("done"));
        CHECK_EQ(none.status().files, 0);
    }

    // The Logger's threshold: DEBUG dropped unless asked for.
    {
        Logger* log = Logger::client();
        log->setLogFile(dir + "/threshold.log", /*rotating=*/false);
        log->setMinLevel(Logger::Info);
        log->log(Logger::Debug, "hidden line");
        log->log(Logger::Info, "shown line");
        log->setMinLevel(Logger::Debug);
        log->log(Logger::Debug, "verbose line");
        QFile f(dir + "/threshold.log");
        CHECK(f.open(QIODevice::ReadOnly));
        const QByteArray text = f.readAll();
        CHECK(!text.contains("hidden line"));
        CHECK(text.contains("shown line"));
        CHECK(text.contains("verbose line"));
        CHECK_EQ(Logger::instance()->minLevel(), Logger::Info); // the default
    }

    run_log_scrubber_tests();
}

// What the archive must never carry to a public issue, in the log's own
// formats, and what it must leave readable.
void run_log_scrubber_tests()
{
    SECTION("LogScrubber");

    LogScrubber::Names names;
    // This PC: its LAN card, VirtualBox, Tailscale (v4 and v6) and a Hyper-V
    // switch; one host with its LAN address.
    names.thisMachine = {{"TOWERX9"},
                         {"192.168.1.66", "192.168.56.1", "100.101.7.12", "172.24.208.1",
                          "fd7a:115c:a1e0::ab12:3c4d"}};
    names.hosts = {{{"TowerX9"}, {}},
                   {{"Nilo-MacBook-Pro"}, {}},
                   {{"zefs-macbook-pro2.home"}, {}},
                   {{"Wolf"}, {}},
                   {{"MiniBox7"}, {"192.168.1.9"}}};
    names.instance = "Salon";
    names.user = "orvane";
    LogScrubber s(names);

    // Secrets: rikey and the client id through Qt's error string, which quotes
    // the whole URL; the pairing handshake.
    {
        const QString out = s.scrubLine(
            R"~([Session] Launch failed: "Error transferring https://192.168.1.5:47984/launch?appid=1&uniqueid=0123456789ABCDEF&uuid=a1b2&mode=1920x1080x60&rikey=00112233445566778899aabbccddeeff&rikeyid=12345 - server replied: Service Unavailable" kind= 3)~");
        CHECK(!out.contains("00112233445566778899aabbccddeeff"));
        CHECK(!out.contains("0123456789ABCDEF"));
        CHECK(!out.contains("12345 "));
        CHECK(out.contains("rikey=(hidden)&rikeyid=(hidden)"));
        CHECK(out.contains("https://192.168.x.{a1}:47984/launch?appid=1&uniqueid=(hidden)"));
        CHECK(out.contains("mode=1920x1080x60"));
        const QString pair = s.scrubLine(
            "Pairing request failed: http pair → Error transferring http://10.0.0.2:47989/"
            "pair?devicename=roth&updateState=1&phrase=getservercert&salt=a1b2c3d4&clientcert="
            "2d2d2d2d2d424547 - server replied: Bad Request");
        CHECK(!pair.contains("a1b2c3d4"));
        CHECK(!pair.contains("2d2d2d2d2d424547"));
        CHECK(!pair.contains("roth"));
        CHECK(pair.contains("phrase=getservercert"));
        CHECK_EQ(s.scrubLine("<root><pairingsecret>ABCDEF0123</pairingsecret><paired>1</paired>"),
                 QString("<root><pairingsecret>(hidden)</pairingsecret><paired>1</paired>"));
    }
    CHECK_EQ(s.scrubLine("[Auth] PIN changed: 482913"), QString("[Auth] PIN changed: (hidden)"));
    CHECK_EQ(s.scrubLine("Pairing initiated for BCA1-22, PIN: 0427"),
             QString("Pairing initiated for BCA1-22, PIN: (hidden)"));
    CHECK_EQ(s.scrubLine("[Auth] Revoke request — token='AbC_dEf-123', size=43"),
             QString("[Auth] Revoke request — token='(hidden)', size=43"));
    CHECK_EQ(s.scrubLine("[IdentityManager] Using Moonlight common unique ID: 0123ABCD4567"),
             QString("[IdentityManager] Using Moonlight common unique ID: (hidden)"));
    CHECK_EQ(s.scrubLine(R"~([main] Revoke teardown (uid= "F1E2D3C4B5" ))~"),
             QString(R"~([main] Revoke teardown (uid= "(hidden)" ))~"));
    // ICE credentials, from libjuice in verbose mode and from a candidate.
    CHECK_EQ(s.scrubLine(R"~([rtc] juice: STUN integrity check failed, password="s3cr3tpwd")~"),
             QString(R"~([rtc] juice: STUN integrity check failed, password="(hidden)")~"));
    CHECK_EQ(s.scrubLine(R"~(STUN local ufrag check failed, expected="abcd", actual="efgh")~"),
             QString(R"~(STUN local ufrag check failed, expected="(hidden)", actual="(hidden)")~"));
    CHECK(!s.scrubLine("candidate:1 1 udp 2122 192.168.1.9 5000 typ host ufrag Xy12 network-id 1")
               .contains("Xy12"));
    CHECK_EQ(s.scrubLine("a=ice-pwd:abcdefghijklmnop"), QString("a=ice-pwd:(hidden)"));
    CHECK_EQ(s.scrubLine("Cookie: mw_session=abc; mw_player=def"), QString("Cookie: (hidden)"));
    CHECK_EQ(s.scrubLine("[Tunnel] Ready — host key C1:EC:02:3F:44:BE:05:AC:66:7A:C8:E9:E0"),
             QString("[Tunnel] Ready — host key (hidden)"));
    // Key ids (base64url, the first 12 characters), in the lines that write
    // them: ControlTunnel, AuthManager, SignalingServer. The tunnel's and the
    // hello's stay hidden even when an id reads like a word.
    CHECK_EQ(s.scrubLine("[Tunnel] Session 1a2b3c4d bound — both fingerprints verified, key "
                         "q1W2e3R4t5Y6"),
             QString("[Tunnel] Session 1a2b3c4d bound — both fingerprints verified, key (hidden)"));
    CHECK_EQ(s.scrubLine("[Tunnel] Session 1a2b3c4d bound — both fingerprints verified, key "
                         "abcdefghijkl"),
             QString("[Tunnel] Session 1a2b3c4d bound — both fingerprints verified, key (hidden)"));
    // ...and the start of the session token it was bound to.
    CHECK_EQ(s.scrubLine("[AuthManager] Bound pairing key Ab3dEf6hIj9k to session abcd1234"),
             QString("[AuthManager] Bound pairing key (hidden) to session (hidden)"));
    CHECK_EQ(s.scrubLine("[AuthManager] Bound pairing key Ab3dEf6hIj9k to session x-Y_9zQ1 "
                         "(session of before the update)"),
             QString("[AuthManager] Bound pairing key (hidden) to session (hidden) (session of "
                     "before the update)"));
    CHECK_EQ(s.scrubLine("hello announced key abcdefghijkl, session is paired with zz-YY_xx0011"),
             QString("hello announced key (hidden), session is paired with (hidden)"));
    // Any other key id after the word key: hex from 8, base64url from 12.
    CHECK_EQ(s.scrubLine("signing key: 0123abcd ready"), QString("signing key: (hidden) ready"));
    CHECK_EQ(s.scrubLine("Key 9F8E7D6C5B4A refused"), QString("Key (hidden) refused"));
    CHECK_EQ(s.scrubLine("device key q1W2e3R4t5Y6Z_ was revoked"),
             QString("device key (hidden) was revoked"));
    // Words after "key" stay, and so does "keyboard".
    for (const char* plain : {"[Input] waiting for a key press before the stream",
                              "[Pair] key verification failed: the signature does not hold",
                              "[Pair] Key Verification done", "[Input] keyboard layout 0000040C",
                              "[Video] key frame requested, key 1234567 short"}) {
        CHECK_EQ(s.scrubLine(plain), QString(plain));
    }

    // The account a worker is started as: user when it is the account the
    // server runs as, else one stand-in per account, the same each time.
    {
        LogScrubber::Names n;
        n.user = "owner.example";
        LogScrubber t(n);
        CHECK_EQ(
            t.scrubLine(
                R"~([StreamWorkerHost] Worker spawned in the console session as "OWNER.EXAMPLE" , pid= 4321)~"),
            QString(
                R"~([StreamWorkerHost] Worker spawned in the console session as "user" , pid= 4321)~"));
        CHECK_EQ(
            t.scrubLine(
                R"~([StreamWorkerHost] Worker spawned in the console session as "alex.example" , pid= 11)~"),
            QString(
                R"~([StreamWorkerHost] Worker spawned in the console session as "user-2" , pid= 11)~"));
        CHECK_EQ(
            t.scrubLine(
                R"~([StreamWorkerHost] Worker spawned through its launcher as "Casey.Example" , pid= 12)~"),
            QString(
                R"~([StreamWorkerHost] Worker spawned through its launcher as "user-3" , pid= 12)~"));
        CHECK_EQ(
            t.scrubLine(
                R"~([StreamWorkerHost] Worker spawned in the console session as "ALEX.EXAMPLE" , pid= 13)~"),
            QString(
                R"~([StreamWorkerHost] Worker spawned in the console session as "user-2" , pid= 13)~"));
        CHECK_EQ(
            t.scrubLine("[StreamWorkerHost] Worker spawned through its launcher as svc_mw, pid=14"),
            QString("[StreamWorkerHost] Worker spawned through its launcher as user-4, pid=14"));
        // Named again later, anywhere: the same stand-in.
        CHECK_EQ(t.scrubLine("[Session] profile of alex.example loaded"),
                 QString("[Session] profile of user-2 loaded"));
        CHECK_EQ(
            t.scrubLine(
                R"~([StreamWorkerHost] Worker spawned in the console session as "owner.example" , pid= 15)~"),
            QString(
                R"~([StreamWorkerHost] Worker spawned in the console session as "user" , pid= 15)~"));
        // A note after the account stays, and is not part of it.
        CHECK_EQ(
            t.scrubLine(
                R"~([StreamWorkerHost] Worker spawned in the console session as "alex.example (elevated)" , pid= 16)~"),
            QString(
                R"~([StreamWorkerHost] Worker spawned in the console session as "user-2 (elevated)" , pid= 16)~"));
        // A whole export: neither the account nor the key id is left.
        const QByteArray out = t.scrub(
            "[StreamWorkerHost] Worker spawned in the console session as \"alex.example\" , pid= "
            "11\n"
            "[Tunnel] Session 1a2b3c4d bound — both fingerprints verified, key q1W2e3R4t5Y6\n");
        CHECK(!out.contains("alex.example"));
        CHECK(!out.contains("q1W2e3R4t5Y6"));
    }
    // An account named before the line that says it is one: on line 1 in a
    // path and in a sentence, its "launcher as" line on line 5.
    {
        LogScrubber::Names n;
        n.user = "owner.example";
        LogScrubber u(n);
        const QByteArray out = u.scrub(
            "[Settings] read C:\\Users\\sam.example\\AppData\\Local\\x.ini for sam.example\n"
            "[Video] encoder ready\n"
            "[Audio] device ready\n"
            "[Session] launch asked\n"
            "[StreamWorkerHost] Worker spawned through its launcher as \"sam.example\" , pid= 7\n");
        const QList<QByteArray> lines = out.split('\n');
        CHECK_EQ(QString::fromUtf8(lines.at(0)),
                 QString("[Settings] read C:\\Users\\user-2\\AppData\\Local\\x.ini for user-2"));
        CHECK(!out.contains("sam.example"));
        // Across the files of one archive: the account learned from the
        // second file first.
        LogScrubber v(n);
        v.learnAccounts(QStringLiteral("[StreamWorkerHost] Worker spawned in the console session "
                                       "as \"jo.example\" , pid= 8\n"));
        CHECK_EQ(v.scrubLine("[Settings] profile C:/Users/jo.example/Documents for jo.example"),
                 QString("[Settings] profile C:/Users/user-2/Documents for user-2"));
        // The server's own account in a path stays user.
        CHECK_EQ(v.scrubLine("[Settings] profile C:/Users/owner.example/Documents"),
                 QString("[Settings] profile C:/Users/user/Documents"));
    }
    CHECK(LogScrubber::notice().contains("user-2"));
    // Keystrokes: hidden, the line kept; the switch's own line stays.
    CHECK_EQ(s.scrubLine("[KBD] KeyA client 'a' (non-US) -> position VK 0x41 | Notepad: a"),
             QString("[KBD] (keystroke hidden)"));
    CHECK_EQ(s.scrubLine("[KBD] keyboard diagnostics on — one line per printable key press"),
             QString("[KBD] keyboard diagnostics on — one line per printable key press"));
    CHECK_EQ(s.scrubLine("[StreamView] Input gate closed (focus): Bank statement.pdf - Viewer"),
             QString("[StreamView] Input gate closed (focus): (hidden)"));
    CHECK_EQ(s.scrubLine("[Auth] Geo data stored for session abcd1234: Lyon, France"),
             QString("[Auth] Geo data stored for session abcd1234: (hidden)"));
    CHECK_EQ(s.scrubLine("Wake-on-LAN sent to host (aa:bb:cc:dd:ee:ff)"),
             QString("Wake-on-LAN sent to host ((hidden MAC))"));
    CHECK(!s.scrubLine("contact: someone.else@example.org").contains("example.org"));

    // Links that open the instance; the project's own names stay.
    CHECK_EQ(
        s.scrubLine(
            R"~([RDV] line up — "https://stream.moonlightweb.top/41zvnyqjdnybgwhw8f20martz4")~"),
        QString(R"~([RDV] line up — "https://stream.moonlightweb.top/(link)")~"));
    CHECK_EQ(s.scrubLine("  From the internet: https://stream.dev.moonlightweb.top/wwj7jmmpb"),
             QString("  From the internet: https://stream.dev.moonlightweb.top/(link)"));
    CHECK_EQ(s.scrubLine("[k3j4 guest 2@192.168.1.20] page /p/Zx81-abcdefgh — Mozilla/5.0"),
             QString("[k3j4 guest 2@192.168.x.{a2}] page /p/(link) — Mozilla/5.0"));
    CHECK_EQ(s.scrubLine("[k3j4 owner@192.168.1.20] page /41zvnyqjdnybgwhw8f20martz4 — x"),
             QString("[k3j4 owner@192.168.x.{a2}] page /(link) — x"));
    // A share link after a host and its port, and after the rendezvous path.
    CHECK_EQ(s.scrubLine("join failed: https://192.168.1.66:8443/p/Zx81-abcdefgh?x=1"),
             QString("join failed: https://192.168.x.{A}:8443/p/(link)?x=1"));
    CHECK_EQ(
        s.scrubLine("[k3j4 owner@192.168.1.20] page /41zvnyqjdnybgwhw8f20martz4/p/Zx81-abcdefgh"),
        QString("[k3j4 owner@192.168.x.{a2}] page /(link)/p/(link)"));
    CHECK_EQ(LogScrubber::hideShareLinks("/p/(link) and /p/abc stay"),
             QString("/p/(link) and /p/abc stay"));
    // The token as a query; another key ending in "token" is not this one.
    CHECK_EQ(LogScrubber::hideShareLinks("GET /api/share/player/info?token=Zx81-abc&x=1"),
             QString("GET /api/share/player/info?token=(hidden)&x=1"));
    CHECK_EQ(LogScrubber::hideShareLinks("mytoken=abc"), QString("mytoken=abc"));
    // And as a JSON member, in the archive too.
    CHECK_EQ(LogScrubber::hideShareLinks(R"({"token": "Zx81-abcdefgh", "slot": 2})"),
             QString(R"~({"token": "(hidden)", "slot": 2})~"));
    CHECK_EQ(LogScrubber::hideShareLinks(R"({"mytoken": "abc"})"),
             QString(R"({"mytoken": "abc"})"));
    CHECK_EQ(s.scrubLine(R"(join body {"token":"Zx81-abcdefgh"})"),
             QString(R"~(join body {"token":"(hidden)"})~"));
    CHECK_EQ(s.scrubLine("SSL certificate loaded from source: CN=8f3b2aa.moonlightweb.top"),
             QString("SSL certificate loaded from source: CN=instance.moonlightweb.top"));
    CHECK_EQ(s.scrubLine("Untrusted Host 'towerx9.tailq7x2k9.ts.net' refused"),
             QString("Untrusted Host '{A}.tailnet.ts.net' refused"));
    // The name a tunnel or proxy on this PC reaches it under: an owner's own
    // domain goes, a tunnel service's suffix stays, a tailnet name is as above.
    // A scrubber of its own: a tailnet name takes a machine letter, which would
    // move the letters the checks below expect.
    {
        LogScrubber f(names);
        CHECK_EQ(
            f.scrubLine("[HttpServer] Requests from this machine under the name "
                        "'games.someone-own.example' (a tunnel or proxy on this PC, or another "
                        "page): treated as remote, without this machine's rights"),
            QString("[HttpServer] Requests from this machine under the name "
                    "'(a name of its own)' (a tunnel or proxy on this PC, or another "
                    "page): treated as remote, without this machine's rights"));
        CHECK_EQ(f.scrubLine("under the name 'quiet-river-blue.trycloudflare.com' (a"),
                 QString("under the name '(name).trycloudflare.com' (a"));
        CHECK_EQ(f.scrubLine("under the name 'ab12.ngrok-free.app' (a"),
                 QString("under the name '(name).ngrok-free.app' (a"));
        CHECK_EQ(f.scrubLine("under the name 'towerx9.tailq7x2k9.ts.net' (a"),
                 QString("under the name '{A}.tailnet.ts.net' (a"));
        CHECK_EQ(f.scrubLine("under the name '(not a name)' (a"),
                 QString("under the name '(not a name)' (a"));
        CHECK_EQ(f.scrubLine("under the name '(none)' (a"), QString("under the name '(none)' (a"));
        // Anything else in parentheses is a header as it came (0.5.1 and before)
        CHECK_EQ(f.scrubLine("untrusted Host '(home.someone-own.example' (possible"),
                 QString("untrusted Host '(a name of its own)' (possible"));
        // A tailnet name the rule above does not take keeps only its suffix
        CHECK_EQ(f.scrubLine("under the name 'pc_1.tailq7x2k9.ts.net' (a"),
                 QString("under the name '(name).ts.net' (a"));
        CHECK_EQ(
            f.scrubLine("[HttpServer] Local privilege denied for untrusted Host "
                        "'mw.someone-own.example:443' (possible DNS rebinding) on /api/health"),
            QString("[HttpServer] Local privilege denied for untrusted Host "
                    "'(a name of its own)' (possible DNS rebinding) on /api/health"));
    }

    // Machines: one capital letter each, by name and by address, {A} being
    // this PC; letters given in order of appearance (MiniBox7's address came
    // first, in the candidate line: {B}); generic words left alone.
    CHECK_EQ(s.scrubLine("[NETWORK] TowerX9 is online (192.168.1.12:47989)"),
             QString("[NETWORK] {A} is online (192.168.x.{a3}:47989)"));
    CHECK_EQ(s.scrubLine("[NETWORK] MiniBox7 is online (192.168.1.9:47989)"),
             QString("[NETWORK] {B} is online (192.168.x.{B}:47989)"));
    CHECK_EQ(s.scrubLine("Host updated: Nilo-MacBook-Pro, then nilo-macbook-pro again"),
             QString("Host updated: {C}, then {C} again"));
    CHECK_EQ(s.scrubLine("mDNS host discovered: zefs-macbook-pro2.local."),
             QString("mDNS host discovered: {D}.local."));
    CHECK_EQ(s.scrubLine("[WolfApi] Wolf answered; MiniBox7 did not"),
             QString("[WolfApi] Wolf answered; {B} did not"));
    // A machine the host list does not know, by its LAN name, is a machine
    // too; Chrome's random mDNS names stay.
    CHECK_EQ(s.scrubLine("mDNS host discovered: Kids-iPad.local. (and kids-ipad.lan) "
                         "f6636672-ff76-4595-8733-2a171e4fcb18.local"),
             QString("mDNS host discovered: {E}.local. (and {E}.lan) "
                     "f6636672-ff76-4595-8733-2a171e4fcb18.local"));
    // This PC's own interfaces are {A}, a second one under the same prefix
    // {A2}; an address of no known machine is a small letter and a number.
    CHECK_EQ(
        s.scrubLine(
            R"~([InternetAccess] Local LAN IP: "192.168.1.66" — all reachable: QList("192.168.1.66", "100.101.7.12", "192.168.56.1", "172.24.208.1", "172.29.128.1"))~"),
        QString(
            R"~([InternetAccess] Local LAN IP: "192.168.x.{A}" — all reachable: QList("192.168.x.{A}", "100.x.x.{A}", "192.168.x.{A2}", "172.24.x.{A}", "172.29.x.{c1}"))~"));
    CHECK_EQ(
        s.scrubLine(
            R"~(Selected candidate pair: local "host fd7a:115c:a1e0::ab12:3c4d:48550/UDP" -> remote "prflx 192.168.1.20:50000/UDP")~"),
        QString(
            R"~(Selected candidate pair: local "host fd::{A}:48550/UDP" -> remote "prflx 192.168.x.{a2}:50000/UDP")~"));
    CHECK_EQ(s.scrubLine("[Settings] instance name: Salon"),
             QString("[Settings] instance name: instance-name"));
    CHECK_EQ(s.scrubLine("[CERT] Found private key: file=C:/Users/orvane/AppData/cert/key.pem"),
             QString("[CERT] Found private key: file=C:/Users/user/AppData/cert/key.pem"));
    CHECK_EQ(s.scrubLine(R"~(dir "C:\\Users\\Pibu\\AppData" and /home/quarn/x and /Users/quix/y)~"),
             QString(R"~(dir "C:\\Users\\user\\AppData" and /home/user/x and /Users/user/y)~"));
    CHECK_EQ(s.scrubLine("Worker spawned in the console session as \"orvane (elevated)\""),
             QString("Worker spawned in the console session as \"user (elevated)\""));

    // Addresses: public ones by a number under a prefix no address has; LAN,
    // CGNAT, link-local and ULA ones of no known machine by a small letter
    // per subnet and a number, under the range's own octets; loopback kept;
    // versions and clocks are not addresses. Subnets a (192.168.1), b
    // (10.0.0) and c (172.29.128) come from the lines above.
    CHECK_EQ(s.scrubLine("[UPNP] External IP address: 88.12.34.56"),
             QString("[UPNP] External IP address: 256.x.x.{1}"));
    CHECK_EQ(s.scrubLine(R"~(Public IP changed from "88.12.34.56" to "90.1.2.3")~"),
             QString(R"~(Public IP changed from "256.x.x.{1}" to "256.x.x.{2}")~"));
    CHECK_EQ(
        s.scrubLine("peers 10.0.0.1 172.20.1.1 127.0.0.1 100.101.1.2 169.254.3.4 0.3.1.22"),
        QString("peers 10.x.x.{b2} 172.20.x.{d1} 127.0.0.1 100.x.x.{e1} 169.254.x.{f1} 0.3.1.22"));
    CHECK_EQ(s.scrubLine("[2026-09-30 10:00:00.123] [INFO] Chrome/153.0.0.0 Safari/537.36"),
             QString("[2026-09-30 10:00:00.123] [INFO] Chrome/153.0.0.0 Safari/537.36"));
    CHECK_EQ(
        s.scrubLine(R"~(candidate:1 1 UDP 2122 3fff:abc:abc:de0:aaaa:bbbb:1:2 5000 typ host)~"),
        QString(R"~(candidate:1 1 UDP 2122 3xxx::{3} 5000 typ host)~"));
    CHECK_EQ(s.scrubLine("from [3fff:abc:abc:de0:aaaa:bbbb:1:2]:443 and fd12:3456::c1 fe80::1 ::1"),
             QString("from [3xxx::{3}]:443 and fd::{g1} fe80::{h1} ::1"));
    CHECK_EQ(s.scrubLine("mapped ::ffff:88.12.34.56 at 12:34:56"),
             QString("mapped ::ffff:256.x.x.{1} at 12:34:56"));

    // With no machine known, who talks to whom still reads: a small letter
    // per subnet, a number per address, the network and the broadcast keeping
    // theirs; past z the letters go on as aa, ab...
    {
        LogScrubber lan;
        CHECK_EQ(lan.scrubLine("192.168.1.66 -> 192.168.1.9, then 192.168.1.66 again"),
                 QString("192.168.x.{a1} -> 192.168.x.{a2}, then 192.168.x.{a1} again"));
        CHECK_EQ(lan.scrubLine("SSDP 192.168.1.255 on 192.168.1.0/24 via 239.255.255.250"),
                 QString("SSDP 192.168.x.{a255} on 192.168.x.{a0}/24 via 239.255.255.250"));
        CHECK_EQ(lan.scrubLine("100.101.7.12 192.168.56.1 172.24.208.1 172.29.128.1"),
                 QString("100.x.x.{b1} 192.168.x.{c1} 172.24.x.{d1} 172.29.x.{e1}"));
        QString last;
        for (int i = 0; i < 21; ++i) // f to z
            last = lan.scrubLine(QStringLiteral("10.0.%1.7").arg(i));
        CHECK_EQ(last, QString("10.x.x.{z1}"));
        CHECK_EQ(lan.scrubLine("10.0.21.7 10.0.22.7"), QString("10.x.x.{aa1} 10.x.x.{ab1}"));
    }
    // IPv6 with its port and no brackets, the way libdatachannel writes a pair.
    {
        LogScrubber pair;
        CHECK_EQ(
            pair.scrubLine(
                R"~(Selected candidate pair: local "host fd7a:115c:a1e0::ab12:3c4d:48550/UDP" -> remote "prflx fd7a:115c:a1e0::ab12:3c4d:63433/UDP")~"),
            QString(
                R"~(Selected candidate pair: local "host fd::{a1}:48550/UDP" -> remote "prflx fd::{a1}:63433/UDP")~"));
        CHECK_EQ(pair.scrubLine("srflx 3fff:abc:abc:de0:aaaa:bbbb:1:2:5000/UDP at 10:00:00.123"),
                 QString("srflx 3xxx::{1}:5000/UDP at 10:00:00.123"));
    }

    // Whole files: PEM blocks go, line endings stay.
    CHECK_EQ(LogScrubber().scrub("a\r\n-----BEGIN PRIVATE KEY-----\r\nMIIE\r\n-----END PRIVATE "
                                 "KEY-----\r\nb\n"),
             QByteArray("a\r\n-----BEGIN PRIVATE KEY----- (hidden) -----END PRIVATE KEY-----"
                        "\r\nb\n"));

    // In the archive: every file and about.txt, one scrubber for all of them.
    {
        QTemporaryDir tmp;
        const QByteArray log = "[Auth] PIN changed: 482913\n"
                               "[UPNP] External IP address: 88.12.34.56\n"
                               "[NETWORK] MiniBox7 is online (192.168.1.9:47989)\n";
        touch(tmp.path() + "/moonlightweb.log", log, QDateTime::currentDateTime());
        LogArchive archive;
        CHECK(archive.start(tmp.path(), QString(), "Settings file: /home/orvane/s.json\n",
                            "logs.zip", LogScrubber(names)));
        QElapsedTimer t;
        t.start();
        while (archive.status().state == QLatin1String("running") && t.elapsed() < 10000)
            QThread::msleep(10);
        CHECK_EQ(archive.status().state, QString("done"));
        const QMap<QString, Entry> entries = readZip(archive.result());
        const QByteArray expected = "[Auth] PIN changed: (hidden)\n"
                                    "[UPNP] External IP address: 256.x.x.{1}\n"
                                    "[NETWORK] {B} is online (192.168.x.{B}:47989)\n";
        CHECK(holds(entries.value("moonlightweb.log"), expected));
        CHECK(holds(entries.value("about.txt"), "Settings file: /home/user/s.json\n"));
    }

    // What moonlightweb-client.log gets of a page's batch: no share link, in
    // the page's address as in its lines, whatever is cut to length.
    SECTION("Client log lines");
    {
        const QString token = "Zx81-abcdefghijklmnopqrstuvwxyz0123456789AB";
        QJsonObject body;
        body["id"] = "k3j4!x";
        body["seq"] = 0;
        body["page"] = "/p/" + token;
        body["ua"] = "Mozilla/5.0";
        body["dropped"] = 2;
        QJsonArray lines;
        lines.append(
            QJsonObject{{"t", 0.0},
                        {"l", "warn"},
                        {"m", "join failed: https://192.168.1.66:8443/p/" + token + "?x=1"}});
        lines.append(QJsonObject{{"t", 0.0}, {"l", "info"}, {"m", "two\nlines /p/" + token}});
        lines.append(QJsonObject{
            {"t", 0.0}, {"l", "error"}, {"m", QString(2 * 1024 - 5, 'a') + "/p/" + token}});
        lines.append(
            QJsonObject{{"t", 0.0},
                        {"l", "warn"},
                        {"m", "GET /api/share/player/info?token=" + token + "&x=1 failed"}});
        body["lines"] = lines;
        // No six characters in a row of the token, anywhere.
        auto leaks = [&token](const QString& text) {
            for (int i = 0; i + 6 <= token.size(); i++)
                if (text.contains(token.mid(i, 6))) return true;
            return false;
        };
        const QList<ClientLogLine> out = clientLogLines(body, "guest 2", "192.168.1.20");
        CHECK_EQ(out.size(), 6);
        for (const ClientLogLine& line : out)
            CHECK(!leaks(line.text));
        CHECK_EQ(out.value(0).text,
                 QString("[k3j4x guest 2@192.168.1.20] page /p/(link) — Mozilla/5.0"));
        CHECK_EQ(out.value(0).level, Logger::Info);
        CHECK_EQ(out.value(1).level, Logger::Warning);
        CHECK(out.value(1).text.endsWith(" 2 earlier lines dropped (the page's buffer was full)"));
        CHECK_EQ(out.value(2).level, Logger::Warning);
        CHECK(out.value(2).text.endsWith(" join failed: https://192.168.1.66:8443/p/(link)?x=1"));
        CHECK(out.value(3).text.endsWith(" two ⏎ lines /p/(link)"));
        CHECK_EQ(out.value(4).level, Logger::Error);
        CHECK(out.value(4).text.endsWith(QString(2 * 1024 - 5, 'a') + "/p/(l […]"));
        CHECK(out.value(5).text.endsWith(" GET /api/share/player/info?token=(hidden)&x=1 failed"));

        // A later batch: no page line. A page's address cut to 200 characters
        // past the link's start.
        body["seq"] = 1;
        body.remove("dropped");
        CHECK_EQ(clientLogLines(body, "owner", "127.0.0.1").size(), 4);
        body["seq"] = 0;
        body["page"] = QString(195, 'x') + "/p/" + token;
        const QString page = clientLogLines(body, "owner", "127.0.0.1").value(0).text;
        CHECK(page.contains(QString(195, 'x') + "/p/(l — Mozilla/5.0"));
        CHECK(!leaks(page));
    }

    // A page's text is data: it stays on one line, and cannot draw a line of
    // the server's own (a forged time stamp and level after a line break).
    SECTION("Client log lines: one line each, whatever the page wrote");
    {
        CHECK_EQ(neutralizeClientText("a\nb\r\nc\rd\te"), QString("a ⏎ b ⏎ c ⏎ d e"));
        CHECK_EQ(neutralizeClientText(QString("x") + QChar(0x1b) + "[31m" + QChar(0x7f) +
                                      QChar(0x85) + QChar(0x2028) + QChar(0x2029) + "y"),
                 QString("x") + QChar(0xfffd) + "[31m" + QString(4, QChar(0xfffd)) + "y");
        CHECK_EQ(neutralizeClientText("é ⏎ 中文 🙂"), QString("é ⏎ 中文 🙂"));

        QJsonObject body;
        body["id"] = "p1";
        body["seq"] = 1;
        QJsonArray lines;
        lines.append(
            QJsonObject{{"t", 0.0},
                        {"l", "info"},
                        {"m", QString("ok\n2026-11-26 19:00:00.000 [ERROR] [Session] forged") +
                                  QChar(0) + "end"}});
        lines.append(QJsonObject{{"t", 0.0}, {"l", "warn"}, {"m", QString(5000, 'b')}});
        body["lines"] = lines;
        const QList<ClientLogLine> out = clientLogLines(body, "owner", "10.0.0.2");
        CHECK_EQ(out.size(), 2);
        for (const ClientLogLine& line : out) {
            CHECK(!line.text.contains('\n'));
            CHECK(!line.text.contains('\r'));
            CHECK(!line.text.contains(QChar(0)));
            CHECK(line.text.startsWith("[p1 owner@10.0.0.2] "));
        }
        CHECK(out.value(0).text.contains("ok ⏎ 2026-11-26 19:00:00.000 [ERROR] [Session] forged"));
        CHECK(out.value(1).text.endsWith(QString(kClientLineChars, 'b') + " […]"));
        CHECK(out.value(1).text.size() <
              kClientLineChars + 64); // the tag, the page's time, the mark
    }

    // What a page prints may carry what is no one's business: the owner link's
    // fragment keys, a share PIN, a cookie, a token. Hidden, by the server.
    SECTION("Client log lines: a page's secrets are hidden");
    {
        const QString k = "AbCdEf0123456789xyzXYZ";
        struct Case
        {
            QString in;
            QString out;
        };
        const QList<Case> cases = {
            {"open https://app.moonlightweb.top/" + k + "#k=" + k + "&n=" + k,
             "open https://app.moonlightweb.top/" + k + "#k=(hidden)&n=(hidden)"},
            {"GET /api/booth/join?code=482913&x=1", "GET /api/booth/join?code=(hidden)&x=1"},
            {"POST /x?Token=" + k, "POST /x?Token=(hidden)"},
            {"{\"pin\":\"4829\",\"name\":\"tv\"}", "{\"pin\":\"(hidden)\",\"name\":\"tv\"}"},
            {"{\"pin\": 4829}", "{\"pin\": \"(hidden)\"}"},
            // An owner link's exchange answers its keys in a JSON body.
            {"answer {\"k\":\"" + k + "\",\"n\":\"" + k + "\",\"host\":\"x\"}",
             "answer {\"k\":\"(hidden)\",\"n\":\"(hidden)\",\"host\":\"x\"}"},
            {"{\"sid\":\"" + k + "\",\"pwd\":\"" + k + "\",\"passwd\":\"" + k + "\"}",
             "{\"sid\":\"(hidden)\",\"pwd\":\"(hidden)\",\"passwd\":\"(hidden)\"}"},
            {"Cookie: mw_session=" + k + "; other=1", "Cookie: (hidden)"},
            {"authorization=Bearer " + k, "authorization=(hidden)"},
            {"sent mw_session=" + k + " back", "sent mw_session=(hidden) back"},
            {"nothing here: n=5 without a separator", "nothing here: n=5 without a separator"},
        };
        for (const Case& c : cases)
            CHECK_EQ(hideClientSecrets(c.in), c.out);

        QJsonObject body;
        body["id"] = "p2";
        body["seq"] = 0;
        body["page"] = "/#k=" + k;
        body["ua"] = "UA";
        QJsonArray lines;
        lines.append(QJsonObject{{"t", 0.0}, {"l", "error"}, {"m", "join …?code=482913 failed"}});
        lines.append(QJsonObject{{"t", 0.0}, {"l", "warn"}, {"m", "link …#k=" + k}});
        body["lines"] = lines;
        for (const ClientLogLine& line : clientLogLines(body, "owner", "10.0.0.2")) {
            CHECK(!line.text.contains(k));
            CHECK(!line.text.contains("482913"));
        }
    }

    // Per sender and per minute, in lines and in bytes; what goes past is
    // counted once, as the sender's next minute begins.
    SECTION("Client log budget");
    {
        ClientLogBudget budget;
        const ClientLogBudget::Limits limits{3, 100};
        auto many = [](int n, int size) {
            QList<ClientLogLine> out;
            for (int i = 0; i < n; i++)
                out.append({Logger::Error, QString(size, 'e')});
            return out;
        };
        CHECK_EQ(budget.admit("s1", many(5, 10), limits, 1000).size(), 3); // lines
        CHECK_EQ(budget.admit("s1", many(1, 10), limits, 2000).size(), 0);
        CHECK_EQ(budget.admit("s2", many(1, 10), limits, 2000).size(), 1); // its own budget
        CHECK_EQ(budget.admit("s3", many(3, 60), limits, 2000).size(), 1); // bytes
        // The next minute: the count first, then the new minute's lines.
        const QList<ClientLogLine> next = budget.admit("s1", many(1, 10), limits, 61000);
        CHECK_EQ(next.size(), 2);
        CHECK_EQ(next.value(0).level, Logger::Warning);
        CHECK(next.value(0).text.startsWith("[s1] 3 client lines dropped"));
        // Nothing dropped: no count.
        CHECK_EQ(budget.admit("s2", many(1, 10), limits, 70000).size(), 1);
        // A minute with nothing dropped after one that did: one count only.
        CHECK_EQ(budget.admit("s1", many(1, 10), limits, 130000).size(), 1);
        // The real budgets hold what they say.
        CHECK(ClientLogBudget::kQuiet.lines < ClientLogBudget::kDebug.lines);
        CHECK(ClientLogBudget::kQuiet.bytes < ClientLogBudget::kDebug.bytes);
        // A clock that goes back starts a new minute: the count, then the lines.
        CHECK_EQ(budget.admit("s4", many(4, 10), limits, 500000).size(), 3);
        const QList<ClientLogLine> back = budget.admit("s4", many(1, 10), limits, 400000);
        CHECK_EQ(back.size(), 2);
        CHECK(back.value(0).text.startsWith("[s4] 1 client lines dropped"));

        // Out of debug mode, a line the page marked as an error counts like any
        // other: the level bounds nothing.
        {
            ClientLogBudget quiet;
            QList<ClientLogLine> errors;
            for (int i = 0; i < ClientLogBudget::kQuiet.lines + 30; i++)
                errors.append({i % 2 ? Logger::Error : Logger::Warning, QStringLiteral("x")});
            CHECK_EQ(quiet.admit("s", errors, ClientLogBudget::kQuiet, 0).size(),
                     ClientLogBudget::kQuiet.lines);
            QList<ClientLogLine> big{{Logger::Error, QString(40 * 1024, 'e')},
                                     {Logger::Error, QString(40 * 1024, 'e')}};
            CHECK_EQ(quiet.admit("t", big, ClientLogBudget::kQuiet, 0).size(), 1); // 64 KB
        }

        // Senders are bounded: past kMaxSenders, the stalest goes, and comes
        // back with a new minute.
        {
            ClientLogBudget crowd;
            CHECK_EQ(crowd.admit("first", many(5, 1), limits, 1000).size(), 3);
            CHECK_EQ(crowd.admit("first", many(1, 1), limits, 1001).size(), 0); // spent
            for (int i = 1; i < ClientLogBudget::kMaxSenders; i++)
                CHECK_EQ(crowd.admit(QString::number(i), many(1, 1), limits, 2000 + i).size(), 1);
            // Still remembered with 256 senders: still spent.
            CHECK_EQ(crowd.admit("first", many(1, 1), limits, 3000).size(), 0);
            // The 257th pushes the stalest out: "first", whose window began first.
            CHECK_EQ(crowd.admit("newcomer", many(1, 1), limits, 4000).size(), 1);
            CHECK_EQ(crowd.admit("first", many(1, 1), limits, 4001).size(), 1);
        }
    }

    // A guest's page out of debug mode is answered 404, as before; an owner's
    // is heard, for its warnings and errors.
    SECTION("Client log: who is heard out of debug mode");
    {
        CHECK(clientLogHeard(true, false));   // a guest, in debug mode
        CHECK(clientLogHeard(true, true));    // an owner, in debug mode
        CHECK(!clientLogHeard(false, false)); // a guest, out of it: 404
        CHECK(clientLogHeard(false, true));   // an owner, out of it
    }

    SECTION("Client log sender: a digest of the session, never its token");
    {
        const QString token = "k9f8e7d6c5b4a3210fedcba9876543210";
        const QString a = clientLogSender(token, "10.0.0.2");
        CHECK(a.startsWith("session "));
        CHECK(!a.contains(token.left(8)));
        CHECK_EQ(a, clientLogSender(token, "10.0.0.3")); // one session, any address
        CHECK(a != clientLogSender(token + "x", "10.0.0.2"));
        CHECK_EQ(clientLogSender("", "127.0.0.1"), QString("host@127.0.0.1"));
    }
}
