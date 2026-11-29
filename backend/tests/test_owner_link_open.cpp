/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * `moonlightweb --open-link`, run by the installer's last page at the click on
 * Finish: the owner's link when it can be had; otherwise the cause in its log
 * (never a link, a key or a nonce) and, once, this machine's admin page without
 * a key. Never that page for a printed link, under --dev or --autostart.
 */
#include "test_framework.h"
#include "server/OwnerLinkOpen.h"

#include <QFile>
#include <QStringList>
#include <QTemporaryDir>

namespace {

// The handoff page as the server hands it out: what rides in its fragment must
// never reach a log line.
const QString kHandoff = QStringLiteral("http://127.0.0.1:47989/owner-handoff#n=SECRETNONCE");
const QString kPrinted = QStringLiteral("https://host.example/#k=SECRETKEY");

struct Fake
{
    bool running = true;
    bool booth = false;
    QList<OwnerLinkOpen::Reply> replies; ///< one per question, the last one repeated
    QStringList asked;
    QStringList opened;
    QStringList said;
    QStringList logged;
    int warnings = 0;
    int pauses = 0;

    OwnerLinkOpen::Deps deps()
    {
        OwnerLinkOpen::Deps d;
        d.running = [this] { return running; };
        d.booth = [this] { return booth; };
        d.ask = [this](const QString& target) {
            asked << target;
            const int i = qMin(asked.size(), static_cast<int>(replies.size())) - 1;
            return i >= 0 ? replies[i] : OwnerLinkOpen::Reply{};
        };
        d.pause = [this](int) { ++pauses; };
        d.open = [this](const QString& url) { opened << url; };
        d.say = [this](const QString& text) { said << text; };
        d.log = [this](bool warning, const QString& line) {
            logged << line;
            if (warning) ++warnings;
        };
        return d;
    }

    /// O3: no log line carries a link, a key, a nonce or a fragment.
    bool logIsClean() const
    {
        for (const QString& line : logged)
            if (line.contains(QLatin1String("://")) || line.contains(QLatin1Char('#')) ||
                line.contains(QLatin1String("k=")) || line.contains(QLatin1String("n=")) ||
                line.contains(QLatin1String("SECRET")) ||
                line.contains(QLatin1String("localhost")) ||
                line.contains(QLatin1String("127.0.0.1")))
                return false;
        return true;
    }

    bool logHas(const char* part) const
    {
        for (const QString& line : logged)
            if (line.contains(QLatin1String(part))) return true;
        return false;
    }
};

OwnerLinkOpen::Reply answered(const QString& url, bool pending = false)
{
    OwnerLinkOpen::Reply r;
    r.ok = true;
    r.httpStatus = 200;
    r.url = url;
    r.pending = pending;
    return r;
}

OwnerLinkOpen::Options opening(bool fallback = true)
{
    OwnerLinkOpen::Options o;
    o.fallback = fallback;
    o.fallbackUrl = OwnerLinkOpen::keylessAdminUrl(8443);
    o.notRunningText = QStringLiteral("not running\n");
    return o;
}

} // namespace

