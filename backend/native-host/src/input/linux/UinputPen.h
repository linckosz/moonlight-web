/*
 * MoonlightWeb — native capture & encoding engine.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program. If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

// The host's pen on Linux (issue #50, on the native host): a third uinput
// device, "MoonlightWeb Pen", beside the keyboard and the absolute pointer —
// a pen tablet as libinput knows it, with its pressure, its tilt along each
// axis, its tip and eraser ends and its two barrel buttons.
//
// Not a screen tablet (no INPUT_PROP_DIRECT): GNOME and KDE would tie one of
// those to a single monitor of their choosing. Like the absolute pointer, its
// range covers the whole desktop, and the position is aimed at the captured
// display inside it.
//
// What a pen event becomes is plain arithmetic over evdev's codes, kept here
// so the tests read it; the codes are spelled out rather than included, so
// those tests run on every platform. UinputInput checks them against
// <linux/input-event-codes.h>.

#include "../PenTrack.h"
#include "mw/native/InputEvent.h"

#include <cstdint>
#include <vector>

namespace mw::native::input::uinputpen {

// evdev's codes, as <linux/input-event-codes.h> has them.
constexpr uint16_t kEvSyn = 0x00;
constexpr uint16_t kEvKey = 0x01;
constexpr uint16_t kEvAbs = 0x03;
constexpr uint16_t kSynReport = 0;
constexpr uint16_t kAbsX = 0x00;
constexpr uint16_t kAbsY = 0x01;
constexpr uint16_t kAbsPressure = 0x18;
constexpr uint16_t kAbsTiltX = 0x1a;
constexpr uint16_t kAbsTiltY = 0x1b;
constexpr uint16_t kBtnToolPen = 0x140;
constexpr uint16_t kBtnToolRubber = 0x141;
constexpr uint16_t kBtnTouch = 0x14a;
constexpr uint16_t kBtnStylus = 0x14b;
constexpr uint16_t kBtnStylus2 = 0x14c;

/// The device's ranges. Position like the absolute pointer's; pressure in
/// 4096 steps, as most tablets; tilt in whole degrees, which at a resolution
/// of 57 units per radian is what libinput reads back as degrees.
constexpr int32_t kPosMax = 32767;
constexpr int32_t kPressureMax = 4095;
constexpr int32_t kTiltMin = -90;
constexpr int32_t kTiltMax = 90;
constexpr int32_t kTiltResolution = 57;

struct Event
{
    uint16_t type;
    uint16_t code;
    int32_t value;
};

/// What the device last said, so each event sends only what changed — a
/// tool or a button reported twice is harmless, one never released is not.
struct State
{
    uint16_t tool = 0; ///< kBtnToolPen, kBtnToolRubber, or 0 out of range
    bool touch = false;
    bool stylus = false;
    bool stylus2 = false;
};

/// The events for one pen event PenTrack let through, at (@p absX, @p absY)
/// in the device's range, ending with SYN_REPORT; @p state follows them.
inline std::vector<Event> events(State& state, const InputEvent& step, int32_t absX, int32_t absY)
{
    using Phase = InputEvent::PenPhase;
    std::vector<Event> out;
    const bool inRange = step.penPhase != Phase::Leave;
    const bool touching = step.penPhase == Phase::Down || step.penPhase == Phase::Move;
    const uint16_t tool =
        !inRange ? 0 : (step.penTool == InputEvent::PenTool::Eraser ? kBtnToolRubber : kBtnToolPen);

    // A change of end first: the old tool leaves before the new one comes,
    // never both in range at once.
    if (state.touch && (!touching || tool != state.tool)) {
        out.push_back({kEvKey, kBtnTouch, 0});
        state.touch = false;
    }
    if (state.tool != 0 && tool != state.tool) {
        out.push_back({kEvAbs, kAbsPressure, 0});
        out.push_back({kEvKey, state.tool, 0});
        state.tool = 0;
    }

    if (inRange) {
        const auto clampPos = [](int32_t v) { return v < 0 ? 0 : (v > kPosMax ? kPosMax : v); };
        out.push_back({kEvAbs, kAbsX, clampPos(absX)});
        out.push_back({kEvAbs, kAbsY, clampPos(absY)});
        int32_t pressure = 0;
        if (touching) {
            const float p = step.penPressure;
            const double scaled = (p > 0.0f && p <= 1.0f ? p : (p > 1.0f ? 1.0 : 0.0)) *
                                  static_cast<double>(kPressureMax);
            pressure = static_cast<int32_t>(scaled + 0.5);
        }
        out.push_back({kEvAbs, kAbsPressure, pressure});
        const PenAxisTilt tilt = penAxisTilt(step.penTilt, step.penRotation);
        out.push_back({kEvAbs, kAbsTiltX, tilt.x});
        out.push_back({kEvAbs, kAbsTiltY, tilt.y});
        if (state.tool != tool) {
            out.push_back({kEvKey, tool, 1});
            state.tool = tool;
        }
    }

    // Barrel buttons only while in range; out of it they go up.
    const bool stylus = inRange && (step.penButtons & 0x01) != 0;
    const bool stylus2 = inRange && (step.penButtons & 0x02) != 0;
    if (stylus != state.stylus) {
        out.push_back({kEvKey, kBtnStylus, stylus ? 1 : 0});
        state.stylus = stylus;
    }
    if (stylus2 != state.stylus2) {
        out.push_back({kEvKey, kBtnStylus2, stylus2 ? 1 : 0});
        state.stylus2 = stylus2;
    }

    if (touching && !state.touch) {
        out.push_back({kEvKey, kBtnTouch, 1});
        state.touch = true;
    }
    out.push_back({kEvSyn, kSynReport, 0});
    return out;
}

} // namespace mw::native::input::uinputpen
