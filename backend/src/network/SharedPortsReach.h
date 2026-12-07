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

#include "IceMuxCore.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

/// How the shared ports are reached from outside, as the admin page says it
/// under "One shared port for streams". The server asks the configured STUN
/// server through each shared port that serves (IceMux::askStun), once at
/// start and when the admin asks again, and judges from the answers, the
/// router's holes and the router's outside address. Nothing here holds a
/// socket or a thread: IceMux, SharedPortsCheck, the tests and the fuzz
/// target call it. docs/design/ice-mux.md, « How far the shared ports reach »
namespace mw::icemux::reach {

inline constexpr size_t kTransactionIdSize = 12;
using TransactionId = mw::icemux::TransactionId;
static_assert(sizeof(TransactionId) == kTransactionIdSize, "a STUN transaction ID is 96 bits");

/// The STUN server of server.json ("stun_server"), as the agents get it:
/// "stun:host:port", "stun:host", "host:port" or "host" (port 3478). False
/// for anything else: another scheme ("stuns:", "turn:"), a query, a user, a
/// bracketed IPv6 address, an empty host or a port out of 1-65535. The host
/// is taken as written; it is resolved, and its address checked, elsewhere.
bool stunServerOf(std::string_view url, std::string* host, uint16_t* port);

/// When the server may ask: once a minute at most, whatever asks (the start,
/// the admin page), and one question at a time.
class Pace
{
public:
    static constexpr uint64_t kGapMs = 60'000;
    enum class May : uint8_t
    {
        Yes,
        Busy,    ///< a question is awaited
        TooSoon, ///< the last one began less than kGapMs ago
    };
    May may(uint64_t nowMs) const noexcept;
    /// How long until may() says yes; 0 when it does, or when busy.
    uint64_t waitMs(uint64_t nowMs) const noexcept;
    void began(uint64_t nowMs) noexcept;
    void ended() noexcept { m_Busy = false; }

private:
    bool m_Asked = false;
    bool m_Busy = false;
    uint64_t m_LastMs = 0;
};

/// A Binding request with no attribute at all: the 20 bytes of its header.
inline constexpr size_t kRequestSize = 20;
void writeRequest(uint8_t* out, const TransactionId& id) noexcept;

/// Whether `data` is a STUN Binding success response, and its transaction ID.
/// The header only: type, magic cookie, a length that the datagram holds.
bool successId(const uint8_t* data, size_t size, TransactionId* id) noexcept;

/// The XOR-MAPPED-ADDRESS of a Binding success response: IPv4 (8 bytes of
/// value) or IPv6 (20 bytes), its port and address taken out of the XOR. The
/// attributes are walked inside the length the header gives and inside the
/// datagram; nothing is allocated. False when it is missing or malformed. The
/// result's `via` is left 0.
bool mappedAddress(const uint8_t* data, size_t size, Peer* mapped) noexcept;

enum class Verdict : uint8_t
{
    Unknown,     ///< not asked yet, or the shared ports are not in use
    Reliable,    ///< a hole is held at a public router address STUN sees, or no NAT
    Risky,       ///< STUN answers, but no hole leads to the port from outside
    Unreachable, ///< no STUN answer through any shared port
    LanOnly,     ///< this server is LAN only: nothing is asked
};

/// The word the admin page gets: "unknown", "reliable", "risky",
/// "unreachable", "lan_only".
const char* name(Verdict verdict) noexcept;

/// What is known of one shared port that serves
struct PortSeen
{
    uint16_t port = 0;
    /// The router forwards this very port here (IceMuxPorts::announced)
    bool holeHeld = false;
    /// STUN answered through it, and where it saw the port
    bool answered = false;
    Peer mapped;
    /// The address STUN saw is one of this machine's own, at this port: no
    /// NAT between it and the server
    bool mappedIsHere = false;
};

/// `routerAddress`: the router's outside IPv4 address as it reports it, in
/// the first four bytes; `routerPublic`: whether that address is a public one
/// (tcp443::publicIpv4). Reliable when one port has an answer that shows no
/// NAT, or that shows the router's own public address while its hole is held;
/// Risky when some port has an answer and none is reliable; Unreachable when
/// no port has one, or none serves.
Verdict judge(bool lanOnly, bool routerPublic, const std::array<uint8_t, 4>& routerAddress,
              const std::vector<PortSeen>& ports) noexcept;

} // namespace mw::icemux::reach
