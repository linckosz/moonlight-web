/*
 * MoonlightWeb — Backend TNR. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */

/**
 * How recent streams ended (StreamEnds.h): what the page that lost its link
 * reads before it decides between starting the stream again and ending it.
 */

#include "../src/streaming/StreamEnds.h"

#include "test_framework.h"

using State = StreamEnds::State;

namespace {

void begin(StreamEnds& ends, const QString& id, const QString& host, int slot, qint64 nowMs)
{
    ends.begin(id, host, slot, QStringLiteral("uid-") + host, QStringLiteral("token"), nowMs);
}

} // namespace

void run_stream_ends_tests()
{
    SECTION("StreamEnds — a crash is a worker gone unasked and unannounced");
    {
        CHECK(StreamEnds::stateAfterExit(false, false) == State::Crashed);
        // Said its session was over: the app closed, the link died under it.
        CHECK(StreamEnds::stateAfterExit(true, false) == State::Ended);
        // Asked to stop and killed once it did not in time.
        CHECK(StreamEnds::stateAfterExit(false, true) == State::Ended);
        CHECK(StreamEnds::stateAfterExit(true, true) == State::Ended);
    }

    SECTION("StreamEnds — a worker killed after a stop is said so, not crashed (A125)");
    {
        // Killed by the server once it outlived a quit or a notice: SIGKILL
        // reads as a crash exit, the log says what it was.
        CHECK_EQ(StreamEnds::exitNote(true, true), QStringLiteral("killed after quit timeout"));
        CHECK_EQ(StreamEnds::exitNote(true, false), QStringLiteral("killed after quit timeout"));
        // Any other crash exit is one.
        CHECK_EQ(StreamEnds::exitNote(false, true), QStringLiteral("crashed"));
        // Exited by itself: nothing to add.
        CHECK(StreamEnds::exitNote(false, false).isEmpty());
    }

    SECTION("StreamEnds — the names the page reads");
    {
        CHECK_EQ(StreamEnds::name(State::Live), QStringLiteral("live"));
        CHECK_EQ(StreamEnds::name(State::Crashed), QStringLiteral("crashed"));
        CHECK_EQ(StreamEnds::name(State::Ended), QStringLiteral("ended"));
        CHECK_EQ(StreamEnds::name(State::Stopped), QStringLiteral("stopped"));
        CHECK_EQ(StreamEnds::name(State::Unknown), QStringLiteral("unknown"));
    }

    SECTION("StreamEnds — ids are 128 random bits");
    {
        const QString a = StreamEnds::newId();
        const QString b = StreamEnds::newId();
        CHECK_EQ(a.size(), 32);
        CHECK(a != b);
        bool hex = true;
        for (QChar c : a)
            hex = hex && QStringLiteral("0123456789abcdef").contains(c);
        CHECK(hex);
    }

    SECTION("StreamEnds — a stream is live, then ends one way");
    {
        StreamEnds ends;
        begin(ends, "s1", "A", 0, 1000);
        const StreamEnds::Entry live = ends.find("s1", 1000);
        CHECK(live.state == State::Live);
        CHECK_EQ(live.hostUuid, QStringLiteral("A"));
        CHECK_EQ(live.slot, 0);
        CHECK_EQ(live.clientUniqueId, QStringLiteral("uid-A"));
        CHECK_EQ(live.sessionToken, QStringLiteral("token"));
        CHECK_EQ(live.atMs, qint64(1000));
        ends.end("s1", State::Crashed, 2000);
        CHECK(ends.find("s1", 2000).state == State::Crashed);
        CHECK_EQ(ends.find("s1", 2000).atMs, qint64(2000));
    }

    SECTION("StreamEnds — the first end stands");
    {
        StreamEnds ends;
        begin(ends, "s1", "A", 0, 0);
        ends.end("s1", State::Stopped, 10);
        // The worker of a stopped stream, killed later, is no crash.
        ends.end("s1", State::Crashed, 20);
        CHECK(ends.find("s1", 30).state == State::Stopped);
    }

    SECTION("StreamEnds — what never streamed is not recorded");
    {
        StreamEnds ends;
        ends.end("never", State::Crashed, 0);
        CHECK_EQ(ends.size(), 0);
        CHECK(ends.find("never", 0).state == State::Unknown);
        begin(ends, "", "A", 0, 0);
        CHECK_EQ(ends.size(), 0);
    }

    SECTION("StreamEnds — an end ages out, a running stream does not");
    {
        StreamEnds ends;
        begin(ends, "long", "A", 0, 0);
        begin(ends, "short", "B", 2, 0);
        ends.end("short", State::Crashed, 1000);
        CHECK(ends.find("short", 1000 + StreamEnds::kMaxAgeMs).state == State::Crashed);
        CHECK(ends.find("short", 1001 + StreamEnds::kMaxAgeMs).state == State::Unknown);
        // Hours of streaming, then a crash: still recorded.
        const qint64 later = 3 * 3600 * 1000;
        CHECK(ends.find("long", later).state == State::Live);
        ends.end("long", State::Crashed, later);
        CHECK(ends.find("long", later + 5000).state == State::Crashed);
        // The aged entry went with the next change.
        CHECK_EQ(ends.size(), 1);
    }

    SECTION("StreamEnds — over capacity, the oldest end goes first");
    {
        StreamEnds ends;
        begin(ends, "running", "A", 0, 0);
        for (int i = 0; i < StreamEnds::kCapacity; ++i) {
            const QString id = QStringLiteral("e%1").arg(i);
            begin(ends, id, "B", 2, 10 + i);
            ends.end(id, State::Ended, 10 + i);
        }
        CHECK_EQ(ends.size(), StreamEnds::kCapacity);
        CHECK(ends.find("e0", 100).state == State::Unknown);
        CHECK(ends.find("e1", 100).state == State::Ended);
        CHECK(ends.find("running", 100).state == State::Live);
    }

    // A Windows PC's sign-in screen, streamed while Remote Desktop has left
    // the session (RemoteDesktopReturnPolicy): its worker goes with the
    // sign-in screen's session when the user signs in through it. Whether
    // that is what happened is read when the page asks: the session back on
    // the PC's screen says "signed_in", and the page starts the same card
    // again, which then streams that screen.
    SECTION("StreamEnds — the sign-in screen, signed in through");
    {
        StreamEnds ends;
        ends.begin("signin", "native", 0, "dev", "tok", 0, /*signInScreen=*/true);
        ends.begin("plain", "native", 1, "dev", "tok", 0);
        CHECK_EQ(StreamEnds::nameFor(ends.find("signin", 1), true), QStringLiteral("live"));
        ends.end("signin", State::Crashed, 10);
        ends.end("plain", State::Crashed, 10);
        CHECK_EQ(StreamEnds::nameFor(ends.find("signin", 20), true), QStringLiteral("signed_in"));
        // Not back on the screen: closed, or another account signed in.
        CHECK_EQ(StreamEnds::nameFor(ends.find("signin", 20), false), QStringLiteral("crashed"));
        // Any other stream is what it was, whatever the session does.
        CHECK_EQ(StreamEnds::nameFor(ends.find("plain", 20), true), QStringLiteral("crashed"));
        // The worker that ended its session itself, as it does when the
        // sign-in screen's session gets a user: the same answer.
        ends.begin("self", "native", 0, "dev", "tok", 30, true);
        ends.end("self", State::Ended, 40);
        CHECK_EQ(StreamEnds::nameFor(ends.find("self", 50), true), QStringLiteral("signed_in"));
        // Stop pressed, or a take-over: never read as a sign-in.
        ends.begin("stop", "native", 0, "dev", "tok", 60, true);
        ends.end("stop", State::Stopped, 70);
        CHECK_EQ(StreamEnds::nameFor(ends.find("stop", 80), true), QStringLiteral("stopped"));
        CHECK_EQ(StreamEnds::nameFor(StreamEnds::Entry{}, true), QStringLiteral("unknown"));
    }

    SECTION("StreamEnds — only the page that started a stream is told how it ended");
    {
        StreamEnds ends;
        ends.begin("phone", "native", 0, "dev", "phone-token", 1);
        ends.begin("local", "native", 0, "dev", QString(), 1); // a page on this machine
        ends.begin("tv", "native", 0, "dev", "tv-token", 1);
        const auto phone = ends.find("phone", 2);
        const auto local = ends.find("local", 2);
        const auto tv = ends.find("tv", 2);
        // Over HTTPS: the same host and the same session, or nothing.
        CHECK(StreamEnds::askedByItsPage(phone, "native", false, "phone-token", false));
        CHECK(!StreamEnds::askedByItsPage(phone, "native", false, "tv-token", false));
        CHECK(!StreamEnds::askedByItsPage(phone, "other-host", false, "phone-token", false));
        CHECK(!StreamEnds::askedByItsPage(phone, "native", true, "phone-token", false));
        CHECK(StreamEnds::askedByItsPage(local, "native", false, QString(), false));
        // A TV on plain HTTP (issue #42): its own stream, by its own key.
        CHECK(StreamEnds::askedByItsPage(tv, "native", false, "tv-token", true));
        CHECK(!StreamEnds::askedByItsPage(phone, "native", false, "tv-token", true));
        // Without a key it is nobody's page: never the stream of this machine's.
        CHECK(!StreamEnds::askedByItsPage(local, "native", false, QString(), true));
        CHECK(!StreamEnds::askedByItsPage(tv, "native", false, QString(), true));
    }
    SECTION("StreamEnds - a stream whose link went waits for its page, then reads as ended");
    {
        CHECK_EQ(StreamEnds::name(State::Dropped), QStringLiteral("dropped"));
        StreamEnds ends;
        begin(ends, "cut", "native", 0, 1000);
        ends.end("cut", State::Dropped, 2000);
        CHECK(ends.find("cut", 2000 + StreamEnds::kDropGraceMs).state == State::Dropped);
        // After its grace: nothing is held for it any more.
        CHECK(ends.find("cut", 2001 + StreamEnds::kDropGraceMs).state == State::Ended);
    }

    SECTION("StreamEnds - a dropped stream the server then stops is stopped, nothing else");
    {
        StreamEnds ends;
        begin(ends, "a", "native", 0, 1);
        ends.end("a", State::Dropped, 2);
        // Stop, a revocation, a Leave or its page taking it back.
        ends.end("a", State::Stopped, 3);
        CHECK(ends.find("a", 4).state == State::Stopped);
        // A dropped stream never becomes a crash or an ended one.
        begin(ends, "b", "native", 0, 1);
        ends.end("b", State::Dropped, 2);
        ends.end("b", State::Crashed, 3);
        ends.end("b", State::Ended, 3);
        CHECK(ends.find("b", 4).state == State::Dropped);
        // And a stopped one never drops.
        begin(ends, "c", "native", 0, 1);
        ends.end("c", State::Stopped, 2);
        ends.end("c", State::Dropped, 3);
        CHECK(ends.find("c", 4).state == State::Stopped);
    }

    SECTION("StreamEnds - only a live or dropped stream is taken back, by its own page");
    {
        StreamEnds ends;
        begin(ends, "live", "native", 0, 1);
        begin(ends, "cut", "native", 0, 1);
        ends.end("cut", State::Dropped, 2);
        begin(ends, "crash", "native", 0, 1);
        ends.end("crash", State::Crashed, 2);
        begin(ends, "closed", "native", 0, 1);
        ends.end("closed", State::Ended, 2);
        begin(ends, "stop", "native", 0, 1);
        ends.end("stop", State::Stopped, 2);
        CHECK(StreamEnds::rejoinRefusal(ends.find("live", 3), true).isEmpty());
        CHECK(StreamEnds::rejoinRefusal(ends.find("cut", 3), true).isEmpty());
        // Never a crash (reconnect_of), an end or a stop, nor an unknown id.
        CHECK(!StreamEnds::rejoinRefusal(ends.find("crash", 3), true).isEmpty());
        CHECK(!StreamEnds::rejoinRefusal(ends.find("closed", 3), true).isEmpty());
        CHECK(!StreamEnds::rejoinRefusal(ends.find("stop", 3), true).isEmpty());
        CHECK(!StreamEnds::rejoinRefusal(ends.find("nobody", 3), true).isEmpty());
        // Never somebody else's.
        CHECK(!StreamEnds::rejoinRefusal(ends.find("live", 3), false).isEmpty());
        CHECK(!StreamEnds::rejoinRefusal(ends.find("cut", 3), false).isEmpty());
        // Dropped past its grace.
        CHECK(!StreamEnds::rejoinRefusal(ends.find("cut", 3 + StreamEnds::kDropGraceMs), true)
                   .isEmpty());
    }

    SECTION("StreamEnds - taken back once: the same rejoin never works twice");
    {
        StreamEnds ends;
        begin(ends, "cut", "native", 0, 1);
        ends.end("cut", State::Dropped, 2);
        CHECK(StreamEnds::rejoinRefusal(ends.find("cut", 3), true).isEmpty());
        // Accepted: the server stops the stream it names.
        ends.end("cut", State::Stopped, 3);
        CHECK(!StreamEnds::rejoinRefusal(ends.find("cut", 4), true).isEmpty());
        // A live one taken back the same way.
        begin(ends, "live", "native", 0, 1);
        ends.end("live", State::Stopped, 3);
        CHECK(!StreamEnds::rejoinRefusal(ends.find("live", 4), true).isEmpty());
    }

    SECTION(
        "StreamEnds - a guest's stream is its device's, never another device of the invitation");
    {
        StreamEnds ends;
        const QString key = StreamEnds::deviceKey(QStringLiteral("cookie-phone"));
        CHECK(!key.isEmpty());
        CHECK(!key.contains(QStringLiteral("cookie-phone")));
        CHECK(StreamEnds::deviceKey(QString()).isEmpty());
        ends.begin("g", "native", 2, "uid", QString(), 1, false, key);
        const auto e = ends.find("g", 2);
        CHECK(StreamEnds::askedByItsDevice(e, 2, QStringLiteral("cookie-phone")));
        // The same invitation opened on another device.
        CHECK(!StreamEnds::askedByItsDevice(e, 2, QStringLiteral("cookie-laptop")));
        CHECK(!StreamEnds::askedByItsDevice(e, 2, QString()));
        // Another slot.
        CHECK(!StreamEnds::askedByItsDevice(e, 3, QStringLiteral("cookie-phone")));
        // A stream without a device (an owner's) is no guest's.
        begin(ends, "o", "native", 2, 1);
        CHECK(!StreamEnds::askedByItsDevice(ends.find("o", 2), 2, QString()));
    }

    SECTION("StreamEnds - a guest who leaves or is let go during the wait has nothing held");
    {
        StreamEnds ends;
        ends.begin("g2", "native", 2, "uid", QString(), 1, false, StreamEnds::deviceKey("c"));
        ends.end("g2", State::Dropped, 2);
        ends.begin("g3", "native", 3, "uid", QString(), 1, false, StreamEnds::deviceKey("d"));
        ends.end("g3", State::Dropped, 2);
        ends.begin("g2live", "native", 2, "uid", QString(), 1, false, StreamEnds::deviceKey("c"));
        ends.stopDroppedOn(2, 3);
        CHECK(ends.find("g2", 4).state == State::Stopped);
        CHECK(!StreamEnds::rejoinRefusal(ends.find("g2", 4), true).isEmpty());
        // Another slot's wait, and a live stream, are left alone.
        CHECK(ends.find("g3", 4).state == State::Dropped);
        CHECK(ends.find("g2live", 4).state == State::Live);
    }

    SECTION("StreamEnds - Stop pressed during the wait stops that page's stream only");
    {
        StreamEnds ends;
        ends.begin("mine", "native", 0, "uid", "tok-a", 1);
        ends.end("mine", State::Dropped, 2);
        ends.begin("theirs", "native", 1, "uid", "tok-b", 1);
        ends.end("theirs", State::Dropped, 2);
        ends.stopDroppedWhere(
            [](const StreamEnds::Entry& e) {
                return e.hostUuid == QLatin1String("native") && e.sessionToken == "tok-a";
            },
            3);
        CHECK(ends.find("mine", 4).state == State::Stopped);
        CHECK(ends.find("theirs", 4).state == State::Dropped);
    }

    SECTION("RejoinLimit - twice in five minutes per device");
    {
        RejoinLimit limit;
        CHECK(limit.take("phone", 0));
        CHECK(limit.take("phone", 1000));
        CHECK(!limit.take("phone", 2000));
        // Another device has its own two.
        CHECK(limit.take("laptop", 2000));
        // A refusal takes nothing: the window counts from the first two.
        CHECK(!limit.take("phone", RejoinLimit::kWindowMs));
        CHECK(limit.take("phone", RejoinLimit::kWindowMs + 1));
        CHECK(!limit.take("phone", RejoinLimit::kWindowMs + 2));
        CHECK(limit.take("phone", RejoinLimit::kWindowMs + 1001));
    }
}
