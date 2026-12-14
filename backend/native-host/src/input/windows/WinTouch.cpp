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

#include <cmath>

namespace mw::native::input {

bool touchPixelOnDisplay(int left, int top, int right, int bottom, float fx, float fy, POINT& out)
{
    if (right <= left || bottom <= top) return false;
    const auto unit = [](float v) { return std::isfinite(v) && v >= 0.0f && v <= 1.0f; };
    if (!unit(fx) || !unit(fy)) return false;
    const long long w = static_cast<long long>(right) - left;
    const long long h = static_cast<long long>(bottom) - top;
    // 0..1 onto the pixels, first to last: nothing left to bound.
    const long long x = left + std::llround(static_cast<double>(fx) * static_cast<double>(w - 1));
    const long long y = top + std::llround(static_cast<double>(fy) * static_cast<double>(h - 1));
    // Within the rectangle by the sums above, and checked all the same: a
    // pixel off the display is one no gate looked at.
    if (x < left || x >= right || y < top || y >= bottom) return false;
    out.x = static_cast<LONG>(x);
    out.y = static_cast<LONG>(y);
    return true;
}

bool winTouchFrame(const TouchFrame& frame, int left, int top, int right, int bottom,
                   WinTouchFrame& out)
{
    using Edge = TouchContact::Edge;
    out = WinTouchFrame{};
    WinTouchFrame built;
    for (uint8_t i = 0; i < frame.count && i < InputEvent::kTouchContacts; ++i) {
        const TouchContact& c = frame.contacts[i];
        POINT at{};
        if (!touchPixelOnDisplay(left, top, right, bottom, c.x, c.y, at)) return false;
        POINTER_TOUCH_INFO& w = built.contacts[built.count++];
        POINTER_INFO& p = w.pointerInfo;
        p.pointerType = PT_TOUCH;
        p.pointerId = c.id;
        // Only the location is set; the raw location stays zero for Windows to fill.
        p.ptPixelLocation = at;

        // The flags of InjectTouchInput's table.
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

        w.touchFlags = TOUCH_FLAG_NONE;
        w.touchMask = TOUCH_MASK_NONE;
        // A pressure only when the browser knew one: 0 is what it says when it
        // does not, and then Windows is given none rather than a false one.
        const bool contact = c.edge == Edge::Down || c.edge == Edge::Move;
        if (contact && std::isfinite(c.pressure) && c.pressure > 0.0f) {
            const long scaled = std::lround(static_cast<double>(c.pressure) * 1024.0);
            w.pressure = static_cast<UINT32>(scaled < 1 ? 1 : (scaled > 1024 ? 1024 : scaled));
            w.touchMask |= TOUCH_MASK_PRESSURE;
        }
    }
    out = built;
    return true;
}

WinTouchFrame winTouchCancelFrame(const WinTouchFrame& last)
{
    WinTouchFrame out;
    for (UINT32 i = 0; i < last.count && i < InputEvent::kTouchContacts; ++i) {
        const POINTER_FLAGS flags = last.contacts[i].pointerInfo.pointerFlags;
        if ((flags & POINTER_FLAG_INCONTACT) == 0) continue;
        POINTER_TOUCH_INFO c = last.contacts[i];
        c.pointerInfo.pointerFlags = POINTER_FLAG_UP | POINTER_FLAG_CANCELED;
        c.pressure = 0;
        c.touchMask &= ~TOUCH_MASK_PRESSURE;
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
        POINTER_TOUCH_INFO c = frame.contacts[i];
        POINTER_FLAGS& flags = c.pointerInfo.pointerFlags;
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
            const POINT p = m_Last.contacts[i].pointerInfo.ptPixelLocation;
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

bool TouchInjectionApi::open(HMODULE user32, DWORD, ULONG, const char*, std::string& why)
{
    using InitFn = BOOL(WINAPI*)(UINT32, DWORD);
    struct Injection
    {
        bool present = false;
        InjectFn inject = nullptr;
        DWORD error = 0;
    };
    // Once in the process, as Windows has it: ten contacts, Windows' own
    // feedback. A later open() gets the first one's answer, never a call of
    // its own.
    static const Injection injection = [user32] {
        Injection out;
        const auto init =
            reinterpret_cast<InitFn>(::GetProcAddress(user32, "InitializeTouchInjection"));
        const auto inject =
            reinterpret_cast<InjectFn>(::GetProcAddress(user32, "InjectTouchInput"));
        if (!init || !inject) return out;
        out.present = true;
        if (init(InputEvent::kTouchContacts, TOUCH_FEEDBACK_DEFAULT))
            out.inject = inject;
        else
            out.error = ::GetLastError();
        return out;
    }();
    if (!injection.present) {
        why = "this Windows has no touch injection (Windows 8 or later)";
        return false;
    }
    if (!injection.inject) {
        why = "Windows refused touch injection (error " + std::to_string(injection.error) + ")";
        return false;
    }
    m_Inject = injection.inject;
    m_Open.store(true, std::memory_order_release);
    return true;
}

bool TouchInjectionApi::inject(const WinTouchFrame& frame)
{
    if (!m_Open.load(std::memory_order_acquire) || !m_Inject) return false;
    if (frame.count == 0) return true;
    // Frames less than a tenth of a millisecond apart are refused as not
    // ready, and the same frame is to be sent again (InjectTouchInput's
    // remarks): twice more, a millisecond apart, before it counts as refused.
    for (int attempt = 0;; ++attempt) {
        if (m_Inject(frame.count, frame.contacts.data())) return true;
        if (attempt == 2 || ::GetLastError() != ERROR_NOT_READY) return false;
        ::Sleep(1);
    }
}

} // namespace mw::native::input
