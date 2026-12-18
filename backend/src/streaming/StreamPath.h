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

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <cmath>
#include <optional>

/// Which path a stream ended up on, and which rungs of its chain the page tried
/// before it. A rung names what was asked for: since the UDP rung of an Internet
/// browser also takes TCP on the shared ports, what won is told apart. Pure, so
/// that every rule is checked on its own.
namespace streampath {

/// The worker's line, exactly: {"event":"pair","via":"udp"|"tcp"}.
inline QJsonObject pairLine(bool tcp)
{
    return QJsonObject{
        {QStringLiteral("event"), QStringLiteral("pair")},
        {QStringLiteral("via"), tcp ? QStringLiteral("tcp") : QStringLiteral("udp")}};
}

/// "udp" or "tcp" from a worker's @p event; nothing for any line that is not
/// exactly pairLine's (another key, another value, another case).
inline std::optional<QString> readPair(const QJsonObject& event)
{
    if (event.size() != 2) return std::nullopt;
    if (event.value(QStringLiteral("event")) != QJsonValue(QStringLiteral("pair")))
        return std::nullopt;
    const QJsonValue via = event.value(QStringLiteral("via"));
    if (via == QJsonValue(QStringLiteral("udp"))) return QStringLiteral("udp");
    if (via == QJsonValue(QStringLiteral("tcp"))) return QStringLiteral("tcp");
    return std::nullopt;
}

/// The most rungs a page tells of; the chain is never longer.
constexpr int kMaxFailed = 4;
/// A rung's time is said in whole seconds, held to this.
constexpr int kMaxSeconds = 60;

struct Failed
{
    QString rung;
    int seconds = 0;
};

/// The rungs the page says failed before this attempt (its "failed_rungs":
/// [{"rung": <name>, "ms": <integer>}, …]). Only names of @p chain are kept,
/// with an integer time; any other entry is left out on its own, and anything
/// that is not such an array gives nothing. Never more than kMaxFailed.
inline QList<Failed> readFailed(const QJsonValue& value, const QStringList& chain)
{
    QList<Failed> out;
    if (!value.isArray()) return out;
    const QJsonArray entries = value.toArray();
    if (entries.size() > kMaxFailed) return out;
    for (const QJsonValue& entry : entries) {
        if (!entry.isObject()) continue;
        const QJsonObject o = entry.toObject();
        const QJsonValue rung = o.value(QStringLiteral("rung"));
        const QJsonValue ms = o.value(QStringLiteral("ms"));
        if (!rung.isString() || !ms.isDouble()) continue;
        const int at = chain.indexOf(rung.toString());
        if (at < 0) continue;
        const double n = ms.toDouble();
        if (!std::isfinite(n) || n != std::floor(n) || n < 0) continue;
        // The chain's own string, never the page's
        out.append({chain.at(at), static_cast<int>(qMin(std::round(n / 1000.0),
                                                        static_cast<double>(kMaxSeconds)))});
    }
    return out;
}

/// The log line's words for @p failed, built from kept values only.
inline QString describe(const QList<Failed>& failed)
{
    QStringList parts;
    for (const Failed& f : failed)
        parts.append(QStringLiteral("%1 after %2 s").arg(f.rung).arg(f.seconds));
    return parts.join(QStringLiteral(", "));
}

/// What a stream on rung @p mode went over, before the worker says: the
/// WebSocket rung has no pair.
inline QString viaOfMode(const QString& mode)
{
    return mode == QLatin1String("wss") ? QStringLiteral("ws") : QString();
}

} // namespace streampath
