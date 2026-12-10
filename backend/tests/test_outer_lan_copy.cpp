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

} // namespace

void run_outer_lan_copy_tests()
{
    classes();
    tunnelDecisions();
    peerBehindOurRouter();
    gate();
}
