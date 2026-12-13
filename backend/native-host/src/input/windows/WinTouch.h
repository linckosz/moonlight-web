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

// A touch screen of our own on Windows (issue #70, on the native host): a
// synthetic pointer device (CreateSyntheticPointerDevice, PT_TOUCH, ten
// contacts), which Windows 10 1809 and later treat as a touch screen. The
// viewer's fingers reach the host as fingers: its own gestures, and the
// applications that read touch, get them as they would from a screen.
//
// The device and its repeat are the pen's (WinSyntheticPointer.h). What is
// the touch screen's own: every frame holds every contact on the screen, as
// Windows wants a touch screen's frames, and the gate is read for each.

#include "../TouchTrack.h"
#include "WinSyntheticPointer.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace mw::native::input {

/// The fields of POINTER_TYPE_INFO for a finger, spelled out for the reason
/// WinPenFrame gives: the SDK declares that struct only for Windows 10 1809
/// and later. POINTER_TOUCH_INFO itself is Windows 8's.
struct WinTouchContact
{
    DWORD type = 2; // PT_TOUCH
    union
    {
        POINTER_TOUCH_INFO touch;
        POINTER_PEN_INFO pen;
    };
    WinTouchContact()
        : touch{}
    {}
};

#if defined(NTDDI_VERSION) && defined(NTDDI_WIN10_RS5) && NTDDI_VERSION >= NTDDI_WIN10_RS5
static_assert(sizeof(WinTouchContact) == sizeof(POINTER_TYPE_INFO) &&
                  offsetof(WinTouchContact, touch) == offsetof(POINTER_TYPE_INFO, touchInfo),
              "WinTouchContact must be laid out as POINTER_TYPE_INFO");
#endif

/// One frame as Windows takes it: every contact on the screen.
struct WinTouchFrame
{
    UINT32 count = 0;
    std::array<WinTouchContact, InputEvent::kTouchContacts> contacts{};
};

inline const void* syntheticFrames(const WinTouchFrame& frame)
{
    return frame.contacts.data();
}
inline UINT32 syntheticCount(const WinTouchFrame& frame)
{
    return frame.count;
}

/// @p frame as Windows takes it, on the display whose rectangle in
/// virtual-desktop pixels is (@p left, @p top, @p right, @p bottom): the
/// flags for each edge, the pressure in 0..1024 when known. Pure, so the
/// tests read it.
WinTouchFrame winTouchFrame(const TouchFrame& frame, int left, int top, int right, int bottom);

/// The flags a contact keeps when its frame is sent again: the down once
/// only, the contact for as long as it lasts.
inline POINTER_FLAGS winTouchRepeatFlags(POINTER_FLAGS flags)
{
    return flags & ~(POINTER_FLAG_DOWN | POINTER_FLAG_UP);
}

/// The frame that cancels every contact of @p last where it was. Pure.
WinTouchFrame winTouchCancelFrame(const WinTouchFrame& last);

/// What keeps the fingers alive between the page's events, without a
/// device, so the tests read it.
///
/// Windows cancels a synthetic contact that is not updated for a while, and a
/// finger held still sends nothing: a press-and-hold would end under a finger
/// that never left the screen. So the last frame is sent again every 50 ms
/// while a contact is down, the lifted ones left out. And since nothing else
/// comes from the page meanwhile, the gate is read again here, every 250 ms
/// at most, for each contact: a window the viewer may not reach that opens
/// under a finger held still cancels every contact, and nothing follows.
class WinTouchRepeat
{
public:
    using Frame = WinTouchFrame;
    using Clock = std::chrono::steady_clock;
    /// Whether a contact at desktop pixel (x, y) may go on being injected.
    using GateCheck = std::function<bool(int x, int y)>;

    static constexpr std::chrono::milliseconds kRepeat{50};
    static constexpr std::chrono::milliseconds kGateEvery{250};

    /// A frame the page's events made was just sent.
    void sent(const WinTouchFrame& frame, Clock::time_point now);

    /// What to send at @p now: nothing when none is due, the last frame
    /// again, or — the gate closed for any contact — the cancel of them all,
    /// after which nothing more until the next sent(). @p gateClosedLift is
    /// set when it cancelled.
    std::vector<WinTouchFrame> tick(Clock::time_point now, const GateCheck& gate,
                                    bool& gateClosedLift);

    /// How long from @p now until tick() may have something to send; max()
    /// when no contact is down.
    std::chrono::milliseconds wait(Clock::time_point now) const;

    bool repeating() const { return m_Repeating; }
    /// Nothing more to repeat (a refused frame, a stop).
    void halt() { m_Repeating = false; }

    /// The contacts the repeat would send again: never more than ten,
    /// whatever came before.
    UINT32 held() const { return m_Last.count; }

private:
    WinTouchFrame m_Last;
    bool m_Repeating = false;
    Clock::time_point m_SentAt;
    Clock::time_point m_GateAt;
};

/// The device, ten contacts, and the repeat that keeps them alive
/// (WinTouchRepeat), as WinSyntheticDevice runs them. close() cancels
/// nothing: cancel the contacts first. takeGateLift() says the repeat
/// cancelled them at a closed gate, and the sink's TouchTrack is then told.
class WinTouch : public WinSyntheticDevice<WinTouchRepeat>
{
public:
    /// Look the functions up and make the device. False with @p why when
    /// Windows has no synthetic touch screen (before 1809) or refused one;
    /// nothing is left behind then. As WinPen::open otherwise.
    bool open(bool ownRepeat, WinTouchRepeat::GateCheck gate, std::string& why)
    {
        return openDevice(PT_TOUCH, InputEvent::kTouchContacts, "touch screen", ownRepeat,
                          std::move(gate), why);
    }
};

} // namespace mw::native::input
