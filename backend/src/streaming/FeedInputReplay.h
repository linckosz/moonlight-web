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

#include "InputPolicy.h"
#include "PenInput.h"
#include "mw/native/FeedInput.h"

#include <QString>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>

/// The inputs of a shared feed's subscribers, played into the one session the
/// feed holds on a remote host (a Sunshine feed: the host is not this machine,
/// so a subscriber's own worker cannot press anything on it).
///
/// Each input comes with the rights the server gave its subscriber, and is
/// checked against them once more here (the input policy, by message type)
/// before it reaches the host: the pipe already refused what the rights do not
/// allow, and this does not rely on it.
///
/// What a subscriber holds down — keys, mouse buttons, the pen — is kept per
/// subscriber. A key two subscribers hold stays down until both let go of it,
/// and a subscriber that goes, or whose rights go down, lets go of what it
/// alone held. The pen is one pen on the host: while one subscriber's is down,
/// another's pen moves are dropped.
///
/// Gamepads: the feed numbers them on the host (0 to 15, first free), from a
/// table of (subscriber, its own index) that it alone keeps. A subscriber's
/// index is only a key in its own rows of that table: it never names a host
/// number, so it can only ever move its own pads. At most four pads a
/// subscriber, sixteen in all. The mask the host gets is the feed's (every pad
/// in the table), never a page's.
///
/// Thread-safe: the pipe's thread plays inputs while the feed's thread ends it.
class FeedInputReplay
{
public:
    /// What playing an input means on the host's wire (MoonlightShim's calls).
    class Sink
    {
    public:
        virtual ~Sink() = default;
        virtual void key(short keyCode, bool down, char modifiers, char flags, bool hold) = 0;
        virtual void mouseMove(short dx, short dy) = 0;
        virtual void mousePosition(short x, short y, short refW, short refH) = 0;
        virtual void mouseButton(bool down, int button, bool hold) = 0;
        virtual void scroll(short amount) = 0;
        virtual void hscroll(short amount) = 0;
        virtual void text(const QString& text) = 0;
        virtual void pen(const PenEvent& event) = 0;
        virtual void lockKeys(bool numLock, bool capsLock, bool scrollLock) = 0;
        /// A pad, by its host number, and the mask of every pad on the host.
        virtual void padArrival(int number, uint16_t mask, uint8_t type, bool rumble) = 0;
        virtual void padState(int number, uint16_t mask, uint32_t buttons, uint8_t leftTrigger,
                              uint8_t rightTrigger, int16_t leftStickX, int16_t leftStickY,
                              int16_t rightStickX, int16_t rightStickY) = 0;
        /// @p mask no longer has @p number.
        virtual void padRemoval(int number, uint16_t mask) = 0;
    };

    /// Host numbers a pad may have (the wire's sixteen).
    static constexpr int kHostPads = 16;

    /// How long a subscriber that holds something may go without a sign of
    /// life (an input, or `alive`) before the feed lets go of it all: a
    /// subscriber whose worker froze with its pipe still open. The same as a
    /// worker's own watchdog for what is held on purpose.
    static constexpr int64_t kStaleHoldMs = 3000;

    explicit FeedInputReplay(Sink& sink);

    /// The input policy a subscriber's rights stand for; @p plainHttp, a TV on
    /// plain HTTP, narrows it to InputMsg::allowedPlainHttp.
    static InputMsg::Policy policyFor(mw::native::feed::Rights rights, bool plainHttp);
    /// The message type an input record is, as the input policy names it.
    static QString policyType(const mw::native::feed::InputRecord& input);

