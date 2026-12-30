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

#pragma once

// What a streaming session's client is allowed to send to the host.
//
// The owner's own sessions run unrestricted. A session shared with an invited
// player carries whatever the owner ticked when they created the share link,
// and the policy is fixed for the life of the worker — the popin freezes it
// before the link is ever usable.
//
// Enforced in the worker rather than in the page, because the page belongs to
// someone else and can send whatever JSON it likes. Deliberately dependency-free
// so both the relays and the codec helpers can hold one.

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <atomic>
#include <optional>

namespace InputMsg {

struct Policy
{
    bool gamepad = true;
    bool keyboardMouse = true;
    /// The HID passthrough (hidattach, hiddetach and the 'hid' channel): a
    /// device recreated on the host is more than a gamepad, so it has a switch
    /// of its own. The owner has it; an invited player only when the sharing
    /// board's box says so (absent reads as false in the worker).
    bool hid = true;
    /// A TV on plain HTTP (issue #42, server/LanHttp.h): whatever the switches
    /// above say, only the messages allowedPlainHttp() names act on the host,
    /// and the session is never unrestricted (no clipboard, no microphone).
    /// Set by the worker from its config; a later setPolicy moves the gamepad,
    /// the keyboard and the mouse, never this (policyFromCommand).
    bool plainHttp = false;

    bool unrestricted() const { return gamepad && keyboardMouse && !plainHttp; }
};

/// The messages a TV on plain HTTP may send: a gamepad, a keyboard, a mouse,
/// and what keeps its own stream running. A list rather than a rule, so that a
/// type added later is refused on this path until it is named here. Left out
/// on purpose: secureattention (Ctrl+Alt+Del), unblockinput (minimises every
/// window), clipboardpaste, the HID passthrough, and the bench's probes.
inline bool allowedPlainHttp(const QString& type)
{
    static const char* const kTypes[] = {
        // gamepad
        "gamepad", "gamepadconnect", "gamepaddisconnect",
        // keyboard
        "keydown", "keyup", "inputstate", "locksync", "textinput",
        // mouse
        "mousemove", "mousedown", "mouseup", "mousewheel", "mousehwheel", "cursormode",
        // its own stream
        "ping", "requestidr", "request_idr", "invalidateref", "framefloor", "clientrefresh",
        "clientbitrate", "clientfpscap", "clientstats", "linkstats", "decodequeue", "vsyncgrid",
        "fpsstep", "aroadnack", "aroadack", "codec_fallback", "cursorfollow"};
    for (const char* t : kTypes)
        if (type == QLatin1String(t)) return true;
    return false;
}

/// Whether a message of this type may act on the host under @p p.
///
/// Refused messages are dropped in silence — answering "forbidden" would tell a
/// probing client exactly which permissions it has. Channel housekeeping (ping,
/// keyframe requests) is never input and always passes, and so does
/// 'framefloor': it says how often a still picture should be re-sent to the
/// player watching, which is about their own view and not about acting on the
/// host — a view-only guest reading a document is precisely who needs it. The
/// 'inputstate' heartbeat carries both worlds, so it passes here and is
/// filtered field by field (see InputMessageCodec.h's filterHeldState). A
/// page's codec_fallback passes too: it only goes in the log (CodecFallbackLog).
/// And 'cursorfollow': it asks for where the host's pointer is, so the page can
/// draw it: what the guest sees, not what it does to the host.
inline bool allowed(const QString& type, const Policy& p)
{
    if (p.plainHttp && !allowedPlainHttp(type)) return false;
    if (type.startsWith(QLatin1String("gamepad"))) return p.gamepad;
    if (type.startsWith(QLatin1String("hid"))) return p.hid;
    if (type == QLatin1String("ping") || type == QLatin1String("requestidr") ||
        type == QLatin1String("request_idr") || type == QLatin1String("clientstats") ||
        type == QLatin1String("linkstats") || type == QLatin1String("invalidateref") ||
        type == QLatin1String("framefloor") || type == QLatin1String("clientrefresh") ||
        type == QLatin1String("clientbitrate") || type == QLatin1String("clientfpscap") ||
        type == QLatin1String("decodequeue") || type == QLatin1String("vsyncgrid") ||
        type == QLatin1String("fpsstep") || type == QLatin1String("codec_fallback") ||
        type == QLatin1String("cursorfollow"))
        return true;
    if (type == QLatin1String("inputstate")) return true;
    return p.keyboardMouse; // key*, mouse*, wheel, textinput, locksync, clipboard
}

/// inputcaps' `pen`: whether this player's pen reaches the host as a pen —
/// only where its pen messages pass at all, and on a host that takes one.
inline bool penCaps(const Policy& p, bool hostTakesPen)
{
    return hostTakesPen && allowed(QStringLiteral("pen"), p);
}

/// inputcaps' `touch`: whether this player's fingers reach the host as touch
/// contacts (issue #70) — under the mouse's rights like the pen, never on the
/// plain-HTTP path, and on a host that takes touch.
inline bool touchCaps(const Policy& p, bool hostTakesTouch)
{
    return hostTakesTouch && allowed(QStringLiteral("touch"), p);
}

/// A codec named in a page's codec_fallback, as the host logs it: one of the
/// codecs it streams, or "other" for anything else.
inline QString codecFallbackWord(const QJsonValue& v)
{
    const QString s = v.toString();
    for (const char* c : {"h264", "hevc", "av1"})
        if (s == QLatin1String(c)) return QString::fromLatin1(c);
    return QStringLiteral("other");
}

/// The log line for a page's codec_fallback ({from, to, hdr}): the codec it
/// leaves, the one it comes back in, and HDR only for a JSON true. Empty when
/// from or to is not a string, or hdr is there and not a bool.
inline QString codecFallbackLine(const QJsonObject& msg)
{
    const QJsonValue from = msg.value(QLatin1String("from"));
    const QJsonValue to = msg.value(QLatin1String("to"));
    const QJsonValue hdr = msg.value(QLatin1String("hdr"));
    if (!from.isString() || !to.isString() || !(hdr.isBool() || hdr.isUndefined())) return {};
    return codecFallbackWord(from) + QLatin1String(" -> ") + codecFallbackWord(to) +
           (hdr == QJsonValue(true) ? QLatin1String(" HDR") : QLatin1String(" SDR"));
}

/// A relay's record of a page's codec fallback: one line in its whole life.
/// The first message uses it up, a malformed one included, so a page sending
/// more cannot fill the log. Nothing else is done with the message.
class CodecFallbackLog
{
public:
    /// The line to log for @p msg, or nothing.
    std::optional<QString> take(const QJsonObject& msg)
    {
        if (m_Used.exchange(true)) return std::nullopt;
        QString line = codecFallbackLine(msg);
        if (line.isEmpty()) return std::nullopt;
        return line;
    }

private:
    std::atomic<bool> m_Used{false};
};

} // namespace InputMsg
