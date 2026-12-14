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

// The host's touch screen on Linux (issue #70, on the native host): a fourth
// uinput device, "MoonlightWeb Touch", beside the keyboard, the absolute
// pointer and the pen — a multi-touch screen as the kernel's type B protocol
// describes one, ten slots, INPUT_PROP_DIRECT.
//
// A direct device is tied by GNOME and KDE to ONE monitor of their choosing,
// which is why the host takes touch only when the captured display is the
// whole desktop (UinputInput::takesTouch): the device's range then covers
// exactly what the viewer sees, and a fraction of the display is a fraction
// of the device.
//
// What a touch frame becomes is plain arithmetic over evdev's codes, kept here
// so the tests read it; the codes are spelled out rather than included, so
// those tests run on every platform. UinputInput checks them against
// <linux/input-event-codes.h>.

#include "../TouchTrack.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace mw::native::input::uinputtouch {

// evdev's codes, as <linux/input-event-codes.h> has them.
constexpr uint16_t kEvSyn = 0x00;
constexpr uint16_t kEvKey = 0x01;
constexpr uint16_t kEvAbs = 0x03;
constexpr uint16_t kSynReport = 0;
constexpr uint16_t kAbsX = 0x00;
constexpr uint16_t kAbsY = 0x01;
constexpr uint16_t kAbsMtSlot = 0x2f;
constexpr uint16_t kAbsMtPositionX = 0x35;
constexpr uint16_t kAbsMtPositionY = 0x36;
constexpr uint16_t kAbsMtToolType = 0x37;
constexpr uint16_t kAbsMtTrackingId = 0x39;
constexpr uint16_t kAbsMtPressure = 0x3a;
constexpr uint16_t kBtnTouch = 0x14a;
constexpr int32_t kMtToolFinger = 0;
constexpr int32_t kMtToolPalm = 2;

/// The device's ranges. Position like the absolute pointer's; pressure in 256
/// steps. Tracking ids count up and wrap below the kernel's 16 bits.
constexpr int32_t kPosMax = 32767;
constexpr int32_t kPressureMax = 255;
constexpr int32_t kTrackingIdMax = 0xFFFF;
constexpr int32_t kSlots = static_cast<int32_t>(InputEvent::kTouchContacts);

struct Event
{
    uint16_t type;
    uint16_t code;
    int32_t value;
};

/// What the device holds, so a frame says only what it must: the tracking id
/// on each slot (-1 when the slot is free) and the next one to hand out.
struct State
{
    std::array<int32_t, InputEvent::kTouchContacts> tracking{-1, -1, -1, -1, -1,
                                                             -1, -1, -1, -1, -1};
    int32_t nextId = 0;
    bool touch = false;

    bool anyDown() const
    {
        for (int32_t t : tracking)
            if (t >= 0) return true;
        return false;
    }
};

/// A fraction of the display (0..1, which TouchTrack has checked) on the
/// device's range.
inline int32_t position(float fraction)
{
    const double v = std::isfinite(fraction) ? static_cast<double>(fraction) : 0.0;
    const long scaled = std::lround(v * kPosMax);
    return static_cast<int32_t>(scaled < 0 ? 0 : (scaled > kPosMax ? kPosMax : scaled));
}

/// The browser says 0 when it knows no pressure, the case of most fingers:
/// the device then reports a full press, as a screen without pressure does.
inline int32_t pressure(float p)
{
    if (!std::isfinite(p) || p <= 0.0f) return kPressureMax;
    const long scaled = std::lround(static_cast<double>(p) * kPressureMax);
    return static_cast<int32_t>(scaled < 1 ? 1 : (scaled > kPressureMax ? kPressureMax : scaled));
}

