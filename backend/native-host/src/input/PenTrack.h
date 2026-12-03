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

// The pen as a sink holds it (issue #50, on the native host): what is checked
// before a pen event reaches the OS, what lifts it, and the arithmetic every
// platform shares. Free of any OS so the tests reach it everywhere.

#include "mw/native/InputEvent.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace mw::native::input {

/// Whether @p e is a pen event within the wire's ranges. Anything else is
/// refused whole, never bounded into something the page did not send: the
/// relay has bounded it already (InputMsg::readPen), so a value out of range
/// here means a caller that skipped that, and guessing what it meant would be
/// wrong. A button bit the pen has not got is refused the same way.
inline bool penEventValid(const InputEvent& e)
{
    using Phase = InputEvent::PenPhase;
    using Tool = InputEvent::PenTool;
    if (e.type != InputEvent::Type::Pen) return false;
    switch (e.penPhase) {
    case Phase::Hover:
    case Phase::Down:
    case Phase::Move:
    case Phase::Up:
    case Phase::Leave: break;
    default: return false;
    }
    switch (e.penTool) {
    case Tool::Unknown:
    case Tool::Pen:
    case Tool::Eraser: break;
    default: return false;
    }
    if ((e.penButtons & ~InputEvent::kPenButtonsMask) != 0) return false;
    const auto unit = [](float v) { return std::isfinite(v) && v >= 0.0f && v <= 1.0f; };
    if (!unit(e.penX) || !unit(e.penY) || !unit(e.penPressure)) return false;
    const bool tiltKnown = e.penTilt != InputEvent::kPenTiltUnknown;
    const bool rotationKnown = e.penRotation != InputEvent::kPenRotationUnknown;
    if (tiltKnown != rotationKnown) return false;
    if (tiltKnown && (e.penTilt > 90 || e.penRotation > 359)) return false;
    return true;
}

/// The lean along each axis, in whole degrees within -90..90: what Windows
/// (POINTER_PEN_INFO tiltX/tiltY) and evdev (ABS_TILT_X/Y) take. The inverse
/// of the page's penAngles(): a pen leaning right has a positive x, one leaning
/// towards the viewer a positive y; its tip points the other way, which is
/// what the rotation says. Upright when the tilt is unknown.
struct PenAxisTilt
{
    int x = 0;
    int y = 0;
};

inline PenAxisTilt penAxisTilt(uint8_t tilt, uint16_t rotation)
{
    PenAxisTilt out;
    if (tilt == InputEvent::kPenTiltUnknown || rotation == InputEvent::kPenRotationUnknown ||
        tilt > 90 || rotation > 359)
        return out;
    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    const double t = tilt * kDeg;
    const double r = rotation * kDeg;
    // tan(tiltX) = -tan(t)·sin(r) and tan(tiltY) = tan(t)·cos(r), written with
    // atan2 so a pen lying flat (t = 90) stays finite.
    const double x = std::atan2(-std::sin(t) * std::sin(r), std::cos(t)) / kDeg;
    const double y = std::atan2(std::sin(t) * std::cos(r), std::cos(t)) / kDeg;
    const auto whole = [](double v) {
        const long rounded = std::lround(v);
        return static_cast<int>(rounded < -90 ? -90 : (rounded > 90 ? 90 : rounded));
    };
    out.x = whole(x);
    out.y = whole(y);
    return out;
}

/// Where a pen at (@p fx, @p fy), fractions of the captured display, lands on
/// the desktop: the display's rectangle in virtual-desktop pixels, whose
/// origin may be negative (a screen left of or above the primary one). Always
/// inside the rectangle, the far edge included as its last pixel. False when
/// there is no rectangle yet.
inline bool penPointOnDisplay(int left, int top, int right, int bottom, float fx, float fy,
                              int& outX, int& outY)
{
    if (right <= left || bottom <= top || !std::isfinite(fx) || !std::isfinite(fy)) return false;
    const double cx = fx < 0.0f ? 0.0 : (fx > 1.0f ? 1.0 : fx);
    const double cy = fy < 0.0f ? 0.0 : (fy > 1.0f ? 1.0 : fy);
    const long long w = static_cast<long long>(right) - left;
    const long long h = static_cast<long long>(bottom) - top;
    long long x = left + static_cast<long long>(std::floor(cx * static_cast<double>(w)));
    long long y = top + static_cast<long long>(std::floor(cy * static_cast<double>(h)));
    if (x > right - 1LL) x = right - 1LL;
    if (y > bottom - 1LL) y = bottom - 1LL;
    outX = static_cast<int>(x);
    outY = static_cast<int>(y);
    return true;
}

