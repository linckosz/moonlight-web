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

// What the host's pen (WinPen.h, issue #50) and its touch screen (WinTouch.h,
// issue #70) share: the repeat that keeps a contact alive, and the way each
// reaches Windows, its Api:
//
//  - the pen: a synthetic pointer device (CreateSyntheticPointerDevice,
//    Windows 10 1809 and later), SyntheticPointerApi below;
//  - the touch screen: the touch injection of the process (InjectTouchInput,
//    Windows 8 and later), TouchInjectionApi in WinTouch.h.
//
// No driver and no service: what each makes belongs to this process and goes
// with it. The functions are looked up at run time, so an older Windows
// simply has no such device and the page keeps its pen or its fingers as it
// had them.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace mw::native::input {

/// The calling thread per-monitor aware (v2) while this lives. The frames,
/// and the window a gate looks for under a contact, are in physical pixels
/// of the virtual desktop, as the capture reports the display: a thread that
/// is not per-monitor aware would have Windows scale them once more on a
/// screen above 100 %. Nothing on a Windows without the call (before 1607).
class ScopedPerMonitorDpi
{
    using DpiFn = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);

public:
    ScopedPerMonitorDpi()
    {
        static const DpiFn set = lookup();
        m_Set = set;
        if (m_Set) m_Before = m_Set(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    }
    ~ScopedPerMonitorDpi()
    {
        if (m_Set && m_Before) m_Set(m_Before);
    }
    ScopedPerMonitorDpi(const ScopedPerMonitorDpi&) = delete;
    ScopedPerMonitorDpi& operator=(const ScopedPerMonitorDpi&) = delete;

private:
    static DpiFn lookup()
    {
        HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
        return user32 ? reinterpret_cast<DpiFn>(
                            ::GetProcAddress(user32, "SetThreadDpiAwarenessContext"))
                      : nullptr;
    }

    DpiFn m_Set = nullptr;
    DPI_AWARENESS_CONTEXT m_Before = nullptr;
};

/// The step of a contact with @p flags: DOWN, UP (a cancel too) or UPDATE.
/// What the let-go line names of the first frame Windows refused: the step,
/// never where the contact was.
inline const char* pointerStep(POINTER_FLAGS flags)
{
    if (flags & POINTER_FLAG_DOWN) return "DOWN";
    if (flags & POINTER_FLAG_UP) return "UP";
    return "UPDATE";
}

/// The pen's way to Windows: a synthetic pointer device of its own
/// (CreateSyntheticPointerDevice), destroyed by close(). A frame is what
/// syntheticFrames() and syntheticCount() make of it.
class SyntheticPointerApi
{
public:
    SyntheticPointerApi() = default;
    SyntheticPointerApi(const SyntheticPointerApi&) = delete;
    SyntheticPointerApi& operator=(const SyntheticPointerApi&) = delete;

    /// Look the functions up and make the device: @p pointerType PT_PEN or
    /// PT_TOUCH, @p contacts at once, Windows' own feedback. False with
    /// @p why, which names the device as @p what, when Windows has no
    /// synthetic pointer (before 1809) or refused one; nothing is left
    /// behind then.
    bool open(HMODULE user32, DWORD pointerType, ULONG contacts, const char* what, std::string& why)
    {
        m_Create =
            reinterpret_cast<CreateFn>(::GetProcAddress(user32, "CreateSyntheticPointerDevice"));
        m_Inject =
            reinterpret_cast<InjectFn>(::GetProcAddress(user32, "InjectSyntheticPointerInput"));
        m_Destroy =
            reinterpret_cast<DestroyFn>(::GetProcAddress(user32, "DestroySyntheticPointerDevice"));
        if (!m_Create || !m_Inject || !m_Destroy) {
            m_Create = nullptr;
            m_Inject = nullptr;
            m_Destroy = nullptr;
            why = std::string("this Windows has no synthetic ") + what +
                  " (Windows 10 1809 or later)";
            return false;
        }
        // POINTER_FEEDBACK_DEFAULT: Windows' own feedback for that pointer.
        HANDLE device = m_Create(pointerType, contacts, 1);
        if (!device) {
            why = std::string("Windows refused a synthetic ") + what + " (error " +
                  std::to_string(::GetLastError()) + ")";
            return false;
        }
        m_Device.store(device, std::memory_order_release);
        return true;
    }

