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

WinPen::~WinPen()
{
    close();
}

bool WinPen::open(bool ownRepeat, std::string& why)
{
    if (m_Device) return true;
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
        m_Device = device;
        m_Repeating = false;
        m_Quit = false;
    }
    if (ownRepeat) m_Thread = std::thread([this] { runRepeat(); });
    return true;
}

void WinPen::close()
{
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Quit = true;
        m_Repeating = false;
    }
    m_Wake.notify_all();
    if (m_Thread.joinable()) m_Thread.join();
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (m_Device && m_Destroy) m_Destroy(m_Device);
    m_Device = nullptr;
}

bool WinPen::injectLocked(const WinPenFrame& frame)
{
    if (!m_Device) return false;
    // The frame is in physical pixels of the virtual desktop, as the capture
    // reports the display; a thread that is not per-monitor aware would have
    // Windows scale it once more on a screen above 100 %.
    DPI_AWARENESS_CONTEXT before = nullptr;
    if (m_SetThreadDpi) before = m_SetThreadDpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const BOOL ok = m_Inject(m_Device, &frame, 1);
    if (m_SetThreadDpi && before) m_SetThreadDpi(before);
    if (!ok) ++m_Refused;
    return ok != FALSE;
}

bool WinPen::send(const WinPenFrame& frame)
{
    bool ok = false;
    bool repeating = false;
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        ok = injectLocked(frame);
        m_Last = frame;
        m_Last.pen.pointerInfo.pointerFlags = winPenRepeatFlags(frame.pen.pointerInfo.pointerFlags);
        // In range — hovering or touching — is what must be kept alive; an
        // up or a leave ends it.
        m_Repeating = ok && (m_Last.pen.pointerInfo.pointerFlags & POINTER_FLAG_INRANGE) != 0;
        m_SentAt = std::chrono::steady_clock::now();
        repeating = m_Repeating;
    }
    if (repeating) m_Wake.notify_all();
    return ok;
}

std::chrono::milliseconds WinPen::repeatIfDue()
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (!m_Repeating || !m_Device) return std::chrono::milliseconds::max();
    const auto now = std::chrono::steady_clock::now();
    const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_SentAt);
    if (since < kRepeat) return kRepeat - since;
    if (!injectLocked(m_Last)) m_Repeating = false;
    m_SentAt = now;
    return kRepeat;
}

void WinPen::runRepeat()
{
    std::unique_lock<std::mutex> lock(m_Mutex);
    while (!m_Quit) {
        if (!m_Repeating) {
            m_Wake.wait(lock, [this] { return m_Quit || m_Repeating; });
            continue;
        }
        const auto due = m_SentAt + kRepeat;
        if (m_Wake.wait_until(lock, due, [this] { return m_Quit || !m_Repeating; })) continue;
        if (std::chrono::steady_clock::now() < m_SentAt + kRepeat) continue; // sent meanwhile
        if (!injectLocked(m_Last)) m_Repeating = false;
        m_SentAt = std::chrono::steady_clock::now();
    }
}

} // namespace mw::native::input
