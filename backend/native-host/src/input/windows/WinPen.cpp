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

#include "WinPen.h"

#include "../PenTrack.h"

#include <cmath>

namespace mw::native::input {

WinPenFrame winPenFrame(const InputEvent& step, int x, int y)
{
    using Phase = InputEvent::PenPhase;
    WinPenFrame f;
    POINTER_INFO& p = f.pen.pointerInfo;
    p.pointerType = PT_PEN;
    p.pointerId = 0; // one pen per device
    p.ptPixelLocation.x = x;
    p.ptPixelLocation.y = y;
    p.ptPixelLocationRaw = p.ptPixelLocation;

    switch (step.penPhase) {
    case Phase::Hover: p.pointerFlags = POINTER_FLAG_INRANGE | POINTER_FLAG_UPDATE; break;
    case Phase::Down:
        p.pointerFlags = POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT | POINTER_FLAG_DOWN;
        break;
    case Phase::Move:
        p.pointerFlags = POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT | POINTER_FLAG_UPDATE;
        break;
    // Out of contact AND out of range on the up, as Windows' own pens do:
    // a hover that follows puts it back in range.
    case Phase::Up: p.pointerFlags = POINTER_FLAG_UP; break;
    case Phase::Leave: p.pointerFlags = POINTER_FLAG_UPDATE; break;
    }
    const bool contact = (p.pointerFlags & POINTER_FLAG_INCONTACT) != 0;
    const bool range = (p.pointerFlags & POINTER_FLAG_INRANGE) != 0;

    f.pen.penFlags = PEN_FLAG_NONE;
    if (range && (step.penButtons & InputEvent::kPenButtonsMask) != 0)
        f.pen.penFlags |= PEN_FLAG_BARREL;
    if (step.penTool == InputEvent::PenTool::Eraser)
        f.pen.penFlags |= contact ? (PEN_FLAG_ERASER | PEN_FLAG_INVERTED) : PEN_FLAG_INVERTED;

    f.pen.penMask = PEN_MASK_NONE;
    if (contact) {
        const float pressure = std::isfinite(step.penPressure) ? step.penPressure : 0.0f;
        const long scaled = std::lround(static_cast<double>(pressure) * 1024.0);
        f.pen.pressure = static_cast<UINT32>(scaled < 0 ? 0 : (scaled > 1024 ? 1024 : scaled));
        f.pen.penMask |= PEN_MASK_PRESSURE;
    }
    // The page's rotation is the way the pen leans, which is already in the
    // tilt along each axis; Windows' rotation is the barrel's twist, which no
    // browser reports. So no PEN_MASK_ROTATION.
    if (range && step.penTilt != InputEvent::kPenTiltUnknown &&
        step.penRotation != InputEvent::kPenRotationUnknown) {
        const PenAxisTilt t = penAxisTilt(step.penTilt, step.penRotation);
        f.pen.tiltX = t.x;
        f.pen.tiltY = t.y;
        f.pen.penMask |= PEN_MASK_TILT_X | PEN_MASK_TILT_Y;
    }
    return f;
}

std::vector<WinPenFrame> winPenLiftFrames(const WinPenFrame& last)
{
    std::vector<WinPenFrame> out;
    const POINTER_FLAGS flags = last.pen.pointerInfo.pointerFlags;
    WinPenFrame f = last;
    f.pen.pressure = 0;
    f.pen.penMask &= ~PEN_MASK_PRESSURE;
    f.pen.penFlags &= ~(PEN_FLAG_BARREL | PEN_FLAG_ERASER);
    if (flags & POINTER_FLAG_INCONTACT) {
        f.pen.pointerInfo.pointerFlags = POINTER_FLAG_UP;
        out.push_back(f);
    } else if (flags & POINTER_FLAG_INRANGE) {
        f.pen.pointerInfo.pointerFlags = POINTER_FLAG_UPDATE;
        out.push_back(f);
    }
    return out;
}

void WinPenRepeat::sent(const WinPenFrame& frame, Clock::time_point now)
{
    m_Last = frame;
    m_Last.pen.pointerInfo.pointerFlags = winPenRepeatFlags(frame.pen.pointerInfo.pointerFlags);
    // In range — hovering or touching — is what must be kept alive; an up or
    // a leave ends it. The page's event was gated by the sink just now.
    m_Repeating = (m_Last.pen.pointerInfo.pointerFlags & POINTER_FLAG_INRANGE) != 0;
    m_SentAt = now;
    m_GateAt = now;
}

std::vector<WinPenFrame> WinPenRepeat::tick(Clock::time_point now, const GateCheck& gate,
                                            bool& gateClosedLift)
{
    gateClosedLift = false;
    std::vector<WinPenFrame> out;
    if (!m_Repeating || now - m_SentAt < kRepeat) return out;
    if (gate && now - m_GateAt >= kGateEvery) {
        m_GateAt = now;
        const POINT p = m_Last.pen.pointerInfo.ptPixelLocation;
        if (!gate(static_cast<int>(p.x), static_cast<int>(p.y))) {
            out = winPenLiftFrames(m_Last);
            m_Repeating = false;
            gateClosedLift = true;
            return out;
        }
    }
    out.push_back(m_Last);
    m_SentAt = now;
    return out;
}

std::chrono::milliseconds WinPenRepeat::wait(Clock::time_point now) const
{
    if (!m_Repeating) return (std::chrono::milliseconds::max)();
    const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_SentAt);
    return since >= kRepeat ? std::chrono::milliseconds(0) : kRepeat - since;
}