    template <class Frame> bool inject(const Frame& frame)
    {
        HANDLE device = m_Device.load(std::memory_order_acquire);
        return device && m_Inject(device, syntheticFrames(frame), syntheticCount(frame)) != FALSE;
    }

    void close()
    {
        HANDLE device = m_Device.exchange(nullptr, std::memory_order_acq_rel);
        if (device && m_Destroy) m_Destroy(device);
    }

    bool isOpen() const { return m_Device.load(std::memory_order_acquire) != nullptr; }

private:
    using CreateFn = HANDLE(WINAPI*)(DWORD, ULONG, DWORD);
    using InjectFn = BOOL(WINAPI*)(HANDLE, const void*, UINT32);
    using DestroyFn = void(WINAPI*)(HANDLE);

    CreateFn m_Create = nullptr;
    InjectFn m_Inject = nullptr;
    DestroyFn m_Destroy = nullptr;
    /// Written under the device's mutex, read by isOpen() from any thread.
    std::atomic<HANDLE> m_Device{nullptr};
};

/// One kind of device, the way it reaches Windows (@p Api), and the repeat
/// that keeps it alive: on a thread of this object's own, or, for a SYSTEM
/// worker following the desktop, on its follower thread (repeatIfDue), since
/// a frame goes to the desktop of the thread that sends it.
///
/// @p Repeat says what is kept alive and how (WinPenRepeat, WinTouchRepeat):
/// its Frame, which syntheticCount() counts and @p Api injects; its
/// GateCheck; and sent(), tick(), wait(), repeating() and halt().
/// @p Api has open(), inject(), close() and isOpen(), as SyntheticPointerApi.
template <class Repeat, class Api = SyntheticPointerApi> class WinSyntheticDevice
{
public:
    using Frame = typename Repeat::Frame;
    using GateCheck = typename Repeat::GateCheck;
    using Clock = typename Repeat::Clock;

    WinSyntheticDevice() = default;
    ~WinSyntheticDevice() { close(); }
    WinSyntheticDevice(const WinSyntheticDevice&) = delete;
    WinSyntheticDevice& operator=(const WinSyntheticDevice&) = delete;

    /// The repeat stopped and the device let go. Lift or cancel what it
    /// holds first: the frame sent before says where the contact ended.
    void close()
    {
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_Quit = true;
            m_Repeat.halt();
        }
        m_Wake.notify_all();
        if (m_Thread.joinable()) m_Thread.join();
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Api.close();
        m_Gate = nullptr;
    }

    bool isOpen() const { return m_Api.isOpen(); }

    /// Inject one frame the page's events made. False when Windows refused
    /// it (counted). A frame with nothing in it is not sent.
    bool send(const Frame& frame)
    {
        if (syntheticCount(frame) == 0) return true;
        bool ok = false;
        bool repeating = false;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            ok = injectLocked(frame);
            m_Repeat.sent(frame, Clock::now());
            if (!ok) m_Repeat.halt();
            repeating = m_Repeat.repeating();
        }
        if (repeating) m_Wake.notify_all();
        return ok;
    }

    /// Cancels what the repeat holds, where Windows last had it, and stops
    /// the repeat: for a frame of the page's that could not be placed. Only
    /// for a @p Repeat that has cancelFrame().
    void cancelHeld()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        const Frame cancel = m_Repeat.cancelFrame();
        m_Repeat.halt();
        if (syntheticCount(cancel) > 0) injectLocked(cancel);
    }

    /// The repeat, on the caller's thread (a SYSTEM worker's follower).
    /// Returns how long until the next one may be due, for its wait.
    std::chrono::milliseconds repeatIfDue()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (!isOpen()) return (std::chrono::milliseconds::max)();
        tickLocked();
        return m_Repeat.wait(Clock::now());
    }

    /// Whether the repeat let go at a closed gate since the last call: the
    /// sink's own record is then told, so the next event starts afresh.
    bool takeGateLift() { return m_GateLift.exchange(false, std::memory_order_acq_rel); }

    uint64_t refused() const { return m_Refused.load(std::memory_order_relaxed); }

    /// The step (pointerStep) of the first frame Windows refused, null when
    /// it refused none; firstRefusedError() is the error it gave then.
    const char* firstRefusedStep() const { return m_FirstStep.load(std::memory_order_acquire); }
    DWORD firstRefusedError() const { return m_FirstError.load(std::memory_order_relaxed); }

    /// For the let-go line: how many frames Windows refused, then the step
    /// and the error of the first one, a number only. Empty when none was.
    std::string refusedNote() const
    {
        const uint64_t count = refused();
        if (count == 0) return {};
        std::string note = ", " + std::to_string(count) + " frame(s) refused by Windows";
        if (const char* step = firstRefusedStep())
            note += std::string(" (the first at ") + step + ", error " +
                    std::to_string(firstRefusedError()) + ")";
        return note;
    }

