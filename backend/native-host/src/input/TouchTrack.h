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

// The fingers as a sink holds them (issue #70, on the native host): what is
// checked before a touch reaches the OS, what cancels it, and the frame every
// platform builds from it. Free of any OS so the tests reach it everywhere.

#include "mw/native/InputEvent.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>

namespace mw::native::input {

/// Whether @p e is a touch event within the wire's ranges: 1 to 10 contacts,
/// each id below 10 and there once only, a known phase, the position and the
/// pressure finite and within 0..1. Anything else is refused whole, never
/// bounded into something the page did not send: the relay has bounded it
/// already (InputMsg::readTouch), so a value out of range here means a caller
/// that skipped that.
inline bool touchEventValid(const InputEvent& e)
{
    using Phase = InputEvent::TouchPhase;
    if (e.type != InputEvent::Type::Touch) return false;
    if (e.touchCount < 1 || e.touchCount > InputEvent::kTouchContacts) return false;
    const auto unit = [](float v) { return std::isfinite(v) && v >= 0.0f && v <= 1.0f; };
    unsigned seen = 0;
    for (uint8_t i = 0; i < e.touchCount; ++i) {
        const InputEvent::TouchPoint& p = e.touches[i];
        switch (p.phase) {
        case Phase::Down:
        case Phase::Move:
        case Phase::Up:
        case Phase::Cancel: break;
        default: return false;
        }
        if (p.id >= InputEvent::kTouchContacts) return false;
        const unsigned bit = 1u << p.id;
        if (seen & bit) return false;
        seen |= bit;
        if (!unit(p.x) || !unit(p.y) || !unit(p.pressure)) return false;
    }
    return true;
}

/// One contact of a frame: where it is and what it does in that frame.
struct TouchContact
{
    enum class Edge : uint8_t
    {
        Down,   ///< touches the screen in this frame
        Move,   ///< still on it, here now
        Up,     ///< left it in this frame, here; not in the next frame
        Cancel, ///< cancelled in this frame, here; not in the next frame
    };
    Edge edge = Edge::Move;
    uint8_t id = 0;
    /// Fractions of the captured display; the platform maps them.
    float x = 0.0f;
    float y = 0.0f;
    /// 0..1; 0 when unknown, and on an up or a cancel.
    float pressure = 0.0f;
};

/// What goes to the OS at once: every contact on the screen, each saying what
/// it does, in the order of their ids. A touch screen's frame is the whole
/// screen, never only what changed.
struct TouchFrame
{
    uint8_t count = 0;
    std::array<TouchContact, InputEvent::kTouchContacts> contacts{};
    bool empty() const { return count == 0; }
};

/// The fingers as the OS was told about them, kept by the sink.
///
/// The engine already hands over whole touches, but the sink has its own
/// reasons to end them: its gate closing (a secure desktop, an elevated
/// window under a finger), a desktop switch, the display changing, its stop().
/// It then cancels every contact, and each stays dead until the page lifts
/// that finger: never resumed, since a contact that comes back under a finger
/// is a new touch to the application, so maybe a tap the viewer never made.
class TouchTrack
{
public:
    /// Whether the contact @p point may go down or move there: read for each
    /// such point, never for a lift.
    using Gate = std::function<bool(const InputEvent::TouchPoint& point)>;

