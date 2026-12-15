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
#include "server/MultiSessionEnd.h"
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

// ── A stream its owner left to the guests ────────────────────────────────────

using MultiSessionGate::Candidate;
using MultiSessionGate::Reach;

const QString kHost = QStringLiteral("host-1");

Candidate ownerSlot(const StreamOwner& owner, int app, int slot, const QString& screen = QString())
{
    return Candidate{{owner, app, slot, Reach::OwnerSlot}, QStringLiteral("owner-device"), screen};
}

Candidate guestSeat(const StreamOwner& streamOwner, int app, int slot,
                    const QString& screen = QString())
{
    return Candidate{{streamOwner, app, slot, Reach::GuestSlot}, QString(), screen};
}

Candidate guestOnItsWay(const StreamOwner& streamOwner, int app, int slot,
                        const QString& screen = QString())
{
    return Candidate{{streamOwner, app, slot, Reach::Pending}, QString(), screen};
}

/// What the gate says to @p who doing @p action on a host where @p here
/// streams, every stream in reach but those @p reaches leaves out.
MultiSessionGate::Decision gateOn(const QList<Candidate>& here, Action action,
                                  const StreamOwner& who, bool administrator = false,
                                  const std::function<bool(const Candidate&)>& reaches = {})
{
    MultiSessionGate::Input in;
    in.keyOn = true;
    in.requester = who;
    in.action = action;
    in.administrator = administrator;
    const std::function<bool(const Candidate&)> every = [](const Candidate&) { return true; };
    in.inReach = MultiSessionGate::collectInReach(true, action, here, reaches ? reaches : every);
    return MultiSessionGate::decide(in);
}

/// A start of @p app on @p screen, on a host whose apps run side by side.
std::function<bool(const Candidate&)> startOn(int app, const QString& screen)
{
    return [app, screen](const Candidate& c) {
        return c.stream.appId == 0 ||
               MultiSessionGate::sameScreen(c.stream.appId, c.screen, app, screen);
    };
}

void testAHeldStreamIsStillSomebodys()
{
    SECTION("multi-session gate: a stream its owner left to the guests stays the owner's");
    // Sam left; a guest still watches Sam's stream of app 7 in seat 4.
    const QList<Candidate> held = {guestSeat(kSam, 7, 4)};
    for (const Action a : {Action::Fresh, Action::Fallback}) {
        const auto d = gateOn(held, a, kAlex);
        CHECK(d.verdict == Verdict::Join);
        CHECK(d.why == Why::InUse);
        CHECK_EQ(d.appId, 7);
        CHECK_EQ(d.status(), 409);
    }
    CHECK(gateOn(held, Action::Reconnect, kAlex).why == Why::ReconnectRefused);
    CHECK(gateOn(held, Action::Standby, kAlex).why == Why::OwnerOnly);
    // Sam, back: the owner's own stream.
    const auto back = gateOn(held, Action::Fresh, kSam);
    CHECK(back.allowed());
    CHECK(back.why == Why::SameOwner);
    // The administrator's start joins like anyone's; stop-session is the way out.
    CHECK(gateOn(held, Action::Fresh, kAlex, true).verdict == Verdict::Join);
    const auto escape = gateOn(held, Action::StopSession, kAlex, true);
    CHECK(escape.allowed());
    CHECK(escape.why == Why::Administrator);
    // Anyone else's stop-session is refused.
    const auto stop = gateOn(held, Action::StopSession, kAlex);
    CHECK(stop.verdict == Verdict::Refuse);
    CHECK(stop.why == Why::OwnerOnly);
    CHECK_EQ(stop.status(), 403);
}

