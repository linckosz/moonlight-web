/*
 * MoonlightWeb — a web client for Moonlight game streaming.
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

// The page's fingers on their way to the native host (issue #70): the
// engine's record of the contacts (TouchHostState, as on the GameStream path)
// and the one InputEvent each page message becomes, which the sink turns into
// one frame. Free of Qt and of the session, so the tests reach it.

#include "TouchInput.h"

#include "mw/native/InputEvent.h"

#include <functional>
#include <mutex>
#include <utility>
#include <vector>

/// One event for the contacts @p events: the whole page message. At most ten,
/// the rest left out; TouchHostState never gives more for one message. The
/// values are the wire's own, already bounded by InputMsg::readTouch; the
/// sink checks them again (TouchTrack).
inline mw::native::InputEvent nativeTouchEvent(const std::vector<TouchEvent>& events)
{
    using mw::native::InputEvent;
    InputEvent out;
    out.type = InputEvent::Type::Touch;
    for (const TouchEvent& e : events) {
        if (out.touchCount >= InputEvent::kTouchContacts) break;
        InputEvent::TouchPoint& p = out.touches[out.touchCount++];
        switch (e.eventType) {
        case Touch::kDown: p.phase = InputEvent::TouchPhase::Down; break;
        case Touch::kUp: p.phase = InputEvent::TouchPhase::Up; break;
        case Touch::kCancel: p.phase = InputEvent::TouchPhase::Cancel; break;
        default: p.phase = InputEvent::TouchPhase::Move; break;
        }
        p.id = e.pointerId;
        p.x = e.x;
        p.y = e.y;
        p.pressure = e.pressure;
    }
    return out;
}

static_assert(mw::native::InputEvent::kTouchContacts == Touch::kMaxContacts,
              "the native touch screen drifted from the touch message");

/// What the engine sends the session for the page's fingers, under one lock:
/// a message, the watchdog's cancel, and the session's start and stop. The
/// watchdog hears whether a contact is down under that same lock, so a cancel
/// can never fall between a contact and its record.
class NativeTouchForward
{
public:
    /// Hands one event to the session.
    using Send = std::function<void(const mw::native::InputEvent&)>;
    /// Tells the watchdog whether a contact is down.
    using Note = std::function<void(bool anyDown)>;

    NativeTouchForward(Send send, Note note)
        : m_Send(std::move(send))
        , m_Note(std::move(note))
    {}

    /// The session takes input from now on.
    void open()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Open = true;
    }

    /// The session is stopping: every contact down cancelled while it still
    /// takes them, and nothing more goes until open().
    void close()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Open) sendLocked(m_State.cancelAll());
        m_Open = false;
        if (m_Note) m_Note(false);
    }

    /// One page message: what TouchHostState lets through, as one event.
    /// Nothing while closed.
    void message(const TouchMessage& message)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (!m_Open) return;
        std::vector<TouchEvent> out;
        const int count = message.count < 0                     ? 0
                          : message.count > Touch::kMaxContacts ? Touch::kMaxContacts
                                                                : message.count;
        for (int i = 0; i < count; ++i)
            for (const TouchEvent& e : m_State.apply(message.points[static_cast<size_t>(i)]))
                out.push_back(e);
        sendLocked(out);
        if (m_Note) m_Note(m_State.anyDown());
    }

    /// The watchdog's cancel: every contact down. Nothing while closed.
    void cancelAll()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (!m_Open) return;
        sendLocked(m_State.cancelAll());
    }

private:
    void sendLocked(const std::vector<TouchEvent>& events)
    {
        if (events.empty() || !m_Send) return;
        m_Send(nativeTouchEvent(events));
    }

    std::mutex m_Mutex;
    TouchHostState m_State;
    bool m_Open = false;
    Send m_Send;
    Note m_Note;
};
