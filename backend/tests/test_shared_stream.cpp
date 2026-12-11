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

#include <cmath>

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

void testCodec()
{
    SECTION("shared stream: the codec server.json names, else H.264; HEVC for HDR on the native "
            "host");
    using SharedStream::codec;
    CHECK(codec(std::nullopt, false, false) == VideoCodec::H264);
    CHECK(codec(VideoCodec::Auto, false, false) == VideoCodec::H264);
    CHECK(codec(VideoCodec::AV1, false, false) == VideoCodec::AV1);
    CHECK(codec(VideoCodec::H264, true, true) == VideoCodec::H264);
    CHECK(codec(std::nullopt, true, true) == VideoCodec::HEVC);
    CHECK(codec(std::nullopt, false, true) == VideoCodec::H264);
}

void testBitrate()
{
    SECTION("shared stream: two thirds of the automatic bitrate, never above a fixed one");
    using SharedStream::bitrateKbps;
    CHECK_EQ(bitrateKbps(30000, std::nullopt), 20000);
    CHECK_EQ(bitrateKbps(30000, 15000), 15000);
    CHECK_EQ(bitrateKbps(30000, 50000), 20000);
    CHECK_EQ(bitrateKbps(30000, 0), 20000);
}

void testCeilings()
{
    SECTION("shared stream: 1200 lines on this network, 768 with the Internet, 60 fps; a width "
            "held to its height");
    using SharedStream::capped;
    MultiSessionVideo::Video v;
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
    const MultiSessionVideo::Video c = capped(v, true);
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

void testFeedPicture()
{
    SECTION("shared stream: the native host's feed at the ceilings, the host's shape, H.264 or "
            "HEVC; server.json's fixed bitrate only when it fixes one");
    using SharedStream::feedPicture;
    using SharedStream::fixedKbps;
    MultiSessionVideo::Video v;
    v.height = 1080;
    const double wide = 16.0 / 9.0;
    CHECK_EQ(feedPicture(v, false, wide).height, 1080);
    CHECK_EQ(feedPicture(v, false, wide).width, 1920);
    CHECK(feedPicture(v, false, wide).h264);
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
    // HEVC when named; anything else the feed carries as H.264.
    v.codec = VideoCodec::HEVC;
    CHECK(!feedPicture(v, false, wide).h264);
    v.codec = VideoCodec::AV1;
    CHECK(feedPicture(v, false, wide).h264);
    // The fixed bitrate.
    v.bitrateAuto = true;
    v.bitrateKbps = 15000;
    CHECK(!fixedKbps(v).has_value());
    v.bitrateAuto = false;
    CHECK_EQ(fixedKbps(v).value_or(-1), 15000);
    v.bitrateKbps = 0;
    CHECK(!fixedKbps(v).has_value());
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
    testCodec();
    testBitrate();
    testCeilings();
    testFeedPicture();
    testFeedRebuildsBounded();
}