void testWhoseAGuestsStreamIs()
{
    SECTION("multi-session gate: whose stream a guest's seat shows");
    const StreamOwner unknown;
    // The owner streaming it now, then the one who left it, then the seat's.
    CHECK(MultiSessionGate::streamOwnerOf(kSam, kAlex, kHere).sameAs(kSam));
    CHECK(MultiSessionGate::streamOwnerOf(unknown, kAlex, kHere).sameAs(kAlex));
    CHECK(MultiSessionGate::streamOwnerOf(unknown, unknown, kHere).sameAs(kHere));
    // None known: nobody's, and every start there joins, its inviter's too.
    const StreamOwner none = MultiSessionGate::streamOwnerOf(unknown, unknown, unknown);
    CHECK(none.kind == StreamOwner::Kind::Unknown);
    CHECK(gateOn({guestSeat(none, 7, 4)}, Action::Fresh, kSam).verdict == Verdict::Join);
    // An invitation opened cold: its guest's stream is its creator's, who
    // starts on it as on their own.
    // An invitation Alex opened on a screen Sam's guests hold: its guest sees
    // Sam's stream, and is counted as on it.
    CHECK(MultiSessionGate::streamOwnerOf(unknown, kSam, kAlex).sameAs(kSam));
    const StreamOwner cold = MultiSessionGate::streamOwnerOf(unknown, unknown, kSam);
    const auto creator = gateOn({guestSeat(cold, 7, 4)}, Action::Fresh, kSam);
    CHECK(creator.allowed());
    CHECK(creator.why == Why::SameOwner);
}

void testAGuestOnItsWay()
{
    SECTION("multi-session gate: a guest's start under way is in reach");
    const auto d = gateOn({guestOnItsWay(kSam, 7, 5)}, Action::Fresh, kAlex);
    CHECK(d.verdict == Verdict::Join);
    CHECK_EQ(d.appId, 7);
}

void testOneScreenTwoApps()
{
    SECTION("multi-session gate: the screen a stream captures, whatever app shows it");
    const QString display1 = QStringLiteral("\\\\?\\DISPLAY#ONE");
    const QString display2 = QStringLiteral("\\\\?\\DISPLAY#TWO");
    const QString virtualScreen = QStringLiteral("virtual");
    // Two screens: a start on the other one goes on beside it.
    const auto beside = gateOn({guestSeat(kSam, 3, 4, display1)}, Action::Fresh, kAlex, false,
                               startOn(4, display2));
    CHECK(beside.allowed());
    CHECK(beside.why == Why::NothingInReach);
    // A display's card and an app opened on that display: one screen.
    CHECK(gateOn({guestSeat(kSam, 3, 4, display1)}, Action::Fresh, kAlex, false,
                 startOn(2001, display1))
              .verdict == Verdict::Join);
    // The virtual display, and an app opened on it while it is the primary.
    CHECK(gateOn({guestSeat(kSam, 1000, 4, virtualScreen)}, Action::Fresh, kAlex, false,
                 startOn(2001, virtualScreen))
              .verdict == Verdict::Join);
    // A screen not worked out is every screen.
    const QString any = QString::fromLatin1(MultiSessionGate::kAnyScreen);
    CHECK(MultiSessionGate::sameScreen(3, any, 4, display2));
    CHECK(MultiSessionGate::sameScreen(3, display1, 4, any));
    CHECK(MultiSessionGate::sameScreen(7, QString(), 7, QString()));
    CHECK(!MultiSessionGate::sameScreen(3, QString(), 4, QString()));
    CHECK(!MultiSessionGate::sameScreen(3, display1, 4, display2));
}

void testAQuitNeverReachesAGuest()
{
    SECTION("multi-session gate: a Stop never reaches a guest's seat");
    // Alex stops a stream of another app while guests watch Sam's: the guests
    // are not Alex's to reach, and not in the way of Alex leaving.
    const QList<Candidate> here = {guestSeat(kSam, 7, 4), guestOnItsWay(kSam, 7, 5)};
    const auto d = gateOn(here, Action::Quit, kAlex);
    CHECK(d.allowed());
    CHECK(d.why == Why::NothingInReach);
    CHECK(!MultiSessionGate::guestsCount(Action::Quit));
    for (const Action a :
         {Action::Fresh, Action::Fallback, Action::Standby, Action::Reconnect, Action::StopSession})
        CHECK(MultiSessionGate::guestsCount(a));
}