void run_owner_link_open_tests()
{
    using OwnerLinkOpen::keylessAdminUrl;
    using OwnerLinkOpen::run;

    SECTION("owner's link open: the keyless page has no key, query or fragment (O1)");

    CHECK_EQ(keylessAdminUrl(443), QStringLiteral("https://localhost/admin"));
    CHECK_EQ(keylessAdminUrl(8443), QStringLiteral("https://localhost:8443/admin"));
    CHECK(!keylessAdminUrl(8443).contains(QLatin1Char('?')));
    CHECK(!keylessAdminUrl(8443).contains(QLatin1Char('#')));

    SECTION("owner's link open: the question asked of the server");

    CHECK_EQ(OwnerLinkOpen::target(false, false),
             QStringLiteral("/api/server/remote-link?open=1&p=/admin"));
    CHECK_EQ(OwnerLinkOpen::target(false, true), QStringLiteral("/api/server/remote-link?open=1"));
    CHECK_EQ(OwnerLinkOpen::target(true, false),
             QStringLiteral("/api/server/remote-link?p=/admin"));
    CHECK_EQ(OwnerLinkOpen::target(true, true), QStringLiteral("/api/server/remote-link"));

    SECTION("owner's link open: a link in hand is opened, once, and said as opened");
    {
        Fake f;
        f.replies << answered(kHandoff);
        CHECK_EQ(run(f.deps(), opening()), 0);
        CHECK_EQ(f.opened, QStringList{kHandoff});
        CHECK(f.logHas("[OpenLink] asked"));
        CHECK(f.logHas("[OpenLink] gave the owner's link to the browser"));
        CHECK_EQ(f.warnings, 0);
        CHECK(f.logIsClean());
        CHECK(f.said.isEmpty());
    }

    SECTION("owner's link open: no server here, the keyless page instead (O1, O2, O3)");
    {
        Fake f;
        f.running = false;
        CHECK_EQ(run(f.deps(), opening()), 1);
        CHECK_EQ(f.opened, QStringList{keylessAdminUrl(8443)});
        CHECK(f.asked.isEmpty());
        CHECK(f.logHas("[OpenLink] asked"));
        CHECK(f.logHas("no server answers"));
        CHECK(f.logHas("to the browser instead"));
        CHECK_EQ(f.warnings, 1);
        CHECK(f.logIsClean());
        CHECK_EQ(f.said, QStringList{QStringLiteral("not running\n")});
    }

    SECTION("owner's link open: a refusal, the keyless page instead, its status logged");
    {
        Fake f;
        OwnerLinkOpen::Reply refused;
        refused.httpStatus = 403;
        refused.error = QStringLiteral("Only available to the host machine");
        f.replies << refused;
        CHECK_EQ(run(f.deps(), opening()), 1);
        CHECK_EQ(f.opened, QStringList{keylessAdminUrl(8443)});
        CHECK(f.logHas("HTTP 403"));
        // The terminal is told the server's words, the log a category.
        CHECK(!f.logHas("Only available"));
        CHECK_EQ(f.said,
                 QStringList{QStringLiteral("Failed: Only available to the host machine\n")});
        CHECK(f.logIsClean());
    }

    SECTION("owner's link open: a channel that cannot be asked");
    {
        Fake f;
        OwnerLinkOpen::Reply silent;
        silent.error = QStringLiteral("the channel belongs to another account");
        f.replies << silent;
        CHECK_EQ(run(f.deps(), opening()), 1);
        CHECK_EQ(f.opened.size(), 1);
        CHECK(f.logHas("could not be asked"));
        CHECK(!f.logHas("another account"));
        CHECK(f.logIsClean());
    }

    SECTION("owner's link open: no link made, the keyless page instead");
    {
        Fake f;
        f.replies << answered(QString());
        CHECK_EQ(run(f.deps(), opening()), 1);
        CHECK_EQ(f.asked.size(), 1); // not "not yet": asked once
        CHECK_EQ(f.opened, QStringList{keylessAdminUrl(8443)});
        CHECK(f.logHas("made no link"));
        CHECK_EQ(f.said, QStringList{QStringLiteral("No link could be made.\n")});
        CHECK(f.logIsClean());
    }

    SECTION("owner's link open: 'not yet' to the end is asked a bounded number of times");
    {
        Fake f;
        f.replies << answered(QString(), /*pending=*/true);
        CHECK_EQ(run(f.deps(), opening()), 1);
        CHECK_EQ(f.asked.size(), OwnerLinkOpen::kAttempts);
        CHECK_EQ(f.pauses, OwnerLinkOpen::kAttempts - 1);
        CHECK_EQ(f.opened, QStringList{keylessAdminUrl(8443)});
        CHECK(f.logIsClean());
    }

    SECTION("owner's link open: 'not yet', then the link, which alone is opened");
    {
        Fake f;
        f.replies << answered(QString(), true) << answered(QString(), true) << answered(kHandoff);
        CHECK_EQ(run(f.deps(), opening()), 0);
        CHECK_EQ(f.asked.size(), 3);
        CHECK_EQ(f.opened, QStringList{kHandoff});
        CHECK(f.logIsClean());
    }

    SECTION("owner's link open: no keyless page under --dev or --autostart (O4)");
    {
        Fake f;
        f.running = false;
        CHECK_EQ(run(f.deps(), opening(/*fallback=*/false)), 1);
        CHECK(f.opened.isEmpty());
        // Still said why, in the log.
        CHECK(f.logHas("no server answers"));
        CHECK(!f.logHas("to the browser instead"));

        Fake g;
        g.replies << answered(QString());
        CHECK_EQ(run(g.deps(), opening(false)), 1);
        CHECK(g.opened.isEmpty());
    }

    SECTION("owner's link open: a printed link is never opened, nor logged");
    {
        OwnerLinkOpen::Options print = opening(/*fallback=*/true);
        print.print = true;

        Fake f;
        f.replies << answered(kPrinted);
        CHECK_EQ(run(f.deps(), print), 0);
        CHECK(f.opened.isEmpty());
        CHECK_EQ(f.said, QStringList{kPrinted + QLatin1Char('\n')});
        CHECK(f.logged.isEmpty());

        // A failure prints its reason and opens nothing, whatever the option says.
        Fake g;
        g.running = false;
        CHECK_EQ(run(g.deps(), print), 1);
        CHECK(g.opened.isEmpty());
        CHECK(g.logged.isEmpty());
    }

    SECTION("owner's link open: Qt's own lines reach its log without a link, key or nonce (O6)");
    {
        using OwnerLinkOpen::qtLineForLog;
        // What Qt's Windows backend writes when the shell refuses the page.
        CHECK(qtLineForLog(
                  QStringLiteral("ShellExecute 'http://127.0.0.1:1/owner-handoff#n=SECRETNONCE' "
                                 "failed (error 2)."))
                  .isEmpty());
        CHECK(qtLineForLog(QStringLiteral("opening https://h.example/?K=SECRETKEY")).isEmpty());
        CHECK(qtLineForLog(QStringLiteral("x n=1")).isEmpty());
        // A line with an address and nothing else is kept, its address masked.
        CHECK_EQ(qtLineForLog(QStringLiteral("cannot reach https://localhost:8443/admin now")),
                 QStringLiteral("cannot reach <url> now"));
        CHECK_EQ(qtLineForLog(QStringLiteral("plain line")), QStringLiteral("plain line"));

        // Through the handler, into a log file, as an --open-link run has it.
        QTemporaryDir dir;
        const QString path = dir.path() + QStringLiteral("/openlink.log");
        const QString before = Logger::instance()->logFilePath();
        Logger::instance()->setLogFile(path, /*rotating=*/false);
        const QtMessageHandler previous = qInstallMessageHandler(OwnerLinkOpen::qtMessageHandler);
        qWarning("ShellExecute 'http://127.0.0.1:1/owner-handoff#n=SECRETNONCE' failed");
        qWarning("ShellExecute 'https://h.example/admin' failed MARKER-KEPT");
        qInstallMessageHandler(previous);
        Logger::instance()->setLogFile(before);

        QFile file(path);
        CHECK(file.open(QIODevice::ReadOnly));
        const QByteArray written = file.readAll();
        CHECK(!written.contains("SECRETNONCE"));
        CHECK(!written.contains("owner-handoff"));
        CHECK(!written.contains("://"));
        CHECK(written.contains("ShellExecute '<url>' failed MARKER-KEPT"));
    }
}
