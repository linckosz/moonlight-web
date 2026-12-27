/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The owner on the shared stream (server/OwnerFeed.h, issue #68): on the feed
 * at once with a guest, back on its own encoder 30 s after the last, one
 * switch per 2 minutes; a standby rides the feed only as the owner's own
 * seamless successor, on this network — on a GameStream host, only where it
 * takes a second session, onto that app's feed there; the order is two
 * booleans, to the owner's live slot only. On a GameStream host of one
 * session, the owner's stream is cut, only toward the feed and only one that
 * can ride after it; its next start rides the feed on a ticket only its own
 * owner and device can use, once, within 12 s.
 */
#include "test_framework.h"
#include "server/IdleSweep.h"
#include "server/MultiSessionEnd.h"
#include "server/OwnerFeed.h"
#include "streaming/IMediaEngine.h"
#include "streaming/SharedFeedRules.h"

#include <QByteArray>
#include <QJsonDocument>
#include <QSet>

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

void testTheWayBackGoesAtItsTime()
{
    SECTION("owner feed: the way back goes 30 s after a guest that stayed a few seconds; the "
            "next switch to the feed waits for 2 minutes after it");
    OwnerFeed::Switch sw;
    sw.guests(1, 0);
    CHECK(sw.due(0, Leg::Direct) == std::optional<Leg>(Leg::Feed));
    sw.guests(0, 10 * kSecond);
    CHECK(!sw.due(39 * kSecond, Leg::Feed).has_value());
    CHECK_EQ(sw.nextCheck(39 * kSecond, Leg::Feed), 40 * kSecond);
    CHECK(sw.due(40 * kSecond, Leg::Feed) == std::optional<Leg>(Leg::Direct));
    // A guest again: the feed waits for the window the way back started.
    sw.guests(1, 60 * kSecond);
    CHECK(!sw.due(60 * kSecond, Leg::Direct).has_value());
    CHECK_EQ(sw.nextCheck(60 * kSecond, Leg::Direct),
             40 * kSecond + SharedStream::kRestartWindowMs);
    CHECK(sw.due(40 * kSecond + SharedStream::kRestartWindowMs, Leg::Direct) ==
          std::optional<Leg>(Leg::Feed));
}

void testAFailedWayBackWaitsForTheWindow()
{
    SECTION("owner feed: a way back that did not happen is asked again at the window's end, not "
            "at every check");
    OwnerFeed::Switch sw;
    sw.guests(1, 0);
    CHECK(sw.due(0, Leg::Direct) == std::optional<Leg>(Leg::Feed));
    sw.guests(0, 10 * kSecond);
    CHECK(sw.due(40 * kSecond, Leg::Feed) == std::optional<Leg>(Leg::Direct));
    // The page kept the feed.
    CHECK(!sw.due(45 * kSecond, Leg::Feed).has_value());
    CHECK_EQ(sw.nextCheck(45 * kSecond, Leg::Feed), 40 * kSecond + SharedStream::kRestartWindowMs);
    CHECK(sw.due(40 * kSecond + SharedStream::kRestartWindowMs, Leg::Feed) ==
          std::optional<Leg>(Leg::Direct));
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
    SECTION("owner feed: an owner whose request is not from the host's network stays on its own "
            "encoder");
    OwnerFeed::StandbyAsk away = ask();
    away.onHostNetwork = false;
    CHECK(!OwnerFeed::mayJoin(away, live(), Leg::Feed));
}

void testMayJoinFromAPublicAddressOfTheHostsNetwork()
{
    SECTION("owner feed: an owner on the host's network through a public link rides the feed, "
            "seamless on the native host and on a GameStream host offered a second session");
    using OwnerFeed::onHostNetwork;
    // This LAN, a public address of the host's own network, both, neither.
    CHECK(onHostNetwork(true, false));
    CHECK(onHostNetwork(false, true));
    CHECK(onHostNetwork(true, true));
    CHECK(!onHostNetwork(false, false));
    OwnerFeed::StandbyAsk viaLink = ask();
    viaLink.onHostNetwork = onHostNetwork(false, true);
    CHECK(OwnerFeed::mayJoin(viaLink, live(), Leg::Feed));
    CHECK(OwnerFeed::mayRide(QStringLiteral("native"), false, false, viaLink, live(), Leg::Feed));
    CHECK(OwnerFeed::mayRide(QStringLiteral("gamestream"), true, true, viaLink, live(), Leg::Feed));
    // Every other check holds as on this LAN.
    CHECK(!OwnerFeed::mayJoin(viaLink, live(), Leg::Direct));
    OwnerFeed::StandbyAsk otherDevice = viaLink;
    otherDevice.sessionToken = QStringLiteral("dev-b");
    CHECK(!OwnerFeed::mayJoin(otherDevice, live(), Leg::Feed));
    OwnerFeed::StandbyAsk otherPage = viaLink;
    otherPage.device = QStringLiteral("FEDCBA9876543210");
    CHECK(!OwnerFeed::mayJoin(otherPage, live(), Leg::Feed));
    OwnerFeed::StandbyAsk mallory = viaLink;
    mallory.requester = session("mallory");
    CHECK(!OwnerFeed::mayJoin(mallory, live(), Leg::Feed));
    OwnerFeed::StandbyAsk ungated = viaLink;
    ungated.passedGate = false;
    CHECK(!OwnerFeed::mayJoin(ungated, live(), Leg::Feed));
    OwnerFeed::StandbyAsk noToken = viaLink;
    noToken.sessionToken.clear();
    CHECK(!OwnerFeed::mayJoin(noToken, live(), Leg::Feed));
    // A GameStream host kept to one session: the cut keeps this LAN alone.
    CHECK(
        !OwnerFeed::mayRide(QStringLiteral("gamestream"), true, false, viaLink, live(), Leg::Feed));
    CHECK(!OwnerFeed::ridesAfterCut({true, false, false}));
    CHECK(OwnerFeed::ridesAfterCut({true, true, false}));
}

void testAGuestOnTheHostsNetworkKeepsTheLanSize()
{
    SECTION("shared stream: a guest on the host's network through a public link keeps this "
            "network's size, while its rights stay those of the Internet");
    const double wide = 16.0 / 9.0;
    const SharedStream::Base base = SharedStream::ownerBase(2160, 3840);
    // Not from this LAN, from a public address of the host's own network.
    const bool fromThisLan = false;
    const bool lan = OwnerFeed::onHostNetwork(fromThisLan, true);
    CHECK(lan);
    CHECK(!fromThisLan);
    CHECK_EQ(SharedStream::feedPicture(base, !lan, wide).height, 1200);
    // Anywhere else on the Internet: the Internet's size.
    CHECK_EQ(SharedStream::feedPicture(base, !OwnerFeed::onHostNetwork(false, false), wide).height,
             768);
}

void testTheSeamlessOrderOnlyWhereTheStandbyCanRide()
{
    SECTION("owner feed: the page is told to switch to the feed only where its standby could "
            "ride it, and always told back from the feed");
    using OwnerFeed::mayOrderSeamless;
    // On its own encoder: an authenticated device on the host's network.
    CHECK(mayOrderSeamless(false, true, true));
    // On localhost (no device token), or from outside the host's network.
    CHECK(!mayOrderSeamless(false, false, true));
    CHECK(!mayOrderSeamless(false, true, false));
    CHECK(!mayOrderSeamless(false, false, false));
    // On the feed: the way back is always open.
    CHECK(mayOrderSeamless(true, false, false));
    CHECK(mayOrderSeamless(true, true, true));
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
    away.onHostNetwork = false;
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

void testTheOrderIsTwoBooleans()
{
    SECTION("owner feed: the order line carries the two booleans and nothing else; the worker "
            "reads booleans or nothing, cut false when absent");
    using Order = OwnerFeed::FeedOrder;
    const QJsonObject on = OwnerFeed::order(true);
    CHECK(on.size() == 3);
    CHECK_EQ(on.value(QStringLiteral("cmd")).toString(), QStringLiteral("feedMode"));
    CHECK(on.value(QStringLiteral("feed")).isBool());
    CHECK(on.value(QStringLiteral("cut")).isBool());
    CHECK(OwnerFeed::orderOf(on) == std::optional<Order>(Order{true, false}));
    CHECK(OwnerFeed::orderOf(OwnerFeed::order(false)) == std::optional<Order>(Order{false, false}));
    const QJsonObject cut = OwnerFeed::order(true, true);
    CHECK(cut.size() == 3);
    CHECK(OwnerFeed::orderOf(cut) == std::optional<Order>(Order{true, true}));
    const auto line = [](const char* json) {
        return QJsonDocument::fromJson(QByteArray(json)).object();
    };
    // An older server's line: no cut.
    CHECK(OwnerFeed::orderOf(line(R"({"cmd":"feedMode","feed":true})")) ==
          std::optional<Order>(Order{true, false}));
    CHECK(!OwnerFeed::orderOf(line(R"({"cmd":"feedMode","feed":"true"})")).has_value());
    CHECK(!OwnerFeed::orderOf(line(R"({"cmd":"feedMode","feed":1})")).has_value());
    CHECK(!OwnerFeed::orderOf(line(R"({"cmd":"feedMode"})")).has_value());
    CHECK(!OwnerFeed::orderOf(line(R"({"cmd":"feedmode","feed":true})")).has_value());
    CHECK(!OwnerFeed::orderOf(line(R"({"cmd":"quit","feed":true})")).has_value());
    CHECK(!OwnerFeed::orderOf(line(R"({"cmd":"feedMode","feed":true,"cut":"true"})")).has_value());
    CHECK(!OwnerFeed::orderOf(line(R"({"cmd":"feedMode","feed":true,"cut":1})")).has_value());
    CHECK(!OwnerFeed::orderOf(line(R"({"cmd":"feedMode","feed":true,"cut":null})")).has_value());
}

void testTheCutGoesToTheFeedOnly()
{
    SECTION("owner feed: on a host of one session the cut goes to the feed only, once per "
            "window, and the way back is never ordered nor spends the window");
    OwnerFeed::Switch sw;
    // No guest: nothing.
    CHECK(!sw.dueToFeed(0, Leg::Direct).has_value());
    sw.guests(1, 10 * kSecond);
    CHECK(sw.dueToFeed(10 * kSecond, Leg::Direct) == std::optional<Leg>(Leg::Feed));
    // Told once.
    CHECK(!sw.dueToFeed(11 * kSecond, Leg::Direct).has_value());
    // Between two legs, or no owner stream: nothing.
    CHECK(!sw.dueToFeed(12 * kSecond, std::nullopt).has_value());
    // On the feed, the last guest gone long ago: it stays there.
    sw.guests(0, 150 * kSecond);
    CHECK(sw.wanted(181 * kSecond) == Leg::Direct);
    CHECK(!sw.dueToFeed(181 * kSecond, Leg::Feed).has_value());
    // The owner back on its own encoder (a start after the ticket's time), a
    // guest again past the first order's window but within 2 minutes of the
    // way back: cut at once — the way back spent nothing.
    sw.guests(1, 200 * kSecond);
    CHECK(!sw.dueToFeed(200 * kSecond, Leg::Feed).has_value());
    CHECK(sw.dueToFeed(200 * kSecond, Leg::Direct) == std::optional<Leg>(Leg::Feed));
    // Within the window of that order: held back until its end.
    OwnerFeed::Switch soon;
    soon.guests(1, 0);
    CHECK(soon.dueToFeed(0, Leg::Direct).has_value());
    CHECK(!soon.dueToFeed(60 * kSecond, Leg::Direct).has_value());
    CHECK(soon.dueToFeed(SharedStream::kRestartWindowMs, Leg::Direct) ==
          std::optional<Leg>(Leg::Feed));
}

void testTheFeedWaitsForACutThatCanRide()
{
    SECTION("owner feed: the feed waits for the owner's cut only on a host of one session, and "
            "only for a stream that can ride after it");
    using OwnerFeed::DirectLeg;
    using OwnerFeed::Way;
    const DirectLeg rides{true, true, false};
    const DirectLeg internet{true, false, false};
    const DirectLeg tv{true, true, true};
    const DirectLeg gone{false, false, false};
    CHECK(OwnerFeed::ridesAfterCut(rides));
    CHECK(!OwnerFeed::ridesAfterCut(internet));
    CHECK(!OwnerFeed::ridesAfterCut(tv));
    CHECK(!OwnerFeed::ridesAfterCut(gone));
    CHECK(OwnerFeed::holdsForCut(Way::Cut, {rides}));
    // Two sessions, or no feed at all: never held.
    CHECK(!OwnerFeed::holdsForCut(Way::Seamless, {rides}));
    CHECK(!OwnerFeed::holdsForCut(Way::None, {rides}));
    // The slot's network unknown or elsewhere, or a TV: no hold, and no cut.
    CHECK(!OwnerFeed::holdsForCut(Way::Cut, {internet}));
    CHECK(!OwnerFeed::holdsForCut(Way::Cut, {tv}));
    CHECK(!OwnerFeed::holdsForCut(Way::Cut, {rides, tv}));
    CHECK(!OwnerFeed::holdsForCut(Way::Cut, {DirectLeg{}}));
    // No owner stream: nothing to wait for.
    CHECK(!OwnerFeed::holdsForCut(Way::Cut, {}));
    CHECK(!OwnerFeed::holdsForCut(Way::Cut, {gone}));
    // A stream on its way out holds the host's session until its worker goes.
    CHECK(OwnerFeed::holdsForCut(Way::Cut, {}, 1));
    CHECK(!OwnerFeed::holdsForCut(Way::Cut, {tv}, 1));
    CHECK(!OwnerFeed::holdsForCut(Way::Seamless, {}, 1));
}

/// The owner's start after its cut, on slot 0, from the device that ran on
/// slot 1 (its twin).
OwnerFeed::RelaunchAsk relaunchAsk()
{
    return {true, true, false, 0, session("alice"), kDevice0, kHost, 7, QStringLiteral("dev-a")};
}

void testTheTicketIsTheOwnersOnly()
{
    SECTION("owner feed: a ticket rides only the same owner, from the same authenticated device "
            "and page, on this network, through the gate, before it lapses, once");
    const qint64 t0 = 1000 * kSecond;
    const auto ticket = [t0]() {
        OwnerFeed::Relaunch r;
        r.left(1, session("alice"), QStringLiteral("dev-a"), kDevice1, kHost, 7, t0);
        return r;
    };
    {
        OwnerFeed::Relaunch r = ticket();
        CHECK_EQ(r.usable(t0), 1);
        // Its own page's id for slot 0: the twin of slot 1's.
        CHECK(r.takes(relaunchAsk(), t0 + 2 * kSecond));
        // Used once: a second start goes direct.
        CHECK(!r.takes(relaunchAsk(), t0 + 3 * kSecond));
        CHECK_EQ(r.usable(t0 + 3 * kSecond), 0);
    }
    {
        // The very device id of the leg that ended.
        OwnerFeed::Relaunch r = ticket();
        OwnerFeed::RelaunchAsk same = relaunchAsk();
        same.slot = 1;
        same.device = kDevice1;
        CHECK(r.takes(same, t0));
    }
    const auto refused = [&](const OwnerFeed::RelaunchAsk& a, qint64 at) {
        OwnerFeed::Relaunch r = ticket();
        return !r.takes(a, at);
    };
    OwnerFeed::RelaunchAsk a = relaunchAsk();
    a.sessionToken = QStringLiteral("dev-b");
    CHECK(refused(a, t0)); // another authenticated device
    a = relaunchAsk();
    a.sessionToken.clear();
    CHECK(refused(a, t0)); // localhost: no device to match
    a = relaunchAsk();
    a.device = QStringLiteral("FEDCBA9876543210");
    CHECK(refused(a, t0)); // another page of the same account
    a = relaunchAsk();
    a.device.clear();
    CHECK(refused(a, t0));
    a = relaunchAsk();
    a.requester = session("mallory");
    CHECK(refused(a, t0)); // another owner
    a.requester = StreamOwner{};
    CHECK(refused(a, t0)); // nobody known
    a = relaunchAsk();
    a.hostUuid = QStringLiteral("host-2");
    CHECK(refused(a, t0));
    a = relaunchAsk();
    a.appId = 8;
    CHECK(refused(a, t0));
    a = relaunchAsk();
    a.slot = 2;
    CHECK(refused(a, t0)); // a guest's seat
    a.slot = -1;
    CHECK(refused(a, t0));
    a = relaunchAsk();
    a.fromThisLan = false;
    CHECK(refused(a, t0)); // from the Internet
    a = relaunchAsk();
    a.passedGate = false;
    CHECK(refused(a, t0)); // the gate did not let it through
    a = relaunchAsk();
    a.plainHttp = true;
    CHECK(refused(a, t0)); // a TV on plain HTTP
    // Lapsed: 12 s after the end.
    CHECK(refused(relaunchAsk(), t0 + OwnerFeed::Relaunch::kTicketMs));
    CHECK(!refused(relaunchAsk(), t0 + OwnerFeed::Relaunch::kTicketMs - 1));
}

void testTheTicketsLifecycle()
{
    SECTION("owner feed: one ticket per owner slot, host and app, the newer replacing; none for "
            "a guest's seat or localhost; all gone with the share or the owner's stop");
    const qint64 t0 = 1000 * kSecond;
    OwnerFeed::Relaunch r;
    // Nothing for a guest's seat, no device, or no authenticated device.
    r.left(2, session("alice"), QStringLiteral("dev-a"), kDevice0, kHost, 7, t0);
    r.left(0, session("alice"), QString(), kDevice0, kHost, 7, t0);
    r.left(0, session("alice"), QStringLiteral("dev-a"), QString(), kHost, 7, t0);
    r.left(0, session("alice"), QStringLiteral("dev-a"), kDevice0, QString(), 7, t0);
    CHECK_EQ(r.usable(t0), 0);
    // The newer replaces the older on the same slot, host and app: one, from
    // the newer end.
    r.left(0, session("alice"), QStringLiteral("dev-a"), kDevice0, kHost, 7, t0);
    r.left(0, session("alice"), QStringLiteral("dev-a"), kDevice0, kHost, 7, t0 + 10 * kSecond);
    CHECK_EQ(r.usable(t0 + 10 * kSecond), 1);
    CHECK_EQ(r.usable(t0 + OwnerFeed::Relaunch::kTicketMs + 5 * kSecond), 1);
    // Another slot is its own.
    r.left(1, session("alice"), QStringLiteral("dev-a"), kDevice1, kHost, 7, t0 + 10 * kSecond);
    CHECK_EQ(r.usable(t0 + 10 * kSecond), 2);
    // Each ticket rides one start; the next start goes direct.
    CHECK(r.takes(relaunchAsk(), t0 + 11 * kSecond));
    CHECK(r.takes(relaunchAsk(), t0 + 11 * kSecond));
    CHECK(!r.takes(relaunchAsk(), t0 + 11 * kSecond));
    // The share reset, or the owner's stop: every ticket goes.
    r.left(0, session("alice"), QStringLiteral("dev-a"), kDevice0, kHost, 7, t0 + 20 * kSecond);
    CHECK_EQ(r.usable(t0 + 20 * kSecond), 1);
    r.clear();
    CHECK_EQ(r.usable(t0 + 20 * kSecond), 0);
    CHECK(!r.takes(relaunchAsk(), t0 + 20 * kSecond));
}

void testTheFeedTookThePlace()
{
    SECTION("owner feed: an owner's direct stream ending within 3 s of its app's feed session "
            "coming up keeps the host to one session; nothing else does");
    CHECK(OwnerFeed::feedTookThePlace(false, 0, 0));
    CHECK(OwnerFeed::feedTookThePlace(false, 1, 2999));
    CHECK(!OwnerFeed::feedTookThePlace(false, 0, OwnerFeed::kTakeOverWindowMs));
    // No feed session up.
    CHECK(!OwnerFeed::feedTookThePlace(false, 0, -1));
    // A leg on the feed, or a guest's seat.
    CHECK(!OwnerFeed::feedTookThePlace(true, 0, 500));
    CHECK(!OwnerFeed::feedTookThePlace(false, 2, 500));
    CHECK(!OwnerFeed::feedTookThePlace(false, -1, 500));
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

/// The feed's places as the server holds them, for the detach cases below.
struct FeedPlaces
{
    QHash<int, QByteArray> tokens;
    QSet<int> guests;
    QSet<int> riders;
    int drawn = 0;

    QByteArray join(int slot)
    {
        bool fresh = false;
        return sharedfeedrules::tokenOf(
            tokens, slot, [this] { return QByteArray("tok-") + QByteArray::number(++drawn); },
            &fresh);
    }
    sharedfeedrules::Released release(int slot)
    {
        return sharedfeedrules::releasePlace(tokens, guests, riders, slot);
    }
};

void testADetachGivesThePlaceBack()
{
    SECTION("owner feed: a stream detached from its slot gives its place on the feed back at "
            "once — the owner's Stop after a relaunch, a standby, a guest — never a newer one's");
    const QString a = QStringLiteral("stream-a");
    const QString b = QStringLiteral("stream-b");

    // The owner rides, the feed dies and is relaunched (nothing of the riders
    // changes), then the owner stops: its place and token go at once, nobody
    // is left — the idle stop is armed, and a death is not relaunched.
    {
        OwnerFeed::Riders riders;
        FeedPlaces feed;
        feed.join(0);
        feed.riders.insert(0);
        riders.rode(0, a);
        CHECK(OwnerFeed::placeBackOnDetach(false, riders, 0, a));
        const sharedfeedrules::Released gone = feed.release(0);
        CHECK(gone.revoke);
        CHECK(gone.rider);
        CHECK(!gone.watchedAfter);
        CHECK(!feed.tokens.contains(0));
        CHECK(!sharedfeedrules::tokensLine(feed.tokens, {}, true).contains(QStringLiteral("0")));
        // Its worker's late end gives nothing back a second time.
        CHECK(!riders.ended(0, a));
        CHECK(!feed.release(0).revoke);
    }

    // A standby whose new start streams directly: the place goes at the detach.
    {
        OwnerFeed::Riders riders;
        FeedPlaces feed;
        feed.join(0);
        feed.riders.insert(0);
        riders.rode(0, a);
        CHECK(OwnerFeed::placeBackOnDetach(false, riders, 0, a));
        CHECK(feed.release(0).revoke);
        CHECK(!riders.replacing(0));
        CHECK(feed.riders.isEmpty());
        CHECK(feed.tokens.isEmpty());
    }

    // A standby or a take-over whose new start rides again: a new token, never
    // the old one; the old stream's end leaves the new one on the feed.
    {
        OwnerFeed::Riders riders;
        FeedPlaces feed;
        const QByteArray old = feed.join(0);
        feed.riders.insert(0);
        riders.rode(0, a);
        CHECK(OwnerFeed::placeBackOnDetach(false, riders, 0, a));
        CHECK(feed.release(0).revoke);
        // Its place already went: the new start has nothing to replace.
        CHECK(!riders.replacing(0));
        const QByteArray fresh = feed.join(0);
        feed.riders.insert(0);
        riders.rode(0, b);
        CHECK(fresh != old);
        CHECK_EQ(feed.drawn, 2);
        CHECK(!riders.ended(0, a));
        CHECK(!OwnerFeed::placeBackOnDetach(false, riders, 0, a));
        CHECK(feed.riders.contains(0));
        CHECK(OwnerFeed::placeBackOnDetach(false, riders, 0, b));
    }

    // A slot that never rode gives nothing back; a guest's always goes, with
    // the owner still on the feed after it.
    {
        OwnerFeed::Riders riders;
        FeedPlaces feed;
        feed.join(0);
        feed.riders.insert(0);
        riders.rode(0, a);
        CHECK(!OwnerFeed::placeBackOnDetach(false, riders, 1, b));
        feed.join(3);
        feed.guests.insert(3);
        CHECK(OwnerFeed::placeBackOnDetach(true, riders, 3, QString()));
        const sharedfeedrules::Released gone = feed.release(3);
        CHECK(gone.revoke);
        CHECK(gone.guest);
        CHECK(gone.watchedAfter);
        CHECK(feed.riders.contains(0));
    }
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

/// The app closed on the host is its own end, and every other code is the
/// host side failing.
void testTheEndNoticeOfATermination()
{
    CHECK(QByteArray(exitNoticeForTermination(0)) == "host-ended");
    CHECK(QByteArray(exitNoticeForTermination(-1)) == "host-lost");
    CHECK(QByteArray(exitNoticeForTermination(-100)) == "host-lost");
    CHECK(QByteArray(exitNoticeForTermination(-104)) == "host-lost");
    CHECK(QByteArray(exitNoticeForTermination(1)) == "host-lost");
}

/// A guest wanting another feed replaces the running one only when nobody
/// watches it: the owner riding it keeps it as a guest does.
void testAWatchedFeedIsNotReplaced()
{
    CHECK(sharedfeedrules::replaceable(0, 0));
    CHECK(!sharedfeedrules::replaceable(1, 0));
    CHECK(!sharedfeedrules::replaceable(0, 1));
    CHECK(!sharedfeedrules::replaceable(2, 1));
}
} // namespace

void run_owner_feed_tests()
{
    testTheSwitch();
    testAGuestBackWithin30s();
    testTheWayBackGoesAtItsTime();
    testAFailedWayBackWaitsForTheWindow();
    testAFailedSwitchIsAskedAgain();
    testMayJoin();
    testMayJoinNeedsTheLiveOwnerSlot();
    testMayJoinOnThisNetworkOnly();
    testMayJoinFromAPublicAddressOfTheHostsNetwork();
    testTheSeamlessOrderOnlyWhereTheStandbyCanRide();
    testAGuestOnTheHostsNetworkKeepsTheLanSize();
    testTheWayByHost();
    testMayRideOnAGameStreamHost();
    testPairedDevice();
    testTheOrderGoesToTheOwnerSlotOnly();
    testTheOrderIsTwoBooleans();
    testTheCutGoesToTheFeedOnly();
    testTheFeedWaitsForACutThatCanRide();
    testTheTicketIsTheOwnersOnly();
    testTheTicketsLifecycle();
    testTheFeedTookThePlace();
    testOwnerGoneGuestsIdleEnd();
    testOwnerGoneGuestsIdleEndOnAGameStreamHost();
    testRidersGiveTheirPlaceBack();
    testADetachGivesThePlaceBack();
    testASwitchOnTheFeedKeepsNoHostToOneSession();
    testTheEndNoticeOfATermination();
    testAWatchedFeedIsNotReplaced();
}
