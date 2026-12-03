/*
 * MoonlightWeb — native capture & encoding engine, test suite.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>. GPLv3.
 */
#include "native_test_framework.h"

#include "input/linux/UinputPen.h"

#include <vector>

using namespace mw::native;
using namespace mw::native::input;
using namespace mw::native::input::uinputpen;

// The host's pen on Linux (issue #50): what each pen event becomes on the
// "MoonlightWeb Pen" uinput device. Pure arithmetic over evdev's codes,
// tested on every platform. A tool left in range, a tip left touching or a
// barrel button never let go of is a pen stuck on the host.

namespace {

InputEvent step(InputEvent::PenPhase phase, float pressure = 0.5f,
                InputEvent::PenTool tool = InputEvent::PenTool::Pen)
{
    InputEvent e;
    e.type = InputEvent::Type::Pen;
    e.penPhase = phase;
    e.penTool = tool;
    e.penX = 0.5f;
    e.penY = 0.5f;
    e.penPressure = pressure;
    return e;
}

/// The value the events give @p code, or @p none when they do not name it.
int32_t valueOf(const std::vector<Event>& events, uint16_t type, uint16_t code, int32_t none = -999)
{
    int32_t v = none;
    for (const Event& e : events)
        if (e.type == type && e.code == code) v = e.value;
    return v;
}

bool endsWithSyn(const std::vector<Event>& events)
{
    return !events.empty() && events.back().type == kEvSyn && events.back().code == kSynReport;
}

using Phase = InputEvent::PenPhase;

} // namespace

void run_uinput_pen_tests()
{
    SECTION("uinput pen — one pen event, the evdev events it takes");

    // A stroke: in range, touch, move, lift, out of range.
    {
        State st;
        auto out = events(st, step(Phase::Hover, 0.9f), 100, 200);
        CHECK(endsWithSyn(out));
        CHECK_EQ(valueOf(out, kEvKey, kBtnToolPen), 1);
        CHECK_EQ(valueOf(out, kEvAbs, kAbsX), 100);
        CHECK_EQ(valueOf(out, kEvAbs, kAbsY), 200);
        CHECK_EQ(valueOf(out, kEvAbs, kAbsPressure), 0); // a hover presses nothing
        CHECK_EQ(valueOf(out, kEvKey, kBtnTouch), -999);

        out = events(st, step(Phase::Down, 1.0f), 100, 200);
        CHECK_EQ(valueOf(out, kEvKey, kBtnTouch), 1);
        CHECK_EQ(valueOf(out, kEvAbs, kAbsPressure), kPressureMax);
        CHECK_EQ(valueOf(out, kEvKey, kBtnToolPen), -999); // already in range
        CHECK(st.touch);

        out = events(st, step(Phase::Move, 0.5f), 110, 200);
        CHECK_EQ(valueOf(out, kEvAbs, kAbsPressure), (kPressureMax + 1) / 2);
        CHECK_EQ(valueOf(out, kEvKey, kBtnTouch), -999);

        out = events(st, step(Phase::Up), 110, 200);
        CHECK_EQ(valueOf(out, kEvKey, kBtnTouch), 0);
        CHECK_EQ(valueOf(out, kEvAbs, kAbsPressure), 0);
        CHECK(!st.touch);
        CHECK_EQ(st.tool, kBtnToolPen); // still above the screen

        out = events(st, step(Phase::Leave), 110, 200);
        CHECK_EQ(valueOf(out, kEvKey, kBtnToolPen), 0);
        CHECK_EQ(st.tool, uint16_t(0));
        CHECK(endsWithSyn(out));
    }

    // A leave straight from contact lets go of everything.
    {
        State st;
        InputEvent down = step(Phase::Down);
        down.penButtons = 0x03;
        events(st, down, 0, 0);
        CHECK(st.stylus && st.stylus2 && st.touch);
        auto out = events(st, step(Phase::Leave), 0, 0);
        CHECK_EQ(valueOf(out, kEvKey, kBtnTouch), 0);
        CHECK_EQ(valueOf(out, kEvKey, kBtnToolPen), 0);
        CHECK_EQ(valueOf(out, kEvKey, kBtnStylus), 0);
        CHECK_EQ(valueOf(out, kEvKey, kBtnStylus2), 0);
        CHECK(!st.touch && !st.stylus && !st.stylus2 && st.tool == 0);
    }

    // The eraser end: the rubber tool, the pen's leaving first.
    {
        State st;
        events(st, step(Phase::Hover), 0, 0);
        auto out = events(st, step(Phase::Down, 0.5f, InputEvent::PenTool::Eraser), 0, 0);
        CHECK_EQ(valueOf(out, kEvKey, kBtnToolPen), 0);
        CHECK_EQ(valueOf(out, kEvKey, kBtnToolRubber), 1);
        CHECK_EQ(valueOf(out, kEvKey, kBtnTouch), 1);
        // The pen tool goes before the rubber comes.
        size_t penOff = 0, rubberOn = 0;
        for (size_t i = 0; i < out.size(); ++i) {
            if (out[i].code == kBtnToolPen && out[i].value == 0) penOff = i;
            if (out[i].code == kBtnToolRubber && out[i].value == 1) rubberOn = i;
        }
        CHECK(penOff < rubberOn);
    }

    // Barrel buttons: each edge once.
    {
        State st;
        InputEvent e = step(Phase::Move);
        e.penButtons = 0x01;
        auto out = events(st, e, 0, 0);
        CHECK_EQ(valueOf(out, kEvKey, kBtnStylus), 1);
        out = events(st, e, 0, 0);
        CHECK_EQ(valueOf(out, kEvKey, kBtnStylus), -999);
        e.penButtons = 0x02;
        out = events(st, e, 0, 0);
        CHECK_EQ(valueOf(out, kEvKey, kBtnStylus), 0);
        CHECK_EQ(valueOf(out, kEvKey, kBtnStylus2), 1);
    }

    // Tilt along each axis, in degrees; upright when unknown.
    {
        State st;
        InputEvent e = step(Phase::Move);
        auto out = events(st, e, 0, 0);
        CHECK_EQ(valueOf(out, kEvAbs, kAbsTiltX), 0);
        CHECK_EQ(valueOf(out, kEvAbs, kAbsTiltY), 0);
        e.penTilt = 30;
        e.penRotation = 0; // leaning towards the viewer
        out = events(st, e, 0, 0);
        CHECK_EQ(valueOf(out, kEvAbs, kAbsTiltX), 0);
        CHECK_EQ(valueOf(out, kEvAbs, kAbsTiltY), 30);
    }

    // Held inside the device's range, whatever it is given.
    {
        State st;
        auto out = events(st, step(Phase::Move, 7.0f), -5, kPosMax + 10);
        CHECK_EQ(valueOf(out, kEvAbs, kAbsX), 0);
        CHECK_EQ(valueOf(out, kEvAbs, kAbsY), kPosMax);
        CHECK_EQ(valueOf(out, kEvAbs, kAbsPressure), kPressureMax);
    }

    // Through PenTrack, a stop lifts it on the device too.
    {
        State st;
        PenTrack track;
        for (const InputEvent& s : track.apply(step(Phase::Down), true))
            events(st, s, 0, 0);
        CHECK(st.touch);
        for (const InputEvent& s : track.release())
            events(st, s, 0, 0);
        CHECK(!st.touch);
        CHECK_EQ(st.tool, uint16_t(0));
    }
}
