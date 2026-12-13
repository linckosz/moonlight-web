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
// issue #70) share: a synthetic pointer device (CreateSyntheticPointerDevice,
// Windows 10 1809 and later) and the repeat that keeps it alive.
//
// No driver and no service: the device belongs to this process and goes with
// it. The three functions are looked up at run time, so an older Windows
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

/// One kind of synthetic pointer device, and the repeat that keeps it alive:
/// on a thread of this object's own, or, for a SYSTEM worker following the
/// desktop, on its follower thread (repeatIfDue), since a frame goes to the
/// desktop of the thread that sends it.
///
/// @p Repeat says what is kept alive and how (WinPenRepeat, WinTouchRepeat):
/// its Frame, which syntheticFrames() and syntheticCount() turn into what one
/// InjectSyntheticPointerInput call takes; its GateCheck; and sent(), tick(),
/// wait(), repeating() and halt().
template <class Repeat> class WinSyntheticDevice
{
public:
    using Frame = typename Repeat::Frame;
    using GateCheck = typename Repeat::GateCheck;
    using Clock = typename Repeat::Clock;

    WinSyntheticDevice() = default;
    ~WinSyntheticDevice() { close(); }
    WinSyntheticDevice(const WinSyntheticDevice&) = delete;
    WinSyntheticDevice& operator=(const WinSyntheticDevice&) = delete;

    /// The repeat stopped and the device destroyed. Lift or cancel what it
    /// holds first: a device that goes away leaves nothing pressed, but the
    /// frame sent before it says where the contact ended.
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
        HANDLE device = m_Device.exchange(nullptr, std::memory_order_acq_rel);
        if (device && m_Destroy) m_Destroy(device);
        m_Gate = nullptr;
    }

    bool isOpen() const { return m_Device.load(std::memory_order_acquire) != nullptr; }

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

protected:
    /// Look the functions up and make the device: @p pointerType PT_PEN or
    /// PT_TOUCH, @p contacts at once, Windows' own feedback. False with
    /// @p why, which names the device as @p what, when Windows has no
    /// synthetic pointer (before 1809) or refused one; nothing is left behind
    /// then. @p ownRepeat: repeat on a thread of this object's own, else the
    /// caller calls repeatIfDue(). @p gate is read by the repeat, on its
    /// thread: it must be safe there.
    bool openDevice(DWORD pointerType, ULONG contacts, const char* what, bool ownRepeat,
                    GateCheck gate, std::string& why)
    {
        if (isOpen()) return true;
        HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
        if (!user32) {
            why = "user32 is not loaded";
            return false;
        }
        m_Create =
            reinterpret_cast<CreateFn>(::GetProcAddress(user32, "CreateSyntheticPointerDevice"));
        m_Inject =
            reinterpret_cast<InjectFn>(::GetProcAddress(user32, "InjectSyntheticPointerInput"));
        m_Destroy =
            reinterpret_cast<DestroyFn>(::GetProcAddress(user32, "DestroySyntheticPointerDevice"));
        m_SetThreadDpi =
            reinterpret_cast<DpiFn>(::GetProcAddress(user32, "SetThreadDpiAwarenessContext"));
        if (!m_Create || !m_Inject || !m_Destroy) {
            m_Create = nullptr;
            m_Inject = nullptr;
            m_Destroy = nullptr;
            m_SetThreadDpi = nullptr;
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
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            m_Gate = std::move(gate);
            m_Repeat = Repeat{};
            m_Quit = false;
            m_Device.store(device, std::memory_order_release);
        }
        if (ownRepeat) m_Thread = std::thread([this] { runRepeat(); });
        return true;
    }

private:
    bool injectLocked(const Frame& frame)
    {
        HANDLE device = m_Device.load(std::memory_order_acquire);
        if (!device) return false;
        // The frame is in physical pixels of the virtual desktop, as the
        // capture reports the display; a thread that is not per-monitor aware
        // would have Windows scale it once more on a screen above 100 %.
        DPI_AWARENESS_CONTEXT before = nullptr;
        if (m_SetThreadDpi) before = m_SetThreadDpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const BOOL ok = m_Inject(device, syntheticFrames(frame), syntheticCount(frame));
        if (m_SetThreadDpi && before) m_SetThreadDpi(before);
        if (!ok) m_Refused.fetch_add(1, std::memory_order_relaxed);
        return ok != FALSE;
    }

    /// One tick of the repeat, under m_Mutex.
    void tickLocked()
    {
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
    Repeat m_Repeat;
    GateCheck m_Gate;
    std::atomic<bool> m_GateLift{false};
    std::atomic<uint64_t> m_Refused{0};

    std::thread m_Thread;
    std::condition_variable m_Wake;
    bool m_Quit = false;
};

} // namespace mw::native::input
