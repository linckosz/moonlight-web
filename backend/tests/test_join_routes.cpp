/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * POST /api/hosts/:id/join (issue #68), driven with requests built by hand
 * around the real ShareManager, MultiSessionPin and OwnerProof: who may join,
 * in which order a join is refused, one seat per session at the common level,
 * the optional PIN, and the stream PIN routes of 0.5.0 gone.
 */
#include "test_framework.h"
#include "common/PairingCrypto.h"
#include "server/MultiSessionPin.h"
#include "server/OwnerProof.h"
#include "server/RestRouter.h"
#include "server/ShareManager.h"
#include "server/routes/JoinRoutes.h"

#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QStringList>

#include <memory>

namespace {

const QString kHost = QStringLiteral("host-uuid-A");
const QString kHostKeyId = QStringLiteral("host-key-id");
const QString kPin = QStringLiteral("482913");
const qint64 kNow = 1'000'000;

struct Browser
{
    QByteArray pem;
    QByteArray spki;
};

Browser newBrowser()
{
    Browser b;
    b.pem = PairingCrypto::generatePrivateKeyPem();
    b.spki = PairingCrypto::publicKeySpkiFromPrivatePem(b.pem);
    return b;
}

/// A server around the route, every dependency in plain sight.
struct Server
{
    std::unique_ptr<ShareManager> share;
    MultiSessionPin pins;
    OwnerProof proofs;
    RestRouter router;
    JoinRoutesDeps::Stream stream;
    QHash<QString, QByteArray> keys; ///< session token → its pairing key
    QStringList reported;            ///< addresses fed to ConnectionGuard
    QString level = QStringLiteral("full");
    QString pin;
    JoinRoutesDeps deps;

    Server()
    {
        QFile::remove(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                      QStringLiteral("/share.json"));
        share = std::make_unique<ShareManager>();
        stream.live = true;
        stream.appId = 7;
        stream.owner = StreamOwner::of(false, QStringLiteral("owner-token"));

        deps.sessionToken = [](const HttpRequest& req) {
            return req.headers.value(QStringLiteral("x-session"));
        };
        deps.pairingKey = [this](const QString& token) { return keys.value(token); };
        deps.machineName = [](const QString& token) { return QStringLiteral("PC-") + token; };
        deps.hostKeyId = []() { return kHostKeyId; };
        deps.addressKey = [](const HttpRequest& req) { return req.clientAddress; };
        deps.reportAuthFailure = [this](const QString& address) { reported.append(address); };
        deps.ownerStream = [this](const QString& hostUuid, int) {
            return hostUuid == kHost ? stream : JoinRoutesDeps::Stream{};
        };
        deps.pin = [this]() { return pin; };
        deps.level = [this]() { return level; };
        deps.nowMs = []() { return kNow; };
        registerJoinRoutes(router, *share, pins, proofs, deps);
    }

    QJsonObject proof(const Browser& b, const QString& token,
                      const QString& action = QStringLiteral("booth_join"),
                      const QString& host = kHost)
    {
        const QByteArray nonce = proofs.issue(token, kNow);
        const QByteArray sig =
            PairingCrypto::sign(b.pem, OwnerProof::boothMessage(kHostKeyId, nonce, action, host));
        QJsonObject p;
        p[QStringLiteral("nonce")] = QString::fromLatin1(nonce.toBase64());
        p[QStringLiteral("sig")] = QString::fromLatin1(sig.toBase64());
        return p;
    }

    HttpResponse post(const QString& path, const QJsonObject& body, const QString& token,
                      const QString& address = QStringLiteral("192.168.1.20"),
                      bool multiSession = true, bool thisMachine = false)
    {
        HttpRequest req;
        req.method = QStringLiteral("POST");
        req.path = path;
        req.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
        req.clientAddress = address;
        req.multiSession = multiSession;
        req.isThisMachine = thisMachine;
        if (!token.isEmpty()) req.headers.insert(QStringLiteral("x-session"), token);
        const QString agent = QStringLiteral("Mozilla/5.0 test");
        req.headers.insert(QStringLiteral("user-agent"), agent);
        HttpResponse reply;
        reply.statusCode = 0;
        router.dispatchAsync(req, [&reply](HttpResponse resp) { reply = std::move(resp); });
        return reply;
    }

    HttpResponse join(const Browser& b, const QString& token, const QString& typed = QString(),
                      const QString& address = QStringLiteral("192.168.1.20"))
    {
        QJsonObject body{{QStringLiteral("app_id"), 7},
                         {QStringLiteral("owner_proof"), proof(b, token)}};
        if (!typed.isNull()) body[QStringLiteral("pin")] = typed;
        return post(QStringLiteral("/api/hosts/") + kHost + QStringLiteral("/join"), body, token,
                    address);
    }
};

QJsonObject bodyOf(const HttpResponse& r)
{
    return QJsonDocument::fromJson(r.body).object();
}

QString errorOf(const HttpResponse& r)
{
    return bodyOf(r).value(QStringLiteral("error")).toString();
}

const QString kJoinPath = QStringLiteral("/api/hosts/host-uuid-A/join");

void testOnlyWithTheKey()
{
    SECTION("join: only with multi_session_enabled, for a host with a stream");
    Server s;
    const Browser sam = newBrowser();
    s.keys.insert(QStringLiteral("sam"), sam.spki);
    const HttpResponse off = s.post(kJoinPath, QJsonObject(), QStringLiteral("sam"),
                                    QStringLiteral("192.168.1.20"), false);
    CHECK_EQ(off.statusCode, 404);
    CHECK(errorOf(off) == QStringLiteral("not_found"));

    s.stream.live = false;
    const HttpResponse none = s.join(sam, QStringLiteral("sam"));
    CHECK_EQ(none.statusCode, 409);
    CHECK(errorOf(none) == QStringLiteral("no_stream"));

    // A host that gives each device its own session: nobody's stream to join.
    s.stream.live = true;
    s.stream.supported = false;
    const HttpResponse wolf = s.join(sam, QStringLiteral("sam"));
    CHECK_EQ(wolf.statusCode, 409);
    CHECK(errorOf(wolf) == QStringLiteral("multi_session_unsupported"));
}

void testTheRoutesOfTheStreamPinAreGone()
{
    SECTION("join: the stream PIN's routes of 0.5.0 answer nothing");
    Server s;
    const Browser sam = newBrowser();
    s.keys.insert(QStringLiteral("sam"), sam.spki);
    for (const char* path : {"/api/booth/join", "/api/booth/pin"}) {
        const HttpResponse r = s.post(QString::fromLatin1(path),
                                      {{QStringLiteral("host_uuid"), kHost},
                                       {QStringLiteral("owner_proof"), s.proof(sam, "sam")}},
                                      QStringLiteral("sam"));
        CHECK_EQ(r.statusCode, 404);
    }
    CHECK_EQ(s.share->freeSlot(), ShareManager::kLastSlot);
}

void testWhoMayJoin()
{
    SECTION("join: a signed-in session, never its own stream, with its key's proof");
    Server s;
    const Browser sam = newBrowser();
    const Browser alex = newBrowser();
    s.keys.insert(QStringLiteral("sam"), sam.spki);
    s.keys.insert(QStringLiteral("owner-token"), alex.spki);

    // No session: nothing to hold a seat by, this machine included.
    const HttpResponse anon = s.post(kJoinPath, QJsonObject(), QString());
    CHECK_EQ(anon.statusCode, 403);
    CHECK(errorOf(anon) == QStringLiteral("session_required"));
    const HttpResponse here =
        s.post(kJoinPath, QJsonObject(), QString(), QStringLiteral("127.0.0.1"), true, true);
    CHECK(errorOf(here) == QStringLiteral("session_required"));

    // The one who streams it already has it.
    const HttpResponse own = s.join(alex, QStringLiteral("owner-token"));
    CHECK_EQ(own.statusCode, 409);
    CHECK(errorOf(own) == QStringLiteral("own_stream"));

    // No key bound to the session, no proof, a proof that does not hold.
    const HttpResponse keyless = s.join(newBrowser(), QStringLiteral("keyless"));
    CHECK(errorOf(keyless) == QStringLiteral("pairing_key_required"));
    const HttpResponse missing = s.post(kJoinPath, QJsonObject(), QStringLiteral("sam"));
    CHECK(errorOf(missing) == QStringLiteral("owner_proof_required"));
    const HttpResponse forged = s.join(alex, QStringLiteral("sam"));
    CHECK_EQ(forged.statusCode, 403);
    CHECK(errorOf(forged) == QStringLiteral("owner_proof_refused"));
    CHECK(s.reported.contains(QStringLiteral("192.168.1.20")));

    // A proof made for another action, or another host, never stands for a join.
    for (const char* action : {"launch", "stop", "booth_takeover"}) {
        const QJsonObject body{
            {QStringLiteral("owner_proof"), s.proof(sam, "sam", QString::fromLatin1(action))}};
        CHECK(errorOf(s.post(kJoinPath, body, QStringLiteral("sam"))) ==
              QStringLiteral("owner_proof_refused"));
    }
    const QJsonObject elsewhere{
        {QStringLiteral("owner_proof"),
         s.proof(sam, "sam", QStringLiteral("booth_join"), QStringLiteral("host-uuid-B"))}};
    CHECK(errorOf(s.post(kJoinPath, elsewhere, QStringLiteral("sam"))) ==
          QStringLiteral("owner_proof_refused"));
    // Nobody got a seat on the way.
    CHECK_EQ(s.share->freeSlot(), ShareManager::kLastSlot);
}

void testAJoinAndItsSeat()
{
    SECTION("join: a seat of its own, at the common level, once per session");
    Server s;
    const Browser sam = newBrowser();
    s.keys.insert(QStringLiteral("sam"), sam.spki);
    s.level = QStringLiteral("gamer");

    HttpResponse r = s.join(sam, QStringLiteral("sam"));
    CHECK_EQ(r.statusCode, 200);
    const int slot = bodyOf(r).value(QStringLiteral("slot")).toInt(-1);
    // The highest seat, above the board's invitation rows.
    CHECK_EQ(slot, ShareManager::kLastSlot);
    CHECK(bodyOf(r).value(QStringLiteral("url")).toString().startsWith(QStringLiteral("/p/")));
    CHECK(r.headers.value(QStringLiteral("Set-Cookie"))
              .startsWith(QLatin1String(ShareManager::kPlayerCookie)));
    CHECK(r.headers.value(QStringLiteral("Cache-Control")) == QStringLiteral("no-store"));
    CHECK(s.share->isBooth(slot));
    const ShareManager::Permissions perms = s.share->permissions(slot);
    CHECK(perms.gamepad);
    CHECK(!perms.keyboardMouse);

    // Again from the same session: the same seat, never a second one.
    r = s.join(sam, QStringLiteral("sam"));
    CHECK_EQ(r.statusCode, 200);
    CHECK_EQ(bodyOf(r).value(QStringLiteral("slot")).toInt(-1), slot);
    CHECK_EQ(s.share->freeSlot(), ShareManager::kLastSlot - 1);

    // The levels, and anything else as a viewer's.
    CHECK(multiSessionPermissionsFor(QStringLiteral("full")).gamepad);
    CHECK(multiSessionPermissionsFor(QStringLiteral("full")).keyboardMouse);
    CHECK(multiSessionPermissionsFor(QStringLiteral("desktop")).keyboardMouse);
    CHECK(!multiSessionPermissionsFor(QStringLiteral("desktop")).gamepad);
    CHECK(!multiSessionPermissionsFor(QStringLiteral("nonsense")).gamepad);
    CHECK(!multiSessionPermissionsFor(QStringLiteral("nonsense")).keyboardMouse);
    // The holder digest is never the token.
    CHECK(!multiSessionHolderOf(QStringLiteral("sam")).contains(QStringLiteral("sam")));
    CHECK(multiSessionHolderOf(QString()).isEmpty());
}

void testThePin()
{
    SECTION("join: with multi_session_pin set, the PIN on top of the session");
    Server s;
    s.pin = kPin;
    const Browser sam = newBrowser();
    s.keys.insert(QStringLiteral("sam"), sam.spki);

    // Asked for, nothing typed: 401, nothing given.
    HttpResponse r = s.join(sam, QStringLiteral("sam"));
    CHECK_EQ(r.statusCode, 401);
    CHECK(errorOf(r) == QStringLiteral("pin_invalid"));
    CHECK(bodyOf(r).contains(QStringLiteral("remaining")));
    // Wrong.
    r = s.join(sam, QStringLiteral("sam"), QStringLiteral("000000"));
    CHECK_EQ(r.statusCode, 401);
    CHECK_EQ(s.share->freeSlot(), ShareManager::kLastSlot);
    // A wrong PIN is never reported to ConnectionGuard.
    CHECK(s.reported.isEmpty());
    // Right, spaces and all.
    r = s.join(sam, QStringLiteral("sam"), QStringLiteral("482 913"));
    CHECK_EQ(r.statusCode, 200);
    // The PIN is in no answer.
    CHECK(!r.body.contains(kPin.toUtf8()));

    // Held back: three wrong tries shut the session's bucket, before its
    // proof or the PIN is looked at.
    const Browser alex = newBrowser();
    s.keys.insert(QStringLiteral("alex"), alex.spki);
    for (int i = 0; i < 3; ++i)
        CHECK_EQ(s.join(alex, QStringLiteral("alex"), QStringLiteral("111111"),
                        QStringLiteral("192.168.1.30"))
                     .statusCode,
                 401);
    r = s.join(alex, QStringLiteral("alex"), kPin, QStringLiteral("192.168.1.30"));
    CHECK_EQ(r.statusCode, 429);
    CHECK(errorOf(r) == QStringLiteral("rate_limited"));
    CHECK(bodyOf(r).value(QStringLiteral("lockout_seconds")).toInt() > 0);

    // No PIN set: none is asked, whatever is typed.
    Server open;
    const Browser robin = newBrowser();
    open.keys.insert(QStringLiteral("robin"), robin.spki);
    CHECK_EQ(open.join(robin, QStringLiteral("robin"), QStringLiteral("whatever")).statusCode, 200);
}

void testRoomFull()
{
    SECTION("join: every seat taken");
    Server s;
    QList<Browser> browsers;
    int n = 0;
    while (s.share->freeSlot() >= 0) {
        const QString token = QStringLiteral("t%1").arg(n++);
        browsers.append(newBrowser());
        s.keys.insert(token, browsers.last().spki);
        CHECK_EQ(s.join(browsers.last(), token).statusCode, 200);
    }
    const Browser late = newBrowser();
    s.keys.insert(QStringLiteral("late"), late.spki);
    const HttpResponse r = s.join(late, QStringLiteral("late"));
    CHECK_EQ(r.statusCode, 503);
    CHECK(errorOf(r) == QStringLiteral("room_full"));
}

} // namespace

void run_join_routes_tests()
{
    testOnlyWithTheKey();
    testTheRoutesOfTheStreamPinAreGone();
    testWhoMayJoin();
    testAJoinAndItsSeat();
    testThePin();
    testRoomFull();
}
