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

// What a stream's end notice may say beyond "the stream ended": that it ended
// because nobody used it for the idle time (session_idle_timeout_minutes,
// issue #68), and how long that was; or that whoever runs the stream sent this
// device away. Nothing else, ever: no machine, no account, no session, no
// count of devices. Built by the server, carried by
// the worker's command line, read again there through clean() before it
// reaches the page.
//
// (The name is the 0.5.0 one, when a booth's stream could be taken over with
// its PIN or after the idle time; no stream is taken over that way any more.)

#include <QJsonObject>
#include <QString>

namespace TakeoverNotice {

/// The idle time a notice may name, as session_idle_timeout_minutes allows it.
constexpr int kMaxIdleMinutes = 1440;

/// @p raw reduced to what a notice may carry: "reason" "idle", and
/// "idle_minutes" when it is a whole number from 1 to kMaxIdleMinutes; or
/// "reason" "sent_away" alone. Empty when it names no reason it knows: the
/// plain notice then.
inline QJsonObject clean(const QJsonObject& raw)
{
    const QString reason = raw.value(QStringLiteral("reason")).toString();
    if (reason == QLatin1String("sent_away")) return {{QStringLiteral("reason"), reason}};
    if (reason != QLatin1String("idle")) return {};
    QJsonObject out{{QStringLiteral("reason"), QStringLiteral("idle")}};
    const QJsonValue minutes = raw.value(QStringLiteral("idle_minutes"));
    if (minutes.isDouble()) {
        const double m = minutes.toDouble();
        if (m >= 1 && m <= kMaxIdleMinutes && m == static_cast<int>(m))
            out.insert(QStringLiteral("idle_minutes"), static_cast<int>(m));
    }
    return out;
}

/// A stream ended after nobody used it for @p idleMinutes.
inline QJsonObject idleEnd(int idleMinutes)
{
    return clean({{QStringLiteral("reason"), QStringLiteral("idle")},
                  {QStringLiteral("idle_minutes"), idleMinutes}});
}

/// The device was sent away from the stream it had joined.
inline QJsonObject sentAway()
{
    return clean({{QStringLiteral("reason"), QStringLiteral("sent_away")}});
}

} // namespace TakeoverNotice
