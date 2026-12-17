/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * What a failed public IP detection says about itself (network/StunClient):
 * no server's name resolving at all — no network or no DNS yet, which the
 * caller tries again soon — is told apart from servers that did not answer.
 * The names are under ".invalid", which never resolves (RFC 6761); the
 * server that does not answer is on the loopback.
 */
#include "test_framework.h"
#include "network/StunClient.h"

#include <QUdpSocket>

void run_stun_client_tests()
{
    SECTION("StunClient: a detection where no name resolves says so");
    {
        StunClient stun;
        QString ip;
        CHECK(!stun.detectPublicIp(
            {{QStringLiteral("stun-a.invalid"), 3478}, {QStringLiteral("stun-b.invalid"), 3478}},
            200, ip));
        CHECK(ip.isEmpty());
        CHECK(stun.noNameResolved());
    }

    SECTION("StunClient: a server that does not answer is not a missing network");
    {
        // A port on the loopback nothing answers on: bound here, never read.
        QUdpSocket silent;
        CHECK(silent.bind(QHostAddress::LocalHost, 0));
        StunClient stun;
        QString ip;
        CHECK(!stun.detectPublicIp({{QStringLiteral("stun-a.invalid"), 3478},
                                    {QStringLiteral("127.0.0.1"), silent.localPort()}},
                                   200, ip));
        CHECK(!stun.noNameResolved());
        // Nor an empty list
        CHECK(!stun.detectPublicIp({}, 200, ip));
        CHECK(!stun.noNameResolved());
    }
}
