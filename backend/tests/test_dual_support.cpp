/*
 * MoonlightWeb — Backend TNR. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */

/**
 * Whether a host is offered a standby (DualSupport.h, issue #36).
 *
 * A host is kept to one session only by the server's own view of a standby:
 * answered as streaming, still streaming beside a live stream that still
 * streams, and no first picture by the end of its wait. Kept for a day, and
 * only while the host reports the same version. A refusal lasts ten minutes,
 * in memory. The page's report is counted, nothing else.
 */

#include "../src/server/DualSupport.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <memory>

#include "test_framework.h"

namespace {
struct FakeClock
{
    std::shared_ptr<qint64> ms = std::make_shared<qint64>(1'700'000'000'000LL);
    DualSupport::Clock clock() const
    {
        auto p = ms;
        return [p] { return *p; };
    }
    void advance(qint64 by) const { *ms += by; }
};

DualSupport::Watch watch(bool firstFrame, bool standby, bool live, bool quitting)
{
    DualSupport::Watch w;
    w.firstFrame = firstFrame;
    w.standbyStreaming = standby;
    w.liveStreaming = live;
    w.quitting = quitting;
    return w;
}

void writeFile(const QString& path, const QByteArray& bytes)
{
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(bytes);
}

QJsonObject readFile(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}
} // namespace

