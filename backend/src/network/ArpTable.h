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
#include <QHostAddress>
#include <QList>
#include <QString>

namespace ArpTable {

/// The MAC of the IPv4 address @p ip in the text of Linux's /proc/net/arp:
/// 6 bytes, or empty when no complete entry names it.
inline QByteArray macFor(const QByteArray& procNetArp, const QString& ip)
{
    constexpr uint kComplete = 0x2; // ATF_COM
    const QHostAddress wanted(ip);
    if (wanted.protocol() != QAbstractSocket::IPv4Protocol) return {};

    // Columns: IP address, HW type, Flags, HW address, Mask, Device.
    const QList<QByteArray> lines = procNetArp.split('\n');
    for (const QByteArray& line : lines) {
        const QList<QByteArray> columns = line.simplified().split(' ');
        if (columns.size() < 4) continue;
        if (QHostAddress(QString::fromLatin1(columns.at(0))) != wanted) continue;
        if (!(columns.at(2).toUInt(nullptr, 16) & kComplete)) continue;

        const QList<QByteArray> parts = columns.at(3).split(':');
        if (parts.size() != 6) continue;
        QByteArray mac;
        for (const QByteArray& part : parts) {
            bool ok = false;
            const uint byte = part.toUInt(&ok, 16);
            if (!ok || byte > 0xFF) break;
            mac.append(static_cast<char>(byte));
        }
        if (mac.size() == 6 && mac != QByteArray(6, '\0')) return mac;
    }
    return {};
}

} // namespace ArpTable
