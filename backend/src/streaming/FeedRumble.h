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

#include "mw/native/FeedInput.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

/// A GameStream host's rumble, sent by its feed to the one subscriber whose pad
/// it is (FeedPublisher::publishTo), under that subscriber's own number for
/// the pad. Written by the feed, read by the subscriber; both check the same
/// bounds: the pad 0 to 3, each motor 0 to 65535. Pure, header-only.
namespace feedrumble {

constexpr int kMotorMax = 65535;

inline bool inRange(int pad, int low, int high)
{
    return pad >= 0 && pad < mw::native::feed::kMaxPadsPerSubscriber && low >= 0 &&
           low <= kMotorMax && high >= 0 && high <= kMotorMax;
}

/// The control message for @p pad's motors. False, and nothing written, when
/// a value is out of range.
inline bool message(int pad, int low, int high, QJsonObject* out)
{
    if (!inRange(pad, low, high)) return false;
    *out = QJsonObject{{QStringLiteral("type"), QStringLiteral("rumble")},
                       {QStringLiteral("pad"), pad},
                       {QStringLiteral("low"), low},
                       {QStringLiteral("high"), high}};
    return true;
}

/// Read a rumble control message. False when it is not one, or a field is
/// missing, not a whole number, or out of range.
inline bool read(const QJsonObject& msg, int* pad, int* low, int* high)
{
    if (msg.value(QStringLiteral("type")).toString() != QLatin1String("rumble")) return false;
    const auto whole = [&msg](const char* key, int* out) {
        const QJsonValue v = msg.value(QLatin1String(key));
        if (!v.isDouble()) return false;
        const double d = v.toDouble();
        // Written so that NaN fails too, before any cast.
        if (!(d >= -1.0 && d <= kMotorMax + 1.0)) return false;
        if (d != static_cast<double>(static_cast<int>(d))) return false;
        *out = static_cast<int>(d);
        return true;
    };
    int p = 0, l = 0, h = 0;
    if (!whole("pad", &p) || !whole("low", &l) || !whole("high", &h)) return false;
    if (!inRange(p, l, h)) return false;
    *pad = p;
    *low = l;
    *high = h;
    return true;
}

} // namespace feedrumble
