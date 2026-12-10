/*
 * MoonlightWeb — Backend TNR. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */

/**
 * A host candidate copied at the router's outside address (OuterLanCopy.h):
 * for every peer when that address is public; held for a peer behind the same
 * outer router when it is private (RFC 1918, link-local); none otherwise. The
 * copy on the router's TCP 443 for a public address only. Every class of
 * address and its edges, for UDP and for the passive TCP listener alike.
 */

#include "../src/streaming/HostCandidates.h"
#include "../src/streaming/OuterLanCopy.h"

#include "test_framework.h"

namespace {

using mw::ice::outerlan::classifyRouterAddress;
using mw::ice::outerlan::RouterAddress;
using mw::ice::outerlan::tunnelCopy;

bool isPublic(const char* ip)
{
    return classifyRouterAddress(QString::fromLatin1(ip)) == RouterAddress::Public;
}
bool isOuterLan(const char* ip)
{
    return classifyRouterAddress(QString::fromLatin1(ip)) == RouterAddress::OuterLan;
}
bool isNone(const char* ip)
{
    return classifyRouterAddress(QString::fromLatin1(ip)) == RouterAddress::None;
}

void classes()
{
    CHECK(isPublic("8.8.8.8"));
    CHECK(isPublic("82.64.1.2"));
    // RFC 1918 and link-local, with their edges
    CHECK(isOuterLan("10.0.0.1"));
    CHECK(isOuterLan("10.255.255.254"));
    CHECK(isOuterLan("172.16.0.1"));
    CHECK(isOuterLan("172.31.255.254"));
    CHECK(isOuterLan("192.168.0.1"));
    CHECK(isOuterLan("192.168.255.254"));
    CHECK(isOuterLan("169.254.1.1"));
    CHECK(!isOuterLan("172.15.255.255"));
    CHECK(!isOuterLan("172.32.0.1"));
    CHECK(!isOuterLan("192.167.255.255"));
    CHECK(!isOuterLan("192.169.0.1"));
    CHECK(!isOuterLan("9.255.255.255"));
    CHECK(!isOuterLan("11.0.0.1"));
    // The provider's shared range, and its edges
    CHECK(isNone("100.64.0.1"));
    CHECK(isNone("100.127.255.254"));
    CHECK(!isOuterLan("100.63.255.255"));
    CHECK(!isOuterLan("100.128.0.1"));
    // Loopback, empty, unparsable, IPv6, IPv4-mapped
    CHECK(isNone("127.0.0.1"));
    CHECK(isNone(""));
    CHECK(isNone("router"));
    CHECK(isNone("300.1.1.1"));
    CHECK(isNone("10.0.0"));
    CHECK(isNone("10.1"));
    CHECK(isNone("192.168.1.1 "));
    CHECK(isNone("192.168.01.1x"));
    CHECK(isNone("fd00::1"));
    CHECK(isNone("fe80::1"));
    CHECK(isNone("2001:db8::1"));
    CHECK(isNone("::ffff:10.0.0.1"));
    CHECK(isNone("::ffff:192.168.1.1"));
}

void tunnelDecisions()
{
    for (const bool tcp : {false, true}) {
        const auto pub = tunnelCopy(QStringLiteral("82.64.1.2"), tcp);
        CHECK(pub.copy && !pub.held);
        CHECK(pub.by443 == tcp); // the 443 copy: passive TCP, public address only

        for (const char* lan : {"192.168.1.1", "10.1.2.3", "172.16.5.5", "169.254.9.9"}) {
            const auto inner = tunnelCopy(QString::fromLatin1(lan), tcp);
            CHECK(inner.copy && inner.held);
            CHECK(!inner.by443);
        }
        for (const char* none : {"100.64.0.1", "127.0.0.1", "", "nope", "fd00::1"}) {
            const auto no = tunnelCopy(QString::fromLatin1(none), tcp);
            CHECK(!no.copy && !no.held && !no.by443);
        }
    }
}

void peerBehindOurRouter()
{
    using mw::ice::outerlan::remoteShowsOurPublicIpv4;
    const QString ours = QStringLiteral("82.64.1.2");
    // A server-reflexive candidate at our own public address: yes, however it
    // came (a forged one only gets the copy, by design)
    CHECK(remoteShowsOurPublicIpv4(
        "candidate:1 1 udp 1686052607 82.64.1.2 51234 typ srflx raddr 0.0.0.0 rport 0", ours));
    CHECK(remoteShowsOurPublicIpv4(
        "a=candidate:1 1 udp 1686052607 82.64.1.2 51234 typ srflx raddr 0.0.0.0 rport 0", ours));
    CHECK(remoteShowsOurPublicIpv4(
        "candidate:2 1 tcp 1518280447 82.64.1.2 9 typ srflx tcptype active", ours));
    // Another address, another type, or nothing to compare with: no
    CHECK(!remoteShowsOurPublicIpv4(
        "candidate:1 1 udp 1686052607 82.64.1.3 51234 typ srflx raddr 0.0.0.0 rport 0", ours));
    CHECK(!remoteShowsOurPublicIpv4("candidate:1 1 udp 2122260223 82.64.1.2 51234 typ host", ours));
    CHECK(
        !remoteShowsOurPublicIpv4("candidate:1 1 udp 1845501695 82.64.1.2 51234 typ prflx", ours));
    CHECK(!remoteShowsOurPublicIpv4("candidate:1 1 udp 41885439 82.64.1.2 3478 typ relay", ours));
    CHECK(!remoteShowsOurPublicIpv4("candidate:1 1 udp 1686052607 ::ffff:82.64.1.2 51234 typ srflx",
                                    ours));
    CHECK(!remoteShowsOurPublicIpv4("candidate:1 1 udp 1686052607 2001:db8::1 51234 typ srflx",
                                    ours));
    CHECK(!remoteShowsOurPublicIpv4("candidate:1 1 udp 1686052607 82.64.1.2 51234 typ srflx",
                                    QString()));
    CHECK(!remoteShowsOurPublicIpv4("candidate:1 1 udp 1686052607 82.64.1.2 51234 typ srflx",
                                    QStringLiteral("fd00::1")));
    CHECK(!remoteShowsOurPublicIpv4("", ours));
    CHECK(!remoteShowsOurPublicIpv4("candidate:1 1 udp", ours));
    CHECK(!remoteShowsOurPublicIpv4("candidate:1 1 udp 1 82.64.1.2 5 typ", ours));
    CHECK(!remoteShowsOurPublicIpv4("garbage 82.64.1.2 typ srflx", ours));
}

void gate()
{
    using mw::ice::outerlan::Copy;
    mw::ice::outerlan::Gate g;
    // Held until open; one per key
    CHECK(g.offer(1, Copy{"udp", "0"}).empty());
    CHECK(g.offer(1, Copy{"udp again", "0"}).empty());
    CHECK(g.offer(2, Copy{"tcp", "0"}).empty());
    CHECK(!g.isOpen());
    const auto held = g.open();
    CHECK(held.size() == 2);
    CHECK(held.size() == 2 && held[0].candidate == "udp" && held[1].candidate == "tcp");
    CHECK(g.isOpen());
    CHECK(g.open().empty()); // once
    // Open: a new key goes at once, a known one never
    const auto now = g.offer(3, Copy{"later", "0"});
    CHECK(now.size() == 1 && now[0].candidate == "later");
    CHECK(g.offer(1, Copy{"udp a third time", "0"}).empty());
    CHECK(g.sent() == 3);
    // Never opened: nothing ever goes
    mw::ice::outerlan::Gate closed;
    CHECK(closed.offer(1, Copy{"x", "0"}).empty());
    CHECK(closed.sent() == 0);
}

void streamCopyPorts()
{
    using mw::ice::LocalCandidate;
    using mw::ice::outerLanCopyPort;
    using T = LocalCandidate::Transport;
    mw::ice::OuterLanView v;
    v.udpHoles = {48597, 3478};
    v.tcpHoles = {48597};
    const auto one = [](T transport, uint16_t port, bool ipv4 = true,
                        NetClassify::Kind kind = NetClassify::Kind::Private, bool host = true) {
        LocalCandidate c;
        c.host = host;
        c.ipv4 = ipv4;
        c.kind = kind;
        c.transport = transport;
        c.port = port;
        return c;
    };
    // An IPv4 host candidate on a forwarded shared port: copied on that port
    CHECK(outerLanCopyPort(one(T::Udp, 48597), v) == 48597);
    CHECK(outerLanCopyPort(one(T::Udp, 3478), v) == 3478);
    CHECK(outerLanCopyPort(one(T::TcpPassive, 48597), v) == 48597);
    // Not forwarded in that transport, or not at all: none
    CHECK(outerLanCopyPort(one(T::TcpPassive, 3478), v) == 0);
    CHECK(outerLanCopyPort(one(T::Udp, 50000), v) == 0);
    CHECK(outerLanCopyPort(one(T::Udp, 0), v) == 0);
    // Never more than that copy: no IPv6, no mesh VPN address, no active or
    // other TCP, no reflexive or relayed candidate
    CHECK(outerLanCopyPort(one(T::Udp, 48597, false), v) == 0);
    CHECK(outerLanCopyPort(one(T::Udp, 48597, true, NetClassify::Kind::Tunnel), v) == 0);
    CHECK(outerLanCopyPort(one(T::TcpActive, 48597), v) == 0);
    CHECK(outerLanCopyPort(one(T::TcpOther, 48597), v) == 0);
    CHECK(outerLanCopyPort(one(T::Udp, 48597, true, NetClassify::Kind::Private, false), v) == 0);
    // Nothing forwarded: none
    CHECK(outerLanCopyPort(one(T::Udp, 48597), mw::ice::OuterLanView{}) == 0);
}

// The stream's way through the rule, as RelayBase takes it: copies at the
// router's address held, then sent once the browser shows this house's
// address, and never otherwise. The same gate and the same test as the
// tunnel's.
void streamNegotiation()
{
    using mw::ice::outerlan::Copy;
    using mw::ice::outerlan::Gate;
    using mw::ice::outerlan::remoteShowsOurPublicIpv4;
    using T = mw::ice::LocalCandidate::Transport;
    const QString house = QStringLiteral("82.64.1.2");
    const uint32_t udp = mw::ice::publicCopyKey(T::Udp, 48597);
    const uint32_t tcp = mw::ice::publicCopyKey(T::TcpPassive, 48597);

    // A browser whose reflexive candidate is this house's address (forged or
    // not, it gets the copies and nothing more): each copy once
    {
        Gate g;
        CHECK(g.offer(udp, Copy{"udp", "0"}).empty());
        CHECK(g.offer(udp, Copy{"udp from another address", "0"}).empty());
        CHECK(g.offer(tcp, Copy{"tcp", "0"}).empty());
        CHECK(remoteShowsOurPublicIpv4(
            "candidate:1 1 udp 1686052607 82.64.1.2 51234 typ srflx raddr 0.0.0.0 rport 0", house));
        CHECK(g.open().size() == 2);
        CHECK(g.offer(udp, Copy{"udp late", "0"}).empty());
        CHECK(g.sent() == 2);
    }
    // Another reflexive address, or none (host candidates only): the gate
    // stays shut, nothing goes
    {
        Gate g;
        CHECK(g.offer(udp, Copy{"udp", "0"}).empty());
        CHECK(!remoteShowsOurPublicIpv4(
            "candidate:1 1 udp 1686052607 82.64.1.3 51234 typ srflx raddr 0.0.0.0 rport 0", house));
        CHECK(!remoteShowsOurPublicIpv4("candidate:1 1 udp 2122260223 192.168.1.20 51234 typ host",
                                        house));
        CHECK(!g.isOpen() && g.sent() == 0);
    }
    // The router's address behind the provider's NAT, or public: no copy of
    // this kind is ever made (the public copy goes to every peer instead)
    CHECK(classifyRouterAddress(QStringLiteral("100.64.0.1")) == RouterAddress::None);
    CHECK(classifyRouterAddress(QStringLiteral("82.64.1.2")) == RouterAddress::Public);
}

} // namespace

void run_outer_lan_copy_tests()
{
    classes();
    tunnelDecisions();
    peerBehindOurRouter();
    gate();
    streamCopyPorts();
    streamNegotiation();
}
