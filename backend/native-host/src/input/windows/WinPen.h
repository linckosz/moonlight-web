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

// A pen of our own on Windows (issue #50, on the native host): a synthetic
// pointer device (CreateSyntheticPointerDevice, PT_PEN), which Windows 10
// 1809 and later treat as a pen. Applications that read Windows Ink — the
// pointer messages, which Edge, Krita in its Windows Ink mode and Photoshop
// use — get its pressure and tilt; one that only reads WinTab gets nothing
// more than before, since WinTab comes with a tablet maker's driver.
//
// No driver and no service: the device belongs to this process and goes with
// it. The three functions are looked up at run time, so an older Windows
// simply has no pen and the page keeps its pen as a finger or the mouse.

#include "mw/native/InputEvent.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mw::native::input {

/// The fields of POINTER_TYPE_INFO for a pen, spelled out: the SDK declares
/// that struct only for an NTDDI of Windows 10 1809 and later, and this file
/// must build against any. POINTER_PEN_INFO itself is Windows 8's.
/// The union is kept whole, touch included: Windows reads a whole
/// POINTER_TYPE_INFO per frame, and the touch half is the larger one.
struct WinPenFrame
{
    DWORD type = 3; // PT_PEN
    union
    {
        POINTER_TOUCH_INFO touch;
        POINTER_PEN_INFO pen;
    };
    WinPenFrame()
        : touch{}
    {
        pen = {};
    }
};

#if defined(NTDDI_VERSION) && defined(NTDDI_WIN10_RS5) && NTDDI_VERSION >= NTDDI_WIN10_RS5
static_assert(sizeof(WinPenFrame) == sizeof(POINTER_TYPE_INFO) &&
                  offsetof(WinPenFrame, pen) == offsetof(POINTER_TYPE_INFO, penInfo),
              "WinPenFrame must be laid out as POINTER_TYPE_INFO");
#endif

/// One pen event as Windows takes it, at desktop pixel (@p x, @p y): the
/// flags for each phase, the eraser, the barrel button, the pressure in
/// 0..1024 and the lean along each axis. @p step is a pen event PenTrack let
/// through. Pure, so the tests read it.
WinPenFrame winPenFrame(const InputEvent& step, int x, int y);

/// The flags a frame keeps when it is sent again: the edges (down, up) once
/// only, the state (in range, in contact) for as long as it lasts.
inline POINTER_FLAGS winPenRepeatFlags(POINTER_FLAGS flags)
{
    return flags & ~(POINTER_FLAG_DOWN | POINTER_FLAG_UP);
}

/// The frames that lift a pen from @p last: an up if it was in contact, then
/// out of range. Pure.
std::vector<WinPenFrame> winPenLiftFrames(const WinPenFrame& last);

/// What keeps the pen alive between the page's events, without a device, so
/// the tests read it.
///
/// Windows cancels a synthetic pointer that is not updated for about a
/// second, and a pen held still sends nothing: a line being drawn would end
/// under a pen that never left the screen. So the last frame is sent again
/// every 50 ms while the pen is in range. And since nothing else comes from
/// the page meanwhile, the gate is read again here, every 250 ms at most, on
/// the point where the pen is: a window the viewer may not reach that opens
/// under a pen held still gets the lift, and nothing after it.
class WinPenRepeat
{
public:
    using Clock = std::chrono::steady_clock;
    /// Whether a pen at desktop pixel (x, y) may go on being injected.
    using GateCheck = std::function<bool(int x, int y)>;

    static constexpr std::chrono::milliseconds kRepeat{50};
    static constexpr std::chrono::milliseconds kGateEvery{250};

    /// A frame the page's events made was just sent.
    void sent(const WinPenFrame& frame, Clock::time_point now);

    /// What to send at @p now: nothing when none is due, the last frame
    /// again, or — the gate closed — the lift, after which nothing more
    /// until the next sent(). @p gateClosedLift is set when it lifted.
    std::vector<WinPenFrame> tick(Clock::time_point now, const GateCheck& gate,
                                  bool& gateClosedLift);

    /// How long from @p now until tick() may have something to send; max()
    /// when nothing is in range.
    std::chrono::milliseconds wait(Clock::time_point now) const;

    bool repeating() const { return m_Repeating; }
    /// Nothing more to repeat (a refused frame, a stop).
    void halt() { m_Repeating = false; }

private:
    WinPenFrame m_Last;
    bool m_Repeating = false;
    Clock::time_point m_SentAt;
    Clock::time_point m_GateAt;
};

/// The device, and the repeat that keeps it alive (WinPenRepeat): on a
/// thread of this object's own, or, for a SYSTEM worker following the
/// desktop, on its follower thread (repeatIfDue), since a frame goes to the
/// desktop of the thread that sends it.
class WinPen
{
public:
    WinPen() = default;
    ~WinPen();
    WinPen(const WinPen&) = delete;
    WinPen& operator=(const WinPen&) = delete;

    /// Look the functions up and make the device. False with @p why when
    /// Windows has no synthetic pen (before 1809) or refused one; nothing is
    /// left behind then. @p ownRepeat: repeat on a thread of this object's
    /// own, else the caller calls repeatIfDue(). @p gate is read by the
    /// repeat, on its thread: it must be safe there.
    bool open(bool ownRepeat, WinPenRepeat::GateCheck gate, std::string& why);
    /// The repeat stopped and the device destroyed. Lift the pen first: a
    /// device that goes away in contact leaves no stroke open, but the frame
    /// sent before it says where the stroke ended.
    void close();
    bool isOpen() const { return m_Device.load(std::memory_order_acquire) != nullptr; }

    /// Inject one frame the page's events made. False when Windows refused
    /// it (counted).
    bool send(const WinPenFrame& frame);

    /// The repeat, on the caller's thread (a SYSTEM worker's follower).
    /// Returns how long until the next one may be due, for its wait.
    std::chrono::milliseconds repeatIfDue();

    /// Whether the repeat lifted the pen at a closed gate since the last call:
    /// the sink's PenTrack is then told, so the next event starts a stroke.
    bool takeGateLift() { return m_GateLift.exchange(false, std::memory_order_acq_rel); }

    uint64_t refused() const { return m_Refused.load(std::memory_order_relaxed); }

private:
    bool injectLocked(const WinPenFrame& frame);
    /// One tick of the repeat, under m_Mutex.
    void tickLocked();
    void runRepeat();

    using CreateFn = HANDLE(WINAPI*)(DWORD, ULONG, DWORD);
    using InjectFn = BOOL(WINAPI*)(HANDLE, const void*, UINT32);
    using DestroyFn = void(WINAPI*)(HANDLE);
    using DpiFn = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);

    CreateFn m_Create = nullptr;
    InjectFn m_Inject = nullptr;
    DestroyFn m_Destroy = nullptr;
    DpiFn m_SetThreadDpi = nullptr;
    /// Written under m_Mutex, read by isOpen() from any thread.
    std::atomic<HANDLE> m_Device{nullptr};

    std::mutex m_Mutex;
    WinPenRepeat m_Repeat;
    WinPenRepeat::GateCheck m_Gate;
    std::atomic<bool> m_GateLift{false};
    std::atomic<uint64_t> m_Refused{0};

    std::thread m_Thread;
    std::condition_variable m_Wake;
    bool m_Quit = false;
};

} // namespace mw::native::input
