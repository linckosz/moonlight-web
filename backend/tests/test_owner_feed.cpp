/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The owner on the shared stream (server/OwnerFeed.h, issue #68): on the feed
 * at once with a guest, back on its own encoder 30 s after the last, one
 * switch per 2 minutes; a standby rides the feed only as the owner's own
 * seamless successor, on this network — on a GameStream host, only where it
 * takes a second session, onto that app's feed there; the order is a
 * boolean, to the owner's live slot only.
 */
#include "test_framework.h"
#include "server/IdleSweep.h"
#include "server/MultiSessionEnd.h"
#include "server/OwnerFeed.h"
#include "streaming/SharedFeedRules.h"

#include <QJsonDocument>

namespace {

using OwnerFeed::Leg;

constexpr qint64 kSecond = 1000;
const QString kHost = QStringLiteral("host-1");
const QString kDevice0 = QStringLiteral("0123456789ABCDEF");
// The page's id for slot 1: slot 0's, its last byte turned over.
const QString kDevice1 = QStringLiteral("0123456789ABCD10");

StreamOwner session(const char* token)
{
    return StreamOwner::of(false, QString::fromLatin1(token));
}

/// The owner live on slot 0, direct, asking for a standby on slot 1.
OwnerFeed::StandbyAsk ask()
{
    return {true, true, 1, session("alice"), kDevice1, kHost, 7, QStringLiteral("dev-a")};
}

OwnerFeed::LiveOwner live()
{
    return {true, 0, kHost, 7, session("alice"), kDevice0, QStringLiteral("dev-a")};
}

void testTheSwitch()
{
    SECTION("owner feed: the first guest asks for the feed at once; 30 s after the last, the "
            "owner's own encoder, not before");
    OwnerFeed::Switch sw;
    sw.guests(1, 0);
    CHECK(sw.wanted(0) == Leg::Feed);
    CHECK(sw.due(0, Leg::Direct) == std::optional<Leg>(Leg::Feed));
    // Told once: the same leg asked again is nothing.
    CHECK(!sw.due(1 * kSecond, Leg::Direct).has_value());
    CHECK(!sw.due(5 * kSecond, Leg::Feed).has_value());

    sw.guests(0, 200 * kSecond);
    CHECK(sw.wanted(229 * kSecond) == Leg::Feed);
    CHECK(!sw.due(229 * kSecond, Leg::Feed).has_value());
    CHECK_EQ(sw.nextCheck(229 * kSecond, Leg::Feed), 230 * kSecond);
    CHECK(sw.due(230 * kSecond, Leg::Feed) == std::optional<Leg>(Leg::Direct));
}

void testAGuestBackWithin30s()
{
    SECTION("owner feed: a guest back within the 30 s keeps the owner on the feed");
    OwnerFeed::Switch sw;
    sw.guests(1, 0);
    CHECK(sw.due(0, Leg::Direct) == std::optional<Leg>(Leg::Feed));
    sw.guests(0, 200 * kSecond);
    sw.guests(1, 215 * kSecond);
    CHECK(sw.wanted(240 * kSecond) == Leg::Feed);
    CHECK(!sw.due(240 * kSecond, Leg::Feed).has_value());
}

void testOneSwitchPer2Minutes()
{
    SECTION("owner feed: a second switch within 2 minutes waits for the window's end");
    OwnerFeed::Switch sw;
    sw.guests(1, 0);
    CHECK(sw.due(0, Leg::Direct) == std::optional<Leg>(Leg::Feed));
    sw.guests(0, 10 * kSecond);
    // Wanted Direct from 40 s, but the window runs until 120 s.
    CHECK(!sw.due(40 * kSecond, Leg::Feed).has_value());
    CHECK_EQ(sw.nextCheck(40 * kSecond, Leg::Feed), SharedStream::kRestartWindowMs);
    CHECK(sw.due(SharedStream::kRestartWindowMs, Leg::Feed) == std::optional<Leg>(Leg::Direct));
}

void testAFailedSwitchIsAskedAgain()
{
    SECTION("owner feed: a switch that did not happen is asked again at the next window, and "
            "nothing is ordered between two legs or with no owner stream");
    OwnerFeed::Switch sw;
    sw.guests(1, 0);
    CHECK(sw.due(0, Leg::Direct).has_value());
    // The page kept its live stream: still direct.
    CHECK(!sw.due(30 * kSecond, Leg::Direct).has_value());
    CHECK(sw.due(SharedStream::kRestartWindowMs, Leg::Direct) == std::optional<Leg>(Leg::Feed));
    OwnerFeed::Switch idle;
    idle.guests(1, 0);
    CHECK(!idle.due(0, std::nullopt).has_value());
}

void testMayJoin()
{
    SECTION("owner feed: a standby rides the feed only as the owner's own seamless successor, "
            "while the app is shared");
    CHECK(OwnerFeed::mayJoin(ask(), live(), Leg::Feed));
    // The app alone again: a direct standby.
    CHECK(!OwnerFeed::mayJoin(ask(), live(), Leg::Direct));
    // Somebody else, or nobody known.
    OwnerFeed::StandbyAsk other = ask();
    other.requester = session("mallory");
    CHECK(!OwnerFeed::mayJoin(other, live(), Leg::Feed));
    other.requester = StreamOwner{};
    CHECK(!OwnerFeed::mayJoin(other, live(), Leg::Feed));
    // The same account from another page: not that stream's successor.
    OwnerFeed::StandbyAsk elsewhere = ask();
    elsewhere.device = QStringLiteral("FEDCBA9876543210");
    CHECK(!OwnerFeed::mayJoin(elsewhere, live(), Leg::Feed));
    // The same owner and the right twin id, from another authenticated device:
    // the id is the page's word, the device is the server's.
    OwnerFeed::StandbyAsk otherDevice = ask();
    otherDevice.sessionToken = QStringLiteral("dev-b");
    CHECK(!OwnerFeed::mayJoin(otherDevice, live(), Leg::Feed));
    // No authenticated device on either side (localhost): direct.
    OwnerFeed::StandbyAsk noToken = ask();
    noToken.sessionToken.clear();
    OwnerFeed::LiveOwner liveNoToken = live();
    liveNoToken.sessionToken.clear();
    CHECK(!OwnerFeed::mayJoin(noToken, liveNoToken, Leg::Feed));
    CHECK(!OwnerFeed::mayJoin(noToken, live(), Leg::Feed));
    CHECK(!OwnerFeed::mayJoin(ask(), liveNoToken, Leg::Feed));
    // Not past the gate as a standby.
    OwnerFeed::StandbyAsk ungated = ask();
    ungated.passedGate = false;
    CHECK(!OwnerFeed::mayJoin(ungated, live(), Leg::Feed));
}

void testMayJoinNeedsTheLiveOwnerSlot()
{
    SECTION("owner feed: no live owner stream on the other owner slot of that app, no ride — a "
            "guest's seat is never one");
    OwnerFeed::LiveOwner gone = live();
    gone.live = false;
    CHECK(!OwnerFeed::mayJoin(ask(), gone, Leg::Feed));
    OwnerFeed::LiveOwner guestSeat = live();
    guestSeat.slot = 2;
    CHECK(!OwnerFeed::mayJoin(ask(), guestSeat, Leg::Feed));
    OwnerFeed::LiveOwner sameSlot = live();
    sameSlot.slot = 1;
    CHECK(!OwnerFeed::mayJoin(ask(), sameSlot, Leg::Feed));
    OwnerFeed::LiveOwner otherApp = live();
    otherApp.appId = 8;
    CHECK(!OwnerFeed::mayJoin(ask(), otherApp, Leg::Feed));
    OwnerFeed::LiveOwner otherHost = live();
    otherHost.hostUuid = QStringLiteral("host-2");
    CHECK(!OwnerFeed::mayJoin(ask(), otherHost, Leg::Feed));
    OwnerFeed::StandbyAsk guestAsk = ask();
    guestAsk.slot = 3;
    CHECK(!OwnerFeed::mayJoin(guestAsk, live(), Leg::Feed));
}

void testMayJoinOnThisNetworkOnly()
{
    SECTION("owner feed: an owner whose request is not from this network stays on its own "
            "encoder");
    OwnerFeed::StandbyAsk away = ask();
    away.fromThisLan = false;
    CHECK(!OwnerFeed::mayJoin(away, live(), Leg::Feed));
}

void testTheWayByHost()
{
    SECTION("owner feed: seamless on the native host and on a GameStream host offered a second "
            "session, a cut on one kept to one session, never on any other host");
    using OwnerFeed::Way;
    using OwnerFeed::wayFor;
    const QString native = QStringLiteral("native");
    const QString gameStream = QStringLiteral("gamestream");
    CHECK(wayFor(native, false) == Way::Seamless);
    CHECK(wayFor(native, true) == Way::Seamless);
    CHECK(wayFor(gameStream, true) == Way::Seamless);
    CHECK(wayFor(gameStream, false) == Way::Cut);
    CHECK(wayFor(QStringLiteral("wolf"), true) == Way::None);
    CHECK(wayFor(QStringLiteral("multiseat"), true) == Way::None);
    // A raw empty type is no provider: providerOf names it first.
    CHECK(wayFor(QString(), true) == Way::None);
    CHECK(wayFor(sharedfeedrules::providerOf(QString()), true) == Way::Seamless);
    CHECK(wayFor(QStringLiteral("Gamestream"), true) == Way::None);
}

void testMayRideOnAGameStreamHost()
{
    SECTION("owner feed: on a GameStream host, a standby rides only onto that app's feed there, "
            "only where the host takes a second session, with every check of the native host; "
            "another device on the same host and app is refused");
    using OwnerFeed::mayRide;
    const QString gameStream = QStringLiteral("gamestream");
    CHECK(mayRide(gameStream, true, true, ask(), live(), Leg::Feed));
    // Kept to one session, or refused lately: no standby rides.
    CHECK(!mayRide(gameStream, true, false, ask(), live(), Leg::Feed));
    // The running feed is not that app's on that host.
    CHECK(!mayRide(gameStream, false, true, ask(), live(), Leg::Feed));
    // The app alone again.
    CHECK(!mayRide(gameStream, true, true, ask(), live(), Leg::Direct));
    // Another device on the same host and app: another authenticated device,
    // another page's id, or the live stream's own id instead of its twin.
    OwnerFeed::StandbyAsk otherDevice = ask();
    otherDevice.sessionToken = QStringLiteral("dev-b");
    CHECK(!mayRide(gameStream, true, true, otherDevice, live(), Leg::Feed));
    OwnerFeed::StandbyAsk otherPage = ask();
    otherPage.device = QStringLiteral("FEDCBA9876543210");
    CHECK(!mayRide(gameStream, true, true, otherPage, live(), Leg::Feed));
    OwnerFeed::StandbyAsk sameId = ask();
    sameId.device = kDevice0;
    CHECK(!mayRide(gameStream, true, true, sameId, live(), Leg::Feed));
    // Somebody else, from outside this network, not past the gate, a guest's seat.
    OwnerFeed::StandbyAsk mallory = ask();
    mallory.requester = session("mallory");
    CHECK(!mayRide(gameStream, true, true, mallory, live(), Leg::Feed));
    OwnerFeed::StandbyAsk away = ask();
    away.fromThisLan = false;
    CHECK(!mayRide(gameStream, true, true, away, live(), Leg::Feed));
    OwnerFeed::StandbyAsk ungated = ask();
    ungated.passedGate = false;
    CHECK(!mayRide(gameStream, true, true, ungated, live(), Leg::Feed));
    OwnerFeed::StandbyAsk guestSeat = ask();
    guestSeat.slot = 2;
    CHECK(!mayRide(gameStream, true, true, guestSeat, live(), Leg::Feed));
    // Another app or another host than the live stream's.
    OwnerFeed::LiveOwner otherApp = live();
    otherApp.appId = 8;
    CHECK(!mayRide(gameStream, true, true, ask(), otherApp, Leg::Feed));
    OwnerFeed::LiveOwner otherHost = live();
    otherHost.hostUuid = QStringLiteral("host-2");
    CHECK(!mayRide(gameStream, true, true, ask(), otherHost, Leg::Feed));
    // Wolf, MultiSeat, a raw empty type: never.
    CHECK(!mayRide(QStringLiteral("wolf"), true, true, ask(), live(), Leg::Feed));
    CHECK(!mayRide(QStringLiteral("multiseat"), true, true, ask(), live(), Leg::Feed));
    CHECK(!mayRide(QString(), true, true, ask(), live(), Leg::Feed));
    // The native host: mayJoin as before, whatever the GameStream inputs say.
    CHECK(mayRide(QStringLiteral("native"), false, false, ask(), live(), Leg::Feed));
    CHECK(!mayRide(QStringLiteral("native"), true, true, otherDevice, live(), Leg::Feed));
}

void testPairedDevice()
{
    SECTION("owner feed: the page's id for the other owner slot, both ways; nothing for an id "
            "that is not the page's");
    CHECK_EQ(OwnerFeed::pairedDevice(kDevice0), kDevice1);
    CHECK_EQ(OwnerFeed::pairedDevice(kDevice1), kDevice0);
    CHECK(OwnerFeed::pairedDevice(QString()).isEmpty());
    CHECK(OwnerFeed::pairedDevice(QStringLiteral("0123456789ABCDE")).isEmpty());
    CHECK(OwnerFeed::pairedDevice(QStringLiteral("0123456789ABCDZZ")).isEmpty());
    CHECK(OwnerFeed::pairedDevice(QStringLiteral("012345678-ABCDEF")).isEmpty());
}

void testTheOrderGoesToTheOwnerSlotOnly()
{
    SECTION("owner feed: the order for an app reaches only its owner's live slot — never a "
            "guest's, never another app's — and none between two legs");
    const QList<OwnerFeed::OwnerSlot> held = {
        {0, true, kHost, 7, false},
        {1, false, QString(), 0, false},
        {2, true, kHost, 7, true},
        {3, true, kHost, 7, true},
    };
    CHECK_EQ(OwnerFeed::orderTarget(held, kHost, 7), 0);
    CHECK(OwnerFeed::liveLeg(held, kHost, 7) == std::optional<Leg>(Leg::Direct));
    CHECK_EQ(OwnerFeed::orderTarget(held, kHost, 8), -1);
    CHECK_EQ(OwnerFeed::orderTarget(held, QStringLiteral("host-2"), 7), -1);
    // Only guests on the app: no owner to tell.
    const QList<OwnerFeed::OwnerSlot> guestsOnly = {{2, true, kHost, 7, true}};
    CHECK_EQ(OwnerFeed::orderTarget(guestsOnly, kHost, 7), -1);
    CHECK(!OwnerFeed::liveLeg(guestsOnly, kHost, 7).has_value());
    // Mid-switch: two legs, nobody told.
    const QList<OwnerFeed::OwnerSlot> both = {{0, true, kHost, 7, false},
                                              {1, true, kHost, 7, true}};
    CHECK_EQ(OwnerFeed::orderTarget(both, kHost, 7), -1);
    CHECK(!OwnerFeed::liveLeg(both, kHost, 7).has_value());
    const QList<OwnerFeed::OwnerSlot> fed = {{1, true, kHost, 7, true}};
    CHECK(OwnerFeed::liveLeg(fed, kHost, 7) == std::optional<Leg>(Leg::Feed));
}

void testTheOrderIsABoolean()
{
    SECTION("owner feed: the order line carries the boolean and nothing else; the worker reads "
            "a boolean or nothing");
    const QJsonObject on = OwnerFeed::order(true);
    CHECK(on.size() == 2);
    CHECK_EQ(on.value(QStringLiteral("cmd")).toString(), QStringLiteral("feedMode"));
    CHECK(on.value(QStringLiteral("feed")).isBool());
    CHECK(OwnerFeed::orderOf(on) == std::optional<bool>(true));
    CHECK(OwnerFeed::orderOf(OwnerFeed::order(false)) == std::optional<bool>(false));
    const auto line = [](const char* json) {
        return QJsonDocument::fromJson(QByteArray(json)).object();
    };
    CHECK(!OwnerFeed::orderOf(line(R"({"cmd":"feedMode","feed":"true"})")).has_value());
    CHECK(!OwnerFeed::orderOf(line(R"({"cmd":"feedMode","feed":1})")).has_value());
    CHECK(!OwnerFeed::orderOf(line(R"({"cmd":"feedMode"})")).has_value());
    CHECK(!OwnerFeed::orderOf(line(R"({"cmd":"feedmode","feed":true})")).has_value());
    CHECK(!OwnerFeed::orderOf(line(R"({"cmd":"quit","feed":true})")).has_value());
}

void testOwnerGoneGuestsIdleEnd()
{
    SECTION("owner feed: the owner on the feed is the owner's stream — never swept; the owner "
            "gone and its guests idle, the guests' stream ends");
    const qint64 minute = 60 * kSecond;
    const qint64 now = 100 * minute;
    // A host where every device shares the app: one group for all.
    const IdleSweep::Group group = IdleSweep::groupOf(kHost, false, true, kDevice0);
    const IdleSweep::Group guests = IdleSweep::groupOf(kHost, false, false, QString());
    CHECK_EQ(group.key, guests.key);
    // The owner's leg on the feed and a guest, nobody used them for an hour.
    const QList<IdleSweep::Stream> withOwner = {{group, now - 60 * minute, 0},
                                                {guests, now - 60 * minute, 0}};
    // Main's rule: held by guests alone only with no owner's stream left.
    CHECK(IdleSweep::sweptGroups(false, true, 30, withOwner, {}, now, {}).isEmpty());
    const QList<IdleSweep::Stream> guestsOnly = {{guests, now - 60 * minute, 0}};
    const QStringList swept =
        IdleSweep::sweptGroups(false, true, 30, guestsOnly, {guests.key}, now, {});
    CHECK(swept.size() == 1);
    // The owner leaving ends nothing of the guests' at once.
    CHECK(MultiSessionEnd::leavesOnly({true, false, true}));
}

void testOwnerGoneGuestsIdleEndOnAGameStreamHost()
{
    SECTION("owner feed: on a GameStream host's feed too, the owner's leg on it is never swept; "
            "the owner gone and its guests idle, the guests' stream ends, and a guest's end "
            "closes nothing on the host");
    const qint64 minute = 60 * kSecond;
    const qint64 now = 100 * minute;
    // Sunshine or Apollo sharing its app: one group for the host.
    const IdleSweep::Group owner = IdleSweep::groupOf(kHost, false, true, kDevice0);
    const IdleSweep::Group guests = IdleSweep::groupOf(kHost, false, false, QString());
    CHECK_EQ(owner.key, guests.key);
    // The owner's leg on the feed and a guest, nobody used them for an hour:
    // an owner's stream is left, so nothing is held by guests alone.
    const QList<IdleSweep::Stream> withOwner = {{owner, now - 60 * minute, 0},
                                                {guests, now - 60 * minute, 0}};
    CHECK(IdleSweep::sweptGroups(false, true, 30, withOwner, {}, now, {}).isEmpty());
    // The owner gone: the guests alone, idle past the half hour, end.
    const QList<IdleSweep::Stream> guestsOnly = {{guests, now - 60 * minute, 0}};
    CHECK(IdleSweep::sweptGroups(false, true, 30, guestsOnly, {guests.key}, now, {}).size() == 1);
    // Used within the half hour: kept.
    const QList<IdleSweep::Stream> busy = {{guests, now - 10 * minute, 0}};
    CHECK(IdleSweep::sweptGroups(false, true, 30, busy, {guests.key}, now, {}).isEmpty());
    // A guest of a GameStream host's feed holds no session there: its end,
    // swept or not, asks the host for nothing.
    CHECK(!sharedfeedrules::guestCancelsHost(true, sharedfeedrules::providerOf(QString())));
    // The owner leaving ends nothing of the guests' at once.
    CHECK(MultiSessionEnd::leavesOnly({true, false, true}));
}

void testRidersGiveTheirPlaceBack()
{
    SECTION("owner feed: a rider's end gives its slot's place back, whenever and however it "
            "ends; an older worker's end never takes a newer one's place");
    OwnerFeed::Riders riders;
    const QString a = QStringLiteral("stream-a");
    const QString b = QStringLiteral("stream-b");
    riders.rode(1, a);
    // Refused, never shown, crashed, retired: the same end, once.
    CHECK(riders.ended(1, a));
    CHECK(!riders.ended(1, a));
    // A worker that never rode gives nothing back.
    CHECK(!riders.ended(0, b));
    CHECK(!riders.ended(1, QString()));

    // A new rider on the slot: the old one's place goes first (a new token),
    // and the old worker's late end leaves the new one on the feed.
    riders.rode(1, a);
    CHECK(riders.replacing(1));
    riders.rode(1, b);
    CHECK(!riders.ended(1, a));
    CHECK(riders.ended(1, b));
    // Nothing held: nothing to replace. One per slot, never more.
    CHECK(!riders.replacing(1));
    riders.rode(0, a);
    riders.rode(0, b);
    CHECK(!riders.ended(0, a));
    CHECK(riders.ended(0, b));
}

void testASwitchOnTheFeedKeepsNoHostToOneSession()
{
    SECTION("owner feed: a leg on the feed ending within 3 s of a standby does not keep its host "
            "to one session");
    // The direct case, unchanged: the live slot ending right after a standby.
    CHECK(OwnerFeed::marksHostOneSession(false, 0, 0));
    CHECK(OwnerFeed::marksHostOneSession(false, 0, 2999));
    CHECK(!OwnerFeed::marksHostOneSession(false, 0, OwnerFeed::kTakeOverWindowMs));
    // No standby started, or not the live slot.
    CHECK(!OwnerFeed::marksHostOneSession(false, 0, -1));
    CHECK(!OwnerFeed::marksHostOneSession(false, 1, 500));
    // A leg on the feed, retired as the leg beside it shows a picture.
    CHECK(!OwnerFeed::marksHostOneSession(true, 0, 0));
    CHECK(!OwnerFeed::marksHostOneSession(true, 0, 1500));
}
} // namespace

void run_owner_feed_tests()
{
    testTheSwitch();
    testAGuestBackWithin30s();
    testOneSwitchPer2Minutes();
    testAFailedSwitchIsAskedAgain();
    testMayJoin();
    testMayJoinNeedsTheLiveOwnerSlot();
    testMayJoinOnThisNetworkOnly();
    testTheWayByHost();
    testMayRideOnAGameStreamHost();
    testPairedDevice();
    testTheOrderGoesToTheOwnerSlotOnly();
    testTheOrderIsABoolean();
    testOwnerGoneGuestsIdleEnd();
    testOwnerGoneGuestsIdleEndOnAGameStreamHost();
    testRidersGiveTheirPlaceBack();
    testASwitchOnTheFeedKeepsNoHostToOneSession();
}
