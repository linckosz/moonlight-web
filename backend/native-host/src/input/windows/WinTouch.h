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

// A touch screen of our own on Windows (issue #70, on the native host): the
// touch injection of the process (InitializeTouchInjection, InjectTouchInput,
// Windows 8 and later, made for remote desktops), ten contacts. The viewer's
// fingers reach the host as fingers: its own gestures, and the applications
// that read touch, get them as they would from a screen.
//
// Touch injection takes each contact at a pixel of the virtual desktop,
// whichever display that pixel is on.
//
// The repeat is the pen's (WinSyntheticPointer.h). What is the touch
// screen's own: every frame holds every contact on the screen, as Windows
// wants a touch screen's frames; a lift is where its contact last was; and
// the pixel the gate looks at is the pixel injected (touchPixelOnDisplay).

#include "../TouchTrack.h"
#include "WinSyntheticPointer.h"
#include "WinTouchTally.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace mw::native::input {

/// One frame as InjectTouchInput takes it: every contact on the screen.
struct WinTouchFrame
{
    UINT32 count = 0;
    std::array<POINTER_TOUCH_INFO, InputEvent::kTouchContacts> contacts{};
};

/// The contacts @p frame holds; a frame with none is not sent.
inline UINT32 syntheticCount(const WinTouchFrame& frame)
{
    return frame.count;
}

/// The step of a touch frame, for the let-go line (pointerStep): DOWN when
/// a contact comes down in it, else UP when one leaves, else UPDATE.
inline const char* syntheticStep(const WinTouchFrame& frame)
{
    POINTER_FLAGS all = 0;
    for (UINT32 i = 0; i < frame.count && i < frame.contacts.size(); ++i)
        all |= frame.contacts[i].pointerInfo.pointerFlags;
    return pointerStep(all);
}

/// The pixel a finger at (@p fx, @p fy) of the display lands on, the display
/// being (@p left, @p top, @p right, @p bottom) in physical pixels of the
/// virtual desktop, its origin maybe negative: 0 is the first pixel of each
/// axis and 1 the last. The one place a finger is put on the host: the sink's
/// gate looks for the window at this pixel, and this pixel is injected.
/// False when there is none (an empty rectangle, a value not within 0..1):
/// the contact is then dropped, never moved to an edge. Pure.
bool touchPixelOnDisplay(int left, int top, int right, int bottom, float fx, float fy, POINT& out);

/// @p frame as Windows takes it, on that display: each contact at its pixel
/// (touchPixelOnDisplay), the flags for its edge, the pressure in 0..1024
/// when known. False, with @p out empty, when a contact has no pixel: the
/// frame is dropped whole. Pure, so the tests read it.
bool winTouchFrame(const TouchFrame& frame, int left, int top, int right, int bottom,
                   WinTouchFrame& out);

/// The flags a contact keeps when its frame is sent again: the down once
/// only, the contact for as long as it lasts.
inline POINTER_FLAGS winTouchRepeatFlags(POINTER_FLAGS flags)
{
    return flags & ~(POINTER_FLAG_DOWN | POINTER_FLAG_UP);
}

/// The frame that cancels every contact of @p last where it was. Pure.
WinTouchFrame winTouchCancelFrame(const WinTouchFrame& last);

/// The contacts that come down in @p frame. Pure.
inline uint64_t winTouchDowns(const WinTouchFrame& frame)
{
    uint64_t downs = 0;
    for (UINT32 i = 0; i < frame.count && i < frame.contacts.size(); ++i)
        if (frame.contacts[i].pointerInfo.pointerFlags & POINTER_FLAG_DOWN) ++downs;
    return downs;
}

/// What keeps the fingers alive between the page's events, without a
/// device, so the tests read it.
///
/// Windows cancels an injected contact that is not updated for a while, and
/// a finger held still sends nothing: a press-and-hold would end under a
/// finger that never left the screen. So the last frame is sent again every
/// 50 ms while a contact is down, the lifted ones left out. And since nothing
/// else comes from the page meanwhile, the gate is read again here, every
/// 250 ms at most, for each contact: a window the viewer may not reach that
/// opens under a finger held still cancels every contact, and nothing follows.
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
    /// The frame that cancels them, where Windows last had them.
    WinTouchFrame cancelFrame() const { return winTouchCancelFrame(m_Last); }

private:
    WinTouchFrame m_Last;
    bool m_Repeating = false;
    Clock::time_point m_SentAt;
    Clock::time_point m_GateAt;
};

/// The touch screen's way to Windows (WinSyntheticDevice's Api): the touch
/// injection of this process.
///
/// Windows keeps one per process and has no call to undo it. So the first
/// open() in the process initialises it, for ten contacts and Windows' own
/// feedback, and every later open() gets that same answer. close() only
/// stops this object from injecting: cancel the contacts first.
class TouchInjectionApi
{
public:
    /// False with @p why, a fixed line, when this Windows has no touch
    /// injection (before Windows 8) or refused it. @p pointerType,
    /// @p contacts and @p what are WinTouch::open's, always the same.
    bool open(HMODULE user32, DWORD pointerType, ULONG contacts, const char* what,
              std::string& why);
    /// One frame: true when Windows took it.
    bool inject(const WinTouchFrame& frame);
    void close() { m_Open.store(false, std::memory_order_release); }
    bool isOpen() const { return m_Open.load(std::memory_order_acquire); }

private:
    using InjectFn = BOOL(WINAPI*)(UINT32, const POINTER_TOUCH_INFO*);
    InjectFn m_Inject = nullptr;
    std::atomic<bool> m_Open{false};
};

/// The touch injection, ten contacts, and the repeat that keeps them alive
/// (WinTouchRepeat), as WinSyntheticDevice runs them. close() cancels
/// nothing: cancel the contacts first. takeGateLift() says the repeat
/// cancelled them at a closed gate, and the sink's TouchTrack is then told.
class WinTouch : public WinSyntheticDevice<WinTouchRepeat, TouchInjectionApi>
{
public:
    /// Initialise the injection and start the repeat. False with @p why
    /// when Windows has no touch injection or refused it; nothing is left
    /// behind then. As WinPen::open otherwise.
    bool open(bool ownRepeat, WinTouchRepeat::GateCheck gate, std::string& why)
    {
        return openDevice(PT_TOUCH, InputEvent::kTouchContacts, "touch screen", ownRepeat,
                          std::move(gate), why);
    }
};

} // namespace mw::native::input