void run_dual_support_tests()
{
    SECTION("DualSupport — only the server's own view of a standby keeps a host to one");
    {
        // No picture, both legs streaming, not quitting: kept.
        CHECK(DualSupport::keepsToOne(watch(false, true, true, false)));
        // A first picture came in (even a moment before the wait ran out).
        CHECK(!DualSupport::keepsToOne(watch(true, true, true, false)));
        // The live stream ended before the wait ran out: nothing to compare.
        CHECK(!DualSupport::keepsToOne(watch(false, true, false, false)));
        // The standby ended, crashed or was stopped on request before then.
        CHECK(!DualSupport::keepsToOne(watch(false, false, true, false)));
        // The server is quitting.
        CHECK(!DualSupport::keepsToOne(watch(false, true, true, true)));
        CHECK_EQ(DualSupport::kFirstFrameWaitMs, qint64(10'000));
    }

    SECTION("DualSupport — the page's report is counted and changes nothing");
    {
        FakeClock c;
        DualSupport dual(QString(), c.clock());
        CHECK_EQ(dual.notePageReport(), 1);
        CHECK_EQ(dual.notePageReport(), 2);
        CHECK_EQ(dual.size(), 0);
        CHECK(dual.offered("A", "7.1.431"));
    }

    SECTION("DualSupport — a kept host is not offered, for a day, at the same version");
    {
        FakeClock c;
        DualSupport dual(QString(), c.clock());
        CHECK(dual.offered("A", "7.1.431"));
        CHECK(dual.keep("A", "7.1.431"));
        CHECK(!dual.keep("A", "7.1.431"));
        CHECK(!dual.keep("", "7.1.431"));
        CHECK(dual.keptToOne("A", "7.1.431"));
        CHECK(!dual.offered("A", "7.1.431"));
        CHECK(dual.offered("B", "7.1.431"));
        c.advance(DualSupport::kKeptForMs - 1);
        CHECK(dual.keptToOne("A", "7.1.431"));
        c.advance(1);
        CHECK(!dual.keptToOne("A", "7.1.431"));
        CHECK(dual.offered("A", "7.1.431"));
        CHECK_EQ(dual.size(), 0);
        CHECK_EQ(dual.lapsed(), 1);
    }

    SECTION("DualSupport — another version of the host lapses the entry");
    {
        FakeClock c;
        DualSupport dual(QString(), c.clock());
        dual.keep("A", "7.1.431");
        CHECK(!dual.keptToOne("A", "2025.118.151840"));
        CHECK(dual.offered("A", "7.1.431"));
        CHECK_EQ(dual.size(), 0);
    }

    SECTION("DualSupport — a refusal lasts ten minutes, and an answer clears it");
    {
        FakeClock c;
        DualSupport dual(QString(), c.clock());
        dual.refused("A");
        CHECK(!dual.offered("A", "7.1.431"));
        CHECK(!dual.keptToOne("A", "7.1.431"));
        c.advance(DualSupport::kRefusalForMs - 1);
        CHECK(dual.refusedLately("A"));
        c.advance(1);
        CHECK(!dual.refusedLately("A"));
        CHECK(dual.offered("A", "7.1.431"));
        dual.refused("A");
        dual.accepted("A");
        CHECK(dual.offered("A", "7.1.431"));
        dual.refused("");
        CHECK(dual.offered("", "7.1.431"));
    }

    SECTION("DualSupport — a refusal is never written to the file");
    {
        QTemporaryDir dir;
        const QString path = QDir(dir.path()).filePath("dual-support.json");
        FakeClock c;
        {
            DualSupport dual(path, c.clock());
            dual.refused("A");
        }
        DualSupport again(path, c.clock());
        CHECK(again.offered("A", "7.1.431"));
    }

    SECTION("DualSupport — the list is capped, the oldest goes");
    {
        FakeClock c;
        DualSupport dual(QString(), c.clock());
        for (int i = 0; i < DualSupport::kMaxHosts; ++i) {
            dual.keep(QStringLiteral("H%1").arg(i), "v");
            c.advance(1000);
        }
        CHECK_EQ(dual.size(), DualSupport::kMaxHosts);
        CHECK(dual.keep("NEW", "v"));
        CHECK_EQ(dual.size(), DualSupport::kMaxHosts);
        CHECK_EQ(dual.dropped(), 1);
        CHECK(!dual.keptToOne("H0", "v"));
        CHECK(dual.keptToOne("H1", "v"));
        CHECK(dual.keptToOne("NEW", "v"));
    }

    SECTION("DualSupport — the list outlives a restart, in the version 2 file");
    {
        QTemporaryDir dir;
        const QString path = QDir(dir.path()).filePath("dual-support.json");
        FakeClock c;
        {
            DualSupport first(path, c.clock());
            CHECK(first.loaded() == DualSupport::Loaded::Nothing);
            first.keep("A", "7.1.431");
        }
        const QJsonObject root = readFile(path);
        CHECK_EQ(root.value("version").toInt(), 2);
        CHECK_EQ(root.value("hosts").toArray().size(), 1);
        DualSupport again(path, c.clock());
        CHECK(again.loaded() == DualSupport::Loaded::Read);
        CHECK(again.keptToOne("A", "7.1.431"));
        c.advance(DualSupport::kKeptForMs);
        DualSupport later(path, c.clock());
        CHECK(!later.keptToOne("A", "7.1.431"));
        CHECK_EQ(DualSupport(path, c.clock()).size(), 0);
    }

    SECTION("DualSupport — a time ahead of the clock keeps nothing");
    {
        FakeClock c;
        DualSupport dual(QString(), c.clock());
        dual.keep("A", "v");
        c.advance(-60LL * 60 * 1000); // the clock set back an hour
        CHECK(!dual.keptToOne("A", "v"));
        CHECK(dual.offered("A", "v"));

        QTemporaryDir dir;
        const QString path = QDir(dir.path()).filePath("dual-support.json");
        const qint64 ahead = *c.ms + 60LL * 60 * 1000;
        writeFile(path, QStringLiteral(R"({"version":2,"hosts":[{"uuid":"A","at":%1,"app":"v"}]})")
                            .arg(ahead)
                            .toUtf8());
        DualSupport read(path, c.clock());
        CHECK_EQ(read.size(), 0);
        CHECK(!read.keptToOne("A", "v"));
    }

    SECTION("DualSupport — a file of the first format keeps nothing");
    {
        QTemporaryDir dir;
        const QString path = QDir(dir.path()).filePath("dual-support.json");
        writeFile(path, R"({"single_session_hosts":["A","B"]})");
        FakeClock c;
        DualSupport dual(path, c.clock());
        CHECK(dual.loaded() == DualSupport::Loaded::Replaced);
        CHECK_EQ(dual.size(), 0);
        CHECK(dual.offered("A", "7.1.431"));
        CHECK_EQ(readFile(path).value("version").toInt(), 2);
        CHECK_EQ(readFile(path).value("hosts").toArray().size(), 0);
    }

    SECTION("DualSupport — malformed, oversized or another version: started empty");
    {
        QTemporaryDir dir;
        const QString path = QDir(dir.path()).filePath("dual-support.json");
        FakeClock c;
        writeFile(path, "not json");
        CHECK(DualSupport(path, c.clock()).loaded() == DualSupport::Loaded::Replaced);
        writeFile(path, R"({"version":3,"hosts":[{"uuid":"A","at":1,"app":"v"}]})");
        {
            DualSupport dual(path, c.clock());
            CHECK(dual.loaded() == DualSupport::Loaded::Replaced);
            CHECK_EQ(dual.size(), 0);
        }
        writeFile(path, QByteArray(DualSupport::kMaxFileBytes + 1, ' '));
        CHECK(DualSupport(path, c.clock()).loaded() == DualSupport::Loaded::Replaced);
        // Entries without a uuid or a time are skipped, the rest is read.
        writeFile(path, R"({"version":2,"hosts":[{"uuid":"","at":5,"app":"v"},)"
                        R"({"uuid":"B","app":"v"},{"uuid":"A","at":1700000000000,"app":"v"}]})");
        DualSupport dual(path, c.clock());
        CHECK(dual.loaded() == DualSupport::Loaded::Read);
        CHECK_EQ(dual.size(), 1);
        CHECK(dual.keptToOne("A", "v"));
    }
}
