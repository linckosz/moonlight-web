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
#include <QString>

#include <cstdint>

// The GameStream service this machine advertises itself, seen by its own mDNS
// browse (ComputerManager::onMdnsServiceAdded).
//
// To add a host seen over mDNS, its .local name is resolved over mDNS too. On
// the machine that advertises that name, the answer to its own question may
// not come back; for that one service the host is asked on the loopback
// address instead, at Sunshine's own HTTP port.
//
// Only when both hold:
//  - the label before ".local" is this machine's host name, case aside (an
//    Avahi conflict name such as "name-2.local" is not taken: it may well be
//    another machine);
//  - the port the service announces is Sunshine's HTTP port. A service on the
//    LAN can carry any name and any port; the loopback request never goes to a
//    port it names.
// Anything else takes the usual path: resolve the name, ask that address.
namespace MdnsSelf {

/// Sunshine's GameStream HTTP port (NvAddress.h's MW_HTTP_PORT).
inline constexpr uint16_t kSunshineHttpPort = 47989;

/// At most this many mDNS names are resolved at the same time; a service seen
/// beyond it is counted and left for the next window.
inline constexpr int kPendingMax = 32;

/// Whether `mdnsHostname` ("name.local" or "name.local.") names this machine,
/// whose host name is `localHostName` (QHostInfo::localHostName()).
inline bool namesThisMachine(const QByteArray& mdnsHostname, const QString& localHostName)
{
    QString name = QString::fromUtf8(mdnsHostname);
    if (name.endsWith(QLatin1Char('.'))) name.chop(1);
    if (!name.endsWith(QLatin1String(".local"), Qt::CaseInsensitive)) return false;
    name.chop(6);
    QString local = localHostName;
    // A host name given with a domain ("pc.lan"): its first label.
    const int dot = local.indexOf(QLatin1Char('.'));
    if (dot >= 0) local.truncate(dot);
    if (name.isEmpty() || local.isEmpty()) return false;
    return name.compare(local, Qt::CaseInsensitive) == 0;
}

/// Whether the service is asked on the loopback address (see above).
inline bool askedOnLoopback(const QByteArray& mdnsHostname, uint16_t srvPort,
                            const QString& localHostName)
{
    return srvPort == kSunshineHttpPort && namesThisMachine(mdnsHostname, localHostName);
}

} // namespace MdnsSelf
