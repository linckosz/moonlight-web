/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * Plain HTTP for the devices the owner listed (issue #42): who arrives that
 * way, under which name, from which page, what it may ask, and with which key.
 */

#include "test_framework.h"
#include "backend/streambackend/NativeHostBackend.h"
#include "server/HomeScreenShell.h"
#include "server/LanHttp.h"
#include "server/LanSeats.h"
#include "server/ShareManager.h"

#include <algorithm>

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QPair>

void run_lan_http_tests()
{
    using namespace LanHttp;

    const QSet<QString> own = {QStringLiteral("192.168.1.10"), QStringLiteral("127.0.0.1"),
                               QStringLiteral("::1"), QStringLiteral("fe80::1%eth0")};
    const QSet<QString> ownIpv4 = {QStringLiteral("192.168.1.10"), QStringLiteral("10.0.0.5")};

    SECTION("LanHttp — the peer, as IPv4 only");

    CHECK_EQ(normalizePeer("192.168.1.50"), QString("192.168.1.50"));
    CHECK_EQ(normalizePeer("::ffff:192.168.1.50"), QString("192.168.1.50"));
    CHECK_EQ(normalizePeer("::FFFF:192.168.1.50"), QString("192.168.1.50"));
    CHECK_EQ(normalizePeer(" 192.168.1.50 "), QString("192.168.1.50"));
    // IPv6 is not served in this version (LH2), whatever its range.
    CHECK(normalizePeer("fe80::1").isEmpty());
    CHECK(normalizePeer("fd00::50").isEmpty());
    CHECK(normalizePeer("fe80::1%eth0").isEmpty());
    CHECK(normalizePeer("::ffff:c0a8:0132").isEmpty());
    // Forms a person would not read as the same address.
    CHECK(normalizePeer("192.168.001.050").isEmpty());
    CHECK(normalizePeer("192.168.1").isEmpty());
    CHECK(normalizePeer("3232235826").isEmpty());
    CHECK(normalizePeer("tv.local").isEmpty());
    CHECK(normalizePeer("").isEmpty());

    SECTION("LanHttp — private ranges");

    CHECK(isPrivateIpv4("10.1.2.3"));
    CHECK(isPrivateIpv4("172.16.0.1"));
    CHECK(isPrivateIpv4("172.31.255.254"));
    CHECK(isPrivateIpv4("192.168.0.1"));
    CHECK(isPrivateIpv4("169.254.10.20"));
    CHECK(!isPrivateIpv4("172.32.0.1"));
    CHECK(!isPrivateIpv4("127.0.0.1"));
    CHECK(!isPrivateIpv4("100.64.1.1")); // carrier-grade NAT: where mesh VPNs live
    CHECK(!isPrivateIpv4("8.8.8.8"));
    CHECK(!isPrivateIpv4("0.0.0.0"));
    CHECK(!isPrivateIpv4("255.255.255.255"));

    SECTION("LanHttp — the list as honoured");

    {
        QStringList dropped;
        const QSet<QString> usable = usableClients(
            {"192.168.1.50", " 192.168.1.51", "::ffff:192.168.1.52", "192.168.1.10", "127.0.0.1",
             "8.8.8.8", "100.64.0.9", "fd00::50", "tv.local", "", "192.168.1.050"},
            own, &dropped);
        CHECK_EQ(usable.size(), qsizetype(3));
        CHECK(usable.contains("192.168.1.50"));
        CHECK(usable.contains("192.168.1.51"));
        CHECK(usable.contains("192.168.1.52"));
        // This machine's own address is never "the TV": another account of this
        // very PC would otherwise arrive as one.
        CHECK(!usable.contains("192.168.1.10"));
        CHECK_EQ(dropped.size(), qsizetype(8));
        CHECK(dropped.contains("192.168.1.10"));
    }

    SECTION("LanHttp — who arrives on plain HTTP");

    {
        const QSet<QString> usable = {QStringLiteral("192.168.1.50")};
        CHECK(admits("192.168.1.50", usable, own));
        CHECK(admits("::ffff:192.168.1.50", usable, own));
        CHECK(!admits("192.168.1.51", usable, own));
        CHECK(!admits("127.0.0.1", usable, own));
        CHECK(!admits("", usable, own));
        // A list that somehow holds this machine's address (written by hand,
        // or an address the machine took since) still never admits it.
        const QSet<QString> mine = {QStringLiteral("192.168.1.10")};
        CHECK(!admits("192.168.1.10", mine, own));
        CHECK(!admits("::ffff:192.168.1.10", mine, own));
        // Nor anything that is not private, even if the set was built by hand.
        const QSet<QString> pub = {QStringLiteral("8.8.8.8")};
        CHECK(!admits("8.8.8.8", pub, own));
    }

    SECTION("LanHttp — the name the page asked for");

    CHECK_EQ(validatedHost("192.168.1.10:8080", ownIpv4, "dualrtx.local", 8080),
             QString("192.168.1.10:8080"));
    CHECK_EQ(validatedHost("10.0.0.5:8080", ownIpv4, "dualrtx.local", 8080),
             QString("10.0.0.5:8080"));
    CHECK_EQ(validatedHost("DualRTX.local:8080", ownIpv4, "dualrtx.local", 8080),
             QString("dualrtx.local:8080"));
    CHECK_EQ(validatedHost("dualrtx.local:8080", ownIpv4, "DualRTX.local", 8080),
             QString("dualrtx.local:8080"));
    // The default port is left out by the browser, and by the answer.
    CHECK_EQ(validatedHost("192.168.1.10", ownIpv4, "dualrtx.local", 80), QString("192.168.1.10"));
    CHECK_EQ(validatedHost("192.168.1.10:80", ownIpv4, "dualrtx.local", 80),
             QString("192.168.1.10"));
    // Another port, or none when the port is not 80.
    CHECK(validatedHost("192.168.1.10:8443", ownIpv4, "dualrtx.local", 8080).isEmpty());
    CHECK(validatedHost("192.168.1.10", ownIpv4, "dualrtx.local", 8080).isEmpty());
    CHECK(validatedHost("192.168.1.10:08080", ownIpv4, "dualrtx.local", 8080).isEmpty());
    CHECK(validatedHost("192.168.1.10:", ownIpv4, "dualrtx.local", 8080).isEmpty());
    // Not one of this machine's addresses: a rebound name, or another host.
    CHECK(validatedHost("192.168.1.11:8080", ownIpv4, "dualrtx.local", 8080).isEmpty());
    CHECK(validatedHost("evil.example:8080", ownIpv4, "dualrtx.local", 8080).isEmpty());
    CHECK(validatedHost("other.local:8080", ownIpv4, "dualrtx.local", 8080).isEmpty());
    CHECK(
        validatedHost("dualrtx.local.evil.example:8080", ownIpv4, "dualrtx.local", 8080).isEmpty());
    CHECK(validatedHost("localhost:8080", ownIpv4, "dualrtx.local", 8080).isEmpty());
    CHECK(validatedHost("127.0.0.1:8080", {"127.0.0.1"}, "dualrtx.local", 8080).isEmpty());
    // IPv6 literals, zones, credentials and paths are not served here.
    CHECK(validatedHost("[fe80::1%25eth0]:8080", ownIpv4, "dualrtx.local", 8080).isEmpty());
    CHECK(validatedHost("[::1]:8080", ownIpv4, "dualrtx.local", 8080).isEmpty());
    CHECK(validatedHost("user@192.168.1.10:8080", ownIpv4, "dualrtx.local", 8080).isEmpty());
    CHECK(validatedHost("192.168.1.10:8080/x", ownIpv4, "dualrtx.local", 8080).isEmpty());
    CHECK(validatedHost("", ownIpv4, "dualrtx.local", 8080).isEmpty());
    CHECK(validatedHost("192.168.1.10:8080", ownIpv4, "dualrtx.local", 0).isEmpty());
    // A name that is not a .local one is never accepted, even if it is ours.
    CHECK(validatedHost("dualrtx:8080", ownIpv4, "dualrtx", 8080).isEmpty());

    SECTION("LanHttp — the page that asks");

    CHECK(originAllowed("http://192.168.1.10:8080", "192.168.1.10:8080"));
    CHECK(originAllowed("HTTP://192.168.1.10:8080", "192.168.1.10:8080"));
    CHECK(originAllowed("http://192.168.1.10", "192.168.1.10"));
    // Required here, unlike on HTTPS.
    CHECK(!originAllowed("", "192.168.1.10:8080"));
    CHECK(!originAllowed("null", "192.168.1.10:8080"));
    CHECK(!originAllowed("https://192.168.1.10:8080", "192.168.1.10:8080"));
    CHECK(!originAllowed("http://192.168.1.10:8443", "192.168.1.10:8080"));
    CHECK(!originAllowed("http://192.168.1.10:8080/", "192.168.1.10:8080"));
    CHECK(!originAllowed("http://dualrtx.local:8080", "192.168.1.10:8080"));
    CHECK(!originAllowed("http://192.168.1.10:8080", ""));

    SECTION("LanHttp — the routes a TV may ask");

    // What it needs.
    CHECK(route("GET", "/"));
    CHECK(route("GET", "/index.html"));
    CHECK(route("HEAD", "/js/app.js"));
    CHECK(route("GET", "/version.json"));
    CHECK(route("GET", "/api/health"));
    CHECK(route("GET", "/api/hosts"));
    CHECK(route("GET", "/api/hosts/abc-123/apps"));
    CHECK(route("POST", "/api/hosts/abc-123/start"));
    CHECK(route("POST", "/api/hosts/abc-123/quit"));
    // The app a host runs, closed from the TV ("Quit and launch", "Close the app").
    CHECK(route("POST", "/api/hosts/abc-123/stop-session"));
    // Asked by the page before each launch, Stop and stop-session, and as a
    // stream starts.
    CHECK(route("POST", "/api/hosts/abc-123/launch-proof"));
    CHECK(route("POST", "/api/hosts/abc-123/quit-ticket"));
    CHECK(!route("GET", "/api/hosts/abc-123/launch-proof"));
    CHECK(route("GET", "/api/hosts/abc-123/stream-state"));
    CHECK(route("GET", "/api/lan-http/status"));
    CHECK(route("POST", "/api/lan-http/pair"));
    CHECK(route("GET", "/api/lan-http/pair/0123456789abcdef"));
    // Signing a TV out is done in Active Sessions, not by the TV.
    CHECK(!route("POST", "/api/lan-http/logout"));
    // Joining someone's stream (issue #68), by its session, and following it
    // from the seat it holds. Never an invitation's PIN, never the board.
    CHECK(route("POST", "/api/hosts/abc-123/join"));
    CHECK(!route("GET", "/api/hosts/abc-123/join"));
    CHECK(!route("POST", "/api/booth/join"));
    CHECK(route("GET", "/api/share/player/info"));
    CHECK(route("POST", "/api/share/player/join"));
    CHECK(route("GET", "/api/share/player/stream-state"));
    CHECK(route("GET", "/api/share/player/presence"));
    CHECK(route("POST", "/api/share/player/leave"));
    CHECK(route("POST", "/api/share/player/log"));
    CHECK(!route("POST", "/api/share/player/pin"));
    CHECK(!route("GET", "/api/share/status"));
    CHECK(!route("POST", "/api/share/slots/2/activate"));
    CHECK(!route("POST", "/api/share/slots/2/deactivate"));
    CHECK(!route("GET", "/api/hosts/abc-123/joined"));
    CHECK(!route("POST", "/api/hosts/abc-123/joined/level"));
    // Static files are read, never written.
    CHECK(!route("POST", "/index.html"));
    CHECK(!route("PUT", "/js/app.js"));
    // The wrong verb on a listed path.
    CHECK(!route("POST", "/api/hosts"));
    CHECK(!route("GET", "/api/hosts/abc-123/start"));
    CHECK(!route("POST", "/api/settings/streaming"));
    // One segment for one star, never none and never two.
    CHECK(!route("GET", "/api/hosts//apps"));
    CHECK(!route("GET", "/api/hosts/a/b/apps"));
    CHECK(!route("GET", "/api/lan-http/pair/"));
    // Everything a TV must never reach, named so that a change here is seen.
    CHECK(!route("GET", "/api"));
    CHECK(!route("GET", "/api/admin/token"));
    CHECK(!route("GET", "/api/admin/settings"));
    CHECK(!route("POST", "/api/admin/settings"));
    CHECK(!route("POST", "/api/admin/pin/generate"));
    CHECK(!route("GET", "/api/admin/join-pin"));
    CHECK(!route("POST", "/api/admin/join-pin/regenerate"));
    CHECK(!route("GET", "/api/app/manifest"));
    CHECK(!route("GET", "/api/app/web-manifest"));
    CHECK(!route("GET", "/api/auth/status"));
    CHECK(!route("POST", "/api/auth/validate"));
    CHECK(!route("GET", "/api/auth/sessions"));
    CHECK(!route("POST", "/api/auth/sessions/revoke"));
    CHECK(!route("POST", "/api/auth/host-key"));
    CHECK(!route("POST", "/api/auth/pair-request"));
    CHECK(!route("POST", "/api/auth/pair-request/abc/approve"));
    CHECK(!route("GET", "/api/server/remote-link"));
    CHECK(!route("GET", "/api/server/status"));
    CHECK(!route("GET", "/api/server/stream-activity"));
    CHECK(!route("POST", "/api/server/stream-disconnect"));
    CHECK(!route("POST", "/api/hosts/abc-123/pair"));
    CHECK(!route("POST", "/api/hosts/manual"));
    CHECK(!route("POST", "/api/hosts/scan"));
    CHECK(!route("POST", "/api/hosts/abc-123/wol"));
    CHECK(!route("POST", "/api/share/slots/2/activate"));
    CHECK(!route("POST", "/api/share/owner-proof"));
    CHECK(!route("GET", "/api/logs/archive"));
    CHECK(!route("POST", "/api/update/start"));
    CHECK(!route("POST", "/api/internet/enable"));
    CHECK(!route("POST", "/api/system/quit"));
    CHECK(!route("POST", "/api/lan-http/approve/abc"));
    CHECK(!route("GET", "/api/lan-http/approve/abc"));
    CHECK(!route("GET", "/api/admin/connection-history"));
    // The links straight to one app (#63, N1): no TV's to make, read or follow.
    CHECK(!route("POST", "/api/app-links"));
    CHECK(!route("GET", "/api/app-links/x7Kq2AbC90"));
    CHECK(!route("POST", "/api/app-links/x7Kq2AbC90/confirm"));
    CHECK(!route("GET", ""));
    CHECK(!route("GET", "api/hosts"));

    SECTION("LanHttp — the stream sockets a TV may open");

    CHECK_EQ(webSocketSlot("/ws"), 0);
    CHECK_EQ(webSocketSlot("/ws1"), 1);
    CHECK_EQ(webSocketSlot("/ws7"), 7);
    CHECK_EQ(webSocketSlot("/ws123"), 123);
    // Never the legacy video relay, never the control channel.
    CHECK_EQ(webSocketSlot("/ws/stream"), -1);
    CHECK_EQ(webSocketSlot("/ws3/stream"), -1);
    CHECK_EQ(webSocketSlot("/ws/control"), -1);
    CHECK_EQ(webSocketSlot("/ws01"), -1);
    CHECK_EQ(webSocketSlot("/ws1234"), -1);
    CHECK_EQ(webSocketSlot("/ws-1"), -1);
    CHECK_EQ(webSocketSlot("/ws1/"), -1);
    CHECK_EQ(webSocketSlot("/wss"), -1);
    CHECK_EQ(webSocketSlot("/"), -1);

    SECTION("LanHttp — the policy of an answer");

    {
        const QString csp = securityPolicy("192.168.1.10:8080");
        CHECK(csp.contains("connect-src 'self' ws://192.168.1.10:8080;"));
        CHECK(!csp.contains("wss://"));
        CHECK(!csp.contains("upgrade-insecure-requests"));
        CHECK(csp.contains("frame-ancestors 'none'"));
        CHECK(securityPolicy("").contains("connect-src 'self';"));
    }

    SECTION("LanHttp — the cookie");

    {
        const QString c = cookie("abc123", 2592000);
        CHECK(c.startsWith("mw_lan_http=abc123;"));
        CHECK(c.contains("HttpOnly"));
        CHECK(c.contains("SameSite=Strict"));
        CHECK(c.contains("Path=/"));
        CHECK(c.contains("Max-Age=2592000"));
        // The browser refuses a Secure cookie over http://.
        CHECK(!c.contains("Secure"));
        CHECK(cookie("abc", -5).contains("Max-Age=0"));
        const QString cleared = clearedCookie();
        CHECK(cleared.startsWith("mw_lan_http=;"));
        CHECK(cleared.contains("Max-Age=0"));
        CHECK(!cleared.contains("Secure"));
    }

    SECTION("LanHttp — reading the cookie");

    CHECK_EQ(tokenFromCookieHeader("mw_lan_http=abc"), QString("abc"));
    CHECK_EQ(tokenFromCookieHeader("a=1; mw_lan_http=abc; b=2"), QString("abc"));
    CHECK_EQ(tokenFromCookieHeader("a=1;mw_lan_http=abc"), QString("abc"));
    // Two of them: neither is read.
    CHECK(tokenFromCookieHeader("mw_lan_http=abc; mw_lan_http=def").isEmpty());
    // The HTTPS cookies are not this one.
    CHECK(tokenFromCookieHeader("mw_session=abc; mw_player=def").isEmpty());
    CHECK(tokenFromCookieHeader("MW_LAN_HTTP=abc").isEmpty());
    CHECK(tokenFromCookieHeader("xmw_lan_http=abc").isEmpty());
    CHECK(tokenFromCookieHeader("").isEmpty());

    SECTION("LanHttp — what a TV is called once let in");

    {
        const QString tv = QStringLiteral("192.168.1.174");
        // The model an Android TV's browser gives, without its build.
        CHECK_EQ(deviceName("Mozilla/5.0 (Linux; Android 11; MiTV-MOSR4 Build/RTM5.220609.003; "
                            "wv) AppleWebKit/537.36 (KHTML, like Gecko) Version/4.0 "
                            "Chrome/157.0.8103.38 Mobile Safari/537.36",
                            tv),
                 QStringLiteral("MiTV-MOSR4"));
        CHECK_EQ(deviceName("Mozilla/5.0 (Linux; Android 9; AFTMM Build/PS7633; wv)", tv),
                 QStringLiteral("AFTMM"));
        CHECK_EQ(deviceName("Mozilla/5.0 (Linux; Android 11; Mi Box S Build/RQ1A; wv)", tv),
                 QStringLiteral("Mi Box S"));
        CHECK_EQ(deviceName("Mozilla/5.0 (Linux; Android 12; SM-T870)", tv),
                 QStringLiteral("SM-T870"));
        // Chrome's stand-in for a model, no model at all, or one that is not
        // plain: the address.
        CHECK_EQ(deviceName("Mozilla/5.0 (Linux; Android 10; K) Chrome/157.0.0.0", tv), tv);
        CHECK_EQ(deviceName("Mozilla/5.0 (SMART-TV; LINUX; Tizen 6.5) AppleWebKit/537.36", tv), tv);
        CHECK_EQ(deviceName("Mozilla/5.0 (Web0S; Linux/SmartTV) AppleWebKit/537.36", tv), tv);
        CHECK_EQ(deviceName("Mozilla/5.0 (Linux; Android 11; <b>TV</b> Build/X; wv)", tv), tv);
        CHECK_EQ(deviceName(QStringLiteral("Mozilla/5.0 (Linux; Android 11; ") +
                                QString(41, QLatin1Char('A')) + QStringLiteral(" Build/X; wv)"),
                            tv),
                 tv);
        CHECK_EQ(deviceName(QStringLiteral("Mozilla/5.0 (Linux; Android 11; TV") + QChar(0x202E) +
                                QStringLiteral("X Build/X; wv)"),
                            tv),
                 tv);
        CHECK_EQ(deviceName("", tv), tv);
        // A User-Agent past a real browser's length is not searched (SR, 14/11):
        // a long run with neither ";" nor ")" would cost the search its square.
        CHECK_EQ(
            deviceName(QStringLiteral("(Linux; Android 11; ") + QString(600, QLatin1Char('a')), tv),
            tv);
        QString longest =
            QStringLiteral("Mozilla/5.0 (Linux; Android 11; MiTV-MOSR4 Build/X; wv) ");
        longest += QString(kMaxUserAgentLength - longest.size(), QLatin1Char('x'));
        CHECK_EQ(deviceName(longest, tv), QStringLiteral("MiTV-MOSR4"));
        CHECK_EQ(deviceName(longest + QLatin1Char('x'), tv), tv);
        // A name that says only the address: none, the address, the old
        // "Browser at"; never a name somebody gave.
        CHECK(namesOnlyAddress("", tv));
        CHECK(namesOnlyAddress(tv, tv));
        CHECK(namesOnlyAddress("Browser at 192.168.1.174", tv));
        CHECK(!namesOnlyAddress("Browser at 192.168.1.175", tv));
        CHECK(!namesOnlyAddress("MiTV-MOSR4", tv));
        CHECK(!namesOnlyAddress("Mi TV", tv));
    }

    SECTION("LanHttp — the list of routes, as it stands");

    // Exactly this list: a route added to LanHttp.cpp shows in this test's diff.
    CHECK_EQ(routeTable(), QStringList({"GET /api/health",
                                        "GET /api/server/hostname",
                                        "GET /api/hosts",
                                        "GET /api/hosts/*/apps",
                                        "GET /api/hosts/*/running-app",
                                        "GET /api/hosts/*/stream-state",
                                        "POST /api/hosts/*/start",
                                        "POST /api/hosts/*/quit",
                                        "POST /api/hosts/*/stop-session",
                                        "POST /api/hosts/*/launch-proof",
                                        "POST /api/hosts/*/quit-ticket",
                                        "POST /api/hosts/*/join",
                                        "GET /api/share/player/info",
                                        "POST /api/share/player/join",
                                        "GET /api/share/player/stream-state",
                                        "GET /api/share/player/presence",
                                        "POST /api/share/player/leave",
                                        "POST /api/share/player/log",
                                        "GET /api/settings/streaming",
                                        "GET /api/lan-http/status",
                                        "POST /api/lan-http/pair",
                                        "GET /api/lan-http/pair/*"}));
    CHECK(openRoute("/api/health"));
    CHECK(openRoute("/api/lan-http/status"));
    CHECK(openRoute("/api/lan-http/pair"));
    CHECK(openRoute("/api/lan-http/pair/0123456789abcdef"));
    CHECK(!openRoute("/api/hosts"));
    CHECK(!openRoute("/api/lan-http/pair/a/b"));

    SECTION(
        "LanHttp — what a TV's start is refused for, with several devices on one stream or not");

    {
        // Another device's stream on this host's owner slot: refused as before
        // with the key off; with it on, the multi-session gate answers (Join).
        CHECK_EQ(startConflict(false, false, true, true), QStringLiteral("in_use_elsewhere"));
        CHECK(startConflict(true, false, true, true).isEmpty());
        // Its own stream on another host: one stream per TV, the key on or off.
        CHECK_EQ(startConflict(false, true, true, false), QStringLiteral("one_stream_per_device"));
        CHECK_EQ(startConflict(true, true, true, false), QStringLiteral("one_stream_per_device"));
        // Its own stream here, an invited player's slot, another host's
        // stream: nothing in the way at that stream.
        for (bool key : {false, true}) {
            CHECK(startConflict(key, true, true, true).isEmpty());
            CHECK(startConflict(key, false, false, true).isEmpty());
            CHECK(startConflict(key, false, true, false).isEmpty());
        }
    }

    SECTION("LanHttp — a seat's cookie, added by the server on the player routes only");

    {
        CHECK_EQ(QString::fromLatin1(kSeatCookieName),
                 QString::fromLatin1(ShareManager::kPlayerCookie));
        CHECK(seatRoute("/api/share/player/info"));
        CHECK(seatRoute("/api/share/player/join"));
        CHECK(!seatRoute("/api/share/player/"));
        CHECK(!seatRoute("/api/share/player/info/x"));
        CHECK(!seatRoute("/api/share/status"));
        CHECK(!seatRoute("/api/hosts/h/join"));
        CHECK(!seatRoute("/p/abc"));
        const QString lan = QStringLiteral("mw_lan_http=T");
        CHECK_EQ(withSeatCookie(lan, "/api/share/player/info", "C"),
                 QStringLiteral("mw_lan_http=T; mw_player=C"));
        CHECK_EQ(withSeatCookie(QString(), "/api/share/player/info", "C"),
                 QStringLiteral("mw_player=C"));
        // Anywhere else, or without a seat: unchanged.
        CHECK_EQ(withSeatCookie(lan, "/api/hosts", "C"), lan);
        CHECK_EQ(withSeatCookie(lan, "/api/hosts/h/join", "C"), lan);
        CHECK_EQ(withSeatCookie(lan, "/api/share/player/info", QString()), lan);
        // Whatever sets it is never sent on plain HTTP.
        CHECK(setsSeatCookie("mw_player=abc; HttpOnly; Secure; Path=/; SameSite=Strict"));
        CHECK(setsSeatCookie(" mw_player=abc"));
        CHECK(!setsSeatCookie("mw_lan_http=abc; HttpOnly; Path=/"));
        CHECK(!setsSeatCookie(QString()));
        // The gate keeps a mw_player the TV sent out of the request: only the
        // server's is ever added.
        const QMap<QString, QString> h{{"cookie", "mw_player=FORGED; mw_lan_http=T"}};
        const Gate g = gate("GET", "/api/share/player/info", h, QStringLiteral("192.168.1.10:8080"),
                            Key::Valid, false);
        CHECK(g.verdict == Verdict::Serve);
        CHECK_EQ(g.cookieHeader, lan);
        CHECK_EQ(withSeatCookie(g.cookieHeader, "/api/share/player/info", QString()), lan);
    }

    SECTION("LanSeats — one seat per TV, one TV per seat");

    {
        LanSeats seats;
        CHECK(!seats.seatOf(QStringLiteral("tv1")).held());
        seats.hold(QStringLiteral("tv1"), 7, QStringLiteral("c1"));
        CHECK_EQ(seats.seatOf(QStringLiteral("tv1")).slot, 7);
        CHECK_EQ(seats.seatOf(QStringLiteral("tv1")).cookie, QStringLiteral("c1"));
        // The same TV again: its new seat replaces the old.
        seats.hold(QStringLiteral("tv1"), 6, QStringLiteral("c2"));
        CHECK_EQ(seats.seatOf(QStringLiteral("tv1")).slot, 6);
        CHECK_EQ(seats.size(), 1);
        // Another TV on that seat: the first one no longer holds it.
        seats.hold(QStringLiteral("tv2"), 6, QStringLiteral("c3"));
        CHECK(!seats.seatOf(QStringLiteral("tv1")).held());
        CHECK_EQ(seats.seatOf(QStringLiteral("tv2")).cookie, QStringLiteral("c3"));
        // Nothing held without a session, a slot or a cookie.
        seats.hold(QString(), 5, QStringLiteral("c"));
        seats.hold(QStringLiteral("tv3"), -1, QStringLiteral("c"));
        seats.hold(QStringLiteral("tv4"), 5, QString());
        CHECK_EQ(seats.size(), 1);
        CHECK(!seats.seatOf(QString()).held());
        // The lapsed are taken out, with their cookies; the others stay.
        seats.hold(QStringLiteral("tv5"), 5, QStringLiteral("c5"));
        const QList<LanSeats::Seat> lapsed = seats.takeLapsed(
            [](const QString& id, const LanSeats::Seat&) { return id != QStringLiteral("tv5"); });
        CHECK_EQ(lapsed.size(), 1);
        CHECK_EQ(lapsed.value(0).slot, 5);
        CHECK_EQ(lapsed.value(0).cookie, QStringLiteral("c5"));
        CHECK(!seats.seatOf(QStringLiteral("tv5")).held());
        CHECK(seats.seatOf(QStringLiteral("tv2")).held());
        seats.release(QStringLiteral("tv2"));
        CHECK_EQ(seats.size(), 0);
    }

    SECTION("LanSeats — a TV's seat ends with its right to be here, at once");

    {
        // tv-a: all good. tv-b: its session ended. tv-c: its session no longer
        // live. tv-d: its address off the list. tv-e: its seat taken since.
        LanSeats seats;
        seats.hold(QStringLiteral("tv-a"), 2, QStringLiteral("ca"));
        seats.hold(QStringLiteral("tv-b"), 3, QStringLiteral("cb"));
        seats.hold(QStringLiteral("tv-c"), 4, QStringLiteral("cc"));
        seats.hold(QStringLiteral("tv-d"), 5, QStringLiteral("cd"));
        seats.hold(QStringLiteral("tv-e"), 6, QStringLiteral("ce"));
        QList<int> closed;
        LanSeats::Sweep s;
        s.liveAddress = [](const QString& id) {
            if (id == QStringLiteral("tv-c")) return QString();
            if (id == QStringLiteral("tv-d")) return QStringLiteral("192.168.1.54");
            return QStringLiteral("192.168.1.50");
        };
        s.listed = [](const QString& address) { return address == QStringLiteral("192.168.1.50"); };
        s.seatLive = [](const LanSeats::Seat& seat) { return seat.cookie != QStringLiteral("ce"); };
        s.close = [&closed](int slot) { closed.append(slot); };

        CHECK_EQ(seats.sweep(QStringLiteral("tv-b"), s), 3);
        std::sort(closed.begin(), closed.end());
        CHECK_EQ(closed, (QList<int>{3, 4, 5}));
        // Taken since: forgotten, its old cookie gives nothing, never closed.
        CHECK(!seats.seatOf(QStringLiteral("tv-e")).held());
        CHECK(!closed.contains(6));
        // The one still here stays.
        CHECK_EQ(seats.size(), 1);
        CHECK_EQ(seats.seatOf(QStringLiteral("tv-a")).slot, 2);
        // Again: nothing more.
        closed.clear();
        CHECK_EQ(seats.sweep(QString(), s), 0);
        CHECK(closed.isEmpty());

        // A question it cannot ask is a no: forgotten, and closed only when the
        // seat is known to be the TV's.
        LanSeats::Sweep blind;
        CHECK_EQ(seats.sweep(QString(), blind), 0);
        CHECK_EQ(seats.size(), 0);
        seats.hold(QStringLiteral("tv-a"), 2, QStringLiteral("ca"));
        LanSeats::Sweep offList = s;
        offList.listed = [](const QString&) { return false; };
        CHECK_EQ(seats.sweep(QString(), offList), 1);
        CHECK_EQ(closed, (QList<int>{2}));
        CHECK_EQ(seats.size(), 0);
    }

    SECTION("LanHttp — the gate of a request, end to end");

    using Headers = QMap<QString, QString>;
    const QString host = QStringLiteral("192.168.1.10:8080");
    const QString origin = QStringLiteral("http://192.168.1.10:8080");
    {
        // a) The HTTPS cookies sent alongside never reach a route.
        const Headers h{{"cookie", "mw_session=S; mw_player=P; mw_lan_http=T; other=1"}};
        const Gate g = gate("GET", "/api/hosts", h, host, Key::Valid, false);
        CHECK(g.verdict == Verdict::Serve);
        CHECK_EQ(g.cookieHeader, QStringLiteral("mw_lan_http=T"));
        const Gate none =
            gate("GET", "/api/hosts", Headers{{"cookie", "mw_session=S"}}, host, Key::None, false);
        CHECK(none.cookieHeader.isEmpty());
        CHECK(gate("GET", "/", Headers{{"cookie", "mw_session=S"}}, host, Key::None, false)
                  .cookieHeader.isEmpty());
    }
    {
        // b) A write without an Origin, or with another one: 403, counted.
        const Headers withCookie{{"cookie", "mw_lan_http=T"}};
        Gate g = gate("POST", "/api/hosts/h/start", withCookie, host, Key::Valid, false);
        CHECK(g.verdict == Verdict::Forbidden);
        CHECK(g.counted);
        Headers foreign = withCookie;
        foreign["origin"] = "http://evil.example";
        g = gate("POST", "/api/hosts/h/start", foreign, host, Key::Valid, false);
        CHECK(g.verdict == Verdict::Forbidden);
        Headers https = withCookie;
        https["origin"] = "https://192.168.1.10:8080";
        CHECK(gate("POST", "/api/hosts/h/start", https, host, Key::Valid, false).verdict ==
              Verdict::Forbidden);
        Headers mine = withCookie;
        mine["origin"] = origin;
        const auto onlyH = [](const QString& id) { return id == QStringLiteral("h"); };
        CHECK(gate("POST", "/api/hosts/h/start", mine, host, Key::Valid, false, onlyH).verdict ==
              Verdict::Serve);
        // RequestGuard's refusal (another site's page, a body that is not JSON).
        g = gate("GET", "/api/hosts", withCookie, host, Key::Valid, true);
        CHECK(g.verdict == Verdict::Forbidden);
        CHECK(g.counted);
    }
    {
        // c) A route not on the list: 404, even with a good key, never counted.
        Headers h{{"cookie", "mw_lan_http=T"}, {"origin", origin}};
        for (const auto& [method, path] :
             QList<QPair<QString, QString>>{{"GET", "/api/admin/settings"},
                                            {"POST", "/api/hosts/h/wol"},
                                            {"GET", "/api/auth/status"},
                                            {"POST", "/api/lan-http/approve/x"},
                                            {"GET", "/api/server/stream-activity"}}) {
            const Gate g = gate(method, path, h, host, Key::Valid, false);
            CHECK(g.verdict == Verdict::NotFound);
            CHECK(!g.counted);
        }
    }
    {
        // N1 (#63): the routes of the links straight to one app answer a TV
        // 404, each of them, even with a good key, and never counted.
        Headers h{{"cookie", "mw_lan_http=T"}, {"origin", origin}};
        for (const auto& [method, path] :
             QList<QPair<QString, QString>>{{"POST", "/api/app-links"},
                                            {"GET", "/api/app-links/x7Kq2AbC90"},
                                            {"POST", "/api/app-links/x7Kq2AbC90/confirm"}}) {
            const Gate g = gate(method, path, h, host, Key::Valid, false);
            CHECK(g.verdict == Verdict::NotFound);
            CHECK(!g.counted);
        }
    }
    {
        // C3: a GET without a good key is refused, and counted only when the
        // key is another address's: a TV whose session ran out keeps asking
        // /api/hosts, and must still reach the route that lets it in again.
        const Headers h{{"cookie", "mw_lan_http=T"}};
        Gate g = gate("GET", "/api/hosts", Headers{}, host, Key::None, false);
        CHECK(g.verdict == Verdict::Unauthorized);
        CHECK(!g.counted);
        g = gate("GET", "/api/hosts", h, host, Key::Expired, false);
        CHECK(g.verdict == Verdict::Unauthorized);
        CHECK(!g.counted);
        g = gate("GET", "/api/hosts", h, host, Key::OtherAddress, false);
        CHECK(g.verdict == Verdict::Unauthorized);
        CHECK(g.counted);
        // A write without a good key: counted.
        Headers w = h;
        w["origin"] = origin;
        g = gate("POST", "/api/hosts/h/start", w, host, Key::Expired, false);
        CHECK(g.verdict == Verdict::Unauthorized);
        CHECK(g.counted);
        // The open routes need no key; static files neither.
        CHECK(gate("GET", "/api/lan-http/status", Headers{}, host, Key::None, false).verdict ==
              Verdict::Serve);
        Headers pair{{"origin", origin}};
        CHECK(gate("POST", "/api/lan-http/pair", pair, host, Key::Expired, false).verdict ==
              Verdict::Serve);
        CHECK(gate("GET", "/js/app.js", Headers{}, host, Key::None, false).verdict ==
              Verdict::Serve);
    }

    SECTION("LanHttp — the routes that name a host");

    {
        QString id;
        CHECK(namesHost("/api/hosts/abc-123/apps", &id));
        CHECK_EQ(id, QStringLiteral("abc-123"));
        CHECK(namesHost("/api/hosts/abc-123", &id));
        CHECK_EQ(id, QStringLiteral("abc-123"));
        // An empty segment still names one, which nothing reaches.
        CHECK(namesHost("/api/hosts//apps", &id));
        CHECK(id.isEmpty());
        CHECK(!namesHost("/api/hosts"));
        CHECK(!namesHost("/api/hostsx/abc/apps"));
        CHECK(!namesHost("/api/lan-http/pair/abc"));
        CHECK(!namesHost("/hosts/abc/apps"));
        // Every route of the list under /api/hosts/ names one: each goes
        // through the host check, and a route added there later does too.
        int named = 0;
        for (const QString& r : routeTable()) {
            const QString path = r.section(QLatin1Char(' '), 1);
            if (!path.startsWith(QLatin1String("/api/hosts/"))) continue;
            CHECK(namesHost(QString(path).replace(QLatin1Char('*'), QLatin1String("x")), &id));
            CHECK_EQ(id, QStringLiteral("x"));
            ++named;
        }
        // apps, running-app, stream-state, start, quit, stop-session,
        // launch-proof, quit-ticket, join.
        CHECK_EQ(named, 9);
    }

    SECTION("LanHttp — this machine's own host, on Windows, Linux and macOS, and no other (#42)");

    {
        const QString nativeId = NativeHostBackend::hostUuid();
        const QString nativeType = NativeHostBackend::typeName();
        const auto allowed = [&](const QString& id, const QString& type, bool streams) {
            return hostAllowed(id, type, nativeId, nativeType, streams);
        };
        // This machine's own host, on a server that streams it.
        CHECK(allowed(nativeId, nativeType, true));
        // Sunshine, Apollo and Wolf, wherever they run.
        CHECK(!allowed(QStringLiteral("5A6B7C8D-0000-1111-2222-333344445555"),
                       QStringLiteral("sunshine"), true));
        CHECK(!allowed(QStringLiteral("apollo-uuid"), QStringLiteral("apollo"), true));
        CHECK(!allowed(QStringLiteral("wolf-uuid"), QStringLiteral("wolf"), true));
        CHECK(!allowed(QStringLiteral("gamestream-uuid"), QString(), true));
        // A server that claims this machine's id is not this machine's host,
        // and the native backend under another id is no host of ours either.
        CHECK(!allowed(nativeId, QStringLiteral("sunshine"), true));
        CHECK(!allowed(nativeId, QString(), true));
        CHECK(!allowed(QStringLiteral("other-id"), nativeType, true));
        // A server that streams no host: none at all.
        CHECK(!allowed(nativeId, nativeType, false));
        // Nothing reaches nothing.
        CHECK(!allowed(QString(), nativeType, true));
        CHECK(!hostAllowed(QString(), QString(), QString(), QString(), true));
        // This machine's own host is streamed to a listed TV wherever it is
        // built, and held to the user's own desktop where the host offers that
        // hold: on Windows only.
#if defined(Q_OS_WIN)
        CHECK(kStreamsThisPc);
        CHECK(kHoldsDesktop);
#elif defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
        CHECK(kStreamsThisPc);
        CHECK(!kHoldsDesktop);
#else
        CHECK(!kStreamsThisPc);
        CHECK(!kHoldsDesktop);
#endif
        // Wherever it streams, this machine's own host is reached and no other.
        CHECK(allowed(nativeId, nativeType, kStreamsThisPc) == kStreamsThisPc);
        CHECK(!allowed(QStringLiteral("sun-local"), QStringLiteral("sunshine"), kStreamsThisPc));
    }

    SECTION("LanHttp — each route that names a host, end to end");

    {
        // The server's table as the predicate reads it. A Sunshine on this
        // very machine (127.0.0.1) or on its LAN address is another host:
        // the address is never asked.
        struct Known
        {
            QString type;
            QString address;
        };
        const QString nativeId = NativeHostBackend::hostUuid();
        const QMap<QString, Known> table{
            {nativeId, {NativeHostBackend::typeName(), QStringLiteral("127.0.0.1")}},
            {QStringLiteral("sun-local"),
             {QStringLiteral("sunshine"), QStringLiteral("127.0.0.1")}},
            {QStringLiteral("sun-lan"),
             {QStringLiteral("sunshine"), QStringLiteral("192.168.1.10")}},
            {QStringLiteral("apollo-far"),
             {QStringLiteral("apollo"), QStringLiteral("192.168.1.30")}},
            {QStringLiteral("wolf-far"), {QStringLiteral("wolf"), QStringLiteral("192.168.1.40")}},
        };
        const auto check = [&](bool windows) {
            return [&table, &nativeId, windows](const QString& id) {
                if (!table.contains(id)) return false;
                return hostAllowed(id, table.value(id).type, nativeId,
                                   NativeHostBackend::typeName(), windows);
            };
        };
        const Headers h{{"cookie", "mw_lan_http=T"}, {"origin", origin}};
        for (const QString& r : routeTable()) {
            const QString method = r.section(QLatin1Char(' '), 0, 0);
            const QString pattern = r.section(QLatin1Char(' '), 1);
            if (!pattern.startsWith(QLatin1String("/api/hosts/"))) continue;
            const auto pathFor = [&pattern](const QString& id) {
                return QString(pattern).replace(QLatin1Char('*'), id);
            };
            // This machine's own host, on a server that streams it: served.
            CHECK(
                gate(method, pathFor(nativeId), h, host, Key::Valid, false, check(true)).verdict ==
                Verdict::Serve);
            // Every other: 403, never counted against the TV.
            for (const QString& id : {QStringLiteral("sun-local"), QStringLiteral("sun-lan"),
                                      QStringLiteral("apollo-far"), QStringLiteral("wolf-far"),
                                      QStringLiteral("unknown-id")}) {
                const Gate g = gate(method, pathFor(id), h, host, Key::Valid, false, check(true));
                CHECK(g.verdict == Verdict::OtherHost);
                CHECK(!g.counted);
            }
            // A server that streams no host: not even this machine's own.
            CHECK(
                gate(method, pathFor(nativeId), h, host, Key::Valid, false, check(false)).verdict ==
                Verdict::OtherHost);
            // No check given: none may.
            CHECK(gate(method, pathFor(nativeId), h, host, Key::Valid, false).verdict ==
                  Verdict::OtherHost);
            // Without a good key, the key is what is said: nothing about ids.
            CHECK(gate(method, pathFor(QStringLiteral("sun-lan")), h, host, Key::Expired, false,
                       check(true))
                      .verdict == Verdict::Unauthorized);
        }
        // The host list itself names none: it is filtered (hostsFor).
        CHECK(gate("GET", "/api/hosts", h, host, Key::Valid, false).verdict == Verdict::Serve);
    }

    SECTION("LanHttp — the host list a TV reads");

    {
        const QString nativeId = NativeHostBackend::hostUuid();
        const QString nativeType = NativeHostBackend::typeName();
        const auto entry = [](const QString& uuid, const QString& type, const QString& address,
                              const QString& name) {
            return QJsonObject{
                {"uuid", uuid}, {"backendType", type}, {"activeAddress", address}, {"name", name}};
        };
        const QJsonArray all{
            entry(QStringLiteral("sun-far"), QStringLiteral("sunshine"),
                  QStringLiteral("192.168.1.20"), QStringLiteral("Living room")),
            entry(nativeId, nativeType, QString(), QStringLiteral("This PC")),
            entry(QStringLiteral("sun-local"), QStringLiteral("sunshine"),
                  QStringLiteral("127.0.0.1"), QStringLiteral("Sunshine here")),
            entry(QStringLiteral("apollo-far"), QStringLiteral("apollo"),
                  QStringLiteral("192.168.1.30"), QStringLiteral("Apollo")),
            entry(QStringLiteral("wolf-far"), QStringLiteral("wolf"),
                  QStringLiteral("192.168.1.40"), QStringLiteral("Wolf")),
            entry(nativeId + QStringLiteral("-2"), nativeType, QString(), QStringLiteral("Alias")),
            entry(QStringLiteral("claims"), QStringLiteral("sunshine"), QStringLiteral("10.0.0.9"),
                  QStringLiteral("Claimer")),
        };
        // A server that streams it: this machine's own entry, whole, and nothing of the others.
        const QJsonArray seen = hostsFor(all, nativeId, nativeType, true);
        CHECK_EQ(seen.size(), qsizetype(1));
        CHECK_EQ(seen.at(0).toObject().value("uuid").toString(), nativeId);
        CHECK_EQ(seen.at(0).toObject().value("name").toString(), QStringLiteral("This PC"));
        // A server claiming this machine's id, with its own backend: left out.
        QJsonArray claiming = all;
        claiming.append(entry(nativeId, QStringLiteral("sunshine"), QStringLiteral("10.0.0.9"),
                              QStringLiteral("Impostor")));
        const QJsonArray seenClaim = hostsFor(claiming, nativeId, nativeType, true);
        CHECK_EQ(seenClaim.size(), qsizetype(1));
        CHECK_EQ(seenClaim.at(0).toObject().value("name").toString(), QStringLiteral("This PC"));
        // A server that streams no host: an empty list.
        CHECK(hostsFor(all, nativeId, nativeType, false).isEmpty());
        // Nothing to filter: nothing.
        CHECK(hostsFor(QJsonArray{}, nativeId, nativeType, true).isEmpty());
    }

    SECTION("LanHttp — the gate of the stream socket");

    {
        const auto own = [](int slot) { return slot == 0; };
        // e) No Origin, or another: 403, counted.
        WsGate g = webSocketGate("", host, "/ws", Key::Valid, own);
        CHECK_EQ(g.status, 403);
        CHECK(g.counted);
        CHECK_EQ(webSocketGate("http://evil.example", host, "/ws", Key::Valid, own).status, 403);
        // Another device's slot: 403.
        g = webSocketGate(origin, host, "/ws1", Key::Valid, own);
        CHECK_EQ(g.status, 403);
        CHECK(g.counted);
        // The legacy relay and the control channel: 404.
        CHECK_EQ(webSocketGate(origin, host, "/ws1/stream", Key::Valid, own).status, 404);
        CHECK_EQ(webSocketGate(origin, host, "/ws/stream", Key::Valid, own).status, 404);
        CHECK_EQ(webSocketGate(origin, host, "/ws/control", Key::Valid, own).status, 404);
        // Without a good key: 401, counted, and the slot never asked.
        bool asked = false;
        g = webSocketGate(origin, host, "/ws", Key::Expired, [&asked](int) {
            asked = true;
            return true;
        });
        CHECK_EQ(g.status, 401);
        CHECK(g.counted);
        CHECK(!asked);
        // Its own slot, with its key: open.
        g = webSocketGate(origin, host, "/ws", Key::Valid, own);
        CHECK_EQ(g.status, 0);
        CHECK_EQ(g.slot, 0);
        CHECK_EQ(webSocketGate(origin, host, "/ws", Key::Valid, {}).status, 403);
    }

    SECTION("LanHttp — a path as the log shows it");

    CHECK_EQ(pathForLog("/api/hosts"), QStringLiteral("/api/hosts"));
    CHECK_EQ(pathForLog("/api/lan-http/pair/AbCdEfGhIjKlMnOp"),
             QStringLiteral("/api/lan-http/pair/*"));
    CHECK_EQ(pathForLog("/api/hosts/3f2a-11/start"), QStringLiteral("/api/hosts/*/start"));
    CHECK_EQ(pathForLog("/js/app.js"), QStringLiteral("/js/*"));
    CHECK_EQ(pathForLog("/api/abcdefghijklmnopqrstuvwxy"), QStringLiteral("/api/*"));
    CHECK_EQ(pathForLog("/"), QStringLiteral("/"));

    SECTION("LanHttp — a link's icon is no TV's (#63)");
    {
        namespace hs = mw::homescreen;
        const QString alias = QStringLiteral("x7Kq2AbC90");
        // A TV reads the shell and the manifest, the files as they are...
        CHECK(route("GET", "/"));
        CHECK(route("GET", "/manifest.webmanifest"));
        // ...never the ones an icon is made from: its way in is not the direct
        // one (HttpServer::staticFileAnswer, Arrival::LanHttp), so ?icon= and
        // ?go= get the ordinary bytes, and no header of the icon's. An icon's
        // name (&n=, I63NAME) is read only for one of those two answers, so a
        // TV's &n= is never read either.
        CHECK(hs::appIconPart("/", alias, QString(), hs::IconReach::Elsewhere) ==
              hs::AppIconPart::None);
        CHECK(hs::appIconPart("/index.html", alias, QString(), hs::IconReach::Elsewhere) ==
              hs::AppIconPart::None);
        CHECK(hs::appIconPart("/manifest.webmanifest", QString(), alias,
                              hs::IconReach::Elsewhere) == hs::AppIconPart::None);
    }

    SECTION("LanHttp — the link each listed device opens");

    {
        const QList<QPair<QHostAddress, int>> subnets = {
            {QHostAddress("10.0.0.5"), 8},
            {QHostAddress("192.168.1.10"), 24},
            {QHostAddress("fe80::1"), 64},
            {QHostAddress("127.0.0.1"), 8},
        };
        const QStringList clients = {"192.168.1.150", "10.20.30.40",         "192.168.2.7",
                                     "192.168.1.150", "192.168.1.10",        "8.8.8.8",
                                     "tv.local",      "::ffff:192.168.1.151"};
        const QList<TvLink> links = tvLinks(clients, subnets, 8080);
        // In the list's order, once each, on the device's own subnet.
        CHECK_EQ(links.size(), qsizetype(3));
        if (links.size() == 3) {
            CHECK_EQ(links[0].client, QString("192.168.1.150"));
            CHECK_EQ(links[0].url, QString("http://192.168.1.10:8080/"));
            CHECK_EQ(links[1].client, QString("10.20.30.40"));
            CHECK_EQ(links[1].url, QString("http://10.0.0.5:8080/"));
            CHECK_EQ(links[2].client, QString("192.168.1.151"));
            CHECK_EQ(links[2].url, QString("http://192.168.1.10:8080/"));
        }
        // Port 80 is not written.
        const QList<TvLink> on80 = tvLinks({"192.168.1.150"}, subnets, 80);
        CHECK_EQ(on80.size(), qsizetype(1));
        if (on80.size() == 1) CHECK_EQ(on80[0].url, QString("http://192.168.1.10/"));
        // A device on no subnet of this machine, or nothing listed: no link.
        CHECK(tvLinks({"192.168.2.7"}, subnets, 8080).isEmpty());
        CHECK(tvLinks({}, subnets, 8080).isEmpty());
        CHECK(tvLinks({"192.168.1.150"}, {}, 8080).isEmpty());
        // Only this machine's IPv4 addresses make a link: an IPv6 one, even
        // one that carries an IPv4 address, never does.
        const QList<QPair<QHostAddress, int>> v6Only = {
            {QHostAddress("::ffff:192.168.1.10"), 120},
            {QHostAddress("fd00::10"), 64},
        };
        CHECK(tvLinks({"192.168.1.150"}, v6Only, 8080).isEmpty());
    }
}
