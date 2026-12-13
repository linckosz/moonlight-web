/*
 * MoonlightWeb — browser-based Sunshine/GameStream client.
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
#include "FeedInputReplay.h"

#include <chrono>

namespace feed = mw::native::feed;

FeedInputReplay::FeedInputReplay(Sink& sink)
    : m_Sink(sink)
    , m_Now([]() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    })
{}

void FeedInputReplay::setClock(std::function<int64_t()> nowMs)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Now = std::move(nowMs);
}

InputMsg::Policy FeedInputReplay::policyFor(feed::Rights rights, bool plainHttp)
{
    InputMsg::Policy p;
    p.gamepad = rights == feed::Rights::Pad || rights == feed::Rights::Full;
    p.keyboardMouse = rights == feed::Rights::Full || rights == feed::Rights::Desk;
    // The HID passthrough has no record on the pipe; refused all the same.
    p.hid = false;
    p.plainHttp = plainHttp;
    return p;
}

QString FeedInputReplay::policyType(const feed::InputRecord& r)
{
    switch (r.type) {
    case feed::InputType::Key: return r.down ? QStringLiteral("keydown") : QStringLiteral("keyup");
    case feed::InputType::MouseMove:
    case feed::InputType::MousePos: return QStringLiteral("mousemove");
    case feed::InputType::MouseButton:
        return r.down ? QStringLiteral("mousedown") : QStringLiteral("mouseup");
    case feed::InputType::Scroll: return QStringLiteral("mousewheel");
    case feed::InputType::HScroll: return QStringLiteral("mousehwheel");
    case feed::InputType::Text: return QStringLiteral("textinput");
    case feed::InputType::Pen: return QStringLiteral("pen");
    case feed::InputType::PadArrival: return QStringLiteral("gamepadconnect");
    case feed::InputType::PadState: return QStringLiteral("gamepad");
    case feed::InputType::PadRemoval: return QStringLiteral("gamepaddisconnect");
    case feed::InputType::LockKeys: return QStringLiteral("locksync");
    case feed::InputType::Release: break;
    }
    // Release presses nothing: it only lets go. Named for what it is, so
    // that no rule ever lets it through as something else.
    return QStringLiteral("release");
}

void FeedInputReplay::input(int id, feed::Rights rights, bool plainHttp, const feed::InputRecord& r)
{
    alive(id);
    if (r.type == feed::InputType::Release) {
        release(id, r.includeHold);
        return;
    }
    if (!InputMsg::allowed(policyType(r), policyFor(rights, plainHttp))) {
        m_Refused.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    std::lock_guard<std::mutex> lock(m_Mutex);
    switch (r.type) {
    case feed::InputType::Key: {
        if (r.down) {
            m_Keys[r.keyCode][id] = r.hold;
            m_Sink.key(r.keyCode, true, static_cast<char>(r.modifiers),
                       static_cast<char>(r.keyFlags), r.hold);
            break;
        }
        auto it = m_Keys.find(r.keyCode);
        if (it == m_Keys.end() || it->second.erase(id) == 0) {
            m_Stray.fetch_add(1, std::memory_order_relaxed);
            break;
        }
        // Still down for someone else: it stays down.
        if (!it->second.empty()) break;
        m_Keys.erase(it);
        m_Sink.key(r.keyCode, false, static_cast<char>(r.modifiers), static_cast<char>(r.keyFlags),
                   r.hold);
        break;
    }
    case feed::InputType::MouseMove: m_Sink.mouseMove(r.x, r.y); break;
    case feed::InputType::MousePos: m_Sink.mousePosition(r.x, r.y, r.refW, r.refH); break;
    case feed::InputType::MouseButton: {
        if (r.down) {
            m_Buttons[r.button][id] = r.hold;
            m_Sink.mouseButton(true, r.button, r.hold);
            break;
        }
        auto it = m_Buttons.find(r.button);
        if (it == m_Buttons.end() || it->second.erase(id) == 0) {
            m_Stray.fetch_add(1, std::memory_order_relaxed);
            break;
        }
        if (!it->second.empty()) break;
        m_Buttons.erase(it);
        m_Sink.mouseButton(false, r.button, r.hold);
        break;
    }
    case feed::InputType::Scroll: m_Sink.scroll(r.amount); break;
    case feed::InputType::HScroll: m_Sink.hscroll(r.amount); break;
    case feed::InputType::Text:
        m_Sink.text(QString::fromUtf8(r.text.data(), static_cast<qsizetype>(r.text.size())));
        break;
    case feed::InputType::Pen: {
        if (m_PenOwner >= 0 && m_PenOwner != id) {
            m_Stray.fetch_add(1, std::memory_order_relaxed);
            break;
        }
        PenEvent e;
        e.eventType = r.penEvent;
        e.toolType = r.penTool;
        e.buttons = r.penButtons;
        e.x = r.penX;
        e.y = r.penY;
        e.pressureOrDistance = r.penPressure;
        e.rotation = r.penRotation;
        e.tilt = r.penTilt;
        if (r.penEvent == feed::kPenDown)
            m_PenOwner = id;
        else if (r.penEvent == feed::kPenUp || r.penEvent == feed::kPenHoverLeave)
            m_PenOwner = -1;
        m_LastPen = e;
        m_Sink.pen(e);
        break;
    }
    case feed::InputType::LockKeys:
        m_Sink.lockKeys(r.locks & 0x01, r.locks & 0x02, r.locks & 0x04);
        break;
    case feed::InputType::PadArrival:
    case feed::InputType::PadState:
    case feed::InputType::PadRemoval: padInputLocked(id, r); break;
    case feed::InputType::Release: break; // handled above
    }
}

int FeedInputReplay::padNumberLocked(int id, uint8_t index) const
{
    for (int n = 0; n < kHostPads; ++n)
        if (m_Pads[n].id == id && m_Pads[n].index == index) return n;
    return -1;
}

uint16_t FeedInputReplay::padMaskLocked() const
{
    uint16_t mask = 0;
    for (int n = 0; n < kHostPads; ++n)
        if (m_Pads[n].id >= 0) mask = static_cast<uint16_t>(mask | (1u << n));
    return mask;
}

void FeedInputReplay::padRestLocked(int number)
{
    HostPad& pad = m_Pads[number];
    if (pad.atRest) return;
    m_Sink.padState(number, padMaskLocked(), 0, 0, 0, 0, 0, 0, 0);
    pad.atRest = true;
}

void FeedInputReplay::padRemoveLocked(int number)
{
    padRestLocked(number);
    m_Pads[number] = HostPad{};
    m_Sink.padRemoval(number, padMaskLocked());
}

void FeedInputReplay::removePadsLocked(int id)
{
    for (int n = 0; n < kHostPads; ++n)
        if (m_Pads[n].id == id) padRemoveLocked(n);
}

void FeedInputReplay::padInputLocked(int id, const feed::InputRecord& r)
{
    // The pipe's reading bounds the index already; read again here, and only
    // as a key in this subscriber's own rows.
    if (r.pad >= feed::kMaxPadsPerSubscriber) {
        m_PadsRefused.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const int number = padNumberLocked(id, r.pad);
    if (r.type == feed::InputType::PadArrival) {
        if (number >= 0) {
            // The same pad said again: the same number, announced again.
            m_Pads[number].type = r.padType;
            m_Pads[number].rumble = r.padRumble;
            m_Sink.padArrival(number, padMaskLocked(), r.padType, r.padRumble);
            return;
        }
        int mine = 0;
        int free = -1;
        for (int n = 0; n < kHostPads; ++n) {
            if (m_Pads[n].id == id) ++mine;
            if (m_Pads[n].id < 0 && free < 0) free = n;
        }
        if (mine >= feed::kMaxPadsPerSubscriber || free < 0) {
            m_PadsRefused.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        m_Pads[free] = HostPad{id, r.pad, r.padType, r.padRumble, true};
        m_Sink.padArrival(free, padMaskLocked(), r.padType, r.padRumble);
        return;
    }
    if (number < 0) {
        m_PadsRefused.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (r.type == feed::InputType::PadRemoval) {
        padRemoveLocked(number);
        return;
    }
    const uint32_t buttons = r.padButtons & feed::kPadButtonsMask;
    m_Pads[number].atRest = buttons == 0 && r.leftTrigger == 0 && r.rightTrigger == 0 &&
                            r.leftStickX == 0 && r.leftStickY == 0 && r.rightStickX == 0 &&
                            r.rightStickY == 0;
    m_Sink.padState(number, padMaskLocked(), buttons, r.leftTrigger, r.rightTrigger, r.leftStickX,
                    r.leftStickY, r.rightStickX, r.rightStickY);
}

void FeedInputReplay::lowered(int id, feed::Rights rights)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    releaseLocked(id, true);
    if (!feed::allowed(rights, feed::InputType::PadState)) removePadsLocked(id);
}

void FeedInputReplay::announcePads()
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    const uint16_t mask = padMaskLocked();
    for (int n = 0; n < kHostPads; ++n) {
        if (m_Pads[n].id < 0) continue;
        m_Pads[n].atRest = true;
        m_Sink.padArrival(n, mask, m_Pads[n].type, m_Pads[n].rumble);
    }
}

bool FeedInputReplay::padOwner(int number, int* id, uint8_t* index) const
{
    if (number < 0 || number >= kHostPads) return false;
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (m_Pads[number].id < 0) return false;
    *id = m_Pads[number].id;
    *index = m_Pads[number].index;
    return true;
}

int FeedInputReplay::padsOnHost() const
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    int n = 0;
    for (const HostPad& pad : m_Pads)
        if (pad.id >= 0) ++n;
    return n;
}

void FeedInputReplay::release(int id, bool includeHold)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    releaseLocked(id, includeHold);
}

void FeedInputReplay::leave(int id)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    releaseLocked(id, true);
    removePadsLocked(id);
    m_LastSeen.erase(id);
}

void FeedInputReplay::alive(int id)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_LastSeen[id] = m_Now();
}

int FeedInputReplay::sweep()
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    const int64_t now = m_Now();
    int released = 0;
    for (const auto& [id, seen] : m_LastSeen) {
        if (now - seen < kStaleHoldMs || !holdsLocked(id)) continue;
        releaseLocked(id, true);
        ++released;
    }
    m_StaleReleased.fetch_add(released, std::memory_order_relaxed);
    return released;
}

void FeedInputReplay::releaseLocked(int id, bool includeHold)
{
    for (auto it = m_Keys.begin(); it != m_Keys.end();) {
        auto mine = it->second.find(id);
        if (mine == it->second.end() || (mine->second && !includeHold)) {
            ++it;
            continue;
        }
        it->second.erase(mine);
        if (!it->second.empty()) {
            ++it;
            continue;
        }
        m_Sink.key(it->first, false, 0, 0, false);
        it = m_Keys.erase(it);
    }
    for (auto it = m_Buttons.begin(); it != m_Buttons.end();) {
        auto mine = it->second.find(id);
        if (mine == it->second.end() || (mine->second && !includeHold)) {
            ++it;
            continue;
        }
        it->second.erase(mine);
        if (!it->second.empty()) {
            ++it;
            continue;
        }
        m_Sink.mouseButton(false, it->first, false);
        it = m_Buttons.erase(it);
    }
    // A pen held down is held on purpose: a line being drawn.
    if (includeHold && m_PenOwner == id) penUpLocked();
    // A stick pushed and left there is held too: back to its rest, the pad
    // still plugged in.
    if (includeHold)
        for (int n = 0; n < kHostPads; ++n)
            if (m_Pads[n].id == id) padRestLocked(n);
}

void FeedInputReplay::penUpLocked()
{
    PenEvent up = m_LastPen;
    up.eventType = Pen::kUp;
    up.pressureOrDistance = 0.0f;
    up.buttons = 0;
    m_Sink.pen(up);
    m_PenOwner = -1;
}

void FeedInputReplay::releaseAll()
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    for (const auto& k : m_Keys)
        m_Sink.key(k.first, false, 0, 0, false);
    for (const auto& b : m_Buttons)
        m_Sink.mouseButton(false, b.first, false);
    m_Keys.clear();
    m_Buttons.clear();
    if (m_PenOwner >= 0) penUpLocked();
    for (int n = 0; n < kHostPads; ++n)
        if (m_Pads[n].id >= 0) padRemoveLocked(n);
}

void FeedInputReplay::reset()
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Keys.clear();
    m_Buttons.clear();
    m_PenOwner = -1;
    m_LastPen = PenEvent{};
    // The host forgot its pads with the session: kept here, at rest, to be
    // announced to the next one.
    for (HostPad& pad : m_Pads)
        pad.atRest = true;
}

bool FeedInputReplay::holds(int id) const
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    return holdsLocked(id);
}

bool FeedInputReplay::holdsLocked(int id) const
{
    if (m_PenOwner == id) return true;
    for (const auto& k : m_Keys)
        if (k.second.count(id)) return true;
    for (const auto& b : m_Buttons)
        if (b.second.count(id)) return true;
    for (const HostPad& pad : m_Pads)
        if (pad.id == id && !pad.atRest) return true;
    return false;
}

int FeedInputReplay::heldOnHost() const
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    return static_cast<int>(m_Keys.size() + m_Buttons.size());
}
