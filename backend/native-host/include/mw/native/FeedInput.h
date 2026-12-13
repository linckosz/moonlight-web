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

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
//  A subscriber's input, on the feed's pipe (Kind::Input).
//
//  When the feed's stream comes from a host that is not this machine, a
//  subscriber's worker cannot press anything itself: what its browser sends
//  goes up the pipe, and the feed replays it in its one session with the
//  host. This is how one such input travels: one record per message, its type
//  in the first byte, then fields of a FIXED size for that type, little-endian.
//  Only text has a length of its own, and a small one.
//
//  Read as coming from a process that may be lying: every type, size and range
//  is checked here, and a record that fails any of them is malformed — its
//  subscriber is cut, never the feed. What a subscriber may send at all is its
//  class (Rights), which the server gives with its token, never the
//  subscriber itself.
//
//  Pure, free of the pipe and of Qt, so both ends and their tests share it.
// ─────────────────────────────────────────────────────────────────────────────

namespace mw::native::feed {

enum class InputType : uint8_t
{
    Key = 1,         ///< code i16, down, modifiers, flags, hold
    MouseMove = 2,   ///< dx i16, dy i16
    MousePos = 3,    ///< x i16, y i16, refW i16, refH i16
    MouseButton = 4, ///< down, button (1-5), hold
    Scroll = 5,      ///< amount i16
    HScroll = 6,     ///< amount i16
    Text = 7,        ///< UTF-8, 1 to kMaxTextBytes bytes
    Pen = 8,         ///< event, tool, buttons, x f32, y f32, pressure f32, rotation u16, tilt
    PadArrival = 9,  ///< local index (0-3), type, rumble
    PadState = 10,   ///< local index, buttons u32, lt, rt, lsx, lsy, rsx, rsy (i16)
    PadRemoval = 11, ///< local index
    LockKeys = 12,   ///< bits: 1 num, 2 caps, 4 scroll
    Release = 13,    ///< release what this subscriber holds; includeHold
};

/// The longest text one record carries, in bytes.
constexpr size_t kMaxTextBytes = 64;
/// The most pads one subscriber has: its local indexes are 0 to this, less one.
constexpr uint8_t kMaxPadsPerSubscriber = 4;
/// The largest Input payload: a text record at its longest.
constexpr uint32_t kMaxInputPayload = 1 + kMaxTextBytes;

/// The pen's ranges, as the pen packet has them (PenInput.h has the same).
constexpr uint8_t kPenHover = 0x00, kPenDown = 0x01, kPenUp = 0x02, kPenMove = 0x03,
                  kPenHoverLeave = 0x06;
constexpr uint8_t kPenToolMax = 0x02;
constexpr uint8_t kPenButtonsMask = 0x07;
constexpr uint16_t kPenRotationUnknown = 0xFFFF;
constexpr uint16_t kPenRotationMax = 359;
constexpr uint8_t kPenTiltUnknown = 0xFF;
constexpr uint8_t kPenTiltMax = 90;
/// LI_CTYPE_UNKNOWN .. LI_CTYPE_NINTENDO.
constexpr uint8_t kPadTypeMax = 3;
/// The highest mouse button (LI's X2).
constexpr uint8_t kMouseButtonMax = 5;
/// MODIFIER_SHIFT | _CTRL | _ALT | _META.
constexpr uint8_t kKeyModifiersMask = 0x0F;
/// SS_KBE_FLAG_NON_NORMALIZED, the one key flag there is.
constexpr uint8_t kKeyFlagsMask = 0x01;
/// Every pad button LI names: the d-pad to the special button (0x0001-0x0400),
/// A B X Y (0xF000), the paddles, the touchpad and misc (0x010000-0x200000).
constexpr uint32_t kPadButtonsMask = 0x3FF7FFu;

/// What a subscriber may send, given by the server with its token.
enum class Rights : uint8_t
{
    /// Nothing: it watches.
    Watch = 0,
    /// Its pads only.
    Pad = 1,
    /// Everything a stream's input may be.
    Full = 2,
    /// Keyboard, mouse, pen and text, but no pad. Numbered after Full, so the
    /// number says nothing of which class gives more (lowers() does).
    Desk = 3,
};

/// Whether @p type is one of a pad's records.
inline bool isPad(InputType type)
{
    return type == InputType::PadArrival || type == InputType::PadState ||
           type == InputType::PadRemoval;
}

/// Whether a subscriber of class @p rights may send @p type. What it may not is
/// dropped and counted, without cutting it: a watcher's page may well go on
/// sending for a moment after its class went down.
inline bool allowed(Rights rights, InputType type)
{
    switch (rights) {
    case Rights::Watch: return false;
    case Rights::Pad: return isPad(type) || type == InputType::Release;
    case Rights::Full: return true;
    case Rights::Desk: return !isPad(type);
    }
    return false;
}

/// Whether going from @p from to @p to takes away anything @p from allowed:
/// then what the subscriber held is let go of.
inline bool lowers(Rights from, Rights to)
{
    const auto pads = [](Rights r) { return r == Rights::Pad || r == Rights::Full; };
    const auto desk = [](Rights r) { return r == Rights::Desk || r == Rights::Full; };
    return (pads(from) && !pads(to)) || (desk(from) && !desk(to));
}

/// One input, read. Only the fields of its type mean anything.
struct InputRecord
{
    InputType type = InputType::Release;
    // Key
    int16_t keyCode = 0;
    uint8_t modifiers = 0;
    uint8_t keyFlags = 0;
    // Key, MouseButton
    bool down = false;
    bool hold = false;
    // MouseButton
    uint8_t button = 0;
    // MouseMove (x, y as dx, dy), MousePos, Pen as fractions below
    int16_t x = 0;
    int16_t y = 0;
    int16_t refW = 0;
    int16_t refH = 0;
    // Scroll, HScroll
    int16_t amount = 0;
    // Text
    std::string text;
    // Pen
    uint8_t penEvent = kPenHover;
    uint8_t penTool = 0;
    uint8_t penButtons = 0;
    float penX = 0.0f;
    float penY = 0.0f;
    float penPressure = 0.0f;
    uint16_t penRotation = kPenRotationUnknown;
    uint8_t penTilt = kPenTiltUnknown;
    // PadArrival, PadState, PadRemoval
    uint8_t pad = 0; ///< the subscriber's own index, 0 to kMaxPadsPerSubscriber - 1
    uint8_t padType = 0;
    bool padRumble = false;
    uint32_t padButtons = 0;
    uint8_t leftTrigger = 0;
    uint8_t rightTrigger = 0;
    int16_t leftStickX = 0;
    int16_t leftStickY = 0;
    int16_t rightStickX = 0;
    int16_t rightStickY = 0;
    // LockKeys
    uint8_t locks = 0;
    // Release
    bool includeHold = false;
};

namespace detail {

/// The fixed size of a record of @p type, type byte included; 0 for text (whose
/// size is its own) and for a type this build does not know.
inline size_t inputSize(uint8_t type)
{
    switch (static_cast<InputType>(type)) {
    case InputType::Key: return 7;
    case InputType::MouseMove: return 5;
    case InputType::MousePos: return 9;
    case InputType::MouseButton: return 4;
    case InputType::Scroll: return 3;
    case InputType::HScroll: return 3;
    case InputType::Text: return 0;
    case InputType::Pen: return 19;
    case InputType::PadArrival: return 4;
    case InputType::PadState: return 16;
    case InputType::PadRemoval: return 2;
    case InputType::LockKeys: return 2;
    case InputType::Release: return 2;
    }
    return 0;
}

inline void putI16(std::vector<uint8_t>& out, int16_t v)
{
    const auto u = static_cast<uint16_t>(v);
    out.push_back(static_cast<uint8_t>(u));
    out.push_back(static_cast<uint8_t>(u >> 8));
}
inline void putU32(std::vector<uint8_t>& out, uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
inline void putF32(std::vector<uint8_t>& out, float f)
{
    uint32_t u = 0;
    static_assert(sizeof(u) == sizeof(f));
    std::memcpy(&u, &f, sizeof(u));
    putU32(out, u);
}
inline int16_t getI16(const uint8_t* p)
{
    return static_cast<int16_t>(static_cast<uint16_t>(p[0] | (p[1] << 8)));
}
inline uint32_t getU32(const uint8_t* p)
{
    uint32_t v = 0;
    for (int i = 3; i >= 0; --i)
        v = (v << 8) | p[i];
    return v;
}
inline float getF32(const uint8_t* p)
{
    const uint32_t u = getU32(p);
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

/// Strict UTF-8: no overlong form, no surrogate, nothing past U+10FFFF, no NUL.
inline bool validUtf8(const uint8_t* p, size_t n)
{
    size_t i = 0;
    while (i < n) {
        const uint8_t c = p[i];
        if (c == 0) return false;
        if (c < 0x80) {
            ++i;
            continue;
        }
        size_t len = 0;
        uint32_t cp = 0;
        if ((c & 0xE0) == 0xC0) {
            len = 2;
            cp = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            len = 4;
            cp = c & 0x07;
        } else {
            return false;
        }
        if (i + len > n) return false;
        for (size_t k = 1; k < len; ++k) {
            if ((p[i + k] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (p[i + k] & 0x3F);
        }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000))
            return false;
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += len;
    }
    return true;
}

inline bool isBool(uint8_t v)
{
    return v <= 1;
}

inline bool unitFraction(float v)
{
    return std::isfinite(v) && v >= 0.0f && v <= 1.0f;
}

} // namespace detail

/// One record as a payload. Nothing is checked here: the reading end checks.
inline std::vector<uint8_t> encodeInput(const InputRecord& r)
{
    using namespace detail;
    std::vector<uint8_t> out;
    out.reserve(32);
    out.push_back(static_cast<uint8_t>(r.type));
    switch (r.type) {
    case InputType::Key:
        putI16(out, r.keyCode);
        out.push_back(r.down ? 1 : 0);
        out.push_back(r.modifiers);
        out.push_back(r.keyFlags);
        out.push_back(r.hold ? 1 : 0);
        break;
    case InputType::MouseMove:
        putI16(out, r.x);
        putI16(out, r.y);
        break;
    case InputType::MousePos:
        putI16(out, r.x);
        putI16(out, r.y);
        putI16(out, r.refW);
        putI16(out, r.refH);
        break;
    case InputType::MouseButton:
        out.push_back(r.down ? 1 : 0);
        out.push_back(r.button);
        out.push_back(r.hold ? 1 : 0);
        break;
    case InputType::Scroll:
    case InputType::HScroll: putI16(out, r.amount); break;
    case InputType::Text: out.insert(out.end(), r.text.begin(), r.text.end()); break;
    case InputType::Pen:
        out.push_back(r.penEvent);
        out.push_back(r.penTool);
        out.push_back(r.penButtons);
        putF32(out, r.penX);
        putF32(out, r.penY);
        putF32(out, r.penPressure);
        out.push_back(static_cast<uint8_t>(r.penRotation));
        out.push_back(static_cast<uint8_t>(r.penRotation >> 8));
        out.push_back(r.penTilt);
        break;
    case InputType::PadArrival:
        out.push_back(r.pad);
        out.push_back(r.padType);
        out.push_back(r.padRumble ? 1 : 0);
        break;
    case InputType::PadState:
        out.push_back(r.pad);
        putU32(out, r.padButtons);
        out.push_back(r.leftTrigger);
        out.push_back(r.rightTrigger);
        putI16(out, r.leftStickX);
        putI16(out, r.leftStickY);
        putI16(out, r.rightStickX);
        putI16(out, r.rightStickY);
        break;
    case InputType::PadRemoval: out.push_back(r.pad); break;
    case InputType::LockKeys: out.push_back(r.locks); break;
    case InputType::Release: out.push_back(r.includeHold ? 1 : 0); break;
    }
    return out;
}

/// Read one record off a whole payload of @p size bytes. False for anything
/// malformed — an unknown type, a size not its type's, a value out of its
/// range —, with @p why saying which; @p out is then left as it was.
inline bool decodeInput(const uint8_t* data, size_t size, InputRecord& out,
                        std::string* why = nullptr)
{
    using namespace detail;
    auto bad = [why](const char* reason) {
        if (why) *why = reason;
        return false;
    };
    if (!data || size == 0) return bad("an empty input");
    const uint8_t t = data[0];
    if (t < static_cast<uint8_t>(InputType::Key) || t > static_cast<uint8_t>(InputType::Release))
        return bad("an unknown kind of input");
    InputRecord r;
    r.type = static_cast<InputType>(t);
    const uint8_t* p = data + 1;
    if (r.type == InputType::Text) {
        const size_t n = size - 1;
        if (n == 0 || n > kMaxTextBytes) return bad("a text of no allowed length");
        if (!validUtf8(p, n)) return bad("a text that is not UTF-8");
        r.text.assign(reinterpret_cast<const char*>(p), n);
        out = std::move(r);
        return true;
    }
    if (size != inputSize(t)) return bad("an input of another size than its kind's");
    switch (r.type) {
    case InputType::Key:
        r.keyCode = getI16(p);
        if (!isBool(p[2]) || !isBool(p[5])) return bad("a key with a flag that is not 0 or 1");
        r.down = p[2] == 1;
        r.modifiers = p[3];
        r.keyFlags = p[4];
        if (r.modifiers & ~kKeyModifiersMask) return bad("a key modifier there is not");
        if (r.keyFlags & ~kKeyFlagsMask) return bad("a key flag there is not");
        r.hold = p[5] == 1;
        break;
    case InputType::MouseMove:
        r.x = getI16(p);
        r.y = getI16(p + 2);
        break;
    case InputType::MousePos:
        r.x = getI16(p);
        r.y = getI16(p + 2);
        r.refW = getI16(p + 4);
        r.refH = getI16(p + 6);
        if (r.refW < 1 || r.refH < 1) return bad("a position against no picture");
        if (r.x < 0 || r.y < 0 || r.x > r.refW || r.y > r.refH)
            return bad("a position outside its picture");
        break;
    case InputType::MouseButton:
        if (!isBool(p[0]) || !isBool(p[2])) return bad("a button with a flag that is not 0 or 1");
        r.down = p[0] == 1;
        r.button = p[1];
        r.hold = p[2] == 1;
        if (r.button < 1 || r.button > kMouseButtonMax) return bad("a mouse button out of range");
        break;
    case InputType::Scroll:
    case InputType::HScroll: r.amount = getI16(p); break;
    case InputType::Pen:
        r.penEvent = p[0];
        r.penTool = p[1];
        r.penButtons = p[2];
        r.penX = getF32(p + 3);
        r.penY = getF32(p + 7);
        r.penPressure = getF32(p + 11);
        r.penRotation = static_cast<uint16_t>(p[15] | (p[16] << 8));
        r.penTilt = p[17];
        if (r.penEvent != kPenHover && r.penEvent != kPenDown && r.penEvent != kPenUp &&
            r.penEvent != kPenMove && r.penEvent != kPenHoverLeave)
            return bad("a pen event out of range");
        if (r.penTool > kPenToolMax) return bad("a pen tool out of range");
        if (r.penButtons & ~kPenButtonsMask) return bad("a pen button the pen has not got");
        if (!unitFraction(r.penX) || !unitFraction(r.penY) || !unitFraction(r.penPressure))
            return bad("a pen position or pressure out of 0..1");
        if (r.penRotation != kPenRotationUnknown && r.penRotation > kPenRotationMax)
            return bad("a pen rotation out of range");
        if (r.penTilt != kPenTiltUnknown && r.penTilt > kPenTiltMax)
            return bad("a pen tilt out of range");
        break;
    case InputType::PadArrival:
        r.pad = p[0];
        r.padType = p[1];
        if (!isBool(p[2])) return bad("a pad with a flag that is not 0 or 1");
        r.padRumble = p[2] == 1;
        if (r.padType > kPadTypeMax) return bad("a pad of an unknown type");
        break;
    case InputType::PadState:
        r.pad = p[0];
        r.padButtons = getU32(p + 1);
        r.leftTrigger = p[5];
        r.rightTrigger = p[6];
        r.leftStickX = getI16(p + 7);
        r.leftStickY = getI16(p + 9);
        r.rightStickX = getI16(p + 11);
        r.rightStickY = getI16(p + 13);
        if (r.padButtons & ~kPadButtonsMask) return bad("a pad button there is not");
        break;
    case InputType::PadRemoval: r.pad = p[0]; break;
    case InputType::LockKeys:
        r.locks = p[0];
        if (r.locks & ~0x07u) return bad("a lock key that is none of the three");
        break;
    case InputType::Release:
        if (!isBool(p[0])) return bad("a release with a flag that is not 0 or 1");
        r.includeHold = p[0] == 1;
        break;
    case InputType::Text: break;
    }
    if ((r.type == InputType::PadArrival || r.type == InputType::PadState ||
         r.type == InputType::PadRemoval) &&
        r.pad >= kMaxPadsPerSubscriber)
        return bad("a pad index past the subscriber's own");
    out = std::move(r);
    return true;
}

/// A subscriber's allowance of input messages: a bucket of kCapacity, filled
/// at kPerSecond — a 1000 Hz mouse and four pads at 250 Hz, with room to
/// spare. Empty: the subscriber sends faster than any person, and is cut.
/// Single-threaded: the pipe's thread only.
class InputBucket
{
public:
    static constexpr double kCapacity = 4000.0;
    static constexpr double kPerSecond = 2000.0;

    /// One message at @p nowUs (a steady clock, µs). False once the bucket is
    /// empty.
    bool take(int64_t nowUs)
    {
        if (m_LastUs >= 0 && nowUs > m_LastUs) {
            m_Level += static_cast<double>(nowUs - m_LastUs) * kPerSecond / 1e6;
            if (m_Level > kCapacity) m_Level = kCapacity;
        }
        if (m_LastUs < 0 || nowUs > m_LastUs) m_LastUs = nowUs;
        if (m_Level < 1.0) return false;
        m_Level -= 1.0;
        return true;
    }

private:
    double m_Level = kCapacity;
    int64_t m_LastUs = -1;
};

} // namespace mw::native::feed
