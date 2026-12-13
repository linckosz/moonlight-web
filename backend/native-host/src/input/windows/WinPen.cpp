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

} // namespace mw::native::input
