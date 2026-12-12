/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * One video stream per app with several devices on it (server/SharedStream.h,
 * issue #68): shared at once, back to the owner alone after 30 s; the
 * Internet's ceiling at once, this network's after 30 s; one restart per
 * 2 minutes; an owner the server picks.
 */
#include "test_framework.h"
#include "server/SharedStream.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>

#include <cmath>
#include <limits>

namespace {

using SharedStream::DelayedOff;
using SharedStream::RestartBudget;
using SharedStream::Streamer;

constexpr qint64 kSecond = 1000;

void testSharedAtOnceBackAfter30s()
{
    SECTION("shared stream: a guest shares the app at once; the owner is alone again 30 s after "
            "the last guest left");
    DelayedOff shared(SharedStream::kBackToSoloMs);
    CHECK(!shared.on(0));
    shared.observe(true, 10 * kSecond);
    CHECK(shared.on(10 * kSecond));
    shared.observe(false, 20 * kSecond);
    CHECK(shared.on(20 * kSecond));
    CHECK(shared.on(49 * kSecond));
    CHECK_EQ(shared.offAt(), 50 * kSecond);
    CHECK(!shared.on(50 * kSecond));
    shared.settle(50 * kSecond);
    CHECK_EQ(shared.offAt(), qint64(-1));
    CHECK(!shared.on(60 * kSecond));
}

void testAGuestBackWithinTheDelay()
{
    SECTION("shared stream: a guest back within the 30 s (a reloaded page) changes nothing");
    DelayedOff shared(SharedStream::kBackToSoloMs);
    shared.observe(true, 0);
    shared.observe(false, 5 * kSecond);
    shared.observe(true, 15 * kSecond);
    CHECK(shared.on(40 * kSecond));
    CHECK_EQ(shared.offAt(), qint64(-1));
    // Gone again: the delay starts over from then.
    shared.observe(false, 50 * kSecond);
    CHECK(shared.on(79 * kSecond));
    CHECK(!shared.on(80 * kSecond));
}

void testTheDelayStartsAtTheFirstLeave()
{
    SECTION("shared stream: no guest seen again does not push the end further");
    DelayedOff shared(SharedStream::kBackToSoloMs);
    shared.observe(true, 0);
    shared.observe(false, 10 * kSecond);
    shared.observe(false, 30 * kSecond);
    CHECK_EQ(shared.offAt(), 40 * kSecond);
}

void testInternetAtOnceLanAfter30s()
{
    SECTION("shared stream: a device on the Internet holds the app to 768 lines at once, this "
            "network's 1200 come back 30 s after it left");
    DelayedOff internet(SharedStream::kBackToLanMs);
    internet.observe(false, 0);
    CHECK(!internet.on(0));
    internet.observe(true, 1 * kSecond);
    CHECK(internet.on(1 * kSecond));
    internet.observe(false, 2 * kSecond);
    CHECK(internet.on(31 * kSecond));
    CHECK(!internet.on(32 * kSecond));
}

void testOneRestartPer2Minutes()
{
    SECTION("shared stream: one restart per 2 minutes; one asked within waits for the end");
    RestartBudget budget;
    CHECK(budget.mayRestart(0));
    budget.restarted(0);
    CHECK(!budget.mayRestart(1 * kSecond));
    CHECK_EQ(budget.nextAt(1 * kSecond), SharedStream::kRestartWindowMs);
    CHECK(budget.mayRestart(SharedStream::kRestartWindowMs));
}

void testAGuestInAndOutOverAndOver()
{
    SECTION("shared stream: a guest in for 1 s and out for 40 s, for 10 minutes, restarts the "
            "stream at most once per 2 minutes");
    DelayedOff shared(SharedStream::kBackToSoloMs);
    RestartBudget budget;
    bool wasShared = false;
    int restarts = 0;
    qint64 lastRestart = -SharedStream::kRestartWindowMs;
    qint64 pendingAt = -1;
    for (qint64 t = 0; t <= 10 * 60 * kSecond; t += kSecond) {
        // In for 1 s, out for 40 s: past the 30 s, so each visit changes the app twice.
        const bool present = (t / kSecond) % 41 == 0;
        shared.observe(present, t);
        const bool isShared = shared.on(t);
        if (!isShared) shared.settle(t);
        if (isShared != wasShared && pendingAt < 0) pendingAt = budget.nextAt(t);
        wasShared = isShared;
        if (pendingAt >= 0 && t >= pendingAt) {
            CHECK(budget.mayRestart(t));
            CHECK(t - lastRestart >= SharedStream::kRestartWindowMs);
            budget.restarted(t);
            lastRestart = t;
            ++restarts;
            pendingAt = -1;
        }
    }
    CHECK(restarts >= 2);
    CHECK(restarts <= 6);
}

void testTheOwnerIsTheServers()
{
    SECTION("shared stream: the owner is the one who shares the links, else the first "
            "authenticated device; never a guest that came by a link");
    using SharedStream::ownerOf;
    CHECK_EQ(ownerOf({}), -1);
    // The first authenticated device.
    CHECK_EQ(ownerOf({Streamer{"b", false, false, 20}, Streamer{"a", false, false, 10}}), 1);
    // The one who shares the links, even when it started later.
    CHECK_EQ(ownerOf({Streamer{"a", false, false, 10}, Streamer{"b", false, true, 20}}), 1);
    // A guest by a link that started first is not the owner.
    CHECK_EQ(ownerOf({Streamer{"", true, false, 1}, Streamer{"a", false, false, 10}}), 1);
    // Not even with an identity, nor saying it shares the links.
    CHECK_EQ(ownerOf({Streamer{"x", true, true, 1}}), -1);
    // No identity, no owner.
    CHECK_EQ(ownerOf({Streamer{"", false, false, 1}}), -1);
}

void testAnAppWithoutOwnerIsShared()
{
    SECTION("shared stream: an app with only guests by a link is shared from the start");
    using SharedStream::hasGuest;
    CHECK(!hasGuest({}));
    CHECK(!hasGuest({Streamer{"a", false, false, 1}}));
    CHECK(hasGuest({Streamer{"a", false, false, 1}, Streamer{"", true, false, 2}}));
    CHECK(hasGuest({Streamer{"", true, false, 1}}));
    CHECK(hasGuest({Streamer{"a", false, false, 1}, Streamer{"b", false, false, 2}}));
}

void testFeedCodec()
{
    SECTION("shared stream: HEVC, switched once to H.264 for a device that decodes no HEVC, the "
            "owner's page included; only the exact \"h264\" asks for it");
    using SharedStream::asksH264;
    using SharedStream::FeedCodec;
    using SharedStream::feedCodecFor;
    CHECK(feedCodecFor(true, false, true) == FeedCodec::ToH264);
    CHECK(feedCodecFor(true, false, false) == FeedCodec::Keep);
    CHECK(feedCodecFor(true, true, true) == FeedCodec::Keep);
    CHECK(feedCodecFor(false, false, true) == FeedCodec::Keep);

    CHECK(asksH264(QJsonValue(QStringLiteral("h264"))));
    CHECK(!asksH264(QJsonValue()));
    CHECK(!asksH264(QJsonValue(QJsonValue::Undefined)));
    CHECK(!asksH264(QJsonValue(QStringLiteral("av1"))));
    CHECK(!asksH264(QJsonValue(QStringLiteral("hevc"))));
    CHECK(!asksH264(QJsonValue(QStringLiteral("H264 "))));
    CHECK(!asksH264(QJsonValue(QStringLiteral("H264"))));
    CHECK(!asksH264(QJsonValue(QStringLiteral(""))));
    CHECK(!asksH264(QJsonValue(264)));
    CHECK(!asksH264(QJsonValue(true)));
    CHECK(!asksH264(QJsonValue(QJsonArray{QStringLiteral("h264")})));
    CHECK(!asksH264(QJsonValue(QJsonObject{{QStringLiteral("h264"), true}})));

    // One switch per feed: the feed as SharedFeed holds it (running, H.264),
    // a switch retiring it. Two owner's pages asking in a row, then a guest.
    struct Feed
    {
        bool running = true;
        bool h264 = false;
        int switches = 0;
        // An owner's page (SharedFeed::join): never starts a feed.
        bool rider(bool asks)
        {
            if (!running) return false;
            if (feedCodecFor(running, h264, asks) == FeedCodec::ToH264) {
                ++switches;
                running = false;
                return false;
            }
            return true;
        }
        // A guest (SharedFeed::acquire): starts the feed when none runs.
        void guest(bool asks)
        {
            if (feedCodecFor(running, h264, asks) == FeedCodec::ToH264) {
                ++switches;
                running = false;
            }
            if (!running) {
                running = true;
                h264 = asks;
            }
        }
    };
    Feed twoRiders;
    CHECK(!twoRiders.rider(true));
    CHECK(!twoRiders.rider(true));
    CHECK_EQ(twoRiders.switches, 1);
    twoRiders.guest(true);
    CHECK(twoRiders.h264);
    CHECK(twoRiders.rider(true));
    CHECK(twoRiders.rider(false));
    CHECK_EQ(twoRiders.switches, 1);

    Feed riderThenGuest;
    CHECK(!riderThenGuest.rider(true));
    riderThenGuest.guest(true);
    riderThenGuest.guest(false);
    riderThenGuest.guest(true);
    CHECK(riderThenGuest.h264);
    CHECK_EQ(riderThenGuest.switches, 1);

    Feed guestThenRider;
    guestThenRider.guest(true);
    CHECK(guestThenRider.rider(true));
    guestThenRider.guest(true);
    CHECK_EQ(guestThenRider.switches, 1);

    // Nobody asking: HEVC throughout, no switch.
    Feed hevc;
    hevc.guest(false);
    CHECK(hevc.rider(false));
    CHECK(!hevc.h264);
    CHECK_EQ(hevc.switches, 0);
}

void testBitrate()
{
    SECTION("shared stream: two thirds of the automatic bitrate");
    using SharedStream::bitrateKbps;
    CHECK_EQ(bitrateKbps(30000), 20000);
    CHECK_EQ(bitrateKbps(24000), 16000);
    CHECK_EQ(bitrateKbps(0), 0);
    CHECK_EQ(bitrateKbps(-5), 0);
    CHECK_EQ(bitrateKbps(std::numeric_limits<int>::max()),
             static_cast<int>(static_cast<qint64>(std::numeric_limits<int>::max()) * 2 / 3));
}

void testCeilings()
{
    SECTION("shared stream: 1200 lines on this network, 768 with the Internet, 60 fps; a width "
            "held to its height");
    using SharedStream::capped;
    SharedStream::Base v;
    v.height = 2160;
    v.fps = 120;
    CHECK_EQ(capped(v, false).height, 1200);
    CHECK_EQ(capped(v, true).height, 768);
    CHECK_EQ(capped(v, false).fps, 60);
    v.height = 720;
    v.fps = 0;
    CHECK_EQ(capped(v, false).height, 720);
    CHECK_EQ(capped(v, true).height, 720);
    CHECK_EQ(capped(v, true).fps, 60);
    v.fps = 30;
    CHECK_EQ(capped(v, true).fps, 30);
    // A custom pair keeps its shape.
    v.width = 2560;
    v.height = 1440;
    const SharedStream::Base c = capped(v, true);
    CHECK_EQ(c.height, 768);
    CHECK_EQ(c.width, 1364);
    CHECK_EQ(capped(v, false).width, 2132);
    // Not even: one less.
    v.width = 0;
    v.height = 767;
    CHECK_EQ(capped(v, true).height, 766);
    // No height: no width either, the host's shape at the ceiling.
    v.width = 1920;
    v.height = 0;
    CHECK_EQ(capped(v, true).height, 768);
    CHECK_EQ(capped(v, true).width, 0);
    // A width at most 4 times the height, and never 0 once given.
    v.width = 100000;
    v.height = 720;
    CHECK_EQ(capped(v, false).width, 2880);
    v.width = 1;
    CHECK_EQ(capped(v, false).width, 2);
    v.width = 0;
    v.height = 1;
    CHECK_EQ(capped(v, false).height, 2);
    // A negative width: none, the host's shape.
    v.width = -1920;
    v.height = 720;
    CHECK_EQ(capped(v, false).width, 0);
    CHECK_EQ(capped(v, false).height, 720);
}

void testOwnerBase()
{
    SECTION("shared stream: it starts from the owner's size, whatever it is, never past the "
            "ceilings");
    using SharedStream::capped;
    using SharedStream::feedPicture;
    using SharedStream::ownerBase;
    const double wide = 16.0 / 9.0;
    constexpr int kMax = std::numeric_limits<int>::max();
    constexpr int kMin = std::numeric_limits<int>::min();
    // The owner's size, nothing else of it.
    CHECK_EQ(ownerBase(2160, 3840).height, 2160);
    CHECK_EQ(ownerBase(2160, 3840).width, 3840);
    CHECK_EQ(ownerBase(2160, 3840).fps, 0);
    // An owner in 4K: 2132x1200 at 60 on this network, 1364x768 with the
    // Internet.
    CHECK_EQ(feedPicture(ownerBase(2160, 3840), false, wide).height, 1200);
    CHECK_EQ(feedPicture(ownerBase(2160, 3840), false, wide).width, 2132);
    CHECK_EQ(feedPicture(ownerBase(2160, 3840), true, wide).height, 768);
    CHECK_EQ(feedPicture(ownerBase(2160, 3840), true, wide).width, 1364);
    CHECK_EQ(capped(ownerBase(2160, 3840), false).fps, 60);
    // An owner in 1080: 1080 on this network.
    CHECK_EQ(feedPicture(ownerBase(1080, 1920), false, wide).height, 1080);
    CHECK_EQ(feedPicture(ownerBase(1080, 1920), false, wide).width, 1920);
    // No owner streaming (0): the ceiling at the host's shape.
    CHECK_EQ(feedPicture(ownerBase(0, 0), false, wide).height, 1200);
    CHECK_EQ(feedPicture(ownerBase(0, 0), false, wide).width, 2132);
    CHECK_EQ(feedPicture(ownerBase(0, 0), true, wide).height, 768);
    // Out of reason: the default, never past a ceiling.
    CHECK_EQ(capped(ownerBase(-1, 0), false).height, 1200);
    CHECK_EQ(capped(ownerBase(-1, 0), false).width, 0);
    CHECK_EQ(capped(ownerBase(2160, 0), true).height, 768);
    CHECK_EQ(capped(ownerBase(2160, 0), true).width, 0);
    CHECK_EQ(capped(ownerBase(kMax, kMax), false).height, 1200);
    CHECK_EQ(capped(ownerBase(kMax, kMax), false).width, 1200);
    CHECK_EQ(capped(ownerBase(kMax, kMax), true).height, 768);
    CHECK_EQ(capped(ownerBase(kMin, kMin), false).height, 1200);
    CHECK_EQ(capped(ownerBase(kMin, kMin), false).width, 0);
    CHECK_EQ(capped(ownerBase(1080, kMax), false).width, 4320);
    CHECK_EQ(feedPicture(ownerBase(kMax, kMax), false, wide).width, 1200);
    // The frame rate: 0 or anything above, 60; never 0 or past 60.
    SharedStream::Base rate = ownerBase(1080, 0);
    rate.fps = 0;
    CHECK_EQ(capped(rate, false).fps, 60);
    rate.fps = 1000;
    CHECK_EQ(capped(rate, false).fps, 60);
    rate.fps = kMax;
    CHECK_EQ(capped(rate, true).fps, 60);
    rate.fps = -30;
    CHECK_EQ(capped(rate, false).fps, 60);
}

void testFeedPicture()
{
    SECTION("shared stream: the native host's feed at the ceilings and the host's shape");
    using SharedStream::feedPicture;
    SharedStream::Base v;
    v.height = 1080;
    const double wide = 16.0 / 9.0;
    CHECK_EQ(feedPicture(v, false, wide).height, 1080);
    CHECK_EQ(feedPicture(v, false, wide).width, 1920);
    CHECK_EQ(feedPicture(v, true, wide).height, 768);
    CHECK_EQ(feedPicture(v, true, wide).width, 1364);
    // A shape out of reason: the usual one.
    CHECK_EQ(feedPicture(v, true, 0.0).width, 1364);
    CHECK_EQ(feedPicture(v, true, 100.0).width, 1364);
    CHECK_EQ(feedPicture(v, true, std::nan("")).width, 1364);
    // A custom size keeps its own shape.
    v.width = 2560;
    v.height = 1440;
    CHECK_EQ(feedPicture(v, true, wide).width, 1364);
    CHECK_EQ(feedPicture(v, true, wide).height, 768);
}

void testFeedVideo()
{
    SECTION("shared stream: the feed worker is told its picture, 60 fps, its bitrate and H.264 "
            "or HEVC, nothing else: SDR 4:2:0 whatever the owner streams");
    using SharedStream::feedVideo;
    // An owner in 4K HDR 4:4:4: only its size reaches the shared stream.
    const SharedStream::FeedPicture p =
        SharedStream::feedPicture(SharedStream::ownerBase(2160, 3840), false, 16.0 / 9.0);
    const QJsonObject hevc = feedVideo(p, 16000, false);
    CHECK_EQ(hevc.size(), 5);
    CHECK_EQ(hevc.value(QStringLiteral("width")).toInt(), 2132);
    CHECK_EQ(hevc.value(QStringLiteral("height")).toInt(), 1200);
    CHECK_EQ(hevc.value(QStringLiteral("fps")).toInt(), 60);
    CHECK_EQ(hevc.value(QStringLiteral("bitrateKbps")).toInt(), 16000);
    CHECK(hevc.value(QStringLiteral("h264")).isBool());
    CHECK(!hevc.value(QStringLiteral("h264")).toBool());
    CHECK(!hevc.contains(QStringLiteral("hdr")));
    CHECK(!hevc.contains(QStringLiteral("yuv444")));
    CHECK(!hevc.contains(QStringLiteral("codec")));
    CHECK(feedVideo(p, 16000, true).value(QStringLiteral("h264")).toBool());
}

void testAdministratorsCeilings()
{
    SECTION("shared stream: the administrator's max_allowed_* hold it after its own ceilings");
    using SharedStream::bitrateKbps;
    using SharedStream::capped;
    using SharedStream::feedPicture;
    using SharedStream::ownerBase;
    using SharedStream::withLimits;
    const double wide = 16.0 / 9.0;
    // No owner streaming, 720 lines at most: 1280x720, not 1200 lines.
    const SharedStream::Base noOwner = withLimits(ownerBase(0, 0), 720, 0, 0, 0);
    CHECK_EQ(feedPicture(noOwner, false, wide).height, 720);
    CHECK_EQ(feedPicture(noOwner, false, wide).width, 1280);
    CHECK_EQ(feedPicture(noOwner, true, wide).height, 720);
    // Its own ceiling below the administrator's: its own.
    CHECK_EQ(feedPicture(withLimits(ownerBase(2160, 3840), 1440, 0, 0, 0), true, wide).height, 768);
    // 1280 wide at most: the owner's 1080p at 1280x720, its shape kept.
    const SharedStream::Base narrow = withLimits(ownerBase(1080, 1920), 0, 1280, 0, 0);
    CHECK_EQ(feedPicture(narrow, false, wide).width, 1280);
    CHECK_EQ(feedPicture(narrow, false, wide).height, 720);
    // A width limit with no owner: the host's shape, then the limit.
    CHECK_EQ(feedPicture(withLimits(ownerBase(0, 0), 0, 1280, 0, 0), false, wide).width, 1280);
    CHECK_EQ(feedPicture(withLimits(ownerBase(0, 0), 0, 1280, 0, 0), false, wide).height, 720);
    // 30 frames a second at most.
    const SharedStream::Base slow = withLimits(ownerBase(1080, 1920), 0, 0, 30, 0);
    CHECK_EQ(capped(slow, false).fps, 30);
    CHECK_EQ(feedPicture(slow, false, wide).fps, 30);
    CHECK_EQ(SharedStream::feedVideo(feedPicture(slow, false, wide), 8000, false)
                 .value(QStringLiteral("fps"))
                 .toInt(),
             30);
    // A rate limit above 60: 60.
    CHECK_EQ(capped(withLimits(ownerBase(1080, 1920), 0, 0, 144, 0), false).fps, 60);
    // 8 Mb/s at most.
    CHECK_EQ(bitrateKbps(30000, 8000), 8000);
    CHECK_EQ(bitrateKbps(9000, 8000), 6000);
    CHECK_EQ(bitrateKbps(30000, 0), 20000);
    // Out of reason: no limit, or the smallest picture, never 0.
    const SharedStream::Base odd = withLimits(ownerBase(1080, 1920), -1, -1, -1, -1);
    CHECK_EQ(odd.maxHeight, 0);
    CHECK_EQ(odd.maxWidth, 0);
    CHECK_EQ(odd.maxFps, 0);
    CHECK_EQ(odd.maxKbps, 0);
    CHECK_EQ(feedPicture(odd, false, wide).height, 1080);
    CHECK_EQ(capped(withLimits(ownerBase(1080, 0), 1, 0, 0, 0), false).height, 2);
    CHECK_EQ(feedPicture(withLimits(ownerBase(1080, 0), 0, 1, 0, 0), false, wide).width, 2);
    CHECK(feedPicture(withLimits(ownerBase(1080, 0), 0, 1, 0, 0), false, wide).height >= 2);
    // No limits: as without them.
    CHECK_EQ(feedPicture(ownerBase(1080, 1920), false, wide).fps, 60);
}

void testFeedRebuildsBounded()
{
    SECTION("shared stream: the native feed is rebuilt at most once per 2 minutes for a device "
            "on the Internet in and out every 31 s for 10 minutes, and not at all when the "
            "state comes back to the feed's");
    SharedStream::FeedNetwork net;
    bool live = false;
    QList<qint64> rebuilds;
    for (qint64 s = 0; s <= 600; ++s) {
        const qint64 now = s * 1000;
        const bool present = (s % 62) < 31;
        const bool wanted = net.observe(present, now);
        if (net.rebuildNow(wanted, live, now)) {
            live = wanted;
            rebuilds.append(now);
        }
    }
    CHECK(rebuilds.size() >= 1);
    CHECK(rebuilds.size() <= 6);
    for (int i = 1; i < rebuilds.size(); ++i)
        CHECK(rebuilds.at(i) - rebuilds.at(i - 1) >= SharedStream::kRestartWindowMs);
    // The first one at once: the Internet's arrival.
    CHECK_EQ(rebuilds.value(0, -1), qint64(0));

    // Held back by the window, then back to the feed's own state: no rebuild.
    SharedStream::FeedNetwork back;
    CHECK(back.observe(true, 0));
    CHECK(back.rebuildNow(true, false, 0));
    CHECK(back.observe(false, 1000));
    CHECK(!back.observe(false, 31000));
    CHECK(!back.rebuildNow(false, true, 31000));
    CHECK_EQ(back.retryAt(), SharedStream::kRestartWindowMs);
    CHECK(back.observe(true, 60000));
    CHECK(!back.rebuildNow(true, true, 60000));
    CHECK_EQ(back.retryAt(), qint64(-1));
}
} // namespace

void run_shared_stream_tests()
{
    testSharedAtOnceBackAfter30s();
    testAGuestBackWithinTheDelay();
    testTheDelayStartsAtTheFirstLeave();
    testInternetAtOnceLanAfter30s();
    testOneRestartPer2Minutes();
    testAGuestInAndOutOverAndOver();
    testTheOwnerIsTheServers();
    testAnAppWithoutOwnerIsShared();
    testFeedCodec();
    testBitrate();
    testCeilings();
    testOwnerBase();
    testFeedPicture();
    testFeedVideo();
    testAdministratorsCeilings();
    testFeedRebuildsBounded();
}