/// The pen as the OS was told about it, kept by the sink.
///
/// The engine already hands over a whole stroke, but the sink has its own
/// reasons to cut one: its gate closing (a secure desktop, an elevated window
/// in front), and its stop(). So it keeps whether the pen is in range and in
/// contact, lifts it from there, and from then on lets nothing through until
/// the gate opens again. A hover moves the pointer like any other pointer, so
/// it is gated exactly like a touch.
class PenTrack
{
public:
    /// What to inject for @p event, in order: nothing when the event is not a
    /// valid pen event (counted in rejected()), and nothing but the lift while
    /// @p gateOpen is false.
    std::vector<InputEvent> apply(const InputEvent& event, bool gateOpen)
    {
        using Phase = InputEvent::PenPhase;
        std::vector<InputEvent> out;
        if (!penEventValid(event)) {
            ++m_Rejected;
            return out;
        }
        if (!gateOpen) return release();

        InputEvent e = event;
        if (e.penTool == InputEvent::PenTool::Unknown) e.penTool = m_Tool;
        switch (event.penPhase) {
        case Phase::Hover:
            if (m_Contact) out.push_back(upFrom(e));
            e.penPressure = 0.0f;
            out.push_back(e);
            m_Range = true;
            m_Contact = false;
            break;
        case Phase::Down:
        case Phase::Move:
            e.penPhase = m_Contact ? Phase::Move : Phase::Down;
            out.push_back(e);
            m_Range = true;
            m_Contact = true;
            break;
        case Phase::Up:
            if (!m_Contact) break;
            out.push_back(upFrom(e));
            m_Contact = false;
            break;
        case Phase::Leave:
            if (m_Contact) out.push_back(upFrom(e));
            if (m_Range || m_Contact) {
                InputEvent leave = e;
                leave.penPhase = Phase::Leave;
                leave.penPressure = 0.0f;
                leave.penButtons = 0;
                out.push_back(leave);
            }
            m_Range = false;
            m_Contact = false;
            break;
        }
        if (!out.empty()) {
            m_Last = out.back();
            m_Tool = m_Last.penTool;
        }
        return out;
    }

    /// What lifts the pen and takes it out of range, where it last was: on the
    /// sink's stop() and when its gate closes. Empty when it is out of range
    /// already, so a second call does nothing.
    std::vector<InputEvent> release()
    {
        std::vector<InputEvent> out;
        if (m_Contact) out.push_back(upFrom(m_Last));
        if (m_Range || m_Contact) {
            InputEvent leave = m_Last;
            leave.penPhase = InputEvent::PenPhase::Leave;
            leave.penPressure = 0.0f;
            leave.penButtons = 0;
            out.push_back(leave);
            m_Last = leave;
        }
        m_Range = false;
        m_Contact = false;
        return out;
    }

    bool inRange() const { return m_Range; }
    bool inContact() const { return m_Contact; }
    /// Events refused by penEventValid(), for the sink's counters: never
    /// their contents, which may be someone's handwriting.
    uint64_t rejected() const { return m_Rejected; }

private:
    static InputEvent upFrom(const InputEvent& from)
    {
        InputEvent up = from;
        up.type = InputEvent::Type::Pen;
        up.penPhase = InputEvent::PenPhase::Up;
        up.penPressure = 0.0f;
        up.penButtons = 0;
        return up;
    }

    bool m_Range = false;
    bool m_Contact = false;
    InputEvent::PenTool m_Tool = InputEvent::PenTool::Pen;
    InputEvent m_Last = [] {
        InputEvent e;
        e.type = InputEvent::Type::Pen;
        e.penTool = InputEvent::PenTool::Pen;
        return e;
    }();
    uint64_t m_Rejected = 0;
};

} // namespace mw::native::input