    /// One input of subscriber @p id, whose rights are @p rights and who is a
    /// TV on plain HTTP when @p plainHttp. It is also a sign of life.
    void input(int id, mw::native::feed::Rights rights, bool plainHttp,
               const mw::native::feed::InputRecord& input);
    /// Subscriber @p id says it is still there. It only puts off the letting
    /// go of what it already holds: it presses nothing, and lets it hold
    /// nothing new.
    void alive(int id);
    /// Let go of everything held by each subscriber that holds something and
    /// has given no sign of life for kStaleHoldMs. How many were let go of.
    int sweep();
    /// The clock sweep() and the signs of life are read on, in ms (tests).
    void setClock(std::function<int64_t()> nowMs);
    /// Let go of what subscriber @p id alone holds; with @p includeHold false,
    /// what it holds as held on purpose (a movement key in gaming mode, the
    /// pen) stays down.
    void release(int id, bool includeHold);
    /// Subscriber @p id has gone: everything it held is let go of, and its
    /// pads are taken off the host.
    void leave(int id);
    /// The rights of subscriber @p id went down to @p rights: what it held is
    /// let go of, and its pads are taken off the host unless @p rights still
    /// allow pads.
    void lowered(int id, mw::native::feed::Rights rights);
    /// The feed ends: everything anyone holds is let go of, on the host, and
    /// every pad is taken off it.
    void releaseAll();
    /// The session these inputs were held in is gone: forget what was pressed
    /// without a word to the host, so that nothing is pressed again in the
    /// next one. The pads stay in the table, at rest, for announcePads().
    void reset();
    /// A new session is up: every pad in the table is announced to it, at rest.
    void announcePads();

    /// The subscriber and its own index of the pad the host numbers
    /// @p number. False when no pad has that number.
    bool padOwner(int number, int* id, uint8_t* index) const;

    /// Whether subscriber @p id holds anything (keys, buttons, the pen, a pad
    /// off its rest).
    bool holds(int id) const;
    /// Keys and buttons held on the host, by anyone.
    int heldOnHost() const;
    /// Pads on the host, by anyone.
    int padsOnHost() const;

    /// Inputs the policy refused.
    int64_t refused() const { return m_Refused.load(std::memory_order_relaxed); }
    /// Pad records refused: an index out of range or not in the subscriber's
    /// table, a fifth pad, a seventeenth.
    int64_t padsRefused() const { return m_PadsRefused.load(std::memory_order_relaxed); }
    /// Releases of what the subscriber did not hold, and pen moves while
    /// another subscriber's pen was down.
    int64_t stray() const { return m_Stray.load(std::memory_order_relaxed); }
    /// Subscribers let go of for want of a sign of life (sweep).
    int64_t staleReleased() const { return m_StaleReleased.load(std::memory_order_relaxed); }

private:
    bool holdsLocked(int id) const;
    using Holders = std::map<int, bool>; ///< subscriber → held on purpose

    void releaseLocked(int id, bool includeHold);
    void penUpLocked();
    void padInputLocked(int id, const mw::native::feed::InputRecord& r);
    int padNumberLocked(int id, uint8_t index) const;
    uint16_t padMaskLocked() const;
    void padRestLocked(int number);
    void padRemoveLocked(int number);
    void removePadsLocked(int id);

    /// A pad on the host, at its host number.
    struct HostPad
    {
        int id = -1; ///< its subscriber; -1: the number is free
        uint8_t index = 0;
        uint8_t type = 0;
        bool rumble = false;
        bool atRest = true;
    };

    Sink& m_Sink;
    mutable std::mutex m_Mutex;
    std::map<short, Holders> m_Keys;
    std::map<int, Holders> m_Buttons;
    HostPad m_Pads[kHostPads];
    int m_PenOwner = -1;
    PenEvent m_LastPen;
    /// subscriber → its last sign of life, on m_Now
    std::map<int, int64_t> m_LastSeen;
    std::function<int64_t()> m_Now;
    std::atomic<int64_t> m_StaleReleased{0};
    std::atomic<int64_t> m_Refused{0};
    std::atomic<int64_t> m_PadsRefused{0};
    std::atomic<int64_t> m_Stray{0};
};