protected:
    /// Open the device through @p Api (its open() says what each argument
    /// is to it, and @p why when it cannot). @p ownRepeat: repeat on a
    /// thread of this object's own, else the caller calls repeatIfDue().
    /// @p gate is read by the repeat, on its thread: it must be safe there.
    bool openDevice(DWORD pointerType, ULONG contacts, const char* what, bool ownRepeat,
                    GateCheck gate, std::string& why)
    {
        if (isOpen()) return true;
        HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
        if (!user32) {
            why = "user32 is not loaded";
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            if (!m_Api.open(user32, pointerType, contacts, what, why)) return false;
            m_Gate = std::move(gate);
            m_Repeat = Repeat{};
            m_Quit = false;
        }
        if (ownRepeat) m_Thread = std::thread([this] { runRepeat(); });
        return true;
    }

private:
    bool injectLocked(const Frame& frame)
    {
        if (!m_Api.isOpen()) return false;
        const ScopedPerMonitorDpi dpi;
        const bool ok = m_Api.inject(frame);
        if (!ok) {
            // Read at once, before any other call can change it.
            const DWORD error = ::GetLastError();
            // The first refusal of the device is kept, once: its error and
            // its step, for the let-go line.
            if (m_Refused.fetch_add(1, std::memory_order_relaxed) == 0) {
                m_FirstError.store(error, std::memory_order_relaxed);
                m_FirstStep.store(syntheticStep(frame), std::memory_order_release);
            }
        }
        return ok;
    }

    /// One tick of the repeat, under m_Mutex.
    void tickLocked()
    {
        // The gate's look under each contact in the frames' own space.
        const ScopedPerMonitorDpi dpi;
        bool lifted = false;
        for (const Frame& f : m_Repeat.tick(Clock::now(), m_Gate, lifted)) {
            if (!injectLocked(f)) {
                m_Repeat.halt();
                break;
            }
        }
        if (lifted) m_GateLift.store(true, std::memory_order_release);
    }

    void runRepeat()
    {
        std::unique_lock<std::mutex> lock(m_Mutex);
        while (!m_Quit) {
            if (!m_Repeat.repeating()) {
                m_Wake.wait(lock, [this] { return m_Quit || m_Repeat.repeating(); });
                continue;
            }
            const auto wait = m_Repeat.wait(Clock::now());
            if (wait.count() > 0) {
                m_Wake.wait_for(lock, wait);
                continue;
            }
            tickLocked();
        }
    }

    Api m_Api;

    std::mutex m_Mutex;
    Repeat m_Repeat;
    GateCheck m_Gate;
    std::atomic<bool> m_GateLift{false};
    std::atomic<uint64_t> m_Refused{0};
    std::atomic<DWORD> m_FirstError{0};
    std::atomic<const char*> m_FirstStep{nullptr};

    std::thread m_Thread;
    std::condition_variable m_Wake;
    bool m_Quit = false;
};

} // namespace mw::native::input