/// The events for one frame TouchTrack made, each ending report with
/// SYN_REPORT; @p state follows them.
///
/// A contact that goes down takes a new tracking id on its slot; one that
/// lifts frees the slot (-1). evdev has no cancel: a cancelled contact is
/// first marked a palm, in a report of its own, and only freed in the next,
/// so that a compositor that honours MT_TOOL_PALM need not take it for a tap.
///
/// The single-touch axes and BTN_TOUCH follow, as the kernel's own pointer
/// emulation does: the lowest slot still down, and whether any is.
inline std::vector<Event> events(State& state, const TouchFrame& frame)
{
    using Edge = TouchContact::Edge;
    std::vector<Event> out;
    if (frame.empty()) return out;

    const auto pointerEmulation = [&state, &out](const TouchFrame& f) {
        for (uint8_t i = 0; i < f.count; ++i) {
            const TouchContact& c = f.contacts[i];
            if (c.id >= InputEvent::kTouchContacts || state.tracking[c.id] < 0) continue;
            if (c.edge != Edge::Down && c.edge != Edge::Move) continue;
            out.push_back({kEvAbs, kAbsX, position(c.x)});
            out.push_back({kEvAbs, kAbsY, position(c.y)});
            break;
        }
        const bool down = state.anyDown();
        if (down != state.touch) {
            out.push_back({kEvKey, kBtnTouch, down ? 1 : 0});
            state.touch = down;
        }
        out.push_back({kEvSyn, kSynReport, 0});
    };

    bool cancelled = false;
    for (uint8_t i = 0; i < frame.count; ++i) {
        const TouchContact& c = frame.contacts[i];
        if (c.id >= InputEvent::kTouchContacts) continue;
        int32_t& tracking = state.tracking[c.id];
        switch (c.edge) {
        case Edge::Down:
            out.push_back({kEvAbs, kAbsMtSlot, c.id});
            if (tracking < 0) {
                tracking = state.nextId;
                state.nextId = state.nextId >= kTrackingIdMax ? 0 : state.nextId + 1;
                out.push_back({kEvAbs, kAbsMtTrackingId, tracking});
                out.push_back({kEvAbs, kAbsMtToolType, kMtToolFinger});
            }
            out.push_back({kEvAbs, kAbsMtPositionX, position(c.x)});
            out.push_back({kEvAbs, kAbsMtPositionY, position(c.y)});
            out.push_back({kEvAbs, kAbsMtPressure, pressure(c.pressure)});
            break;
        case Edge::Move:
            if (tracking < 0) break; // never went down here: nothing to move
            out.push_back({kEvAbs, kAbsMtSlot, c.id});
            out.push_back({kEvAbs, kAbsMtPositionX, position(c.x)});
            out.push_back({kEvAbs, kAbsMtPositionY, position(c.y)});
            out.push_back({kEvAbs, kAbsMtPressure, pressure(c.pressure)});
            break;
        case Edge::Up:
            if (tracking < 0) break;
            out.push_back({kEvAbs, kAbsMtSlot, c.id});
            out.push_back({kEvAbs, kAbsMtTrackingId, -1});
            tracking = -1;
            break;
        case Edge::Cancel:
            if (tracking < 0) break;
            out.push_back({kEvAbs, kAbsMtSlot, c.id});
            out.push_back({kEvAbs, kAbsMtToolType, kMtToolPalm});
            cancelled = true;
            break;
        }
    }
    if (out.empty()) return out;
    pointerEmulation(frame);

    if (cancelled) {
        // The palms, freed in a report of their own.
        for (uint8_t i = 0; i < frame.count; ++i) {
            const TouchContact& c = frame.contacts[i];
            if (c.edge != Edge::Cancel || c.id >= InputEvent::kTouchContacts) continue;
            int32_t& tracking = state.tracking[c.id];
            if (tracking < 0) continue;
            out.push_back({kEvAbs, kAbsMtSlot, c.id});
            out.push_back({kEvAbs, kAbsMtTrackingId, -1});
            tracking = -1;
        }
        pointerEmulation(frame);
    }
    return out;
}

/// Whether the captured display is the whole desktop, the one layout where a
/// direct device lands where the viewer sees it: the display server counted
/// exactly one screen, and the display's rectangle is the desktop's. Closed
/// whenever anything is unknown — a count of 0, no display or no desktop yet:
/// two screens of one size can look like one to KMS alone.
inline bool oneScreen(int screens, int rectLeft, int rectTop, int rectWidth, int rectHeight,
                      int deskLeft, int deskTop, int deskWidth, int deskHeight)
{
    if (screens != 1) return false;
    if (rectWidth <= 1 || rectHeight <= 1) return false;
    if (deskWidth <= 1 || deskHeight <= 1) return false;
    return rectLeft == deskLeft && rectTop == deskTop && rectWidth == deskWidth &&
           rectHeight == deskHeight;
}

} // namespace mw::native::input::uinputtouch