void testTheStreamADeviceJoins()
{
    SECTION("multi-session gate: the stream a device that joins is put on");
    // The owner's stream first; with the owner gone, a guest's seat on it.
    const QList<Candidate> both = {guestSeat(kAlex, 7, 4), ownerSlot(kSam, 7, 0)};
    CHECK_EQ(MultiSessionGate::joinableStream(both, 7), 1);
    const QList<Candidate> held = {guestSeat(kSam, 7, 4)};
    const int pick = MultiSessionGate::joinableStream(held, 7);
    CHECK_EQ(pick, 0);
    CHECK(held.at(pick).stream.owner.sameAs(kSam));
    CHECK_EQ(MultiSessionGate::joinableStream(held, 0), 0);
    CHECK_EQ(MultiSessionGate::joinableStream(held, 9), -1);
    CHECK_EQ(MultiSessionGate::joinableStream({}, 7), -1);
    // Another app on the same screen joins the stream the gate pointed it to;
    // one on another screen finds none.
    const QString display1 = QStringLiteral("display-one");
    const QList<Candidate> onScreen = {guestSeat(kSam, 3, 4, display1)};
    CHECK_EQ(MultiSessionGate::joinableStream(onScreen, 2001, display1), 0);
    CHECK_EQ(MultiSessionGate::joinableStream(onScreen, 2001, QStringLiteral("display-two")), -1);
    CHECK_EQ(MultiSessionGate::joinableStream(onScreen, 3, display1), 0);
}

void testAJoinIsOfferedOnlyWithASession()
{
    SECTION("multi-session gate: a Join is offered only to a caller with a session");
    // No session cookie, this machine's own page included: the join route
    // would answer session_required, so the page is offered none.
    CHECK(!MultiSessionGate::joinOffered(QString()));
    CHECK(!MultiSessionGate::joinOffered(QLatin1String("")));
    CHECK(MultiSessionGate::joinOffered(QStringLiteral("a-session")));
}

void testHeldStreamsByScreen()
{
    SECTION("multi-session gate: the notes of streams left to guests, screen by screen");
    MultiSessionGate::HeldStreams held;
    const QString x = QStringLiteral("screen-x");
    const QString y = QStringLiteral("screen-y");
    held.note(kHost, x, kSam);
    held.note(kHost, y, kSam);
    CHECK_EQ(held.size(), 2);
    // An Unknown owner is no note.
    held.note(kHost, QStringLiteral("screen-z"), StreamOwner{});
    CHECK_EQ(held.size(), 2);
    // The last guest of X leaves: X's note goes, Y's stays.
    held.keepOnly({MultiSessionGate::HeldStreams::keyOf(kHost, y)});
    CHECK(held.ownerOf(kHost, x).kind == StreamOwner::Kind::Unknown);
    CHECK(held.ownerOf(kHost, y).sameAs(kSam));
    // An owner's stream on Y again: Y's note only.
    held.note(kHost, x, kAlex);
    held.forget(kHost, y);
    CHECK(held.ownerOf(kHost, y).kind == StreamOwner::Kind::Unknown);
    CHECK(held.ownerOf(kHost, x).sameAs(kAlex));
    // Another host's screen of the same name is another note.
    CHECK(held.ownerOf(QStringLiteral("host-2"), x).kind == StreamOwner::Kind::Unknown);
    held.clear();
    CHECK_EQ(held.size(), 0);
}

void testTheKeyOff()
{
    SECTION("multi-session gate: with the key off, nothing in reach and joined seats end");
    const QList<Candidate> here = {ownerSlot(kSam, 7, 0), guestSeat(kSam, 7, 4)};
    for (const Action a : kAll)
        CHECK(MultiSessionGate::collectInReach(false, a, here, [](const Candidate&) {
                  return true;
              }).isEmpty());
    // The seats a stream PIN made end; an invitation's stay.
    const QList<std::pair<int, bool>> seats = {{2, false}, {5, true}, {8, true}};
    CHECK(MultiSessionGate::seatsEndingWithoutKey(false, seats) == QList<int>({5, 8}));
    CHECK(MultiSessionGate::seatsEndingWithoutKey(true, seats).isEmpty());
}

