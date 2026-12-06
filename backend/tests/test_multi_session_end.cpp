/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * How a stream ends with several devices on it (server/MultiSessionEnd.h,
 * issue #68): a Stop is the device leaving, and the host's app ends with the
 * last one out, never under anybody still watching.
 */
#include "test_framework.h"
#include "server/MultiSessionEnd.h"

namespace {

MultiSessionEnd::Input stop(bool keyOn, bool appPerDevice, bool othersStay)
{
    MultiSessionEnd::Input in;
    in.keyOn = keyOn;
    in.appPerDevice = appPerDevice;
    in.othersStay = othersStay;
    return in;
}

void testAStopLeaves()
{
    SECTION("multi-session end: a Stop leaves while anyone else streams the host");
    // Someone else still there: the device leaves, nothing more.
    CHECK(MultiSessionEnd::leavesOnly(stop(true, false, true)));
    // The last one out: the Stop as without the key, quit_app included.
    CHECK(!MultiSessionEnd::leavesOnly(stop(true, false, false)));
    // The key off: as ever.
    CHECK(!MultiSessionEnd::leavesOnly(stop(false, false, true)));
    // A seat of its own per device (MultiSeat): its Stop already ends nothing
    // of anyone else's.
    CHECK(!MultiSessionEnd::leavesOnly(stop(true, true, true)));
}

void testTheLastOneOut()
{
    SECTION("multi-session end: only the owner's setting closes the app, with the last one out");
    using MultiSessionEnd::closesApp;
    using MultiSessionEnd::Leaver;
    // Anyone still watching: never, whoever leaves and whatever was asked.
    for (const Leaver who : {Leaver::Owner, Leaver::Guest}) {
        CHECK(!closesApp(who, true, true, true));
        CHECK(!closesApp(who, true, true, false));
        CHECK(!closesApp(who, true, false, false));
    }
    // The last one out, on a host that keeps the app for a resume: the owner's
    // "Quit the app when the stream stops" closes it...
    CHECK(closesApp(Leaver::Owner, false, true, true));
    CHECK(!closesApp(Leaver::Owner, false, false, true));
    // ...a device that joined never does, whatever it asked: the app waits
    // for the idle time, or for someone to quit it.
    CHECK(!closesApp(Leaver::Guest, false, true, true));
    CHECK(!closesApp(Leaver::Guest, false, false, true));
    // A host that keeps no app for a resume: it closes, as ever.
    for (const Leaver who : {Leaver::Owner, Leaver::Guest}) {
        CHECK(closesApp(who, false, false, false));
        CHECK(closesApp(who, false, true, false));
    }
}

void testStopSessionSparesAJoinedDevice()
{
    SECTION("multi-session end: stop-session spares a device that joined, but the administrator's");
    using MultiSessionEnd::JoinedSeat;
    using MultiSessionEnd::kJoinStartingSecs;
    using MultiSessionEnd::stopSessionRefused;
    const qint64 now = 1'800'000'000;
    const JoinedSeat streaming{true, now - 3600};
    const JoinedSeat starting{false, now - 5};
    const JoinedSeat gone{false, now - kJoinStartingSecs};

    // A device that joined streams the host, or is starting to: refused.
    CHECK(stopSessionRefused(true, false, {streaming}, now));
    CHECK(stopSessionRefused(true, false, {starting}, now));
    CHECK(stopSessionRefused(true, false, {gone, starting}, now));
    // The administrator ends them all, on purpose.
    CHECK(!stopSessionRefused(true, true, {streaming, starting}, now));
    // Nobody joined (an invitation's guests are no joined devices): as ever.
    CHECK(!stopSessionRefused(true, false, {}, now));
    // A seat with no stream past the start's window: a device gone without
    // leaving keeps nobody from ending the host's streams.
    CHECK(!stopSessionRefused(true, false, {gone}, now));
    CHECK(!stopSessionRefused(true, false, {JoinedSeat{false, 0}}, now));
    // A clock set back since the join keeps nobody waiting longer.
    CHECK(!stopSessionRefused(true, false, {JoinedSeat{false, now + 3600}}, now));
    // The key off: as ever.
    CHECK(!stopSessionRefused(false, false, {streaming}, now));
}

void testOthersOnStream()
{
    SECTION("multi-session end: the devices still on the stream, each counted once");
    using MultiSessionEnd::othersOnStream;
    using MultiSessionEnd::OtherStream;
    CHECK_EQ(othersOnStream({}), 0);
    // Each guest's seat is a device of its own, whatever id it carries.
    CHECK_EQ(othersOnStream({{false, QString()}, {false, QString()}}), 2);
    CHECK_EQ(othersOnStream({{false, "AAAA"}, {false, "AAAA"}}), 2);
    // An owner's two legs, its stream and its standby: one device.
    CHECK_EQ(othersOnStream({{true, "AAAA"}, {true, "AAAA"}}), 1);
    // Two devices of the owner's slots, and the guests beside them.
    CHECK_EQ(othersOnStream({{true, "AAAA"}, {true, "BBBB"}, {false, "AAAA"}}), 3);
    // An owner's slot naming no device counts for one.
    CHECK_EQ(othersOnStream({{true, QString()}, {true, QString()}}), 2);
}

} // namespace

void run_multi_session_end_tests()
{
    testAStopLeaves();
    testTheLastOneOut();
    testStopSessionSparesAJoinedDevice();
    testOthersOnStream();
}
