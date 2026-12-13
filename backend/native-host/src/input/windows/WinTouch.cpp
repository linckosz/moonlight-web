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

#include "WinTouch.h"

#include "../PenTrack.h"

#include <cmath>

namespace mw::native::input {

WinTouchFrame winTouchFrame(const TouchFrame& frame, int left, int top, int right, int bottom)
{
    using Edge = TouchContact::Edge;
    WinTouchFrame out;
    for (uint8_t i = 0; i < frame.count && i < InputEvent::kTouchContacts; ++i) {
        const TouchContact& c = frame.contacts[i];
        WinTouchContact& w = out.contacts[out.count++];
        POINTER_INFO& p = w.touch.pointerInfo;
        p.pointerType = PT_TOUCH;
        p.pointerId = c.id;
        // The pen's mapping, which is any point's: inside the display's
        // rectangle, whose origin may be negative. Its corner when there is
        // no rectangle yet, which the sink's gate refuses before a down.
        int x = left;
        int y = top;
        penPointOnDisplay(left, top, right, bottom, c.x, c.y, x, y);
        p.ptPixelLocation.x = x;
        p.ptPixelLocation.y = y;
        p.ptPixelLocationRaw = p.ptPixelLocation;

        // The flags of InjectTouchInput's table, which synthetic touch keeps.
        switch (c.edge) {
        case Edge::Down:
            p.pointerFlags = POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT | POINTER_FLAG_DOWN;
            break;
        case Edge::Move:
            p.pointerFlags = POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT | POINTER_FLAG_UPDATE;
            break;
        case Edge::Up: p.pointerFlags = POINTER_FLAG_UP; break;
        case Edge::Cancel: p.pointerFlags = POINTER_FLAG_UP | POINTER_FLAG_CANCELED; break;
        }

        w.touch.touchFlags = TOUCH_FLAG_NONE;
        w.touch.touchMask = TOUCH_MASK_NONE;
        // A pressure only when the browser knew one: 0 is what it says when it
        // does not, and then Windows is given none rather than a false one.
        const bool contact = c.edge == Edge::Down || c.edge == Edge::Move;
        if (contact && std::isfinite(c.pressure) && c.pressure > 0.0f) {
            const long scaled = std::lround(static_cast<double>(c.pressure) * 1024.0);
            w.touch.pressure =
                static_cast<UINT32>(scaled < 1 ? 1 : (scaled > 1024 ? 1024 : scaled));
            w.touch.touchMask |= TOUCH_MASK_PRESSURE;
        }
    }
    return out;
}

WinTouchFrame winTouchCancelFrame(const WinTouchFrame& last)
{
    WinTouchFrame out;
    for (UINT32 i = 0; i < last.count && i < InputEvent::kTouchContacts; ++i) {
        const POINTER_FLAGS flags = last.contacts[i].touch.pointerInfo.pointerFlags;
        if ((flags & POINTER_FLAG_INCONTACT) == 0) continue;
        WinTouchContact c = last.contacts[i];
        c.touch.pointerInfo.pointerFlags = POINTER_FLAG_UP | POINTER_FLAG_CANCELED;
        c.touch.pressure = 0;
        c.touch.touchMask &= ~TOUCH_MASK_PRESSURE;
        out.contacts[out.count++] = c;
    }
    return out;
}

void WinTouchRepeat::sent(const WinTouchFrame& frame, Clock::time_point now)
{
    // The contacts still on the screen, as a frame sent again carries them:
    // a lifted or cancelled one is in its own frame only.
    m_Last = WinTouchFrame{};
    for (UINT32 i = 0; i < frame.count && i < InputEvent::kTouchContacts; ++i) {
        WinTouchContact c = frame.contacts[i];
        POINTER_FLAGS& flags = c.touch.pointerInfo.pointerFlags;
        if ((flags & POINTER_FLAG_INCONTACT) == 0) continue;
        flags = winTouchRepeatFlags(flags) | POINTER_FLAG_UPDATE;
        m_Last.contacts[m_Last.count++] = c;
    }
    // The page's event was gated by the sink just now.
    m_Repeating = m_Last.count > 0;
    m_SentAt = now;
    m_GateAt = now;
}

std::vector<WinTouchFrame> WinTouchRepeat::tick(Clock::time_point now, const GateCheck& gate,
                                                bool& gateClosedLift)
{
    gateClosedLift = false;
    std::vector<WinTouchFrame> out;
    if (!m_Repeating || now - m_SentAt < kRepeat) return out;
    if (gate && now - m_GateAt >= kGateEvery) {
        m_GateAt = now;
        for (UINT32 i = 0; i < m_Last.count; ++i) {
            const POINT p = m_Last.contacts[i].touch.pointerInfo.ptPixelLocation;
            if (!gate(static_cast<int>(p.x), static_cast<int>(p.y))) {
                out.push_back(winTouchCancelFrame(m_Last));
                m_Repeating = false;
                gateClosedLift = true;
                return out;
            }
        }
    }
    out.push_back(m_Last);
    m_SentAt = now;
    return out;
}

std::chrono::milliseconds WinTouchRepeat::wait(Clock::time_point now) const
{
    if (!m_Repeating) return (std::chrono::milliseconds::max)();
    const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_SentAt);
    return since >= kRepeat ? std::chrono::milliseconds(0) : kRepeat - since;
}

} // namespace mw::native::input
