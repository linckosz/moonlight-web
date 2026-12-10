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

#include "network/Tcp443Guard.h"
#include "server/NetClassify.h"

#include <QHostAddress>
#include <QString>

#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The router's outside address (as UPnP gives it), and what a host candidate
// copied there is for.
//
//  - A public IPv4 address: the copy is the one a browser anywhere on the
//    Internet aims at. It goes to every peer.
//  - A private one (RFC 1918, or link-local): the router this machine talks to
//    sits behind another one (an ISP box in router mode, then the user's own
//    router). Only a browser on the box's network reaches that address, and the
//    router forwards the held port here. So the copy goes to a browser behind
//    the same box only: one that showed, in this negotiation, a
//    server-reflexive candidate at this house's own public IPv4 (as this host's
//    STUN query sees it). Until it has, the copy waits; then it goes out once.
//  - Anything else (the provider's shared range 100.64/10, a loopback, an IPv6
//    address, nothing, something that does not parse): no copy at all.
//
// The same rule for the tunnel (ControlTunnel) and the streams
// (IceMuxPorts::announced, RelayBase).
namespace mw::ice::outerlan {

/// Whether `ip` is an IPv4 address in figures in RFC 1918 (10/8, 172.16/12,
/// 192.168/16) or link-local (169.254/16). Never 100.64/10, a loopback, a
/// public address, an IPv6 one, an IPv4-mapped form or anything that does not
/// parse.
inline bool isRouterLanAddress(const QString& ip)
{
    // Four groups of one to three figures and nothing else: no short form
    // ("10.1"), no IPv6 or IPv4-mapped form, no spaces.
    int dots = 0, run = 0;
    for (const QChar ch : ip) {
        if (ch == QLatin1Char('.')) {
            if (run == 0) return false;
            ++dots;
            run = 0;
        } else if (ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) {
            if (++run > 3) return false;
        } else {
            return false;
        }
    }
    if (dots != 3 || run == 0) return false;
    const QHostAddress address(ip);
    if (address.isNull() || address.protocol() != QAbstractSocket::IPv4Protocol) return false;
    return NetClassify::classify(ip) == NetClassify::Kind::Private;
}

enum class RouterAddress
{
    Public,   ///< copied for every peer
    OuterLan, ///< copied for a peer behind the same outer router only
    None,     ///< no copy
};

inline RouterAddress classifyRouterAddress(const QString& ip)
{
    if (mw::tcp443::publicIpv4(ip)) return RouterAddress::Public;
    if (isRouterLanAddress(ip)) return RouterAddress::OuterLan;
    return RouterAddress::None;
}

/// What the tunnel does with one IPv4 host candidate (UDP, or the passive TCP
/// listener's) given the router's outside address.
struct TunnelCopy
{
    bool copy = false;  ///< a copy at the router's address, on the mapped port
    bool held = false;  ///< sent only once the peer showed this house's address
    bool by443 = false; ///< and a copy on the router's TCP 443 (passive TCP only)
};

inline TunnelCopy tunnelCopy(const QString& routerIp, bool tcpPassive)
{
    TunnelCopy out;
    switch (classifyRouterAddress(routerIp)) {
    case RouterAddress::Public:
        out.copy = true;
        out.by443 = tcpPassive;
        break;
    case RouterAddress::OuterLan:
        out.copy = true;
        out.held = true;
        break;
    case RouterAddress::None: break;
    }
    return out;
}

/// Whether one remote candidate line ("candidate:…" or "a=candidate:…") is a
/// server-reflexive candidate at `ourPublicIpv4` (an IPv4 address in figures):
/// the browser that sent it leaves through the same public address as this
/// house. Host, peer-reflexive and relayed candidates never count.
inline bool remoteShowsOurPublicIpv4(std::string_view line, const QString& ourPublicIpv4)
{
    if (ourPublicIpv4.isEmpty() || ourPublicIpv4.contains(QLatin1Char(':'))) return false;
    const QHostAddress ours(ourPublicIpv4);
    if (ours.isNull() || ours.protocol() != QAbstractSocket::IPv4Protocol) return false;
    if (line.substr(0, 2) == "a=") line.remove_prefix(2);
    if (line.substr(0, 10) != "candidate:") return false;
    // candidate:<foundation> <component> <transport> <priority> <address> <port> typ <type> ...
    std::vector<std::string_view> tokens;
    size_t i = 0;
    while (i < line.size() && tokens.size() < 8) {
        while (i < line.size() && line[i] == ' ')
            ++i;
        const size_t start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\r' && line[i] != '\n')
            ++i;
        if (i > start) tokens.push_back(line.substr(start, i - start));
        if (i < line.size() && (line[i] == '\r' || line[i] == '\n')) break;
    }
    if (tokens.size() < 8 || tokens[6] != "typ" || tokens[7] != "srflx") return false;
    const QString address = QString::fromUtf8(tokens[4].data(), static_cast<int>(tokens[4].size()));
    if (address.contains(QLatin1Char(':'))) return false; // IPv6, or an IPv4-mapped form
    const QHostAddress theirs(address);
    return !theirs.isNull() && theirs.protocol() == QAbstractSocket::IPv4Protocol && theirs == ours;
}

/// One copy to send: the candidate line and its media id.
struct Copy
{
    std::string candidate;
    std::string mid;
};

/// The held copies of one negotiation: kept until the browser showed this
/// house's public address, then each sent once. A key says what a copy is
/// (its transport and port, HostCandidates.h publicCopyKey); a second copy
/// under the same key is never sent.
class Gate
{
public:
    /// A copy to send: returned at once when the gate is open and the key is
    /// new, held when it is closed, dropped when the key was seen.
    std::vector<Copy> offer(uint32_t key, Copy copy)
    {
        if (!m_Keys.insert(key).second) return {};
        if (m_Open) {
            ++m_Sent;
            return {std::move(copy)};
        }
        m_Held.push_back(std::move(copy));
        return {};
    }

    /// The browser showed this house's public address: the held copies, once.
    std::vector<Copy> open()
    {
        if (m_Open) return {};
        m_Open = true;
        std::vector<Copy> out;
        out.swap(m_Held);
        m_Sent += static_cast<int>(out.size());
        return out;
    }

    bool isOpen() const { return m_Open; }
    /// How many copies went out (for one log line, a count).
    int sent() const { return m_Sent; }

private:
    bool m_Open = false;
    int m_Sent = 0;
    std::set<uint32_t> m_Keys;
    std::vector<Copy> m_Held;
};

} // namespace mw::ice::outerlan