void testTheGatesLines()
{
    SECTION("multi-session gate: one line per decision, one a second for the same");
    MultiSessionGate::GateLogThrottle log;
    int unwritten = -1;
    // Fifty times the same refusal within a second: one line.
    CHECK(
        log.admit(kHost, Action::Reconnect, Verdict::Refuse, Why::ReconnectRefused, 0, &unwritten));
    CHECK_EQ(unwritten, 0);
    int written = 1;
    for (int i = 1; i < 50; ++i)
        if (log.admit(kHost, Action::Reconnect, Verdict::Refuse, Why::ReconnectRefused, i * 10,
                      &unwritten))
            ++written;
    CHECK_EQ(written, 1);
    // The next one a second later says how many went unwritten.
    CHECK(log.admit(kHost, Action::Reconnect, Verdict::Refuse, Why::ReconnectRefused, 1000,
                    &unwritten));
    CHECK_EQ(unwritten, 49);

    // Another decision within the same second is written at once.
    MultiSessionGate::GateLogThrottle fresh;
    CHECK(fresh.admit(kHost, Action::Fresh, Verdict::Allow, Why::NothingInReach, 5000, &unwritten));
    CHECK(
        fresh.admit(kHost, Action::StopSession, Verdict::Refuse, Why::OwnerOnly, 5001, &unwritten));
    CHECK(fresh.admit(kHost, Action::Fresh, Verdict::Join, Why::InUse, 5002, &unwritten));
    // And another host's same decision too.
    CHECK(fresh.admit(QStringLiteral("host-2"), Action::Fresh, Verdict::Allow, Why::NothingInReach,
                      5003, &unwritten));

    // The line: the host, the decision, the counts; never a token.
    MultiSessionGate::Decision d;
    d.verdict = Verdict::Join;
    d.why = Why::InUse;
    const QList<MultiSessionGate::Stream> inReach = {{kSam, 7, 0, Reach::OwnerSlot},
                                                     {kSam, 7, 4, Reach::GuestSlot},
                                                     {kSam, 7, 5, Reach::GuestSlot},
                                                     {kSam, 7, -1, Reach::Pending}};
    const QString line = MultiSessionGate::logLine(kHost, Action::Fresh, d, inReach, 3);
    CHECK(line == QStringLiteral("[Join] Gate on host host-1: fresh -> join (in-use), in reach: "
                                 "owner 1 guest 2 pending 1, +3 more since the last line"));
    CHECK(!line.contains(QStringLiteral("session-sam")));
}

// ── The host list's word on a host (others_streaming, stop_offered) ──────────

using MultiSessionGate::Reach;
using MultiSessionGate::Stream;

/// T21: only with the key on, never to a TV on plain HTTP nor to a device on
/// the sign-in screen.
void testWhoIsToldOthersStream()
{
    CHECK(MultiSessionGate::othersStreamingShown(true, false, false));
    CHECK(!MultiSessionGate::othersStreamingShown(false, false, false));
    CHECK(!MultiSessionGate::othersStreamingShown(true, true, false));
    CHECK(!MultiSessionGate::othersStreamingShown(true, false, true));
}

/// T21b: the administrator, an owner with a stream there, an owner whose
/// stream its guests hold now (F1b); never another owner, never Unknown.
void testWhomItConcerns()
{
    const QList<Stream> samHere = {{kSam, 7, 0, Reach::OwnerSlot}, {kSam, 7, 3, Reach::GuestSlot}};
    // Sam left: Sam's stream, held by a device that joined.
    const QList<Stream> samLeft = {{kSam, 7, 3, Reach::GuestSlot}};
    CHECK(MultiSessionGate::concernedBy(kSam, false, samHere));
    CHECK(MultiSessionGate::concernedBy(kSam, false, samLeft));
    CHECK(!MultiSessionGate::concernedBy(kAlex, false, samHere));
    CHECK(!MultiSessionGate::concernedBy(kAlex, false, samLeft));
    CHECK(MultiSessionGate::concernedBy(kAlex, true, samLeft));
    CHECK(!MultiSessionGate::concernedBy(kAlex, false, {}));
    // A start of Alex's under way is no stream of Alex's yet.
    CHECK(!MultiSessionGate::concernedBy(kAlex, false, {{kAlex, 7, -1, Reach::Pending}}));
    // Unknown is nobody's.
    const QList<Stream> nobodys = {{kNobody, 7, 3, Reach::GuestSlot}};
    CHECK(!MultiSessionGate::concernedBy(kNobody, false, nobodys));
    CHECK(MultiSessionGate::concernedBy(kNobody, true, nobodys));
}

