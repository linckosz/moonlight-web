/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * How far the shared ports reach (network/SharedPortsReach): the STUN
 * question the server asks through each shared port, what it reads of the
 * answer, the verdict the admin page gets, which STUN server it asks, and how
 * often. No socket here (test_ice_mux_sockets.cpp asks through real ones).
 */
#include "test_framework.h"
#include "network/SharedPortsReach.h"

#include <cstring>
#include <string>
#include <vector>

using namespace mw::icemux;
using namespace mw::icemux::reach;

namespace {

using Bytes = std::vector<uint8_t>;

const uint8_t kCookie[4] = {0x21, 0x12, 0xA4, 0x42};

TransactionId someId()
{
    TransactionId id;
    for (size_t i = 0; i < id.size(); ++i)
        id[i] = static_cast<uint8_t>(0xA0 + i);
    return id;
}

/// A Binding success response under someId(), with these attributes
/// (type, value), padded as STUN pads them.
Bytes success(const std::vector<std::pair<uint16_t, Bytes>>& attrs, uint16_t type = 0x0101)
{
    Bytes b(20, 0);
    b[0] = static_cast<uint8_t>(type >> 8);
    b[1] = static_cast<uint8_t>(type);
    std::memcpy(&b[4], kCookie, 4);
    const TransactionId id = someId();
    std::memcpy(&b[8], id.data(), id.size());
    for (const auto& [attr, value] : attrs) {
        const size_t at = b.size();
        b.resize(at + 4 + ((value.size() + 3) & ~size_t(3)), 0);
        b[at] = static_cast<uint8_t>(attr >> 8);
        b[at + 1] = static_cast<uint8_t>(attr);
        b[at + 2] = static_cast<uint8_t>(value.size() >> 8);
        b[at + 3] = static_cast<uint8_t>(value.size());
        std::memcpy(b.data() + at + 4, value.data(), value.size());
    }
    const size_t length = b.size() - 20;
    b[2] = static_cast<uint8_t>(length >> 8);
    b[3] = static_cast<uint8_t>(length);
    return b;
}

/// The value of an XOR-MAPPED-ADDRESS for IPv4 a.b.c.d:port
Bytes xorV4(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port)
{
    const uint8_t address[4] = {a, b, c, d};
    Bytes v(8, 0);
    v[1] = 0x01;
    v[2] = static_cast<uint8_t>((port >> 8) ^ kCookie[0]);
    v[3] = static_cast<uint8_t>((port & 0xFF) ^ kCookie[1]);
    for (int i = 0; i < 4; ++i)
        v[4 + i] = static_cast<uint8_t>(address[i] ^ kCookie[i]);
    return v;
}

/// The value of an XOR-MAPPED-ADDRESS for 2001:db8::1:port, under someId()
Bytes xorV6(uint16_t port)
{
    uint8_t address[16] = {0x20, 0x01, 0x0d, 0xb8};
    address[15] = 1;
    const TransactionId id = someId();
    Bytes v(20, 0);
    v[1] = 0x02;
    v[2] = static_cast<uint8_t>((port >> 8) ^ kCookie[0]);
    v[3] = static_cast<uint8_t>((port & 0xFF) ^ kCookie[1]);
    for (int i = 0; i < 16; ++i)
        v[4 + i] = static_cast<uint8_t>(address[i] ^ (i < 4 ? kCookie[i] : id[i - 4]));
    return v;
}

void questions()
{
    SECTION("SharedPortsReach: the question, and the answer's header");
    uint8_t request[kRequestSize];
    const TransactionId id = someId();
    writeRequest(request, id);
    // A Binding request, no attribute, the cookie, the ID
    CHECK(request[0] == 0x00 && request[1] == 0x01 && request[2] == 0 && request[3] == 0);
    CHECK(std::memcmp(request + 4, kCookie, 4) == 0);
    CHECK(std::memcmp(request + 8, id.data(), id.size()) == 0);
    // A request is not an answer
    CHECK(!successId(request, sizeof(request), nullptr));

    const Bytes answer = success({{0x0020, xorV4(203, 0, 113, 7, 40001)}});
    TransactionId got{};
    CHECK(successId(answer.data(), answer.size(), &got));
    CHECK(got == id);
    // An error response, another cookie, a length the datagram does not hold,
    // a length that is not whole words, too short: none is
    CHECK(!successId(success({}, 0x0111).data(), 20, nullptr));
    Bytes cookie = answer;
    cookie[7] ^= 1;
    CHECK(!successId(cookie.data(), cookie.size(), nullptr));
    CHECK(!successId(answer.data(), answer.size() - 4, nullptr));
    Bytes odd = answer;
    odd[3] = 13;
    CHECK(!successId(odd.data(), odd.size(), nullptr));
    CHECK(!successId(answer.data(), 19, nullptr));
    CHECK(!successId(nullptr, 0, nullptr));
}

void mapped()
{
    SECTION("SharedPortsReach: where the STUN server saw the port");
    Peer p;
    // IPv4, after another attribute
    Bytes b = success({{0x8022, Bytes{'x', 'y', 'z'}}, {0x0020, xorV4(203, 0, 113, 7, 40001)}});
    CHECK(mappedAddress(b.data(), b.size(), &p));
    CHECK(p.family == 4 && p.port == 40001 && p.via == 0);
    CHECK(p.address[0] == 203 && p.address[1] == 0 && p.address[2] == 113 && p.address[3] == 7);
    // IPv6, the ID in its mask
    b = success({{0x0020, xorV6(40002)}});
    CHECK(mappedAddress(b.data(), b.size(), &p));
    CHECK(p.family == 6 && p.port == 40002);
    CHECK(p.address[0] == 0x20 && p.address[3] == 0xb8 && p.address[15] == 1);
    // None at all, or a MAPPED-ADDRESS alone (not XOR'ed): nothing taken
    CHECK(!mappedAddress(success({}).data(), 20, &p));
    CHECK(!mappedAddress(success({{0x0001, xorV4(1, 2, 3, 4, 5)}}).data(),
                         success({{0x0001, xorV4(1, 2, 3, 4, 5)}}).size(), &p));
    // A family and a length that do not go together, an unknown family, a
    // first byte that is not zero, a value too short
    Bytes v = xorV4(203, 0, 113, 7, 1);
    v[1] = 0x02;
    CHECK(!mappedAddress(success({{0x0020, v}}).data(), success({{0x0020, v}}).size(), &p));
    v = xorV4(203, 0, 113, 7, 1);
    v[1] = 0x03;
    CHECK(!mappedAddress(success({{0x0020, v}}).data(), success({{0x0020, v}}).size(), &p));
    v = xorV4(203, 0, 113, 7, 1);
    v[0] = 1;
    CHECK(!mappedAddress(success({{0x0020, v}}).data(), success({{0x0020, v}}).size(), &p));
    CHECK(!mappedAddress(success({{0x0020, Bytes{0, 1, 2}}}).data(),
                         success({{0x0020, Bytes{0, 1, 2}}}).size(), &p));
    // An attribute that says it runs past the message
    b = success({{0x0020, xorV4(203, 0, 113, 7, 40001)}});
    b[23] = 200;
    CHECK(!mappedAddress(b.data(), b.size(), &p));
    // The message cut short of what its header says
    b = success({{0x0020, xorV4(203, 0, 113, 7, 40001)}});
    CHECK(!mappedAddress(b.data(), b.size() - 1, &p));
    // Not an answer at all
    uint8_t request[kRequestSize];
    writeRequest(request, someId());
    CHECK(!mappedAddress(request, sizeof(request), &p));
    CHECK(!mappedAddress(b.data(), b.size(), nullptr));
}

PortSeen seen(uint16_t port, bool hole, bool answered, std::array<uint8_t, 4> at = {0, 0, 0, 0},
              bool here = false)
{
    PortSeen p;
    p.port = port;
    p.holeHeld = hole;
    p.answered = answered;
    p.mapped.family = answered ? 4 : 0;
    std::copy(at.begin(), at.end(), p.mapped.address.begin());
    p.mapped.port = port;
    p.mappedIsHere = here;
    return p;
}

void verdicts()
{
    SECTION("SharedPortsReach: the verdict");
    const std::array<uint8_t, 4> router = {198, 51, 100, 20};
    const std::array<uint8_t, 4> elsewhere = {203, 0, 113, 99};
    // LAN only, whatever else
    CHECK(judge(true, true, router, {seen(3479, true, true, router)}) == Verdict::LanOnly);
    // No port, or no answer: unreachable
    CHECK(judge(false, true, router, {}) == Verdict::Unreachable);
    CHECK(judge(false, true, router, {seen(3479, true, false), seen(48550, true, false)}) ==
          Verdict::Unreachable);
    // One NAT, forwarded: STUN sees the router's own public address
    CHECK(judge(false, true, router, {seen(3479, true, true, router)}) == Verdict::Reliable);
    // ...on one port of two is enough
    CHECK(judge(false, true, router, {seen(3479, false, false), seen(48550, true, true, router)}) ==
          Verdict::Reliable);
    // No NAT at all
    CHECK(judge(false, false, router, {seen(48550, false, true, elsewhere, true)}) ==
          Verdict::Reliable);
    // STUN answers, but no hole: risky
    CHECK(judge(false, true, router, {seen(48550, false, true, router)}) == Verdict::Risky);
    // A hole, but STUN sees another address: a second NAT in front
    CHECK(judge(false, true, router, {seen(48550, true, true, elsewhere)}) == Verdict::Risky);
    // A hole, at an address that is not public
    CHECK(judge(false, false, router, {seen(48550, true, true, router)}) == Verdict::Risky);
    // The router's address seen over IPv6 is not the router's IPv4 one
    PortSeen v6 = seen(48550, true, true, router);
    v6.mapped.family = 6;
    CHECK(judge(false, true, router, {v6}) == Verdict::Risky);

    CHECK(std::string(name(Verdict::Unknown)) == "unknown");
    CHECK(std::string(name(Verdict::Reliable)) == "reliable");
    CHECK(std::string(name(Verdict::Risky)) == "risky");
    CHECK(std::string(name(Verdict::Unreachable)) == "unreachable");
    CHECK(std::string(name(Verdict::LanOnly)) == "lan_only");
}

void servers()
{
    SECTION("SharedPortsReach: the STUN server of server.json");
    std::string host;
    uint16_t port = 0;
    CHECK(stunServerOf("stun:stream.example.org:3478", &host, &port));
    CHECK(host == "stream.example.org" && port == 3478);
    CHECK(stunServerOf("STUN:stun.example.net:19302", &host, &port));
    CHECK(host == "stun.example.net" && port == 19302);
    CHECK(stunServerOf("stun:stun.example.net", &host, &port) && port == 3478);
    CHECK(stunServerOf("stun.example.net:3479", &host, &port) && port == 3479);
    CHECK(stunServerOf("198.51.100.4", &host, &port) && host == "198.51.100.4" && port == 3478);
    // A name as long as DNS allows, and not one character more
    const std::string longest = std::string(249, 'a') + ".org";
    CHECK(longest.size() == 253);
    CHECK(stunServerOf("stun:" + longest + ":3478", &host, &port) && host == longest);
    CHECK(!stunServerOf("stun:a" + longest + ":3478", &host, &port));
    CHECK(!stunServerOf("a" + longest, &host, &port));
    // An empty host, or an empty port after its colon
    CHECK(!stunServerOf("stun::3478", &host, &port));
    CHECK(!stunServerOf("stun.example.net:", &host, &port));
    // Another scheme, a query, a user, a path, IPv6 in brackets, nothing,
    // a port that is not one
    for (const char* refused :
         {"stuns:stun.example.net:5349", "turn:turn.example.net:3478", "turns:turn.example.net",
          "stun:stun.example.net:3478?transport=udp", "stun:user@stun.example.net",
          "http://stun.example.net/", "stun:[2001:db8::1]:3478", "stun:2001:db8::1", "",
          "stun:", ":3478", "stun:stun.example.net:", "stun:stun.example.net:0",
          "stun:stun.example.net:65536", "stun:stun.example.net:123456", "stun:a b",
          "(none, LAN-only)"})
        CHECK(!stunServerOf(refused, &host, &port));
}

void pace()
{
    SECTION("SharedPortsReach: once a minute at most, one at a time");
    Pace p;
    CHECK(p.may(0) == Pace::May::Yes && p.waitMs(0) == 0);
    p.began(1000);
    CHECK(p.may(1000) == Pace::May::Busy && p.may(90'000) == Pace::May::Busy);
    CHECK(p.waitMs(2000) == 0);
    p.ended();
    CHECK(p.may(4000) == Pace::May::TooSoon);
    CHECK(p.waitMs(4000) == Pace::kGapMs - 3000);
    CHECK(p.may(1000 + Pace::kGapMs - 1) == Pace::May::TooSoon);
    CHECK(p.may(1000 + Pace::kGapMs) == Pace::May::Yes && p.waitMs(1000 + Pace::kGapMs) == 0);
}

} // namespace

void run_shared_ports_reach_tests()
{
    questions();
    mapped();
    verdicts();
    servers();
    pace();
}
