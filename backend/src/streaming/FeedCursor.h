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

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1String>
#include <QString>

#include <cmath>

/// The host pointer's shape, sent by the shared feed to its subscribers. The
/// feed never draws the pointer into its picture: each page draws this shape
/// at its own mouse, as on a stream of its own. Written by the feed
/// (FeedPublisher::setCursorShape), read by each subscriber, which hands the
/// decoded image to its relay exactly as a session of its own would. Both
/// sides check the same bounds. Pure, header-only.
namespace feedcursor {

/// The largest image, base64, a shape may carry.
constexpr int kMaxPngBase64 = 64 * 1024;
/// Where the hotspot may sit in the image, in pixels.
constexpr int kMaxHotspot = 256;
/// Desktop pixels to frame pixels.
constexpr double kMinScale = 0.25;
constexpr double kMaxScale = 8.0;

/// The pointer names a host gives (CSS cursor keywords). Any other is dropped:
/// the page then draws the image.
inline bool knownKind(const QString& kind)
{
    static const char* const kKinds[] = {
        "default",     "text",      "wait",         "crosshair",     "nwse-resize",
        "nesw-resize", "ew-resize", "ns-resize",    "move",          "not-allowed",
        "pointer",     "progress",  "help",         "grab",          "grabbing",
        "copy",        "alias",     "context-menu", "vertical-text",
    };
    for (const char* k : kKinds)
        if (kind == QLatin1String(k)) return true;
    return false;
}

inline int clampHotspot(int v)
{
    return v < 0 ? 0 : (v > kMaxHotspot ? kMaxHotspot : v);
}

inline double clampScale(double s)
{
    return s < kMinScale ? kMinScale : (s > kMaxScale ? kMaxScale : s);
}

/// The message for a shape. False, and nothing written, when the image is too
/// large or the scale is not a number.
inline bool build(const QByteArray& png, int hotspotX, int hotspotY, bool visible,
                  const QString& kind, double scale, QJsonObject* out)
{
    if (!std::isfinite(scale)) return false;
    const QByteArray b64 = png.toBase64();
    if (b64.size() > kMaxPngBase64) return false;
    QJsonObject m{{QStringLiteral("type"), QStringLiteral("cursorShape")},
                  {QStringLiteral("visible"), visible},
                  {QStringLiteral("hotspotX"), clampHotspot(hotspotX)},
                  {QStringLiteral("hotspotY"), clampHotspot(hotspotY)},
                  {QStringLiteral("scale"), clampScale(scale)}};
    if (knownKind(kind)) m.insert(QStringLiteral("kind"), kind);
    if (!b64.isEmpty()) m.insert(QStringLiteral("png"), QString::fromLatin1(b64));
    *out = m;
    return true;
}

/// What a subscriber reads of a shape message.
struct Shape
{
    QByteArray png; ///< decoded; empty when the message carries none
    int hotspotX = 0;
    int hotspotY = 0;
    bool visible = false;
    QString kind; ///< empty, or one of knownKind()
    double scale = 1.0;
};

/// Read a shape message. False when it is not one, has a key it should not,
/// or a field of the wrong type: a hotspot that is not a whole finite number,
/// a scale that is not finite, an image too large or not valid base64.
inline bool read(const QJsonObject& msg, Shape* out)
{
    if (msg.value(QStringLiteral("type")).toString() != QLatin1String("cursorShape")) return false;
    for (auto it = msg.begin(); it != msg.end(); ++it) {
        const QString& key = it.key();
        if (key != QLatin1String("type") && key != QLatin1String("visible") &&
            key != QLatin1String("hotspotX") && key != QLatin1String("hotspotY") &&
            key != QLatin1String("scale") && key != QLatin1String("kind") &&
            key != QLatin1String("png"))
            return false;
    }
    Shape s;
    const QJsonValue visible = msg.value(QStringLiteral("visible"));
    if (!visible.isBool()) return false;
    s.visible = visible.toBool();
    const auto whole = [&msg](const char* key, int* v) {
        const QJsonValue j = msg.value(QLatin1String(key));
        if (!j.isDouble()) return false;
        const double d = j.toDouble();
        // Written so that NaN fails too, before any cast.
        if (!(d >= -1.0e6 && d <= 1.0e6)) return false;
        if (d != std::floor(d)) return false;
        *v = clampHotspot(static_cast<int>(d));
        return true;
    };
    if (!whole("hotspotX", &s.hotspotX) || !whole("hotspotY", &s.hotspotY)) return false;
    const QJsonValue scale = msg.value(QStringLiteral("scale"));
    if (!scale.isDouble() || !std::isfinite(scale.toDouble())) return false;
    s.scale = clampScale(scale.toDouble());
    if (msg.contains(QStringLiteral("kind"))) {
        const QJsonValue kind = msg.value(QStringLiteral("kind"));
        if (!kind.isString()) return false;
        if (knownKind(kind.toString())) s.kind = kind.toString();
    }
    if (msg.contains(QStringLiteral("png"))) {
        const QJsonValue png = msg.value(QStringLiteral("png"));
        if (!png.isString()) return false;
        const QString text = png.toString();
        if (text.size() > kMaxPngBase64) return false;
        if (!text.isEmpty()) {
            const auto decoded = QByteArray::fromBase64Encoding(
                text.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
            if (!decoded || decoded.decoded.isEmpty()) return false;
            s.png = decoded.decoded;
        }
    }
    *out = s;
    return true;
}

/// Where the pointer may be, in frame pixels, on either axis: past any frame
/// the feed encodes, with room for a pointer just off its edge.
constexpr double kMaxPosition = 16384.0;

/// The host pointer's position, sent by the feed to its subscribers next to
/// the shape: the hotspot, in frame pixels. Each guest's page that draws the
/// pointer where the host has it (a guest whose mouse is captured, a viewer
/// without the mouse) places it there. `visible` false: the pointer left the
/// picture or the host hides it, and the coordinates mean nothing.
struct Position
{
    double x = 0.0;
    double y = 0.0;
    bool visible = false;
};

/// The message for a position. False, and nothing written, when a coordinate
/// is not a number. A hidden pointer is at 0,0: where it is off the picture
/// is not the guests' to know.
inline bool buildPosition(double x, double y, bool visible, QJsonObject* out)
{
    if (!std::isfinite(x) || !std::isfinite(y)) return false;
    if (!visible) x = y = 0.0;
    const auto clamp = [](double v) {
        return v < -kMaxPosition ? -kMaxPosition : (v > kMaxPosition ? kMaxPosition : v);
    };
    *out = QJsonObject{{QStringLiteral("type"), QStringLiteral("cursorPos")},
                       {QStringLiteral("x"), clamp(x)},
                       {QStringLiteral("y"), clamp(y)},
                       {QStringLiteral("visible"), visible}};
    return true;
}

/// Read a position message. False when it is not one, has a key it should
/// not, or a field of the wrong type: a coordinate that is not a finite number
/// within kMaxPosition, a visibility that is not a boolean.
inline bool readPosition(const QJsonObject& msg, Position* out)
{
    if (msg.value(QStringLiteral("type")).toString() != QLatin1String("cursorPos")) return false;
    for (auto it = msg.begin(); it != msg.end(); ++it) {
        const QString& key = it.key();
        if (key != QLatin1String("type") && key != QLatin1String("x") &&
            key != QLatin1String("y") && key != QLatin1String("visible"))
            return false;
    }
    const QJsonValue visible = msg.value(QStringLiteral("visible"));
    if (!visible.isBool()) return false;
    const auto coordinate = [&msg](const char* key, double* v) {
        const QJsonValue j = msg.value(QLatin1String(key));
        if (!j.isDouble()) return false;
        const double d = j.toDouble();
        // Written so that NaN fails too.
        if (!(d >= -kMaxPosition && d <= kMaxPosition)) return false;
        *v = d;
        return true;
    };
    Position p;
    p.visible = visible.toBool();
    if (!coordinate("x", &p.x) || !coordinate("y", &p.y)) return false;
    *out = p;
    return true;
}

} // namespace feedcursor
