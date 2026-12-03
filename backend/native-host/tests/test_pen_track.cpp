/*
 * MoonlightWeb — native capture & encoding engine, test suite.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>. GPLv3.
 */
#include "native_test_framework.h"

#include "input/PenTrack.h"

#include <cmath>
#include <limits>

using namespace mw::native;
using namespace mw::native::input;

// The pen as a sink holds it (issue #50, on the native host): what is refused
// before it reaches the OS, what lifts it, and where it lands. Pure
// arithmetic, tested on every platform: a pen left down on a host, or one
// aimed past the captured screen, is a quiet failure nobody at the host
// would see coming.

namespace {

InputEvent pen(InputEvent::PenPhase phase, float x = 0.5f, float y = 0.5f, float pressure = 0.5f)
{
    InputEvent e;
    e.type = InputEvent::Type::Pen;
    e.penPhase = phase;
    e.penTool = InputEvent::PenTool::Pen;
    e.penX = x;
    e.penY = y;
    e.penPressure = pressure;
    return e;
}

using Phase = InputEvent::PenPhase;

} // namespace

void run_pen_track_tests()
{
    SECTION("Pen track — what reaches the OS, what lifts it, where it lands");

    // ── Refused whole, never bounded ─────────────────────────────────────────
    {
        CHECK(penEventValid(pen(Phase::Move)));

        InputEvent notPen = pen(Phase::Move);
        notPen.type = InputEvent::Type::MouseMoveAbsolute;
        CHECK(!penEventValid(notPen));

        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        for (float bad : {nan, inf, -inf, -0.01f, 1.01f, 1e30f}) {
            CHECK(!penEventValid(pen(Phase::Move, bad, 0.5f)));
            CHECK(!penEventValid(pen(Phase::Move, 0.5f, bad)));
            CHECK(!penEventValid(pen(Phase::Move, 0.5f, 0.5f, bad)));
        }

        // A button bit the pen has not got.
        InputEvent buttons = pen(Phase::Move);
        buttons.penButtons = 0x08;
        CHECK(!penEventValid(buttons));
        buttons.penButtons = InputEvent::kPenButtonsMask;
        CHECK(penEventValid(buttons));

        // A phase or a tool out of its enum.
        InputEvent phase = pen(Phase::Move);
        phase.penPhase = static_cast<Phase>(9);
        CHECK(!penEventValid(phase));
        InputEvent tool = pen(Phase::Move);
        tool.penTool = static_cast<InputEvent::PenTool>(7);
        CHECK(!penEventValid(tool));

        // Tilt and rotation: both known and in range, or both unknown.
        InputEvent tilt = pen(Phase::Move);
        tilt.penTilt = 30;
        CHECK(!penEventValid(tilt));
        tilt.penRotation = 359;
        CHECK(penEventValid(tilt));
        tilt.penRotation = 360;
        CHECK(!penEventValid(tilt));
        tilt.penRotation = 0;
        tilt.penTilt = 91;
        CHECK(!penEventValid(tilt));
    }

    // ── A stroke, whole ──────────────────────────────────────────────────────
    {
        PenTrack track;
        auto out = track.apply(pen(Phase::Hover, 0.2f, 0.2f, 0.9f), true);
        CHECK_EQ(out.size(), size_t(1));
        CHECK(out[0].penPhase == Phase::Hover);
        CHECK_EQ(out[0].penPressure, 0.0f); // a hover presses nothing
        CHECK(track.inRange());
        CHECK(!track.inContact());

        out = track.apply(pen(Phase::Down), true);
        CHECK_EQ(out.size(), size_t(1));
        CHECK(out[0].penPhase == Phase::Down);
        CHECK(track.inContact());

        // A second down is the same stroke going on.
        out = track.apply(pen(Phase::Down, 0.6f), true);
        CHECK(out[0].penPhase == Phase::Move);

        out = track.apply(pen(Phase::Up, 0.6f), true);
        CHECK_EQ(out.size(), size_t(1));
        CHECK(out[0].penPhase == Phase::Up);
        CHECK_EQ(out[0].penPressure, 0.0f);
        CHECK(!track.inContact());
        CHECK(track.inRange());

        // An up for a pen not down is nothing.
        CHECK(track.apply(pen(Phase::Up), true).empty());

        out = track.apply(pen(Phase::Leave), true);
        CHECK_EQ(out.size(), size_t(1));
        CHECK(out[0].penPhase == Phase::Leave);
        CHECK(!track.inRange());
        CHECK(track.apply(pen(Phase::Leave), true).empty());
    }

    // A leave for a pen still down lifts it first.
    {
        PenTrack track;
        track.apply(pen(Phase::Down), true);
        auto out = track.apply(pen(Phase::Leave), true);
        CHECK_EQ(out.size(), size_t(2));
        CHECK(out[0].penPhase == Phase::Up);
        CHECK(out[1].penPhase == Phase::Leave);
        CHECK_EQ(out[1].penButtons, uint8_t(0));
    }

    // An unknown tool keeps the one the pen last had: the eraser stays one.
    {
        PenTrack track;
        InputEvent eraser = pen(Phase::Down);
        eraser.penTool = InputEvent::PenTool::Eraser;
        track.apply(eraser, true);
        InputEvent move = pen(Phase::Move);
        move.penTool = InputEvent::PenTool::Unknown;
        auto out = track.apply(move, true);
        CHECK(out[0].penTool == InputEvent::PenTool::Eraser);
    }

    // ── The gate closing: lifted once, then nothing until it opens ───────────
    {
        PenTrack track;
        track.apply(pen(Phase::Down, 0.3f, 0.4f), true);
        track.apply(pen(Phase::Move, 0.35f, 0.4f), true);

        auto out = track.apply(pen(Phase::Move, 0.4f, 0.4f), false);
        CHECK_EQ(out.size(), size_t(2));
        CHECK(out[0].penPhase == Phase::Up);
        // Where the pen last was, not where the refused move would have put it.
        CHECK(std::fabs(out[0].penX - 0.35f) < 1e-6f);
        CHECK(out[1].penPhase == Phase::Leave);
        CHECK(!track.inContact());
        CHECK(!track.inRange());

        // Closed: hovers move the pointer too, so they are held back as well.
        CHECK(track.apply(pen(Phase::Move), false).empty());
        CHECK(track.apply(pen(Phase::Hover), false).empty());
        CHECK(track.apply(pen(Phase::Down), false).empty());

        // Open again: the next event places the pen afresh.
        out = track.apply(pen(Phase::Move, 0.5f, 0.5f), true);
        CHECK_EQ(out.size(), size_t(1));
        CHECK(out[0].penPhase == Phase::Down);
    }

    // A pen only hovering is taken out of range when the gate closes.
    {
        PenTrack track;
        track.apply(pen(Phase::Hover), true);
        auto out = track.apply(pen(Phase::Hover), false);
        CHECK_EQ(out.size(), size_t(1));
        CHECK(out[0].penPhase == Phase::Leave);
    }

    // ── stop(): what is down is lifted, once ────────────────────────────────
    {
        PenTrack track;
        CHECK(track.release().empty());
        track.apply(pen(Phase::Down), true);
        auto out = track.release();
        CHECK_EQ(out.size(), size_t(2));
        CHECK(out[0].penPhase == Phase::Up);
        CHECK(out[1].penPhase == Phase::Leave);
        CHECK(track.release().empty());
    }

    // ── Counters only ────────────────────────────────────────────────────────
    {
        PenTrack track;
        InputEvent bad = pen(Phase::Move);
        bad.penButtons = 0x80;
        CHECK(track.apply(bad, true).empty());
        CHECK(track.apply(bad, false).empty());
        CHECK_EQ(track.rejected(), uint64_t(2));
        CHECK(!track.inRange());
    }

    // ── Tilt along each axis, back from the page's tilt and rotation ─────────
    {
        // Upright, and unknown, are both upright.
        PenAxisTilt t = penAxisTilt(0, 0);
        CHECK_EQ(t.x, 0);
        CHECK_EQ(t.y, 0);
        t = penAxisTilt(InputEvent::kPenTiltUnknown, InputEvent::kPenRotationUnknown);
        CHECK_EQ(t.x, 0);
        CHECK_EQ(t.y, 0);

        // Leaning towards the viewer: the tip points up (rotation 0), +y.
        t = penAxisTilt(30, 0);
        CHECK_EQ(t.x, 0);
        CHECK_EQ(t.y, 30);
        // Leaning right: the tip points left (rotation 270), +x.
        t = penAxisTilt(30, 270);
        CHECK_EQ(t.x, 30);
        CHECK_EQ(t.y, 0);
        // Leaning left: the tip points right (rotation 90), -x.
        t = penAxisTilt(30, 90);
        CHECK_EQ(t.x, -30);
        CHECK_EQ(t.y, 0);
        // Leaning away: the tip points down (rotation 180), -y.
        t = penAxisTilt(45, 180);
        CHECK_EQ(t.x, 0);
        CHECK_EQ(t.y, -45);

        // The page's own case: tiltX = tiltY = 45 is a tilt of about 55
        // degrees, rotation 315 (penAngles); it comes back as 45, 45.
        t = penAxisTilt(55, 315);
        CHECK(std::abs(t.x - 45) <= 1);
        CHECK(std::abs(t.y - 45) <= 1);

        // Lying flat stays finite, within -90..90.
        t = penAxisTilt(90, 45);
        CHECK(t.x >= -90 && t.x <= 90 && t.y >= -90 && t.y <= 90);

        // Out of range in: upright out.
        t = penAxisTilt(91, 0);
        CHECK_EQ(t.x, 0);
        t = penAxisTilt(30, 360);
        CHECK_EQ(t.y, 0);
    }

    // ── Where it lands: inside the captured display, always ──────────────────
    {
        int x = -1;
        int y = -1;
        CHECK(penPointOnDisplay(0, 0, 1920, 1080, 0.5f, 0.5f, x, y));
        CHECK_EQ(x, 960);
        CHECK_EQ(y, 540);

        // The far edge is the last pixel, not the screen next door.
        CHECK(penPointOnDisplay(0, 0, 1920, 1080, 1.0f, 1.0f, x, y));
        CHECK_EQ(x, 1919);
        CHECK_EQ(y, 1079);

        // A screen left of and above the primary one: negative, and ordinary.
        CHECK(penPointOnDisplay(-1920, -1080, 0, 0, 0.0f, 0.0f, x, y));
        CHECK_EQ(x, -1920);
        CHECK_EQ(y, -1080);
        CHECK(penPointOnDisplay(-1920, -1080, 0, 0, 1.0f, 1.0f, x, y));
        CHECK_EQ(x, -1);
        CHECK_EQ(y, -1);

        // The second screen of two, at a scale of its own (2560 wide at 150 %:
        // its rectangle is what Windows reports, in physical pixels).
        CHECK(penPointOnDisplay(1920, 0, 4480, 1440, 0.5f, 0.0f, x, y));
        CHECK_EQ(x, 3200);
        CHECK_EQ(y, 0);

        // Out of range, or not a number: held inside, or nothing.
        CHECK(penPointOnDisplay(0, 0, 1920, 1080, 7.0f, -3.0f, x, y));
        CHECK_EQ(x, 1919);
        CHECK_EQ(y, 0);
        CHECK(!penPointOnDisplay(0, 0, 1920, 1080, std::numeric_limits<float>::quiet_NaN(), 0.5f, x,
                                 y));
        CHECK(!penPointOnDisplay(0, 0, 0, 0, 0.5f, 0.5f, x, y));
    }
}