WinPen::~WinPen()
{
    close();
}

bool WinPen::open(bool ownRepeat, WinPenRepeat::GateCheck gate, std::string& why)
{
    if (isOpen()) return true;
    HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
    if (!user32) {
        why = "user32 is not loaded";
        return false;
    }
    m_Create = reinterpret_cast<CreateFn>(::GetProcAddress(user32, "CreateSyntheticPointerDevice"));
    m_Inject = reinterpret_cast<InjectFn>(::GetProcAddress(user32, "InjectSyntheticPointerInput"));
    m_Destroy =
        reinterpret_cast<DestroyFn>(::GetProcAddress(user32, "DestroySyntheticPointerDevice"));
    m_SetThreadDpi =
        reinterpret_cast<DpiFn>(::GetProcAddress(user32, "SetThreadDpiAwarenessContext"));
    if (!m_Create || !m_Inject || !m_Destroy) {
        m_Create = nullptr;
        m_Inject = nullptr;
        m_Destroy = nullptr;
        m_SetThreadDpi = nullptr;
        why = "this Windows has no synthetic pen (Windows 10 1809 or later)";
        return false;
    }
    // PT_PEN, one contact, Windows' own pen feedback.
    HANDLE device = m_Create(3, 1, 1);
    if (!device) {
        why = "Windows refused a synthetic pen (error " + std::to_string(::GetLastError()) + ")";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Gate = std::move(gate);
        m_Repeat = WinPenRepeat{};
        m_Quit = false;
        m_Device.store(device, std::memory_order_release);
    }
    if (ownRepeat) m_Thread = std::thread([this] { runRepeat(); });
    return true;
}

void WinPen::close()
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

bool WinPen::injectLocked(const WinPenFrame& frame)
{
    HANDLE device = m_Device.load(std::memory_order_acquire);
    if (!device) return false;
    // The frame is in physical pixels of the virtual desktop, as the capture
    // reports the display; a thread that is not per-monitor aware would have
    // Windows scale it once more on a screen above 100 %.
    DPI_AWARENESS_CONTEXT before = nullptr;
    if (m_SetThreadDpi) before = m_SetThreadDpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const BOOL ok = m_Inject(device, &frame, 1);
    if (m_SetThreadDpi && before) m_SetThreadDpi(before);
    if (!ok) m_Refused.fetch_add(1, std::memory_order_relaxed);
    return ok != FALSE;
}

bool WinPen::send(const WinPenFrame& frame)
{
    bool ok = false;
    bool repeating = false;
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        ok = injectLocked(frame);
        m_Repeat.sent(frame, WinPenRepeat::Clock::now());
        if (!ok) m_Repeat.halt();
        repeating = m_Repeat.repeating();
    }
    if (repeating) m_Wake.notify_all();
    return ok;
}

void WinPen::tickLocked()
{
    bool lifted = false;
    for (const WinPenFrame& f : m_Repeat.tick(WinPenRepeat::Clock::now(), m_Gate, lifted)) {
        if (!injectLocked(f)) {
            m_Repeat.halt();
            break;
        }
    }
    if (lifted) m_GateLift.store(true, std::memory_order_release);
}

std::chrono::milliseconds WinPen::repeatIfDue()
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (!isOpen()) return (std::chrono::milliseconds::max)();
    tickLocked();
    return m_Repeat.wait(WinPenRepeat::Clock::now());
}

void WinPen::runRepeat()
{
    std::unique_lock<std::mutex> lock(m_Mutex);
    while (!m_Quit) {
        if (!m_Repeat.repeating()) {
            m_Wake.wait(lock, [this] { return m_Quit || m_Repeat.repeating(); });
            continue;
        }
        const auto wait = m_Repeat.wait(WinPenRepeat::Clock::now());
        if (wait.count() > 0) {
            m_Wake.wait_for(lock, wait);
            continue;
        }
        tickLocked();
    }
}

} // namespace mw::native::input
