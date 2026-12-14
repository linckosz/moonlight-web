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

#include <atomic>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

/// What became of the page's touch on one native stream, in counts only: the
/// inputcaps the page was sent, the page's touch messages and their fate, the
/// events handed to the host. Written once, at the stream's end, by line().
class NativeTouchTally
{
public:
    void caps(bool touch) const { (touch ? m_CapsOn : m_CapsOff).fetch_add(1, kOrder); }
    void dropped(bool unreadable) { (unreadable ? m_Unreadable : m_NoTouch).fetch_add(1, kOrder); }
    void passed() { m_Passed.fetch_add(1, kOrder); }

    /// Whether the stream had anything to do with touch: the host could make a
    /// touch screen (@p hostTakesTouch), the page was told it could send touch,
    /// or the page sent some all the same.
    bool involved(bool hostTakesTouch) const
    {
        return hostTakesTouch || m_CapsOn.load(kOrder) || messages() > 0;
    }

    /// The end-of-stream line: integers and fixed words, nothing else.
    std::string line(uint64_t toHost) const
    {
        return "touch: inputcaps with touch " + std::to_string(m_CapsOn.load(kOrder)) +
               "; inputcaps without touch " + std::to_string(m_CapsOff.load(kOrder)) +
               "; page touch messages " + std::to_string(messages()) +
               "; dropped as the host takes no touch " + std::to_string(m_NoTouch.load(kOrder)) +
               "; unreadable " + std::to_string(m_Unreadable.load(kOrder)) +
               "; events to the host " + std::to_string(toHost);
    }

    /// For the next stream of the same engine.
    void reset()
    {
        for (std::atomic<uint64_t>* c :
             {&m_CapsOn, &m_CapsOff, &m_NoTouch, &m_Unreadable, &m_Passed})
            c->store(0, kOrder);
    }

private:
    static constexpr std::memory_order kOrder = std::memory_order_relaxed;

    uint64_t messages() const
    {
        return m_NoTouch.load(kOrder) + m_Unreadable.load(kOrder) + m_Passed.load(kOrder);
    }

    // inputcaps is built from a const engine: counted all the same.
    mutable std::atomic<uint64_t> m_CapsOn{0};
    mutable std::atomic<uint64_t> m_CapsOff{0};
    std::atomic<uint64_t> m_NoTouch{0};
    std::atomic<uint64_t> m_Unreadable{0};
    std::atomic<uint64_t> m_Passed{0};
};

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

    /// How many events went to the session since the last call, cancels
    /// included; the count starts again from zero.
    uint64_t takeSent()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        const uint64_t sent = m_Sent;
        m_Sent = 0;
        return sent;
    }

private:
    void sendLocked(const std::vector<TouchEvent>& events)
    {
        if (events.empty() || !m_Send) return;
        m_Send(nativeTouchEvent(events));
        ++m_Sent;
    }

    std::mutex m_Mutex;
    TouchHostState m_State;
    bool m_Open = false;
    uint64_t m_Sent = 0;
    Send m_Send;
    Note m_Note;
};
