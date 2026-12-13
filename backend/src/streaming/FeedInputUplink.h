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

#include "InputWatchdog.h"
#include "PenInput.h"
#include "mw/native/FeedInput.h"

#include <QString>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>

/// A guest's input, sent up a GameStream host's feed rather than pressed here:
/// that host is not this machine, and the feed's one session on it plays every
/// guest's input (FeedInputReplay).
///
/// Each call becomes one record of the pipe (mw/native/FeedInput.h), as
/// MoonlightShim would have put it on GameStream's wire: keys as virtual-key
/// codes, a character as text on its press, Ctrl+Alt+Del as its three keys.
/// A record the feed would read as malformed — and cut this guest for — is
/// never sent: it is checked here first, dropped and counted.
///
/// Gamepads go up under the page's own number (0 to 3), never with a mask: the
/// feed numbers them on the host. A number past 3 is not sent, counted.
///
/// Thread-safe: the relay's thread sends while the engine's watchdog lets go.
class FeedInputUplink
{
public:
    using SendInput = std::function<void(const mw::native::feed::InputRecord& input)>;
    using SendAlive = std::function<void()>;

    /// How often, at most, `alive` goes up while the guest's page beats.
    static constexpr int64_t kAliveEveryMs = 1000;

    FeedInputUplink(SendInput sendInput, SendAlive sendAlive);

    /// Before the pipe goes away: nothing is sent from then on.
    void detach();

    /// Whether the feed's host takes pen events (its `info`).
    void setPen(bool pen) { m_Pen.store(pen, std::memory_order_relaxed); }
    bool pen() const { return m_Pen.load(std::memory_order_relaxed); }

    void key(short keyCode, bool down, char modifiers, char flags, bool hold);
    /// Text, cut into records of at most feed::kMaxTextBytes on UTF-8
    /// boundaries.
    void text(const QString& text);
    /// A character typed as a key: its text on the press, nothing on the
    /// release (the text event types it outright).
    void keyChar(const QString& ch, bool down);
    void secureAttention();
    void mouseMove(short dx, short dy);
    void mousePosition(short x, short y, short refW, short refH);
    void mouseButton(bool down, int button, bool hold);
    void scroll(short amount);
    void hscroll(short amount);
    void pen(const PenEvent& event);
    void lockKeys(bool numLock, bool capsLock, bool scrollLock);
    /// A gamepad's arrival, state or removal, by the page's number for it.
    void padArrival(int controllerNumber, uint8_t type, bool rumble);
    void padState(int controllerNumber, uint32_t buttons, uint8_t leftTrigger, uint8_t rightTrigger,
                  int16_t leftStickX, int16_t leftStickY, int16_t rightStickX, int16_t rightStickY);
    void padRemoval(int controllerNumber);
    /// The feed came back (a new session on the host, which knows none of
    /// this guest's pads): each pad still plugged in is said again, its
    /// arrival alone — no state, no key. The feed reads it as any arrival,
    /// with this guest's rights as they are now.
    void replayPads();
    /// Let go, on the feed, of what this guest holds: everything, or what it
    /// does not hold on purpose.
    void release(bool includeHold);

    /// The guest's page beat (its heartbeat reached the engine's watchdog).
    /// Sends `alive`, at most once per kAliveEveryMs of @p nowMs.
    void heartbeat(int64_t nowMs);

    /// The engine's watchdog sink: @p local's calls while @p uplink returns
    /// null (this machine is the host), else the feed's. Up the pipe, each
    /// key and button let go of is its release; a release of everything, or
    /// of all but what is held on purpose with the modifiers too, is also
    /// said whole (Release), for the feed to let go of what it holds for this
    /// guest. A short stall's release, which keeps the modifiers, goes key
    /// by key only, as on this machine. A pad put back at rest is its state at
    /// rest. Characters and the pen send nothing of their own: none was sent
    /// up as held.
    static InputWatchdog::Sink routed(InputWatchdog::Sink local,
                                      std::function<FeedInputUplink*()> uplink);

    /// Records not sent because the feed would have read them as malformed.
    int64_t invalid() const { return m_Invalid.load(std::memory_order_relaxed); }
    /// Gamepad events not sent: a number past 3.
    int64_t padsDropped() const { return m_PadsDropped.load(std::memory_order_relaxed); }

private:
    void send(const mw::native::feed::InputRecord& input);
    /// send()'s, with m_Mutex already held.
    void sendLocked(const mw::native::feed::InputRecord& input);
    bool padIndex(int controllerNumber, uint8_t* index);

    /// A pad of this guest's page, plugged in: what its arrival said.
    struct PadSeen
    {
        bool present = false;
        uint8_t type = 0;
        bool rumble = false;
    };

    std::mutex m_Mutex;
    SendInput m_SendInput;      ///< under m_Mutex
    SendAlive m_SendAlive;      ///< under m_Mutex
    int64_t m_LastAliveMs = -1; ///< under m_Mutex
    /// By the page's number; kept with what is sent, under m_Mutex, so a
    /// removal and a replay never cross.
    std::array<PadSeen, mw::native::feed::kMaxPadsPerSubscriber> m_Pads{};
    std::atomic<bool> m_Pen{false};
    std::atomic<int64_t> m_Invalid{0};
    std::atomic<int64_t> m_PadsDropped{0};
};
