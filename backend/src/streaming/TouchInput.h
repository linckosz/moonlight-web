/*
 * MoonlightWeb — browser-based Sunshine/GameStream client.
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

// Fingers as fingers (issue #70): each one a contact of the host's own touch
// screen, for a host that takes them — Sunshine's touch extension (the same
// feature flag as its pen), or the native host where its platform can make a
// touch screen. The page sends a touch only once the relay has said the host
// takes one (inputcaps `touch`, IMediaEngine::supportsTouch()).
//
// Kept free of moonlight-common-c and of Qt so the tests can hold it; the
// values are the touch packet's own, and MoonlightShim.cpp checks them
// against Limelight.h.

#include <array>
#include <cstdint>
#include <vector>

namespace Touch {

// LI_TOUCH_EVENT_*: the events a touch packet carries.
constexpr uint8_t kDown = 0x01;
constexpr uint8_t kUp = 0x02;
constexpr uint8_t kMove = 0x03;
constexpr uint8_t kCancel = 0x04;

constexpr uint16_t kRotationUnknown = 0xFFFF; // LI_ROT_UNKNOWN

/// Contacts a page may hold at once, numbered 0..kMaxContacts-1. A finger
/// beyond that stays on the page, unsent; ten fingers is a whole pair of hands.
constexpr int kMaxContacts = 10;

} // namespace Touch

/// One contact's event, as the touch packet carries it. The position is a
/// fraction of the picture, the pressure one of the screen's range (0..1);
/// a pressure of 0 is unknown, which is what most browsers give.
struct TouchEvent
{
    uint8_t eventType = Touch::kMove;
    uint8_t pointerId = 0;
    float x = 0.0f;
    float y = 0.0f;
    float pressure = 0.0f;
};

/// One page message: an event and the contacts it changed, at most
/// Touch::kMaxContacts of them, each number once. A fixed array: nothing the
/// page sends sizes anything on the server.
struct TouchMessage
{
    uint8_t eventType = Touch::kMove;
    int count = 0;
    std::array<TouchEvent, Touch::kMaxContacts> points{};
};

/// The contacts as the host was told about them.
///
/// The page's own contacts are always whole (down, moves, up or cancel), but
/// the host's can be cut under them: the input watchdog cancels contacts held
/// through a link gone silent, and a change of the guest's rights cancels them
/// too. The page knows nothing of that and goes on with its moves. Unlike the
/// pen, whose stroke resumes, a cancelled contact stays gone until the page
/// lifts that finger: put down again under a finger, it would be a new touch to
/// the application — a tap, maybe — that the viewer never made. A touch
/// cancelled on a real screen never comes back either.
class TouchHostState
{
public:
    /// What to send the host for @p event, one contact's: nothing, or one event.
    /// A down on a contact already down moves it (never two downs in a row); a
    /// move, an up or a cancel for a contact the host does not hold sends
    /// nothing.
    std::vector<TouchEvent> apply(const TouchEvent& event)
    {
        std::vector<TouchEvent> out;
        if (event.pointerId >= Touch::kMaxContacts) return out;
        Slot& slot = m_Slots[event.pointerId];
        switch (event.eventType) {
        case Touch::kDown: {
            TouchEvent e = event;
            e.eventType = slot.state == State::Down ? Touch::kMove : Touch::kDown;
            out.push_back(e);
            slot.state = State::Down;
            slot.last = e;
            break;
        }
        case Touch::kMove:
            if (slot.state != State::Down) break;
            out.push_back(event);
            slot.last = event;
            break;
        case Touch::kUp:
            if (slot.state == State::Down) out.push_back(event);
            slot.state = State::Lifted;
            break;
        case Touch::kCancel:
            if (slot.state == State::Down) {
                // Where the contact last was: a page's cancel carries no place.
                TouchEvent e = slot.last;
                e.eventType = Touch::kCancel;
                out.push_back(e);
            }
            slot.state = State::Lifted;
            break;
        default: break;
        }
        return out;
    }

    /// Cancels every contact the host holds down, each where it last was.
    /// Those contacts stay gone until the page lifts their finger (apply()).
    /// Empty when none is down.
    std::vector<TouchEvent> cancelAll()
    {
        std::vector<TouchEvent> out;
        for (Slot& slot : m_Slots) {
            if (slot.state != State::Down) continue;
            TouchEvent e = slot.last;
            e.eventType = Touch::kCancel;
            out.push_back(e);
            slot.state = State::Cancelled;
        }
        return out;
    }

    /// Whether the host holds any contact down.
    bool anyDown() const
    {
        for (const Slot& slot : m_Slots)
            if (slot.state == State::Down) return true;
        return false;
    }

private:
    enum class State : uint8_t
    {
        Lifted,
        Down,
        Cancelled
    };
    struct Slot
    {
        State state = State::Lifted;
        TouchEvent last;
    };
    std::array<Slot, Touch::kMaxContacts> m_Slots{};
};
