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

#include "server/EncodeGpuAsk.h"

#include "server/MultiSessionGate.h"
#include "server/SessionPool.h"
#include "server/StreamOwner.h"

#include <cmath>

namespace EncodeGpuAsk {

namespace {

/// @p value's "name" when it is a string of 1 to kMaxNameLength characters.
QString nameOf(const QJsonObject& value)
{
    const QJsonValue name = value.value(QStringLiteral("name"));
    if (!name.isString()) return QString();
    const QString text = name.toString();
    if (text.isEmpty() || text.size() > kMaxNameLength) return QString();
    return text;
}

} // namespace

QJsonObject physical(const QJsonValue& asked, const QJsonArray& options)
{
    if (!asked.isObject()) return {};
    const QJsonObject ask = asked.toObject();
    const QString name = nameOf(ask);
    const QJsonValue numberValue = ask.value(QStringLiteral("number"));
    if (name.isEmpty() || !numberValue.isDouble()) return {};
    const double number = numberValue.toDouble();
    if (number < 1 || number > kMaxNumber || number != std::floor(number)) return {};
    for (const QJsonValue& option : options) {
        const QJsonObject entry = option.toObject();
        if (entry.value(QStringLiteral("name")).toString() == name &&
            entry.value(QStringLiteral("number")).toInt() == static_cast<int>(number))
            return QJsonObject{{QStringLiteral("name"), entry.value(QStringLiteral("name"))},
                               {QStringLiteral("number"), entry.value(QStringLiteral("number"))}};
    }
    return {};
}

QString virtualDisplay(const QJsonValue& asked, const QJsonArray& names)
{
    if (!asked.isObject()) return QString();
    const QString name = nameOf(asked.toObject());
    if (name.isEmpty()) return QString();
    for (const QJsonValue& known : names)
        if (known.isString() && known.toString() == name) return known.toString();
    return QString();
}

bool isAsked(const QJsonValue& asked)
{
    return !asked.isUndefined() && !asked.isNull();
}

bool mayAsk(const SessionPool& pool, int ownSlot, const QString& hostUuid, int appId,
            const QString& screen, bool standby, const StreamOwner& requester)
{
    for (int i = 0; i < pool.size(); ++i) {
        if (i == ownSlot || !pool.live(i)) continue;
        const SessionPool::Slot& slot = pool.at(i);
        if (slot.hostUuid != hostUuid ||
            !MultiSessionGate::sameScreen(slot.appId, slot.screenKey, appId, screen))
            continue;
        if (!standby || !slot.owner.sameAs(requester)) return false;
    }
    return true;
}

void addTo(QJsonObject& cfg, const QJsonObject& entry)
{
    cfg.remove(QStringLiteral("encodeGpuName"));
    cfg.remove(QStringLiteral("encodeGpuNumber"));
    if (entry.isEmpty()) return;
    cfg[QStringLiteral("encodeGpuName")] = entry.value(QStringLiteral("name")).toString();
    cfg[QStringLiteral("encodeGpuNumber")] = entry.value(QStringLiteral("number")).toInt();
}

QString reported(const QJsonObject& event)
{
    return nameOf(event);
}

} // namespace EncodeGpuAsk
