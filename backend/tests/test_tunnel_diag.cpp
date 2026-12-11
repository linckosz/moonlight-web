/*
 * MoonlightWeb — Backend TNR. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */

/**
 * A browser's report of a tunnel that could not be opened (TunnelDiag.h,
 * issue #48). What matters: the log line is made of this file's words and
 * clamped numbers only, nothing the browser wrote reaches it as written, and
 * the lines an hour are bounded across all sessions, the rest counted and said
 * once. And for a tunnel that did open, the line names its path and the class
 * of the browser's address, never the address.
 */

#include "../src/server/TunnelDiag.h"

#include "test_framework.h"

#include <QJsonArray>
#include <QJsonObject>

void run_tunnel_diag_tests()
{
    using namespace TunnelDiag;

    SECTION("TunnelDiag — a car's report, as issue #48 would have had it");
    {
        const QJsonObject msg{
            {QStringLiteral("type"), QStringLiteral("diag")},
            {QStringLiteral("why"), QStringLiteral("failed")},
            {QStringLiteral("ice"), QStringLiteral("failed")},
            {QStringLiteral("connection"), QStringLiteral("failed")},
            {QStringLiteral("gathering"), QStringLiteral("complete")},
            {QStringLiteral("ms"), 9812.6},
            {QStringLiteral("cand"), QJsonObject{{QStringLiteral("host/udp/v4"), 1}}},
            {QStringLiteral("recv"), 6},
            {QStringLiteral("checks"), QJsonObject{{QStringLiteral("sent"), 14},
                                                   {QStringLiteral("answered"), 0},
                                                   {QStringLiteral("received"), 0}}},
        };
        const QString line = describe(msg);
        CHECK(line ==
              QStringLiteral("the browser found no route (failed) — ice=failed, connection=failed, "
                             "gathering=complete, 9812 ms after its answer; sent host/udp/v4 x1; "
                             "had 6 from this host; checks sent 14, answered 0, received 0"));
    }

    SECTION("TunnelDiag — a browser that found no address of its own in time");
    {
        const QJsonObject msg{
            {QStringLiteral("why"), QStringLiteral("nothing")},
            {QStringLiteral("ice"), QStringLiteral("new")},
            {QStringLiteral("connection"), QStringLiteral("connecting")},
            {QStringLiteral("gathering"), QStringLiteral("gathering")},
            {QStringLiteral("ms"), 5003},
            {QStringLiteral("cand"), QJsonObject{}},
        };
        CHECK(
            describe(msg) ==
            QStringLiteral("the browser found no route (nothing) — ice=new, connection=connecting, "
                           "gathering=gathering, 5003 ms after its answer; sent no candidate; "
                           "had 0 from this host; no check counters"));
    }

    SECTION("TunnelDiag — a state outside the list is written as other, never as sent");
    {
        const QJsonObject msg{
            {QStringLiteral("why"), QStringLiteral("evil\n[Auth] admin signed in")},
            {QStringLiteral("ice"), QStringLiteral("failed; rm -rf")},
            {QStringLiteral("connection"), 3},
            {QStringLiteral("gathering"), QJsonArray{QStringLiteral("complete")}},
        };
        const QString line = describe(msg);
        CHECK(line.startsWith(QStringLiteral("the browser found no route (other) — ice=other, "
                                             "connection=other, gathering=other, 0 ms")));
        CHECK(!line.contains(QStringLiteral("evil")));
        CHECK(!line.contains(QStringLiteral("rm -rf")));
        CHECK(!line.contains(QLatin1Char('\n')));
    }

    SECTION("TunnelDiag — only the known candidate kinds are read, in this file's order");
    {
        const QJsonObject msg{
            {QStringLiteral("cand"),
             QJsonObject{
                 {QStringLiteral("srflx/udp/v4"), 2},
                 {QStringLiteral("host/udp/mdns"), 1},
                 {QStringLiteral("203.0.113.9:4000"), 5},
                 {QStringLiteral("host/sctp/v4"), 7},
                 {QStringLiteral("relay/tcp/v6"), 0},
             }},
        };
        const QString line = describe(msg);
        CHECK(line.contains(QStringLiteral("; sent host/udp/mdns x1, srflx/udp/v4 x2;")));
        CHECK(!line.contains(QStringLiteral("203.0.113.9")));
        CHECK(!line.contains(QStringLiteral("sctp")));
        CHECK(!line.contains(QStringLiteral("relay")));
    }

    SECTION("TunnelDiag — numbers are clamped, and what is not a number counts as none");
    {
        const QJsonObject msg{
            {QStringLiteral("ms"), 1e12},
            {QStringLiteral("recv"), -4},
            {QStringLiteral("cand"),
             QJsonObject{{QStringLiteral("host/tcp/v6"), 1e9},
                         {QStringLiteral("host/udp/v4"), QStringLiteral("12")}}},
            {QStringLiteral("checks"),
             QJsonObject{{QStringLiteral("sent"), 123456},
                         {QStringLiteral("answered"), QStringLiteral("7")}}},
        };
        const QString line = describe(msg);
        CHECK(line.contains(QStringLiteral("600000 ms after its answer")));
        CHECK(line.contains(QStringLiteral("; sent host/tcp/v6 x999; had 0 from this host")));
        CHECK(line.contains(QStringLiteral("checks sent 999, answered 0, received 0")));
    }

    SECTION("TunnelDiag — the pairs the counters come from, and those still listed");
    {
        const QJsonObject msg{
            {QStringLiteral("checks"), QJsonObject{{QStringLiteral("sent"), 40},
                                                   {QStringLiteral("answered"), 0},
                                                   {QStringLiteral("received"), 0},
                                                   {QStringLiteral("seen"), 6},
                                                   {QStringLiteral("left"), 0}}},
        };
        CHECK(describe(msg).endsWith(QStringLiteral("; checks sent 40, answered 0, received 0, "
                                                    "over 6 pairs (0 still listed)")));

        // The last read did not answer in time: the pairs, without the count left.
        const QJsonObject noLeft{
            {QStringLiteral("checks"),
             QJsonObject{{QStringLiteral("sent"), 3}, {QStringLiteral("seen"), 1e9}}},
        };
        CHECK(describe(noLeft).endsWith(
            QStringLiteral("; checks sent 3, answered 0, received 0, over 999 pairs")));

        // Not numbers: dropped, as an earlier page's report reads.
        const QJsonObject odd{
            {QStringLiteral("checks"), QJsonObject{{QStringLiteral("sent"), 2},
                                                   {QStringLiteral("seen"), QStringLiteral("6")},
                                                   {QStringLiteral("left"), 4}}},
        };
        CHECK(describe(odd).endsWith(QStringLiteral("; checks sent 2, answered 0, received 0")));
    }

    SECTION("TunnelDiag — an empty report still makes a line that says so");
    {
        const QString line = describe(QJsonObject{});
        CHECK(line.contains(QStringLiteral("sent no candidate")));
        CHECK(line.endsWith(QStringLiteral("; no check counters")));
    }

    SECTION("TunnelDiag — the hour's lines are bounded, the rest counted and said once");
    {
        Limiter lim;
        const qint64 t0 = 1000;
        for (int i = 0; i < kMaxLinesPerWindow; ++i)
            CHECK(lim.admit(t0 + i));
        CHECK(!lim.admit(t0 + 100));
        CHECK(!lim.admit(t0 + 200));
        CHECK_EQ(lim.ignored(), 2);
        // Still within the hour: nothing to say yet.
        CHECK_EQ(lim.closeWindow(t0 + kWindowMs - 1), 0);
        CHECK(lim.msLeft(t0 + 1000) == kWindowMs - 1000);
        // The hour is over: said once, then never again.
        CHECK_EQ(lim.closeWindow(t0 + kWindowMs), 2);
        CHECK_EQ(lim.closeWindow(t0 + kWindowMs + 5), 0);
        CHECK(lim.msLeft(t0 + kWindowMs + 5) == 0);
        // A new hour starts with the next report.
        CHECK(lim.admit(t0 + kWindowMs + 10));
        CHECK_EQ(lim.ignored(), 0);
    }

    SECTION("TunnelDiag — an hour with nothing ignored closes without a word");
    {
        Limiter lim;
        CHECK(lim.admit(0));
        CHECK_EQ(lim.closeWindow(kWindowMs * 2), 0);
    }

    SECTION("TunnelDiag — the browser's address by its class, never by itself");
    {
        CHECK_EQ(addressClass(QStringLiteral("192.168.1.42")), QStringLiteral("private v4"));
        CHECK_EQ(addressClass(QStringLiteral("10.20.30.40")), QStringLiteral("private v4"));
        CHECK_EQ(addressClass(QStringLiteral("172.31.255.1")), QStringLiteral("private v4"));
        CHECK_EQ(addressClass(QStringLiteral("172.32.0.1")), QStringLiteral("public v4"));
        CHECK_EQ(addressClass(QStringLiteral("100.64.0.1")), QStringLiteral("cgnat v4"));
        CHECK_EQ(addressClass(QStringLiteral("100.127.255.254")), QStringLiteral("cgnat v4"));
        CHECK_EQ(addressClass(QStringLiteral("100.128.0.1")), QStringLiteral("public v4"));
        CHECK_EQ(addressClass(QStringLiteral("169.254.7.7")), QStringLiteral("link-local v4"));
        CHECK_EQ(addressClass(QStringLiteral("203.0.113.9")), QStringLiteral("public v4"));
        CHECK_EQ(addressClass(QStringLiteral("::ffff:192.168.1.5")), QStringLiteral("private v4"));
        CHECK_EQ(addressClass(QStringLiteral("fe80::1")), QStringLiteral("link-local v6"));
        CHECK_EQ(addressClass(QStringLiteral("fd7a:115c:a1e0::1")), QStringLiteral("ula v6"));
        CHECK_EQ(addressClass(QStringLiteral("2001:db8::5")), QStringLiteral("public v6"));
        CHECK_EQ(addressClass(QStringLiteral("127.0.0.1")), QStringLiteral("loopback"));
        CHECK_EQ(addressClass(QStringLiteral("::1")), QStringLiteral("loopback"));
        CHECK_EQ(addressClass(QString()), QStringLiteral("unresolved"));
        CHECK_EQ(addressClass(QStringLiteral("4f1c-car.local")), QStringLiteral("unresolved"));
    }

    SECTION("TunnelDiag — an opened tunnel says its path and no address");
    {
        // The car of issue #48 on its LTE: our passive TCP side, the browser
        // dialling from behind its carrier's NAT.
        const QString line = openedLine(QStringLiteral("host"), QStringLiteral("tcp-passive"),
                                        QStringLiteral("prflx"), QStringLiteral("tcp-active"),
                                        QStringLiteral("198.51.100.23"));
        CHECK_EQ(line, QStringLiteral("open — route host/tcp-passive here, prflx/tcp-active at the "
                                      "browser, a public v4 address"));
        CHECK(!line.contains(QStringLiteral("198.51")));
    }
}
