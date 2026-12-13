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

#include <QAbstractSocket>
#include <QHostAddress>
#include <QString>

/// The address someone typed in "Add manually", split into a host and a port.
struct HostAddressInput
{
    bool ok = false;
    QString host;
    quint16 port = 0;
};

namespace HostAddressInputDetail {
// 1 to 5 ASCII digits, 1 to 65535. No sign, no space.
inline bool parsePort(const QString& text, quint16& port)
{
    if (text.isEmpty() || text.size() > 5) return false;
    for (const QChar c : text) {
        if (c < QLatin1Char('0') || c > QLatin1Char('9')) return false;
    }
    bool ok = false;
    const uint value = text.toUInt(&ok);
    if (!ok || value < 1 || value > 65535) return false;
    port = static_cast<quint16>(value);
    return true;
}

inline bool isIpv6(const QString& text)
{
    const QHostAddress address(text);
    return !address.isNull() && address.protocol() == QAbstractSocket::IPv6Protocol;
}
} // namespace HostAddressInputDetail

/// Accepted forms: a name or an IPv4 address, either one with ":port"; a bare
/// IPv6 address; "[IPv6]" and "[IPv6]:port". Without a port the default one
/// applies. Anything else, including text that is not an address or a name
/// (spaces, control or invisible format characters, '/', '@', '?', '#', more
/// than 255 characters), is refused with ok = false.
inline HostAddressInput parseHostAddressInput(const QString& input, quint16 defaultPort)
{
    using namespace HostAddressInputDetail;

    HostAddressInput result;
    const QString text = input.trimmed();
    if (text.isEmpty() || text.size() > 255) return result;
    for (const QChar c : text) {
        if (c.isSpace() || c.category() == QChar::Other_Control ||
            c.category() == QChar::Other_Format || c == QLatin1Char('/') || c == QLatin1Char('@') ||
            c == QLatin1Char('?') || c == QLatin1Char('#')) {
            return result;
        }
    }

    quint16 port = defaultPort;
    QString host;

    if (text.startsWith(QLatin1Char('['))) {
        // "[IPv6]" or "[IPv6]:port". Only an IPv6 address may sit between the
        // brackets, so a name never gets there.
        const int close = text.indexOf(QLatin1Char(']'));
        if (close < 0) return result;
        host = text.mid(1, close - 1);
        if (!isIpv6(host)) return result;
        const QString rest = text.mid(close + 1);
        if (!rest.isEmpty()) {
            if (!rest.startsWith(QLatin1Char(':')) || !parsePort(rest.mid(1), port)) return result;
        }
    } else {
        if (text.contains(QLatin1Char('[')) || text.contains(QLatin1Char(']'))) return result;
        const int colons = text.count(QLatin1Char(':'));
        if (colons == 0) {
            host = text;
        } else if (colons == 1) {
            const int colon = text.indexOf(QLatin1Char(':'));
            host = text.left(colon);
            if (host.isEmpty() || !parsePort(text.mid(colon + 1), port)) return result;
        } else {
            // Two colons or more: a bare IPv6 address, on the default port.
            if (!isIpv6(text)) return result;
            host = text;
        }
    }

    result.ok = true;
    result.host = host;
    result.port = port;
    return result;
}
