/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The multi-session gate (server/MultiSessionGate.h, issue #68): with several
 * devices on one stream, nobody's stream is ever ended, replaced or taken over
 * by somebody else's request. A start is told to join; a second leg, a start
 * again after a crash, a Stop and a stop-session that reach someone else's
 * stream are refused, the administrator's Stop alone excepted.
 */
#include "test_framework.h"
#include "server/MultiSessionGate.h"

namespace {

using MultiSessionGate::Action;
using MultiSessionGate::Verdict;
using MultiSessionGate::Why;

const StreamOwner kSam = StreamOwner::of(false, QStringLiteral("session-sam"));
const StreamOwner kAlex = StreamOwner::of(false, QStringLiteral("session-alex"));
const StreamOwner kHere = StreamOwner::of(true, QString());
const StreamOwner kNobody = StreamOwner::of(false, QString());

/// Sam streams app 7 (slot 0, and the standby leg of a quality switch); @p who asks.
MultiSessionGate::Input samStreams(Action action, const StreamOwner& who = kAlex)
{
    MultiSessionGate::Input in;
    in.keyOn = true;
    in.requester = who;
    in.action = action;
    in.inReach = {{kSam, 7, 0}, {kSam, 7, 1}};
    return in;
}

constexpr Action kAll[] = {Action::Fresh,     Action::Fallback,    Action::Standby,
                           Action::Reconnect, Action::StopSession, Action::Quit};

void testKeyOff()
{
    SECTION("multi-session gate: the key off, everything as without it");
    for (const Action a : kAll) {
        MultiSessionGate::Input in = samStreams(a);
        in.keyOn = false;
        const auto d = MultiSessionGate::decide(in);
        CHECK(d.allowed());
        CHECK(d.why == Why::KeyOff);
        CHECK(d.code().isEmpty());
        CHECK_EQ(d.status(), 200);
    }
}

void testNothingOfSomeoneElses()
{
    SECTION("multi-session gate: nobody's stream in reach, or only the caller's own");
    for (const Action a : kAll) {
        MultiSessionGate::Input empty;
        empty.keyOn = true;
        empty.requester = kAlex;
        empty.action = a;
        CHECK(MultiSessionGate::decide(empty).why == Why::NothingInReach);
        const auto own = MultiSessionGate::decide(samStreams(a, kSam));
        CHECK(own.allowed());
        CHECK(own.why == Why::SameOwner);
    }
}

void testAStartJoins()
{
    SECTION("multi-session gate: a start where someone else streams joins instead");
    for (const Action a : {Action::Fresh, Action::Fallback}) {
        MultiSessionGate::Input in = samStreams(a);
        in.inReach = {{kSam, 7, 0}, {kAlex, 9, 6}};
        // The caller's own stream elsewhere on the host is not the one offered.
        in.requester = kAlex;
        const auto d = MultiSessionGate::decide(in);
        CHECK(d.verdict == Verdict::Join);
        CHECK(d.why == Why::InUse);
        CHECK_EQ(d.appId, 7);
        CHECK_EQ(d.firstOther, 0);
        CHECK(d.code() == QStringLiteral("stream_in_use"));
        CHECK_EQ(d.status(), 409);
    }
}

void testNoTakeOverOfAnyKind()
{
    SECTION("multi-session gate: no take-over of any kind, from anyone");
    // This machine, a caller nobody can name, a signed-in device: a start
    // joins, the rest is refused. No PIN, no idle time, no bypass.
    for (const StreamOwner& who : {kAlex, kHere, kNobody}) {
        CHECK(MultiSessionGate::decide(samStreams(Action::Fresh, who)).verdict == Verdict::Join);
        const auto standby = MultiSessionGate::decide(samStreams(Action::Standby, who));
        CHECK(standby.verdict == Verdict::Refuse);
        CHECK(standby.code() == QStringLiteral("not_your_stream"));
        const auto reconnect = MultiSessionGate::decide(samStreams(Action::Reconnect, who));
        CHECK(reconnect.verdict == Verdict::Refuse);
        CHECK(reconnect.code() == QStringLiteral("reconnect_refused"));
        CHECK_EQ(reconnect.status(), 409);
        for (const Action a : {Action::Quit, Action::StopSession}) {
            const auto d = MultiSessionGate::decide(samStreams(a, who));
            CHECK(d.verdict == Verdict::Refuse);
            CHECK(d.code() == QStringLiteral("not_your_stream"));
            CHECK_EQ(d.status(), 403);
        }
    }
    // A stream nobody can be told apart from is nobody's own, not even
    // another nobody's.
    MultiSessionGate::Input unknown = samStreams(Action::Quit, kNobody);
    unknown.inReach = {{kNobody, 7, 0}};
    CHECK(MultiSessionGate::decide(unknown).verdict == Verdict::Refuse);
}

void testTheAdministratorsWayOut()
{
    SECTION("multi-session gate: the administrator ends every stream with stop-session only");
    // Which wins (the administrator's way out over the gate): a stop-session
    // goes on; a Stop is the administrator's device leaving, so one that
    // reaches someone else's stream is refused like anyone's; a start still
    // joins, and a second leg or a start again after a crash is still refused.
    {
        MultiSessionGate::Input in = samStreams(Action::StopSession);
        in.administrator = true;
        const auto d = MultiSessionGate::decide(in);
        CHECK(d.allowed());
        CHECK(d.why == Why::Administrator);
    }
    {
        MultiSessionGate::Input in = samStreams(Action::Quit);
        in.administrator = true;
        const auto d = MultiSessionGate::decide(in);
        CHECK(d.verdict == Verdict::Refuse);
        CHECK(d.code() == QStringLiteral("not_your_stream"));
        CHECK_EQ(d.status(), 403);
    }
    for (const Action a : {Action::Fresh, Action::Fallback}) {
        MultiSessionGate::Input in = samStreams(a);
        in.administrator = true;
        CHECK(MultiSessionGate::decide(in).verdict == Verdict::Join);
    }
    for (const Action a : {Action::Standby, Action::Reconnect}) {
        MultiSessionGate::Input in = samStreams(a);
        in.administrator = true;
        CHECK(MultiSessionGate::decide(in).verdict == Verdict::Refuse);
    }
    // And with the key off it changes nothing.
    MultiSessionGate::Input off = samStreams(Action::Quit);
    off.keyOn = false;
    off.administrator = true;
    CHECK(MultiSessionGate::decide(off).why == Why::KeyOff);
}

void testWhatAQuitReaches()
{
    SECTION("multi-session gate: what a quit reaches");
    const QString mine = QStringLiteral("AAAA000000000001");
    const QString theirs = QStringLiteral("BBBB000000000002");
    CHECK(MultiSessionGate::quitReaches(false, mine, mine));
    CHECK(!MultiSessionGate::quitReaches(false, mine, theirs));
    CHECK(MultiSessionGate::quitReaches(false, QString(), theirs));
    CHECK(MultiSessionGate::quitReaches(false, mine, QString()));
    // A host-wide cancel reaches every stream there, whatever the page names.
    CHECK(MultiSessionGate::quitReaches(true, mine, theirs));
}

void testNames()
{
    SECTION("multi-session gate: the names the logs use");
    CHECK(QString::fromLatin1(MultiSessionGate::whyName(Why::InUse)) == QStringLiteral("in-use"));
    CHECK(QString::fromLatin1(MultiSessionGate::whyName(Why::Administrator)) ==
          QStringLiteral("administrator"));
}

} // namespace

void run_multi_session_gate_tests()
{
    testKeyOff();
    testNothingOfSomeoneElses();
    testAStartJoins();
    testNoTakeOverOfAnyKind();
    testTheAdministratorsWayOut();
    testWhatAQuitReaches();
    testNames();
}
