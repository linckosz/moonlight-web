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
#include "FeedInputUplink.h"

#include <QByteArray>

#include <utility>
#include <vector>

namespace feed = mw::native::feed;

FeedInputUplink::FeedInputUplink(SendInput sendInput, SendAlive sendAlive)
    : m_SendInput(std::move(sendInput))
    , m_SendAlive(std::move(sendAlive))
{}

void FeedInputUplink::detach()
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_SendInput = nullptr;
    m_SendAlive = nullptr;
    m_Pads = {};
}

void FeedInputUplink::send(const feed::InputRecord& r)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    sendLocked(r);
}

void FeedInputUplink::sendLocked(const feed::InputRecord& r)
{
    // What the feed would cut this guest for never leaves: the same reading
    // the feed does, done here first.
    const std::vector<uint8_t> bytes = feed::encodeInput(r);
    feed::InputRecord check;
    if (!feed::decodeInput(bytes.data(), bytes.size(), check)) {
        m_Invalid.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (m_SendInput) m_SendInput(r);
}

void FeedInputUplink::key(short keyCode, bool down, char modifiers, char flags, bool hold)
{
    feed::InputRecord r;
    r.type = feed::InputType::Key;
    r.keyCode = keyCode;
    r.down = down;
    // Only the bits GameStream names: shift, ctrl, alt, meta; the one flag.
    r.modifiers = static_cast<uint8_t>(modifiers) & feed::kKeyModifiersMask;
    r.keyFlags = static_cast<uint8_t>(flags) & feed::kKeyFlagsMask;
    r.hold = hold;
    send(r);
}

void FeedInputUplink::text(const QString& text)
{
    // Whole characters only: a cut inside one would be malformed UTF-8.
    std::string chunk;
    const auto flush = [this, &chunk]() {
        if (chunk.empty()) return;
        feed::InputRecord r;
        r.type = feed::InputType::Text;
        r.text = chunk;
        send(r);
        chunk.clear();
    };
    for (int i = 0; i < text.size();) {
        const int width = text.at(i).isHighSurrogate() && i + 1 < text.size() ? 2 : 1;
        const QByteArray one = text.mid(i, width).toUtf8();
        i += width;
        if (one.isEmpty()) continue;
        if (chunk.size() + static_cast<size_t>(one.size()) > feed::kMaxTextBytes) flush();
        chunk.append(one.constData(), static_cast<size_t>(one.size()));
    }
    flush();
}

void FeedInputUplink::keyChar(const QString& ch, bool down)
{
    if (down) text(ch);
}

void FeedInputUplink::secureAttention()
{
    // GameStream has no message for it: the three keys, as MoonlightShim
    // sends them.
    constexpr short kCtrl = 0x11, kAlt = 0x12, kDelete = 0x2E;
    key(kCtrl, true, 0, 0, false);
    key(kAlt, true, 0, 0, false);
    key(kDelete, true, 0, 0, false);
    key(kDelete, false, 0, 0, false);
    key(kAlt, false, 0, 0, false);
    key(kCtrl, false, 0, 0, false);
}

void FeedInputUplink::mouseMove(short dx, short dy)
{
    feed::InputRecord r;
    r.type = feed::InputType::MouseMove;
    r.x = dx;
    r.y = dy;
    send(r);
}

void FeedInputUplink::mousePosition(short x, short y, short refW, short refH)
{
    feed::InputRecord r;
    r.type = feed::InputType::MousePos;
    r.x = x;
    r.y = y;
    r.refW = refW;
    r.refH = refH;
    send(r);
}

void FeedInputUplink::mouseButton(bool down, int button, bool hold)
{
    if (button < 1 || button > feed::kMouseButtonMax) {
        m_Invalid.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    feed::InputRecord r;
    r.type = feed::InputType::MouseButton;
    r.down = down;
    r.button = static_cast<uint8_t>(button);
    r.hold = hold;
    send(r);
}

void FeedInputUplink::scroll(short amount)
{
    feed::InputRecord r;
    r.type = feed::InputType::Scroll;
    r.amount = amount;
    send(r);
}

void FeedInputUplink::hscroll(short amount)
{
    feed::InputRecord r;
    r.type = feed::InputType::HScroll;
    r.amount = amount;
    send(r);
}

void FeedInputUplink::pen(const PenEvent& e)
{
    // A host that takes no pen events gets none: the page was told so too.
    if (!pen()) return;
    feed::InputRecord r;
    r.type = feed::InputType::Pen;
    r.penEvent = e.eventType;
    r.penTool = e.toolType;
    r.penButtons = e.buttons;
    r.penX = e.x;
    r.penY = e.y;
    r.penPressure = e.pressureOrDistance;
    r.penRotation = e.rotation;
    r.penTilt = e.tilt;
    send(r);
}

void FeedInputUplink::lockKeys(bool numLock, bool capsLock, bool scrollLock)
{
    feed::InputRecord r;
    r.type = feed::InputType::LockKeys;
    r.locks = static_cast<uint8_t>((numLock ? 0x01 : 0) | (capsLock ? 0x02 : 0) |
                                   (scrollLock ? 0x04 : 0));
    send(r);
}

bool FeedInputUplink::padIndex(int controllerNumber, uint8_t* index)
{
    if (controllerNumber < 0 || controllerNumber >= feed::kMaxPadsPerSubscriber) {
        m_PadsDropped.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    *index = static_cast<uint8_t>(controllerNumber);
    return true;
}

void FeedInputUplink::padArrival(int controllerNumber, uint8_t type, bool rumble)
{
    feed::InputRecord r;
    if (!padIndex(controllerNumber, &r.pad)) return;
    r.type = feed::InputType::PadArrival;
    // A type the wire does not name is an unknown pad, not a malformed one.
    r.padType = type <= feed::kPadTypeMax ? type : 0;
    r.padRumble = rumble;
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Pads[r.pad] = PadSeen{true, r.padType, r.padRumble};
    sendLocked(r);
}

void FeedInputUplink::padState(int controllerNumber, uint32_t buttons, uint8_t leftTrigger,
                               uint8_t rightTrigger, int16_t leftStickX, int16_t leftStickY,
                               int16_t rightStickX, int16_t rightStickY)
{
    feed::InputRecord r;
    if (!padIndex(controllerNumber, &r.pad)) return;
    r.type = feed::InputType::PadState;
    r.padButtons = buttons & feed::kPadButtonsMask;
    r.leftTrigger = leftTrigger;
    r.rightTrigger = rightTrigger;
    r.leftStickX = leftStickX;
    r.leftStickY = leftStickY;
    r.rightStickX = rightStickX;
    r.rightStickY = rightStickY;
    send(r);
}

void FeedInputUplink::padRemoval(int controllerNumber)
{
    feed::InputRecord r;
    if (!padIndex(controllerNumber, &r.pad)) return;
    r.type = feed::InputType::PadRemoval;
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Pads[r.pad] = PadSeen{};
    sendLocked(r);
}

void FeedInputUplink::replayPads()
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    for (size_t i = 0; i < m_Pads.size(); ++i) {
        if (!m_Pads[i].present) continue;
        feed::InputRecord r;
        r.type = feed::InputType::PadArrival;
        r.pad = static_cast<uint8_t>(i);
        r.padType = m_Pads[i].type;
        r.padRumble = m_Pads[i].rumble;
        sendLocked(r);
    }
}

void FeedInputUplink::release(bool includeHold)
{
    feed::InputRecord r;
    r.type = feed::InputType::Release;
    r.includeHold = includeHold;
    send(r);
}

InputWatchdog::Sink FeedInputUplink::routed(InputWatchdog::Sink local,
                                            std::function<FeedInputUplink*()> uplink)
{
    InputWatchdog::Sink sink;
    sink.releaseKey = [local, uplink](const InputWatchdog::HeldKey& k) {
        if (FeedInputUplink* up = uplink()) {
            up->key(k.keyCode, false, 0, k.flags, false);
            return;
        }
        if (local.releaseKey) local.releaseKey(k);
    };
    sink.releaseButton = [local, uplink](int button) {
        if (FeedInputUplink* up = uplink()) {
            up->mouseButton(false, button, false);
            return;
        }
        if (local.releaseButton) local.releaseButton(button);
    };
    sink.neutralizePad = [local, uplink](short controller, short mask) {
        if (FeedInputUplink* up = uplink()) {
            up->padState(controller, 0, 0, 0, 0, 0, 0, 0);
            return;
        }
        if (local.neutralizePad) local.neutralizePad(controller, mask);
    };
    sink.releaseChar = [local, uplink](const QString& ch, const CharKeyHints& hints) {
        if (uplink()) return;
        if (local.releaseChar) local.releaseChar(ch, hints);
    };
    sink.liftPen = [local, uplink]() {
        if (uplink()) return;
        if (local.liftPen) local.liftPen();
    };
    // Like the pen: a guest that sends up the pipe opens no touch of its own.
    sink.cancelTouch = [local, uplink]() {
        if (uplink()) return;
        if (local.cancelTouch) local.cancelTouch();
    };
    sink.released = [local, uplink](bool includeHold, bool keepModifiers) {
        if (FeedInputUplink* up = uplink()) {
            if (!keepModifiers) up->release(includeHold);
            return;
        }
        if (local.released) local.released(includeHold, keepModifiers);
    };
    return sink;
}

void FeedInputUplink::heartbeat(int64_t nowMs)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (m_LastAliveMs >= 0 && nowMs - m_LastAliveMs < kAliveEveryMs) return;
    if (!m_SendAlive) return;
    m_LastAliveMs = nowMs;
    m_SendAlive();
}