/// T22: the requester's own owner stream and in-process stream are not
/// counted; a guest's seat always is, its own stream's included; a start under
/// way is not; somebody else's owner stream is.
void testHowManyOthers()
{
    const QList<Stream> streams = {
        {kSam, 7, 0, Reach::OwnerSlot},  {kSam, 7, 1, Reach::OwnerSlot},
        {kSam, 7, 3, Reach::GuestSlot},  {kSam, 7, 4, Reach::GuestSlot},
        {kAlex, 9, -1, Reach::Pending},  {kAlex, 9, 2, Reach::OwnerSlot},
        {kSam, 0, -1, Reach::InProcess},
    };
    CHECK(MultiSessionGate::othersStreaming(kSam, streams) == 3);  // 2 seats + Alex
    CHECK(MultiSessionGate::othersStreaming(kAlex, streams) == 5); // Sam x2, 2 seats, in-process
    CHECK(MultiSessionGate::othersStreaming(kSam, {{kSam, 7, 3, Reach::GuestSlot}}) == 1);
    CHECK(MultiSessionGate::othersStreaming(kSam, {}) == 0);
    // Unknown is nobody's own: an Unknown requester counts every stream.
    CHECK(MultiSessionGate::othersStreaming(kNobody, {{kNobody, 7, 0, Reach::OwnerSlot}}) == 1);
}

/// T23: stop_offered is the stop-session's own verdict, the gate (every
/// stream of the host in reach) and then a device that joined, for the
/// administrator, the owner whose stream its invitation's guests hold, the
/// same owner with a device that joined, and another owner.
void testWhoMayStopTheHeldStream()
{
    const auto offered = [](const StreamOwner& who, bool admin, const QList<Stream>& inReach,
                            const QList<MultiSessionEnd::JoinedSeat>& joined) {
        MultiSessionGate::Input in;
        in.keyOn = true;
        in.requester = who;
        in.action = Action::StopSession;
        in.administrator = admin;
        in.inReach = inReach;
        if (!MultiSessionGate::decide(in).allowed()) return false;
        return !MultiSessionEnd::stopSessionRefused(true, admin, joined, 1000);
    };
    const QList<Stream> heldByGuests = {{kSam, 7, 3, Reach::GuestSlot}};
    const QList<MultiSessionEnd::JoinedSeat> invitationOnly;
    const QList<MultiSessionEnd::JoinedSeat> aDeviceJoined = {{true, 900}};
    CHECK(offered(kAlex, true, heldByGuests, aDeviceJoined));
    CHECK(offered(kSam, false, heldByGuests, invitationOnly));
    CHECK(!offered(kSam, false, heldByGuests, aDeviceJoined));
    CHECK(!offered(kAlex, false, heldByGuests, invitationOnly));
}

void testATvOnPlainHttpNeverEndsAnothersStream()
{
    SECTION("multi-session gate: a TV on plain HTTP is told to join, and ends nobody's stream");
    // A TV holds its own session token; it is never the administrator
    // (SeatClaims::adminEscape is false for plain HTTP, test_seat_claims).
    const StreamOwner tv = StreamOwner::of(false, QStringLiteral("tv-token"));
    CHECK(!tv.sameAs(kSam));
    for (const Action a : kAll) {
        MultiSessionGate::Input in = samStreams(a, tv);
        in.administrator = false;
        const auto d = MultiSessionGate::decide(in);
        if (a == Action::Fresh || a == Action::Fallback) {
            // Its start where Sam streams: the Join, nothing started over it.
            CHECK(d.verdict == Verdict::Join);
            CHECK(d.code() == QStringLiteral("stream_in_use"));
        } else {
            // A second leg, a start again, a Stop or a stop-session that
            // would reach Sam's stream: refused.
            CHECK(d.verdict == Verdict::Refuse);
        }
        CHECK(!d.allowed());
    }
    // Its own stream, or nobody's: through, as for anyone.
    for (const Action a : kAll) {
        MultiSessionGate::Input own = samStreams(a, tv);
        own.inReach = {{tv, 7, 2}};
        CHECK(MultiSessionGate::decide(own).allowed());
    }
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
    testAHeldStreamIsStillSomebodys();
    testWhoseAGuestsStreamIs();
    testAGuestOnItsWay();
    testOneScreenTwoApps();
    testAQuitNeverReachesAGuest();
    testTheStreamADeviceJoins();
    testAJoinIsOfferedOnlyWithASession();
    testHeldStreamsByScreen();
    testTheKeyOff();
    testTheGatesLines();
    testWhoIsToldOthersStream();
    testWhomItConcerns();
    testHowManyOthers();
    testWhoMayStopTheHeldStream();
    testATvOnPlainHttpNeverEndsAnothersStream();
}