    /// The frame for @p event: empty when the event is not a valid touch
    /// event (counted in rejected()) or changes nothing the OS sees. @p gate
    /// is read for each point that goes down or moves on a live contact,
    /// after the event was found valid; the first one it refuses cancels
    /// every contact, and none of the event's own goes down.
    TouchFrame apply(const InputEvent& event, const Gate& gate)
    {
        using Phase = InputEvent::TouchPhase;
        if (!touchEventValid(event)) {
            ++m_Rejected;
            return {};
        }
        bool open = true;
        if (gate) {
            for (uint8_t i = 0; i < event.touchCount && open; ++i) {
                const InputEvent::TouchPoint& p = event.touches[i];
                const bool goes = p.phase == Phase::Down ||
                                  (p.phase == Phase::Move && m_Slots[p.id].state == State::Down);
                if (goes && !gate(p)) open = false;
            }
        }
        if (!open) {
            TouchFrame out = cancelAll();
            for (uint8_t i = 0; i < event.touchCount; ++i) {
                const InputEvent::TouchPoint& p = event.touches[i];
                Slot& slot = m_Slots[p.id];
                if (p.phase == Phase::Down)
                    slot.state = State::Dead;
                else if (p.phase == Phase::Up || p.phase == Phase::Cancel)
                    slot.state = State::Lifted;
            }
            return out;
        }

        // What each id does in this frame, beyond still being on the screen.
        std::array<bool, InputEvent::kTouchContacts> changed{};
        std::array<bool, InputEvent::kTouchContacts> fresh{};
        std::array<TouchContact::Edge, InputEvent::kTouchContacts> ending{};
        std::array<bool, InputEvent::kTouchContacts> ends{};
        for (uint8_t i = 0; i < event.touchCount; ++i) {
            const InputEvent::TouchPoint& p = event.touches[i];
            Slot& slot = m_Slots[p.id];
            switch (p.phase) {
            case Phase::Down:
                // A second down on a contact already down moves it: never a
                // second touch where the first never left.
                fresh[p.id] = slot.state != State::Down;
                slot.state = State::Down;
                slot.x = p.x;
                slot.y = p.y;
                slot.pressure = p.pressure;
                changed[p.id] = true;
                break;
            case Phase::Move:
                if (slot.state != State::Down) break;
                slot.x = p.x;
                slot.y = p.y;
                slot.pressure = p.pressure;
                changed[p.id] = true;
                break;
            case Phase::Up:
            case Phase::Cancel:
                // Where the contact last was, which the gate saw: the page's
                // own position for the lift was never checked.
                if (slot.state == State::Down) {
                    ends[p.id] = true;
                    ending[p.id] =
                        p.phase == Phase::Up ? TouchContact::Edge::Up : TouchContact::Edge::Cancel;
                    changed[p.id] = true;
                }
                slot.state = State::Lifted;
                break;
            }
        }
        bool any = false;
        for (bool c : changed)
            any = any || c;
        if (!any) return {};

        TouchFrame out;
        for (uint8_t id = 0; id < InputEvent::kTouchContacts; ++id) {
            const Slot& slot = m_Slots[id];
            if (slot.state != State::Down && !ends[id]) continue;
            TouchContact& c = out.contacts[out.count++];
            c.id = id;
            c.x = slot.x;
            c.y = slot.y;
            if (ends[id]) {
                c.edge = ending[id];
                c.pressure = 0.0f;
            } else {
                c.edge = fresh[id] ? TouchContact::Edge::Down : TouchContact::Edge::Move;
                c.pressure = slot.pressure;
            }
        }
        return out;
    }

    /// Cancels every contact on the screen, where it last was; each stays
    /// dead until the page lifts that finger. Empty when none is down, so a
    /// second call does nothing.
    TouchFrame cancelAll()
    {
        TouchFrame out;
        for (uint8_t id = 0; id < InputEvent::kTouchContacts; ++id) {
            Slot& slot = m_Slots[id];
            if (slot.state != State::Down) continue;
            TouchContact& c = out.contacts[out.count++];
            c.edge = TouchContact::Edge::Cancel;
            c.id = id;
            c.x = slot.x;
            c.y = slot.y;
            slot.state = State::Dead;
        }
        return out;
    }

    /// The device cancelled them already (its repeat, at a closed gate): the
    /// state cancelAll() leaves, without its frame.
    void cancelledByDevice()
    {
        for (Slot& slot : m_Slots)
            if (slot.state == State::Down) slot.state = State::Dead;
    }

    bool anyDown() const
    {
        for (const Slot& slot : m_Slots)
            if (slot.state == State::Down) return true;
        return false;
    }

    /// Events refused by touchEventValid(), for the sink's counters: never
    /// their contents, which say where someone's fingers were.
    uint64_t rejected() const { return m_Rejected; }

private:
    enum class State : uint8_t
    {
        Lifted,
        Down,
        /// Cancelled by the sink, the page's finger still on its screen:
        /// nothing until the page lifts it.
        Dead,
    };
    struct Slot
    {
        State state = State::Lifted;
        float x = 0.0f;
        float y = 0.0f;
        float pressure = 0.0f;
    };
    std::array<Slot, InputEvent::kTouchContacts> m_Slots{};
    uint64_t m_Rejected = 0;
};

} // namespace mw::native::input
