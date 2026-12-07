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
#include "SharedPortsReach.h"

#include <cstring>

namespace mw::icemux::reach {

namespace {

constexpr uint8_t kCookie[4] = {0x21, 0x12, 0xA4, 0x42};
constexpr uint16_t kBindingRequest = 0x0001;
constexpr uint16_t kBindingSuccess = 0x0101;
constexpr uint16_t kXorMappedAddress = 0x0020;
constexpr size_t kHeader = 20;

uint16_t read16(const uint8_t* p) noexcept
{
    return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

/// The header of a STUN message of `type` that the datagram holds whole: its
/// attributes' length, or -1.
long bodyOf(const uint8_t* data, size_t size, uint16_t type) noexcept
{
    if (!data || size < kHeader) return -1;
    if (read16(data) != type) return -1;
    if (std::memcmp(data + 4, kCookie, 4) != 0) return -1;
    const size_t length = read16(data + 2);
    if ((length & 3) != 0 || length > size - kHeader) return -1;
    return static_cast<long>(length);
}

} // namespace

void writeRequest(uint8_t* out, const TransactionId& id) noexcept
{
    out[0] = static_cast<uint8_t>(kBindingRequest >> 8);
    out[1] = static_cast<uint8_t>(kBindingRequest);
    out[2] = 0;
    out[3] = 0;
    std::memcpy(out + 4, kCookie, 4);
    std::memcpy(out + 8, id.data(), id.size());
}

bool successId(const uint8_t* data, size_t size, TransactionId* id) noexcept
{
    if (bodyOf(data, size, kBindingSuccess) < 0) return false;
    if (id) std::memcpy(id->data(), data + 8, id->size());
    return true;
}

bool mappedAddress(const uint8_t* data, size_t size, Peer* mapped) noexcept
{
    const long body = bodyOf(data, size, kBindingSuccess);
    if (body < 0 || !mapped) return false;
    const uint8_t* at = data + kHeader;
    const uint8_t* const end = at + body;
    while (end - at >= 4) {
        const uint16_t type = read16(at);
        const size_t length = read16(at + 2);
        const size_t padded = (length + 3) & ~size_t(3);
        if (padded > static_cast<size_t>(end - at) - 4) return false;
        const uint8_t* value = at + 4;
        if (type == kXorMappedAddress) {
            if (length < 4 || value[0] != 0) return false;
            Peer out;
            out.port = static_cast<uint16_t>(read16(value + 2) ^ 0x2112);
            if (value[1] == 0x01 && length == 8) {
                out.family = 4;
                for (size_t i = 0; i < 4; ++i)
                    out.address[i] = static_cast<uint8_t>(value[4 + i] ^ kCookie[i]);
            } else if (value[1] == 0x02 && length == 20) {
                out.family = 6;
                for (size_t i = 0; i < 16; ++i) {
                    // The cookie, then the transaction ID
                    const uint8_t mask = i < 4 ? kCookie[i] : data[8 + (i - 4)];
                    out.address[i] = static_cast<uint8_t>(value[4 + i] ^ mask);
                }
            } else {
                return false;
            }
            *mapped = out;
            return true;
        }
        at += 4 + padded;
    }
    return false;
}

bool stunServerOf(std::string_view url, std::string* host, uint16_t* port)
{
    std::string_view rest = url;
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    const auto startsWith = [&](std::string_view s, std::string_view prefix) {
        if (s.size() < prefix.size()) return false;
        for (size_t i = 0; i < prefix.size(); ++i)
            if (lower(s[i]) != prefix[i]) return false;
        return true;
    };
    // Another scheme ("stuns:", "turn:") is left as "name:port" with a port
    // that is not figures, and refused below like any other
    if (startsWith(rest, "stun:")) rest.remove_prefix(5);
    if (rest.empty() || rest.size() > 253 + 6) return false;
    for (const char c : rest) {
        // A name or figures, and one colon before the port: nothing else
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '-' || c == ':';
        if (!ok) return false;
    }
    uint32_t number = 3478;
    const size_t colon = rest.find(':');
    std::string_view name = rest;
    if (colon != std::string_view::npos) {
        name = rest.substr(0, colon);
        const std::string_view digits = rest.substr(colon + 1);
        if (digits.empty() || digits.size() > 5) return false;
        number = 0;
        for (const char c : digits) {
            if (c < '0' || c > '9') return false; // a second colon among them
            number = number * 10 + static_cast<uint32_t>(c - '0');
        }
        if (number == 0 || number > 65535) return false;
    }
    if (name.empty() || name.size() > 253) return false;
    if (host) host->assign(name.data(), name.size());
    if (port) *port = static_cast<uint16_t>(number);
    return true;
}

Pace::May Pace::may(uint64_t nowMs) const noexcept
{
    if (m_Busy) return May::Busy;
    if (m_Asked && nowMs - m_LastMs < kGapMs) return May::TooSoon;
    return May::Yes;
}

uint64_t Pace::waitMs(uint64_t nowMs) const noexcept
{
    if (m_Busy || !m_Asked || nowMs - m_LastMs >= kGapMs) return 0;
    return kGapMs - (nowMs - m_LastMs);
}

void Pace::began(uint64_t nowMs) noexcept
{
    m_Asked = true;
    m_Busy = true;
    m_LastMs = nowMs;
}

const char* name(Verdict verdict) noexcept
{
    switch (verdict) {
    case Verdict::Reliable: return "reliable";
    case Verdict::Risky: return "risky";
    case Verdict::Unreachable: return "unreachable";
    case Verdict::LanOnly: return "lan_only";
    case Verdict::Unknown: break;
    }
    return "unknown";
}

Verdict judge(bool lanOnly, bool routerPublic, const std::array<uint8_t, 4>& routerAddress,
              const std::vector<PortSeen>& ports) noexcept
{
    if (lanOnly) return Verdict::LanOnly;
    bool answered = false;
    for (const PortSeen& p : ports) {
        if (!p.answered) continue;
        answered = true;
        if (p.mappedIsHere) return Verdict::Reliable;
        const bool atRouter = p.mapped.family == 4 &&
                              std::memcmp(p.mapped.address.data(), routerAddress.data(), 4) == 0;
        if (p.holeHeld && routerPublic && atRouter) return Verdict::Reliable;
    }
    return answered ? Verdict::Risky : Verdict::Unreachable;
}

} // namespace mw::icemux::reach
