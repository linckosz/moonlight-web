/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * POST /api/hosts/:id/join (issue #68), driven with requests built by hand
 * around the real ShareManager, MultiSessionPin and OwnerProof: who may join,
 * in which order a join is refused, one seat per session, every input outside
 * a booth and the owner's level in one, the optional PIN, the stream PIN
 * routes of 0.5.0 gone, and the booth's routes of the levels.
 */
#include "test_framework.h"
#include "common/PairingCrypto.h"
#include "server/JoinedLevels.h"
#include "server/MultiSessionPin.h"
#include "server/OwnerProof.h"
#include "server/PlayerSeat.h"
#include "server/RestRouter.h"
#include "server/SessionGate.h"
#include "server/LanHttp.h"
#include "server/LanSeats.h"
#include "server/ShareManager.h"
#include "server/routes/JoinRoutes.h"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QStringList>

#include <memory>

namespace {

const QString kHost = QStringLiteral("host-uuid-A");
const QString kHostKeyId = QStringLiteral("host-key-id");
const QString kPin = QStringLiteral("4829");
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
    QString ceiling = QStringLiteral("full");
    QString pin;
    bool booth = false;    ///< --noadmin: what every request says (adminLocked)
    bool admin = false;    ///< what every request says of isLocal (the administrator)
    QStringList ephemeral; ///< session tokens of ephemeral sessions
    JoinedLevels levels;
    JoinRoutesDeps deps;
    /// TVs on plain HTTP: the tokens whose sessions hold, and the seats kept
    /// for them (token → slot, cookie).
    QStringList liveTvs;
    QHash<QString, QPair<int, QString>> keptSeats;
    bool keepSeats = true;
    /// The TVs' seats as the server keeps them (by token here), and the
    /// seats ended by a send-away, each with whether it was already kept out
    /// when its end began.
    LanSeats lanSeats;
    QList<QPair<int, bool>> ended;

    explicit Server(bool tvDeps = true)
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
        deps.isEphemeral = [this](const QString& token) { return ephemeral.contains(token); };
        deps.machineName = [](const QString& token) { return QStringLiteral("PC-") + token; };
        deps.hostKeyId = []() { return kHostKeyId; };
        deps.addressKey = [](const HttpRequest& req) { return req.clientAddress; };
        deps.reportAuthFailure = [this](const QString& address) { reported.append(address); };
        deps.ownerStream = [this](const QString& hostUuid, int) {
            return hostUuid == kHost ? stream : JoinRoutesDeps::Stream{};
        };
        deps.pin = [this]() { return pin; };
        deps.ceiling = [this]() { return ceiling; };
        deps.nowMs = []() { return kNow; };
        if (tvDeps) {
            deps.lanHttpToken = [this](const HttpRequest& req) {
                const QString token = req.headers.value(QStringLiteral("x-lan"));
                return req.lanHttp && liveTvs.contains(token) ? token : QString();
            };
            deps.keepLanSeat = [this](const QString& token, int slot, const QString& cookie) {
                if (!keepSeats) return false;
                keptSeats.insert(token, {slot, cookie});
                lanSeats.hold(token, slot, cookie);
                return true;
            };
        }
        // As the server's: the stream, the seat, then a TV's kept cookie.
        deps.endSeat = [this](int slot) {
            const bool keptOut = levels.isSentAway(kHost, stream.owner, share->holderOf(slot),
                                                   share->entryAddress(slot));
            ended.append({slot, keptOut});
            share->deactivate(slot, ShareManager::EndReason::OwnerToggle);
            lanSeats.releaseSlot(slot);
        };
        registerJoinRoutes(router, *share, pins, proofs, levels, deps);
    }

    /// POST /api/hosts/:id/join from a TV on plain HTTP holding @p token:
    /// no proof, the PIN only when @p typed is given.
    HttpResponse tvJoin(const QString& token, const QString& typed = QString(),
                        const QString& host = kHost)
    {
        HttpRequest req;
        req.method = QStringLiteral("POST");
        req.path = QStringLiteral("/api/hosts/") + host + QStringLiteral("/join");
        QJsonObject body{{QStringLiteral("app_id"), 7}};
        if (!typed.isNull()) body[QStringLiteral("pin")] = typed;
        req.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
        req.clientAddress = QStringLiteral("192.168.1.50");
        req.multiSession = true;
        req.lanHttp = true;
        req.adminLocked = booth;
        if (!token.isEmpty()) req.headers.insert(QStringLiteral("x-lan"), token);
        req.headers.insert(QStringLiteral("user-agent"), QStringLiteral("Mozilla/5.0 TV"));
        HttpResponse reply;
        reply.statusCode = 0;
        router.dispatchAsync(req, [&reply](HttpResponse resp) { reply = std::move(resp); });
        return reply;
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
                      const QString& address = QStringLiteral("192.0.2.20"),
                      bool multiSession = true, bool thisMachine = false,
                      const QString& method = QStringLiteral("POST"))
    {
        HttpRequest req;
        req.method = method;
        req.path = path;
        req.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
        req.clientAddress = address;
        req.multiSession = multiSession;
        req.isThisMachine = thisMachine;
        req.adminLocked = booth;
        req.isLocal = admin;
        if (!token.isEmpty()) req.headers.insert(QStringLiteral("x-session"), token);
        const QString agent = QStringLiteral("Mozilla/5.0 test");
        req.headers.insert(QStringLiteral("user-agent"), agent);
        HttpResponse reply;
        reply.statusCode = 0;
        router.dispatchAsync(req, [&reply](HttpResponse resp) { reply = std::move(resp); });
        return reply;
    }

    HttpResponse join(const Browser& b, const QString& token, const QString& typed = QString(),
                      const QString& address = QStringLiteral("192.0.2.20"))
    {
        QJsonObject body{{QStringLiteral("app_id"), 7},
                         {QStringLiteral("owner_proof"), proof(b, token)}};
        if (!typed.isNull()) body[QStringLiteral("pin")] = typed;
        return post(QStringLiteral("/api/hosts/") + kHost + QStringLiteral("/join"), body, token,
                    address);
    }

    /// GET /api/hosts/:id/joined, as @p token.
    HttpResponse seats(const QString& token, const QString& host = kHost)
    {
        return post(QStringLiteral("/api/hosts/") + host + QStringLiteral("/joined"), QJsonObject(),
                    token, QStringLiteral("192.0.2.20"), true, false, QStringLiteral("GET"));
    }

    /// POST joined/level (@p slot empty) or joined/:slot/level, as @p token,
    /// with a proof for "joined_level" by @p b unless @p withProof is false.
    HttpResponse setLevel(const Browser& b, const QString& token, const QString& level,
                          const QString& slot = QString(), bool withProof = true,
                          const QString& action = QStringLiteral("joined_level"))
    {
        QJsonObject body{{QStringLiteral("level"), level}};
        if (withProof) body[QStringLiteral("owner_proof")] = proof(b, token, action);
        const QString path = QStringLiteral("/api/hosts/") + kHost + QStringLiteral("/joined/") +
                             (slot.isEmpty() ? QString() : slot + QLatin1Char('/')) +
                             QStringLiteral("level");
        return post(path, body, token);
    }

    /// The proof @p b makes for sending seat @p seat away on @p host.
    QJsonObject seatProof(const Browser& b, const QString& token, const QString& seat,
                          const QString& host = kHost)
    {
        const QByteArray nonce = proofs.issue(token, kNow);
        const QByteArray sig = PairingCrypto::sign(
            b.pem, OwnerProof::boothMessage(kHostKeyId, nonce, QStringLiteral("joined_send_away"),
                                            host, seat));
        QJsonObject p;
        p[QStringLiteral("nonce")] = QString::fromLatin1(nonce.toBase64());
        p[QStringLiteral("sig")] = QString::fromLatin1(sig.toBase64());
        return p;
    }

    /// POST joined/:slot/send-away as @p token, with @p proof (none when empty).
    HttpResponse sendAway(const QString& token, int slot, const QJsonObject& proof)
    {
        QJsonObject body;
        if (!proof.isEmpty()) body[QStringLiteral("owner_proof")] = proof;
        return post(QStringLiteral("/api/hosts/") + kHost + QStringLiteral("/joined/") +
                        QString::number(slot) + QStringLiteral("/send-away"),
                    body, token);
    }

    /// @p method @p path from a TV on plain HTTP holding @p token.
    HttpResponse fromTv(const QString& method, const QString& path, const QString& token)
    {
        HttpRequest req;
        req.method = method;
        req.path = path;
        req.body = QByteArrayLiteral("{}");
        req.clientAddress = QStringLiteral("192.168.1.50");
        req.multiSession = true;
        req.lanHttp = true;
        req.adminLocked = booth;
        req.headers.insert(QStringLiteral("x-lan"), token);
        req.headers.insert(QStringLiteral("x-session"), token);
        HttpResponse reply;
        reply.statusCode = 0;
        router.dispatchAsync(req, [&reply](HttpResponse resp) { reply = std::move(resp); });
        return reply;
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
                                    QStringLiteral("192.0.2.20"), false);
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
    CHECK(s.reported.contains(QStringLiteral("192.0.2.20")));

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
    SECTION("join: a seat of its own, at the booth's level, once per session");
    Server s;
    const Browser sam = newBrowser();
    s.keys.insert(QStringLiteral("sam"), sam.spki);
    s.booth = true;
    s.ceiling = QStringLiteral("gamer");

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
    SECTION("join: with the stream join PIN on, the PIN on top of the session");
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
    r = s.join(sam, QStringLiteral("sam"), QStringLiteral("0000"));
    CHECK_EQ(r.statusCode, 401);
    CHECK_EQ(s.share->freeSlot(), ShareManager::kLastSlot);
    // A wrong PIN is never reported to ConnectionGuard.
    CHECK(s.reported.isEmpty());
    // Right.
    r = s.join(sam, QStringLiteral("sam"), kPin);
    CHECK_EQ(r.statusCode, 200);
    // The PIN is in no answer.
    CHECK(!r.body.contains(kPin.toUtf8()));

    // Held back: three wrong tries shut the session's bucket, before its
    // proof or the PIN is looked at.
    const Browser alex = newBrowser();
    s.keys.insert(QStringLiteral("alex"), alex.spki);
    for (int i = 0; i < 3; ++i)
        CHECK_EQ(s.join(alex, QStringLiteral("alex"), QStringLiteral("1111"),
                        QStringLiteral("192.0.2.30"))
                     .statusCode,
                 401);
    r = s.join(alex, QStringLiteral("alex"), kPin, QStringLiteral("192.0.2.30"));
    CHECK_EQ(r.statusCode, 429);
    CHECK(errorOf(r) == QStringLiteral("rate_limited"));
    CHECK(bodyOf(r).value(QStringLiteral("lockout_seconds")).toInt() > 0);

    // Only a JSON string of four ASCII digits is the PIN: the same digits as a
    // number, or with a space, are wrong tries.
    const Browser kim = newBrowser();
    s.keys.insert(QStringLiteral("kim"), kim.spki);
    {
        QJsonObject body{{QStringLiteral("app_id"), 7},
                         {QStringLiteral("owner_proof"), s.proof(kim, QStringLiteral("kim"))},
                         {QStringLiteral("pin"), kPin.toInt()}};
        r = s.post(QStringLiteral("/api/hosts/") + kHost + QStringLiteral("/join"), body,
                   QStringLiteral("kim"), QStringLiteral("192.0.2.40"));
        CHECK_EQ(r.statusCode, 401);
        CHECK(errorOf(r) == QStringLiteral("pin_invalid"));
    }
    r = s.join(kim, QStringLiteral("kim"), QStringLiteral("48 29"), QStringLiteral("192.0.2.40"));
    CHECK_EQ(r.statusCode, 401);
    r = s.join(kim, QStringLiteral("kim"), kPin + QStringLiteral(" "),
               QStringLiteral("192.0.2.40"));
    CHECK_EQ(r.statusCode, 401);

    // No PIN set: none is asked, whatever is typed.
    Server open;
    const Browser robin = newBrowser();
    open.keys.insert(QStringLiteral("robin"), robin.spki);
    CHECK_EQ(open.join(robin, QStringLiteral("robin"), QStringLiteral("whatever")).statusCode, 200);
}

void testTheAdministratorTypesNoPin()
{
    SECTION("join: the stream join PIN is asked of the devices that are not the administrator's");
    {
        // The administrator's session, outside a booth: in without the PIN.
        Server s;
        s.pin = kPin;
        s.admin = true;
        const Browser sam = newBrowser();
        s.keys.insert(QStringLiteral("sam"), sam.spki);
        const HttpResponse r = s.join(sam, QStringLiteral("sam"));
        CHECK_EQ(r.statusCode, 200);
        CHECK(!r.body.contains(kPin.toUtf8()));
    }
    {
        // Still its key's proof, before the PIN would be.
        Server s;
        s.pin = kPin;
        s.admin = true;
        s.keys.insert(QStringLiteral("sam"), newBrowser().spki);
        const HttpResponse r =
            s.post(QStringLiteral("/api/hosts/") + kHost + QStringLiteral("/join"),
                   QJsonObject{{QStringLiteral("app_id"), 7}}, QStringLiteral("sam"));
        CHECK_EQ(r.statusCode, 403);
        CHECK(errorOf(r) == QStringLiteral("owner_proof_required"));
    }
    {
        // An ephemeral session with the same privilege: asked.
        Server s;
        s.pin = kPin;
        s.admin = true;
        s.ephemeral.append(QStringLiteral("sam"));
        const Browser sam = newBrowser();
        s.keys.insert(QStringLiteral("sam"), sam.spki);
        CHECK_EQ(s.join(sam, QStringLiteral("sam")).statusCode, 401);
        CHECK_EQ(s.join(sam, QStringLiteral("sam"), kPin).statusCode, 200);
    }
    {
        // No session, on this machine or not: no seat, as before.
        Server s;
        s.pin = kPin;
        s.admin = true;
        const QString path = QStringLiteral("/api/hosts/") + kHost + QStringLiteral("/join");
        const QJsonObject body{{QStringLiteral("app_id"), 7}};
        HttpResponse r = s.post(path, body, QString(), QStringLiteral("127.0.0.1"), true, true);
        CHECK_EQ(r.statusCode, 403);
        CHECK(errorOf(r) == QStringLiteral("session_required"));
        r = s.post(path, body, QString());
        CHECK_EQ(r.statusCode, 403);
        CHECK(errorOf(r) == QStringLiteral("session_required"));
    }
    {
        // Every try shut: the administrator is held too.
        Server s;
        s.pin = kPin;
        for (int i = 0; i < MultiSessionPin::kGlobalFailures; ++i) {
            const QString token = QStringLiteral("guess-%1").arg(i);
            const Browser b = newBrowser();
            s.keys.insert(token, b.spki);
            s.join(b, token, QStringLiteral("1111"), QStringLiteral("192.0.3.%1").arg(i));
        }
        s.admin = true;
        const Browser sam = newBrowser();
        s.keys.insert(QStringLiteral("sam"), sam.spki);
        const HttpResponse r = s.join(sam, QStringLiteral("sam"));
        CHECK_EQ(r.statusCode, 429);
        CHECK(errorOf(r) == QStringLiteral("rate_limited"));
    }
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

/// A joined seat on @p host held by @p token at @p level, as a join leaves it,
/// for the stream of @p owner.
int seatAt(Server& s, const QString& token, const QString& level, const QString& host = kHost,
           const StreamOwner& owner = StreamOwner::of(false, QStringLiteral("owner-token")))
{
    const int slot = s.share->freeSlot();
    QString link;
    QString cookie;
    if (slot < 0 ||
        !s.share->activateBound(slot, host, 7, multiSessionPermissionsFor(level),
                                QStringLiteral("PC-") + token, QStringLiteral("ua"), link, cookie))
        return -1;
    s.share->markHolder(slot, multiSessionHolderOf(token));
    s.share->setSeatOwner(slot, owner);
    return slot;
}

void testEveryInputOutsideABooth()
{
    SECTION("join: outside a booth every input, whatever multi_session_level says");
    for (const char* ceiling : {"viewer", "gamer", "desktop", "full", "nonsense"}) {
        Server s;
        const Browser sam = newBrowser();
        s.keys.insert(QStringLiteral("sam"), sam.spki);
        s.ceiling = QString::fromLatin1(ceiling);
        const HttpResponse r = s.join(sam, QStringLiteral("sam"));
        CHECK_EQ(r.statusCode, 200);
        const int slot = bodyOf(r).value(QStringLiteral("slot")).toInt(-1);
        CHECK(s.share->permissions(slot).accessLevel() == QStringLiteral("full"));
    }

    SECTION("join: in a booth multi_session_level, read at each join");
    {
        Server s;
        s.booth = true;
        s.ceiling = QStringLiteral("desktop");
        const Browser sam = newBrowser();
        s.keys.insert(QStringLiteral("sam"), sam.spki);
        int slot = bodyOf(s.join(sam, QStringLiteral("sam"))).value(QStringLiteral("slot")).toInt();
        CHECK(s.share->permissions(slot).accessLevel() == QStringLiteral("desktop"));
        s.ceiling = QStringLiteral("nonsense");
        const Browser robin = newBrowser();
        s.keys.insert(QStringLiteral("robin"), robin.spki);
        slot = bodyOf(s.join(robin, QStringLiteral("robin"))).value(QStringLiteral("slot")).toInt();
        CHECK(s.share->permissions(slot).accessLevel() == QStringLiteral("viewer"));
    }
}

void testTheBoardOfAJoinedDevice()
{
    SECTION("join: outside a booth, a seat below full writes nothing on that host's board");
    for (const char* level : {"viewer", "gamer", "desktop"}) {
        Server s;
        const int slot = seatAt(s, QStringLiteral("sam"), QString::fromLatin1(level));
        CHECK(slot >= 0);

        // That host, or a row bound to no host yet: refused, and said so.
        for (const QString& host : {kHost, QString()}) {
            const std::optional<HttpResponse> refused =
                joinedLevelRefusal(*s.share, QStringLiteral("sam"), host, false);
            CHECK(refused.has_value());
            if (!refused) continue;
            CHECK_EQ(refused->statusCode, 403);
            CHECK(errorOf(*refused) == QStringLiteral("joined_level"));
            CHECK(refused->headers.value(QStringLiteral("Cache-Control")) ==
                  QStringLiteral("no-store"));
        }
        // Another host's board, another session, no session at all: not this rule.
        CHECK(!joinedLevelRefusal(*s.share, QStringLiteral("sam"), QStringLiteral("host-uuid-B"),
                                  false));
        CHECK(!joinedLevelRefusal(*s.share, QStringLiteral("alex"), kHost, false));
        CHECK(!joinedLevelRefusal(*s.share, QString(), kHost, false));

        // Read from the seats each time: the seat gone, the rule goes with it.
        s.share->deactivate(slot, ShareManager::EndReason::GuestLeft);
        CHECK(!joinedLevelRefusal(*s.share, QStringLiteral("sam"), kHost, false));
    }

    SECTION("join: outside a booth, a full seat shares like its owner");
    {
        Server s;
        const Browser sam = newBrowser();
        s.keys.insert(QStringLiteral("sam"), sam.spki);
        CHECK_EQ(s.join(sam, QStringLiteral("sam")).statusCode, 200);
        CHECK(!joinedLevelRefusal(*s.share, QStringLiteral("sam"), kHost, false));
        CHECK(!joinedLevelRefusal(*s.share, QStringLiteral("sam"), QString(), false));
    }

    SECTION("join: in a booth, a joined seat shares nothing, at any level");
    for (const char* level : {"viewer", "gamer", "desktop", "full"}) {
        Server s;
        const int slot = seatAt(s, QStringLiteral("sam"), QString::fromLatin1(level));
        for (const QString& host : {kHost, QString()}) {
            const std::optional<HttpResponse> refused =
                joinedLevelRefusal(*s.share, QStringLiteral("sam"), host, true);
            CHECK(refused.has_value());
            if (!refused) continue;
            CHECK_EQ(refused->statusCode, 403);
            CHECK(errorOf(*refused) == QStringLiteral("joined_booth"));
            CHECK(refused->headers.value(QStringLiteral("Cache-Control")) ==
                  QStringLiteral("no-store"));
        }
        // The stream's owner holds no seat, another host's board is not this one.
        CHECK(!joinedLevelRefusal(*s.share, QStringLiteral("owner-token"), kHost, true));
        CHECK(!joinedLevelRefusal(*s.share, QStringLiteral("sam"), QStringLiteral("host-uuid-B"),
                                  true));
        CHECK(!joinedLevelRefusal(*s.share, QString(), kHost, true));
        s.share->deactivate(slot, ShareManager::EndReason::GuestLeft);
        CHECK(!joinedLevelRefusal(*s.share, QStringLiteral("sam"), kHost, true));
    }

    SECTION("join: of a session's seats, the most restrictive decides");
    {
        Server s;
        const QString holder = multiSessionHolderOf(QStringLiteral("sam"));
        ShareManager::Permissions full;
        full.gamepad = true;
        full.keyboardMouse = true;
        QString link;
        QString cookie;
        CHECK(s.share->activateBound(ShareManager::kLastSlot, kHost, 7, full, QStringLiteral("PC"),
                                     QStringLiteral("ua"), link, cookie));
        s.share->markHolder(ShareManager::kLastSlot, holder);
        CHECK(s.share->activateBound(ShareManager::kLastSlot - 1, kHost, 7,
                                     ShareManager::Permissions{}, QStringLiteral("PC"),
                                     QStringLiteral("ua"), link, cookie));
        s.share->markHolder(ShareManager::kLastSlot - 1, holder);
        CHECK(joinedLevelRefusal(*s.share, QStringLiteral("sam"), kHost, false).has_value());
        CHECK(joinedLevelRefusal(*s.share, QStringLiteral("sam"), QString(), false).has_value());
    }

    SECTION("board: a session with a key and no seat proves it, a join's proof never stands");
    {
        Server s;
        const Browser sam = newBrowser();
        for (const char* action : {"activate", "credentials"}) {
            const QString what = QString::fromLatin1(action);
            CHECK(s.proofs.check(QStringLiteral("sam"), sam.spki, kHostKeyId, what, 2,
                                 QJsonObject(), kNow) == OwnerProof::Result::Missing);
            // Signed for a join of that host: not a proof for the board.
            CHECK(s.proofs.check(QStringLiteral("sam"), sam.spki, kHostKeyId, what, 2,
                                 s.proof(sam, QStringLiteral("sam")),
                                 kNow) == OwnerProof::Result::Refused);
        }
    }
}

void testOnlyTheGuestRoutesWithoutASession()
{
    SECTION("session gate: a guest's cookie opens /api/share/player/ and nothing else");
    // The sharing board, as ShareRoutes registers it.
    RestRouter router;
    const auto none = [](const HttpRequest&) { return HttpResponse::json(QJsonObject()); };
    router.get(QStringLiteral("/api/share/status"), none);
    for (const char* path :
         {"/api/share/owner-proof", "/api/share/link-address", "/api/share/pin-check",
          "/api/share/slots/:n/activate", "/api/share/slots/:n/credentials",
          "/api/share/slots/:n/permissions", "/api/share/slots/:n/ttl", "/api/share/slots/:n/name",
          "/api/share/slots/:n/deactivate"})
        router.post(QString::fromLatin1(path), none);

    for (const char* path :
         {"/api/share/status", "/api/share/owner-proof", "/api/share/link-address",
          "/api/share/pin-check", "/api/share/slots/2/activate", "/api/share/slots/2/credentials",
          "/api/share/slots/2/permissions", "/api/share/slots/2/ttl", "/api/share/slots/2/name",
          "/api/share/slots/2/deactivate", "/api/share/player", "/api/shareplayer/x"})
        CHECK(!SessionGate::openWithoutSession(QString::fromLatin1(path)));
    CHECK(SessionGate::openWithoutSession(QStringLiteral("/api/share/player/pin")));

    // A path the gate lets through never reaches the board's routes, however
    // it is spelled.
    for (const char* path :
         {"/api/share/player/../slots/2/activate", "/api/share/player/..%2Fslots/2/credentials",
          "/api/share/player//../../share/status", "/api/share/player/../link-address",
          "/api/share/player/../pin-check"}) {
        const QString p = QString::fromLatin1(path);
        CHECK(SessionGate::openWithoutSession(p));
        CHECK(!router.hasRoute(QStringLiteral("GET"), p));
        CHECK(!router.hasRoute(QStringLiteral("POST"), p));
    }
}

const QString kSeatsPath = QStringLiteral("/api/hosts/host-uuid-A/joined");

/// A booth with the owner's stream up on kHost and its owner's key bound.
struct Booth
{
    Server s;
    Browser owner = newBrowser();
    Browser sam = newBrowser();
    const QString ownerToken = QStringLiteral("owner-token");

    Booth()
    {
        s.booth = true;
        s.keys.insert(ownerToken, owner.spki);
        s.keys.insert(QStringLiteral("sam"), sam.spki);
    }

    int samJoins()
    {
        const HttpResponse r = s.join(sam, QStringLiteral("sam"));
        return r.statusCode == 200 ? bodyOf(r).value(QStringLiteral("slot")).toInt(-1) : -1;
    }
};

void testWhereTheLevelRoutesAnswer()
{
    SECTION("levels: with the key, for a host with a stream; the next ones' in a booth only");
    Booth b;
    b.s.booth = false;
    // Outside a booth: the list, saying so; the next devices' level is a
    // booth's only.
    const HttpResponse list = b.s.seats(b.ownerToken);
    CHECK_EQ(list.statusCode, 200);
    CHECK(!bodyOf(list).value(QStringLiteral("booth")).toBool(true));
    CHECK_EQ(b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer")).statusCode, 404);
    CHECK(errorOf(b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer"))) ==
          QStringLiteral("not_found"));
    CHECK_EQ(b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer"), QStringLiteral("8"))
                 .statusCode,
             404);
    CHECK(b.s.levels.isEmpty());
    // A stream this machine started, outside a booth: any request from here is
    // "this machine", so nobody's key stands for it there.
    b.s.stream.owner = StreamOwner::of(true, QString());
    const HttpResponse here =
        b.s.post(kSeatsPath, QJsonObject(), b.ownerToken, QStringLiteral("127.0.0.1"), true, true,
                 QStringLiteral("GET"));
    CHECK_EQ(here.statusCode, 404);
    CHECK(errorOf(here) == QStringLiteral("not_found"));
    const HttpResponse hereAway = b.s.post(
        kSeatsPath + QStringLiteral("/8/send-away"),
        QJsonObject{{QStringLiteral("owner_proof"),
                     b.s.proof(b.owner, b.ownerToken, QStringLiteral("joined_send_away"), kHost)}},
        b.ownerToken, QStringLiteral("127.0.0.1"), true, true);
    CHECK_EQ(hereAway.statusCode, 404);
    b.s.stream.owner = StreamOwner::of(false, b.ownerToken);

    b.s.booth = true;
    const HttpResponse off =
        b.s.post(kSeatsPath, QJsonObject(), b.ownerToken, QStringLiteral("192.0.2.20"), false,
                 false, QStringLiteral("GET"));
    CHECK_EQ(off.statusCode, 404);

    // No session: nobody's levels.
    CHECK(errorOf(b.s.seats(QString())) == QStringLiteral("session_required"));
    CHECK(errorOf(b.s.setLevel(b.owner, QString(), QStringLiteral("viewer"), QString(), false)) ==
          QStringLiteral("session_required"));
    // No stream on that host.
    b.s.stream.live = false;
    CHECK_EQ(b.s.seats(b.ownerToken).statusCode, 409);
    CHECK(errorOf(b.s.seats(b.ownerToken)) == QStringLiteral("no_stream"));
    CHECK(errorOf(b.s.seats(b.ownerToken, QStringLiteral("host-uuid-B"))) ==
          QStringLiteral("no_stream"));
}

void testWhoSetsTheLevels()
{
    SECTION("levels: the one who started the stream, never a device that joined it");
    Booth b;
    const int slot = b.samJoins();
    CHECK(slot >= 0);

    // The device that joined: not its own level, not the next ones', not a read.
    CHECK_EQ(b.s.seats(QStringLiteral("sam")).statusCode, 403);
    CHECK(errorOf(b.s.seats(QStringLiteral("sam"))) == QStringLiteral("not_owner"));
    HttpResponse r = b.s.setLevel(b.sam, QStringLiteral("sam"), QStringLiteral("viewer"));
    CHECK(errorOf(r) == QStringLiteral("not_owner"));
    r = b.s.setLevel(b.sam, QStringLiteral("sam"), QStringLiteral("viewer"), QString::number(slot));
    CHECK(errorOf(r) == QStringLiteral("not_owner"));
    CHECK(b.s.share->permissions(slot).accessLevel() == QStringLiteral("full"));
    // Another signed-in session, and this machine without a session.
    CHECK(errorOf(b.s.seats(QStringLiteral("alex"))) == QStringLiteral("not_owner"));
    const HttpResponse here =
        b.s.post(kSeatsPath, QJsonObject(), QString(), QStringLiteral("127.0.0.1"), true, true,
                 QStringLiteral("GET"));
    CHECK(errorOf(here) == QStringLiteral("session_required"));

    // The owner: its key's proof for this action on this host, every write.
    r = b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer"), QString(), false);
    CHECK(errorOf(r) == QStringLiteral("owner_proof_required"));
    for (const char* other : {"booth_join", "activate", "launch", "stop"}) {
        r = b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer"), QString(), true,
                         QString::fromLatin1(other));
        CHECK_EQ(r.statusCode, 403);
        CHECK(errorOf(r) == QStringLiteral("owner_proof_refused"));
    }
    // Signed by another key, or for another host.
    r = b.s.setLevel(b.sam, b.ownerToken, QStringLiteral("viewer"));
    CHECK(errorOf(r) == QStringLiteral("owner_proof_refused"));
    const QJsonObject elsewhere{{QStringLiteral("level"), QStringLiteral("viewer")},
                                {QStringLiteral("owner_proof"),
                                 b.s.proof(b.owner, b.ownerToken, QStringLiteral("joined_level"),
                                           QStringLiteral("host-uuid-B"))}};
    CHECK(errorOf(b.s.post(kSeatsPath + QStringLiteral("/level"), elsewhere, b.ownerToken)) ==
          QStringLiteral("owner_proof_refused"));
    // A level proof never stands for a join either.
    const QJsonObject joinWithLevelProof{
        {QStringLiteral("app_id"), 7},
        {QStringLiteral("owner_proof"),
         b.s.proof(b.sam, QStringLiteral("sam"), QStringLiteral("joined_level"))}};
    CHECK(errorOf(b.s.post(kJoinPath, joinWithLevelProof, QStringLiteral("sam"))) ==
          QStringLiteral("owner_proof_refused"));
    // Nothing was written on the way.
    CHECK(b.s.levels.isEmpty());
    CHECK(b.s.share->permissions(slot).accessLevel() == QStringLiteral("full"));

    // The proof is spent even when what it came with is refused.
    QJsonObject body{{QStringLiteral("level"), QStringLiteral("nonsense")},
                     {QStringLiteral("owner_proof"),
                      b.s.proof(b.owner, b.ownerToken, QStringLiteral("joined_level"))}};
    CHECK(errorOf(b.s.post(kSeatsPath + QStringLiteral("/level"), body, b.ownerToken)) ==
          QStringLiteral("bad_level"));
    body[QStringLiteral("level")] = QStringLiteral("viewer");
    CHECK(errorOf(b.s.post(kSeatsPath + QStringLiteral("/level"), body, b.ownerToken)) ==
          QStringLiteral("owner_proof_refused"));

    r = b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer"));
    CHECK_EQ(r.statusCode, 200);
    CHECK(bodyOf(r).value(QStringLiteral("default_level")).toString() == QStringLiteral("viewer"));
}

void testTheLevelsAndTheCeiling()
{
    SECTION("levels: one of four, never above multi_session_level");
    Booth b;
    b.s.ceiling = QStringLiteral("desktop");
    for (const char* bad : {"", "admin", "FULL", "full ", "1"}) {
        const HttpResponse r = b.s.setLevel(b.owner, b.ownerToken, QString::fromLatin1(bad));
        CHECK_EQ(r.statusCode, 400);
        CHECK(errorOf(r) == QStringLiteral("bad_level"));
    }
    {
        // Not a string at all.
        QJsonObject body{{QStringLiteral("level"), 3},
                         {QStringLiteral("owner_proof"),
                          b.s.proof(b.owner, b.ownerToken, QStringLiteral("joined_level"))}};
        CHECK(errorOf(b.s.post(kSeatsPath + QStringLiteral("/level"), body, b.ownerToken)) ==
              QStringLiteral("bad_level"));
    }
    for (const char* above : {"gamer", "full"}) {
        const HttpResponse r = b.s.setLevel(b.owner, b.ownerToken, QString::fromLatin1(above));
        CHECK_EQ(r.statusCode, 400);
        CHECK(errorOf(r) == QStringLiteral("above_ceiling"));
    }
    CHECK(b.s.levels.isEmpty());
    for (const char* ok : {"viewer", "desktop"})
        CHECK_EQ(b.s.setLevel(b.owner, b.ownerToken, QString::fromLatin1(ok)).statusCode, 200);

    // Within, under each ceiling.
    CHECK(JoinedLevels::within(QStringLiteral("viewer"), QStringLiteral("viewer")));
    CHECK(!JoinedLevels::within(QStringLiteral("gamer"), QStringLiteral("desktop")));
    CHECK(!JoinedLevels::within(QStringLiteral("desktop"), QStringLiteral("gamer")));
    CHECK(JoinedLevels::within(QStringLiteral("gamer"), QStringLiteral("full")));
    CHECK(!JoinedLevels::within(QStringLiteral("full"), QStringLiteral("gamer")));
    // A ceiling that is no level is a viewer's.
    CHECK(JoinedLevels::within(QStringLiteral("viewer"), QStringLiteral("nonsense")));
    CHECK(!JoinedLevels::within(QStringLiteral("gamer"), QStringLiteral("nonsense")));
    CHECK(!JoinedLevels::within(QStringLiteral("nonsense"), QStringLiteral("full")));

    SECTION("levels: the owner's choice for the next device, under the ceiling read at each join");
    {
        Booth c;
        CHECK_EQ(c.s.setLevel(c.owner, c.ownerToken, QStringLiteral("desktop")).statusCode, 200);
        int slot = c.samJoins();
        CHECK(c.s.share->permissions(slot).accessLevel() == QStringLiteral("desktop"));
        // The ceiling comes down below the choice: the next one gets the ceiling.
        c.s.ceiling = QStringLiteral("gamer");
        const Browser robin = newBrowser();
        c.s.keys.insert(QStringLiteral("robin"), robin.spki);
        HttpResponse r = c.s.join(robin, QStringLiteral("robin"));
        slot = bodyOf(r).value(QStringLiteral("slot")).toInt(-1);
        CHECK(c.s.share->permissions(slot).accessLevel() == QStringLiteral("gamer"));
        CHECK(bodyOf(c.s.seats(c.ownerToken)).value(QStringLiteral("default_level")).toString() ==
              QStringLiteral("gamer"));
        // A seat already there keeps what it has: a device joining again gets
        // its own seat back, at its level.
        CHECK(c.s.share->permissions(c.samJoins()).accessLevel() == QStringLiteral("desktop"));
    }
}

void testTheChoiceEndsWithItsStream()
{
    SECTION("levels: the choice is gone once its stream ends or changes hands");
    {
        // Another owner's stream on that host now: back to the ceiling.
        Booth b;
        CHECK_EQ(b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer")).statusCode, 200);
        const Browser alex = newBrowser();
        b.s.keys.insert(QStringLiteral("alex"), alex.spki);
        b.s.stream.owner = StreamOwner::of(false, QStringLiteral("alex"));
        const HttpResponse r = b.s.seats(QStringLiteral("alex"));
        CHECK(bodyOf(r).value(QStringLiteral("default_level")).toString() ==
              QStringLiteral("full"));
        // And the first owner's choice does not come back with their stream.
        b.s.stream.owner = StreamOwner::of(false, b.ownerToken);
        CHECK(bodyOf(b.s.seats(b.ownerToken)).value(QStringLiteral("default_level")).toString() ==
              QStringLiteral("full"));
        CHECK(b.s.levels.isEmpty());
    }
    {
        // The stream ended (the sweep, the app's end): its choice goes.
        Booth b;
        CHECK_EQ(b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer")).statusCode, 200);
        b.s.levels.prune([](const QString&, const StreamOwner&) { return true; });
        CHECK(!b.s.levels.isEmpty());
        b.s.levels.prune([](const QString&, const StreamOwner&) { return false; });
        CHECK(b.s.levels.isEmpty());
        CHECK(b.s.share->permissions(b.samJoins()).accessLevel() == QStringLiteral("full"));

        CHECK_EQ(b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("gamer")).statusCode, 200);
        b.s.levels.forget(kHost);
        CHECK(b.s.levels.isEmpty());
    }
    // Nobody to tell apart: nothing kept.
    JoinedLevels levels;
    CHECK(!levels.choose(kHost, StreamOwner{}, QStringLiteral("viewer")));
    CHECK(!levels.choose(QString(), StreamOwner::of(false, QStringLiteral("t")),
                         QStringLiteral("viewer")));
    CHECK(levels.isEmpty());
}

void testOneSeatsLevel()
{
    SECTION("levels: one seat's level, live, to its worker");
    Booth b;
    const int slot = b.samJoins();
    CHECK(slot >= 0);
    QList<std::pair<bool, bool>> pushed;
    QObject::connect(b.s.share.get(), &ShareManager::permissionsChanged,
                     [&pushed](int, bool gamepad, bool keyboardMouse, bool) {
                         pushed.append({gamepad, keyboardMouse});
                     });

    HttpResponse r =
        b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer"), QString::number(slot));
    CHECK_EQ(r.statusCode, 200);
    // Down to the worker: from now on its keys, mouse and pad are refused there.
    CHECK(b.s.share->permissions(slot).accessLevel() == QStringLiteral("viewer"));
    CHECK_EQ(pushed.size(), 1);
    if (!pushed.isEmpty()) {
        CHECK(!pushed.last().first);
        CHECK(!pushed.last().second);
    }
    r = b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("gamer"), QString::number(slot));
    CHECK(b.s.share->permissions(slot).accessLevel() == QStringLiteral("gamer"));
    // Above the ceiling: refused, the seat as it was.
    b.s.ceiling = QStringLiteral("desktop");
    r = b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("full"), QString::number(slot));
    CHECK(errorOf(r) == QStringLiteral("above_ceiling"));
    CHECK(b.s.share->permissions(slot).accessLevel() == QStringLiteral("gamer"));
    b.s.ceiling = QStringLiteral("full");

    SECTION("levels: any other seat answers the same 404");
    // An invitation's row, a seat on another host, a seat of another owner's
    // stream, a free seat, and seats named otherwise than by plain digits.
    QString token;
    QString pin;
    ShareManager::SlotStatus status;
    CHECK(b.s.share->activate(ShareManager::kFirstSlot, kHost, 7, ShareManager::kTtlSecs, token,
                              pin, status));
    const int elsewhere =
        seatAt(b.s, QStringLiteral("robin"), QStringLiteral("full"), QStringLiteral("host-uuid-B"));
    const int othersStream = seatAt(b.s, QStringLiteral("kim"), QStringLiteral("full"), kHost,
                                    StreamOwner::of(false, QStringLiteral("alex")));
    const int free = b.s.share->freeSlot();
    QList<HttpResponse> answers;
    for (const QString& name :
         {QString::number(ShareManager::kFirstSlot), QString::number(elsewhere),
          QString::number(othersStream), QString::number(free), QStringLiteral("0"),
          QStringLiteral("01"), QStringLiteral("+8"), QStringLiteral("99999999999")}) {
        answers.append(b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer"), name));
    }
    for (const HttpResponse& a : answers) {
        CHECK_EQ(a.statusCode, 404);
        CHECK(a.body == answers.first().body);
        CHECK(a.headers == answers.first().headers);
    }
    CHECK(errorOf(answers.first()) == QStringLiteral("not_found"));
    // And a send-away in a booth, and the next ones' level outside one, give
    // that same answer too.
    const HttpResponse inBooth = b.s.post(kSeatsPath + QStringLiteral("/") + QString::number(slot) +
                                              QStringLiteral("/send-away"),
                                          QJsonObject(), b.ownerToken);
    CHECK(inBooth.body == answers.first().body);
    CHECK(inBooth.headers == answers.first().headers);
    CHECK(b.s.share->isBooth(slot));
    b.s.booth = false;
    const HttpResponse offBooth = b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer"));
    CHECK(offBooth.body == answers.first().body);
    CHECK(offBooth.headers == answers.first().headers);
    b.s.booth = true;
    // None of them changed.
    CHECK(b.s.share->permissions(elsewhere).accessLevel() == QStringLiteral("full"));
    CHECK(b.s.share->permissions(othersStream).accessLevel() == QStringLiteral("full"));
}

void testWhatTheListSays()
{
    SECTION("levels: the list says the levels and the seats, and nothing secret");
    Booth b;
    b.s.ceiling = QStringLiteral("desktop");
    const int slot = b.samJoins();
    seatAt(b.s, QStringLiteral("robin"), QStringLiteral("full"), QStringLiteral("host-uuid-B"));
    seatAt(b.s, QStringLiteral("kim"), QStringLiteral("full"), kHost,
           StreamOwner::of(false, QStringLiteral("alex")));
    QString token;
    QString pin;
    ShareManager::SlotStatus status;
    CHECK(b.s.share->activate(ShareManager::kFirstSlot, kHost, 7, ShareManager::kTtlSecs, token,
                              pin, status));

    const HttpResponse r = b.s.seats(b.ownerToken);
    CHECK_EQ(r.statusCode, 200);
    CHECK(r.headers.value(QStringLiteral("Cache-Control")) == QStringLiteral("no-store"));
    const QJsonObject o = bodyOf(r);
    QStringList keys = o.keys();
    keys.sort();
    CHECK(keys == (QStringList{QStringLiteral("booth"), QStringLiteral("ceiling"),
                               QStringLiteral("default_level"), QStringLiteral("seats")}));
    CHECK(o.value(QStringLiteral("booth")).toBool(false));
    CHECK(o.value(QStringLiteral("ceiling")).toString() == QStringLiteral("desktop"));
    CHECK(o.value(QStringLiteral("default_level")).toString() == QStringLiteral("desktop"));
    const QJsonArray seats = o.value(QStringLiteral("seats")).toArray();
    // Sam's seat only: not the other host's, not the other owner's, not the link.
    CHECK_EQ(seats.size(), 1);
    if (!seats.isEmpty()) {
        const QJsonObject seat = seats.first().toObject();
        QStringList seatKeys = seat.keys();
        seatKeys.sort();
        CHECK(seatKeys == (QStringList{QStringLiteral("entry_level"), QStringLiteral("label"),
                                       QStringLiteral("level"), QStringLiteral("plain_http"),
                                       QStringLiteral("slot"), QStringLiteral("streaming")}));
        CHECK_EQ(seat.value(QStringLiteral("slot")).toInt(), slot);
        CHECK(!seat.value(QStringLiteral("plain_http")).toBool(true));
        CHECK(seat.value(QStringLiteral("level")).toString() == QStringLiteral("desktop"));
        CHECK(seat.value(QStringLiteral("entry_level")).toString() == QStringLiteral("desktop"));
        CHECK(seat.value(QStringLiteral("label")).toString() == QStringLiteral("PC-sam"));
    }
    // No holder, no address, no link, no PIN of anybody's.
    CHECK(!r.body.contains(multiSessionHolderOf(QStringLiteral("sam")).toUtf8()));
    CHECK(!r.body.contains("192.0.2.20"));
    CHECK(!r.body.contains(token.toUtf8()));
    CHECK(!r.body.contains(pin.toUtf8()));
    CHECK(!r.body.contains("owner-token"));
}

void testATvOnPlainHttpJoins()
{
    SECTION("join: a TV on plain HTTP joins by its session, without a proof or the PIN");
    Server s;
    s.pin = kPin;
    s.liveTvs.append(QStringLiteral("tv"));

    const HttpResponse r = s.tvJoin(QStringLiteral("tv"));
    CHECK_EQ(r.statusCode, 200);
    const int slot = bodyOf(r).value(QStringLiteral("slot")).toInt(-1);
    CHECK_EQ(slot, ShareManager::kLastSlot);
    CHECK(bodyOf(r).value(QStringLiteral("url")).toString().startsWith(QStringLiteral("/p/")));
    // No cookie for the TV: the server keeps the seat's.
    CHECK(!r.headers.contains(QStringLiteral("Set-Cookie")));
    CHECK(s.keptSeats.contains(QStringLiteral("tv")));
    const QPair<int, QString> kept = s.keptSeats.value(QStringLiteral("tv"));
    CHECK_EQ(kept.first, slot);
    CHECK(!kept.second.isEmpty());
    CHECK_EQ(s.share->slotForCookie(kept.second), slot);
    CHECK(!r.body.contains(kept.second.toUtf8()));
    // Every input outside a booth, marked as a TV's on plain HTTP.
    CHECK(s.share->permissions(slot).accessLevel() == QStringLiteral("full"));
    CHECK(!s.share->permissions(slot).hid);
    CHECK(s.share->isPlainHttpSeat(slot));
    // The PIN's count was not touched: a device on HTTPS still has every try.
    const Browser sam = newBrowser();
    s.keys.insert(QStringLiteral("sam"), sam.spki);
    const HttpResponse wrong = s.join(sam, QStringLiteral("sam"), QStringLiteral("0000"));
    CHECK_EQ(wrong.statusCode, 401);
    Server fresh;
    fresh.pin = kPin;
    fresh.keys.insert(QStringLiteral("sam"), sam.spki);
    const HttpResponse first = fresh.join(sam, QStringLiteral("sam"), QStringLiteral("0000"));
    CHECK_EQ(bodyOf(wrong).value(QStringLiteral("remaining")).toInt(-1),
             bodyOf(first).value(QStringLiteral("remaining")).toInt(-2));

    // Again: the same seat, a fresh cookie, the old one no longer good.
    const HttpResponse again = s.tvJoin(QStringLiteral("tv"));
    CHECK_EQ(again.statusCode, 200);
    CHECK_EQ(bodyOf(again).value(QStringLiteral("slot")).toInt(-1), slot);
    CHECK(s.keptSeats.value(QStringLiteral("tv")).second != kept.second);
    CHECK_EQ(s.share->slotForCookie(kept.second), -1);
}

void testATvWithoutAGoodSession()
{
    SECTION("join: a TV on plain HTTP without a live session gets no seat");
    Server s;
    s.liveTvs.append(QStringLiteral("tv"));
    // No cookie, a session that no longer holds (revoked, out of time, its
    // approver gone, another address, off the list): all the same here.
    for (const QString& token : {QString(), QStringLiteral("stale")}) {
        const HttpResponse r = s.tvJoin(token);
        CHECK_EQ(r.statusCode, 403);
        CHECK(errorOf(r) == QStringLiteral("session_required"));
    }
    CHECK_EQ(s.share->freeSlot(), ShareManager::kLastSlot);
    CHECK(s.keptSeats.isEmpty());

    // Its own stream: nothing to join.
    s.stream.owner = StreamOwner::of(false, QStringLiteral("tv"));
    const HttpResponse own = s.tvJoin(QStringLiteral("tv"));
    CHECK_EQ(own.statusCode, 409);
    CHECK(errorOf(own) == QStringLiteral("own_stream"));
    CHECK_EQ(s.share->freeSlot(), ShareManager::kLastSlot);
}

void testATvSeatThatCannotBeKept()
{
    SECTION("join: a TV's seat the server cannot keep is no seat (fail closed)");
    {
        Server s;
        s.liveTvs.append(QStringLiteral("tv"));
        s.keepSeats = false;
        const HttpResponse r = s.tvJoin(QStringLiteral("tv"));
        CHECK_EQ(r.statusCode, 503);
        CHECK(!r.headers.contains(QStringLiteral("Set-Cookie")));
        CHECK_EQ(s.share->freeSlot(), ShareManager::kLastSlot);
    }
    {
        // A server that keeps no seats for TVs: no such route for them.
        Server s(false);
        const HttpResponse r = s.tvJoin(QStringLiteral("tv"));
        CHECK_EQ(r.statusCode, 404);
        CHECK_EQ(s.share->freeSlot(), ShareManager::kLastSlot);
    }
}

void testHttpsJoinsAsBefore()
{
    SECTION("join: on HTTPS, the proof and the PIN are asked as before, a TV's token or not");
    Server s;
    s.pin = kPin;
    s.liveTvs.append(QStringLiteral("tv"));
    // Not on plain HTTP: the TV's token stands for nothing, the proof is asked.
    HttpRequest req;
    req.method = QStringLiteral("POST");
    req.path = kJoinPath;
    req.body =
        QJsonDocument(QJsonObject{{QStringLiteral("app_id"), 7}}).toJson(QJsonDocument::Compact);
    req.clientAddress = QStringLiteral("192.168.1.50");
    req.multiSession = true;
    req.headers.insert(QStringLiteral("x-lan"), QStringLiteral("tv"));
    req.headers.insert(QStringLiteral("x-session"), QStringLiteral("tv"));
    HttpResponse reply;
    s.router.dispatchAsync(req, [&reply](HttpResponse resp) { reply = std::move(resp); });
    CHECK_EQ(reply.statusCode, 403);
    CHECK(errorOf(reply) == QStringLiteral("pairing_key_required"));
    // A browser with its key: still the PIN.
    const Browser sam = newBrowser();
    s.keys.insert(QStringLiteral("sam"), sam.spki);
    CHECK(errorOf(s.join(sam, QStringLiteral("sam"))) == QStringLiteral("pin_invalid"));
    const HttpResponse ok = s.join(sam, QStringLiteral("sam"), kPin);
    CHECK_EQ(ok.statusCode, 200);
    CHECK(ok.headers.value(QStringLiteral("Set-Cookie"))
              .startsWith(QLatin1String(ShareManager::kPlayerCookie)));
    CHECK(!s.share->isPlainHttpSeat(bodyOf(ok).value(QStringLiteral("slot")).toInt(-1)));
    CHECK(s.keptSeats.isEmpty());
}

/// The value of mw_player in a Cookie header, empty without one.
QString playerCookieIn(const QString& header)
{
    const QString name = QString::fromLatin1(ShareManager::kPlayerCookie) + QLatin1Char('=');
    for (const QString& part : header.split(QLatin1Char(';'))) {
        const QString p = part.trimmed();
        if (p.startsWith(name)) return p.mid(name.size());
    }
    return QString();
}

/// The seat token of a join's answer ("/p/<token>").
QString linkOf(const HttpResponse& r)
{
    return bodyOf(r).value(QStringLiteral("url")).toString().mid(3);
}

void testATvReachesItsOwnSeatOnly()
{
    SECTION("join: on plain HTTP, the player routes reach this TV's own seat and none other");
    Server s;
    s.liveTvs.append(QStringLiteral("tv"));
    const HttpResponse tvJoined = s.tvJoin(QStringLiteral("tv"));
    CHECK_EQ(tvJoined.statusCode, 200);
    const int tvSlot = bodyOf(tvJoined).value(QStringLiteral("slot")).toInt(-1);
    const QString tvLink = linkOf(tvJoined);
    const QString tvCookie = s.keptSeats.value(QStringLiteral("tv")).second;
    // Another device's seat on the same stream.
    const Browser sam = newBrowser();
    s.keys.insert(QStringLiteral("sam"), sam.spki);
    const HttpResponse samJoined = s.join(sam, QStringLiteral("sam"));
    CHECK_EQ(samJoined.statusCode, 200);
    const int samSlot = bodyOf(samJoined).value(QStringLiteral("slot")).toInt(-1);
    const QString samLink = linkOf(samJoined);
    const QString samCookie =
        playerCookieIn(samJoined.headers.value(QStringLiteral("Set-Cookie")).section(';', 0, 0));
    CHECK(tvSlot != samSlot && !samCookie.isEmpty());

    // What the server keeps: this TV's session holds its own seat.
    LanSeats seats;
    seats.hold(QStringLiteral("tv-session"), tvSlot, tvCookie);
    const QString host = QStringLiteral("192.168.1.10:8080");
    const QString path = QStringLiteral("/api/share/player/join");
    // As HttpServer::serveLanHttp: the gate first, then the seat's cookie of
    // the session the key proved, on the player routes only. nullopt: refused.
    const auto cookieSent = [&](const QString& sent, LanHttp::Key key,
                                const QString& sessionId) -> std::optional<QString> {
        QMap<QString, QString> headers{
            {QStringLiteral("cookie"), sent},
            {QStringLiteral("origin"), QStringLiteral("http://") + host}};
        const LanHttp::Gate g =
            LanHttp::gate(QStringLiteral("POST"), path, headers, host, key, false);
        if (g.verdict != LanHttp::Verdict::Serve) return std::nullopt;
        return playerCookieIn(
            LanHttp::withSeatCookie(g.cookieHeader, path, seats.seatOf(sessionId).cookie));
    };
    // The player route's own two factors (ShareRoutes, player/join): the
    // link names a live seat, and the cookie names that same seat.
    const auto routeLets = [&](const QString& link, const std::optional<QString>& cookie) {
        if (!cookie) return false;
        const int slot = s.share->slotForToken(link);
        return slot >= 0 && s.share->slotForCookie(*cookie) == slot;
    };
    const QString lanOnly = QStringLiteral("mw_lan_http=T");

    // z1: a TV's valid session that holds no seat: no cookie, no seat.
    const auto none = cookieSent(lanOnly, LanHttp::Key::Valid, QStringLiteral("other-tv"));
    CHECK(none.has_value() && none->isEmpty());
    CHECK(!routeLets(tvLink, none));
    CHECK(!routeLets(samLink, none));
    // z2: without a valid session: refused at the gate, whatever is sent.
    for (LanHttp::Key key :
         {LanHttp::Key::None, LanHttp::Key::Expired, LanHttp::Key::OtherAddress}) {
        CHECK(!cookieSent(lanOnly + QStringLiteral("; mw_player=") + tvCookie, key,
                          QStringLiteral("tv-session"))
                   .has_value());
    }
    // z3: a mw_player the client sends is never the one that goes on: not
    // without a seat, and not in place of the TV's own.
    const QString forged = lanOnly + QStringLiteral("; mw_player=") + samCookie;
    const auto withoutSeat = cookieSent(forged, LanHttp::Key::Valid, QStringLiteral("other-tv"));
    CHECK(withoutSeat.has_value() && withoutSeat->isEmpty());
    CHECK(!routeLets(samLink, withoutSeat));
    const auto withSeat = cookieSent(forged, LanHttp::Key::Valid, QStringLiteral("tv-session"));
    CHECK(withSeat.has_value() && *withSeat == tvCookie);
    CHECK(!routeLets(samLink, withSeat));
    // z4: another seat, by its link or its socket: refused. Its own: let through.
    const auto own = cookieSent(lanOnly, LanHttp::Key::Valid, QStringLiteral("tv-session"));
    CHECK(!routeLets(samLink, own));
    CHECK(routeLets(tvLink, own));
    const auto ownSeat = [&](int slot) {
        return seats.seatOf(QStringLiteral("tv-session")).slot == slot;
    };
    const QString origin = QStringLiteral("http://") + host;
    CHECK_EQ(LanHttp::webSocketGate(origin, host, QStringLiteral("/ws%1").arg(samSlot),
                                    LanHttp::Key::Valid, ownSeat)
                 .status,
             403);
    CHECK_EQ(LanHttp::webSocketGate(origin, host, QStringLiteral("/ws%1").arg(tvSlot),
                                    LanHttp::Key::Valid, ownSeat)
                 .status,
             0);
    // Once the TV's seat ends, its cookie opens nothing, even kept.
    s.share->deactivate(tvSlot, ShareManager::EndReason::OwnerToggle);
    CHECK(!routeLets(tvLink, own));
}

void testATvInABooth()
{
    SECTION("join: a TV on plain HTTP in a booth gets the booth's level, never above it");
    Server s;
    s.booth = true;
    s.ceiling = QStringLiteral("gamer");
    s.liveTvs.append(QStringLiteral("tv"));
    const HttpResponse r = s.tvJoin(QStringLiteral("tv"));
    CHECK_EQ(r.statusCode, 200);
    const int slot = bodyOf(r).value(QStringLiteral("slot")).toInt(-1);
    CHECK(s.share->permissions(slot).gamepad);
    CHECK(!s.share->permissions(slot).keyboardMouse);
    // Its owner's list says it is a TV on plain HTTP.
    const QJsonArray seats =
        bodyOf(s.seats(QStringLiteral("owner-token"))).value(QStringLiteral("seats")).toArray();
    CHECK_EQ(seats.size(), 1);
    CHECK(seats.first().toObject().value(QStringLiteral("plain_http")).toBool(false));
}

/// Outside a booth, with the owner's stream up on kHost and its key bound.
struct Outside : Booth
{
    Outside() { s.booth = false; }

    /// Sam joins from @p address: the seat, its link and its cookie.
    int samJoins(QString* link = nullptr, QString* cookie = nullptr,
                 const QString& address = QStringLiteral("192.0.2.30"))
    {
        const HttpResponse r = s.join(sam, QStringLiteral("sam"), QString(), address);
        if (r.statusCode != 200) return -1;
        if (link) *link = linkOf(r);
        if (cookie)
            *cookie =
                playerCookieIn(r.headers.value(QStringLiteral("Set-Cookie")).section(';', 0, 0));
        return bodyOf(r).value(QStringLiteral("slot")).toInt(-1);
    }
};

void testTheAdministratorInABoothOrSentAway()
{
    SECTION("join: the administrator types the PIN in a booth, and is refused once sent away");
    {
        // In a booth: asked, the administrator's privilege or not.
        Booth b;
        b.s.pin = kPin;
        b.s.admin = true;
        CHECK_EQ(b.s.join(b.sam, QStringLiteral("sam")).statusCode, 401);
        CHECK_EQ(b.s.join(b.sam, QStringLiteral("sam"), kPin).statusCode, 200);
    }
    {
        // Sent away by the stream's owner: refused before anything else.
        Outside p;
        p.s.admin = true;
        const int seat = p.samJoins();
        CHECK(seat >= 0);
        p.s.admin = false;
        CHECK_EQ(p.s.sendAway(p.ownerToken, seat,
                              p.s.seatProof(p.owner, p.ownerToken, QString::number(seat)))
                     .statusCode,
                 200);
        p.s.pin = kPin;
        p.s.admin = true;
        CHECK(errorOf(p.s.join(p.sam, QStringLiteral("sam"))) == QStringLiteral("sent_away"));
    }
}

void testOneSeatsLevelOutsideABooth()
{
    SECTION("people: outside a booth a seat's level only comes down from its join's");
    Outside o;
    const int slot = o.samJoins();
    CHECK(slot >= 0);
    // Outside a booth a device joins with every input: that is its entry.
    CHECK(o.s.share->entryLevel(slot) == QStringLiteral("full"));
    const QJsonArray listed =
        bodyOf(o.s.seats(o.ownerToken)).value(QStringLiteral("seats")).toArray();
    CHECK_EQ(listed.size(), 1);
    CHECK(listed.first().toObject().value(QStringLiteral("entry_level")).toString() ==
          QStringLiteral("full"));

    const QString n = QString::number(slot);
    CHECK_EQ(o.s.setLevel(o.owner, o.ownerToken, QStringLiteral("viewer"), n).statusCode, 200);
    CHECK(o.s.share->permissions(slot).accessLevel() == QStringLiteral("viewer"));
    CHECK_EQ(o.s.setLevel(o.owner, o.ownerToken, QStringLiteral("gamer"), n).statusCode, 200);
    CHECK(o.s.share->permissions(slot).accessLevel() == QStringLiteral("gamer"));
    // The administrator's ceiling holds here too.
    o.s.ceiling = QStringLiteral("desktop");
    HttpResponse r = o.s.setLevel(o.owner, o.ownerToken, QStringLiteral("full"), n);
    CHECK(errorOf(r) == QStringLiteral("above_ceiling"));
    CHECK(o.s.share->permissions(slot).accessLevel() == QStringLiteral("gamer"));
    o.s.ceiling = QStringLiteral("full");

    // A seat that joined lower: never above it, gamepad and keys each.
    const int low = seatAt(o.s, QStringLiteral("kim"), QStringLiteral("gamer"));
    o.s.share->markEntry(low, QStringLiteral("gamer"), QStringLiteral("192.0.2.40"));
    const QString l = QString::number(low);
    for (const char* above : {"desktop", "full"}) {
        r = o.s.setLevel(o.owner, o.ownerToken, QString::fromLatin1(above), l);
        CHECK_EQ(r.statusCode, 400);
        CHECK(errorOf(r) == QStringLiteral("above_join_level"));
        CHECK(o.s.share->permissions(low).accessLevel() == QStringLiteral("gamer"));
    }
    CHECK_EQ(o.s.setLevel(o.owner, o.ownerToken, QStringLiteral("viewer"), l).statusCode, 200);
    CHECK_EQ(o.s.setLevel(o.owner, o.ownerToken, QStringLiteral("gamer"), l).statusCode, 200);
    // A seat with no entry known: a viewer's at most.
    const int unknown = seatAt(o.s, QStringLiteral("lee"), QStringLiteral("viewer"));
    r = o.s.setLevel(o.owner, o.ownerToken, QStringLiteral("gamer"), QString::number(unknown));
    CHECK(errorOf(r) == QStringLiteral("above_join_level"));
    // In a booth, the ceiling alone, as before.
    o.s.booth = true;
    CHECK_EQ(o.s.setLevel(o.owner, o.ownerToken, QStringLiteral("full"), l).statusCode, 200);
    o.s.booth = false;

    SECTION("people: a TV's seat stays a TV's on plain HTTP when its level changes");
    o.s.liveTvs.append(QStringLiteral("tv"));
    const int tv = bodyOf(o.s.tvJoin(QStringLiteral("tv"))).value(QStringLiteral("slot")).toInt(-1);
    CHECK(tv >= 0);
    CHECK_EQ(o.s.setLevel(o.owner, o.ownerToken, QStringLiteral("viewer"), QString::number(tv))
                 .statusCode,
             200);
    CHECK(o.s.share->isPlainHttpSeat(tv));
    bool tagged = false;
    for (const QJsonValue& v :
         bodyOf(o.s.seats(o.ownerToken)).value(QStringLiteral("seats")).toArray())
        if (v.toObject().value(QStringLiteral("slot")).toInt() == tv)
            tagged = v.toObject().value(QStringLiteral("plain_http")).toBool(false);
    CHECK(tagged);
}

void testTheEntryIsSetOnce()
{
    SECTION("people: a seat's entry is set when it opens, never again, gone with it");
    Outside o;
    const int slot = o.samJoins(nullptr, nullptr, QStringLiteral("192.0.2.30"));
    CHECK(o.s.share->entryAddress(slot) == QStringLiteral("192.0.2.30"));
    // Handed back to its holder from elsewhere: the same entry.
    CHECK_EQ(o.samJoins(nullptr, nullptr, QStringLiteral("192.0.2.31")), slot);
    CHECK(o.s.share->entryAddress(slot) == QStringLiteral("192.0.2.30"));
    CHECK(o.s.share->entryLevel(slot) == QStringLiteral("full"));
    o.s.share->markEntry(slot, QStringLiteral("viewer"), QStringLiteral("192.0.2.99"));
    CHECK(o.s.share->entryLevel(slot) == QStringLiteral("full"));
    CHECK(o.s.share->entryAddress(slot) == QStringLiteral("192.0.2.30"));
    // The seat ends: nothing of it is left for the next one in that slot.
    o.s.share->deactivate(slot, ShareManager::EndReason::GuestLeft);
    CHECK(o.s.share->entryLevel(slot).isEmpty());
    CHECK(o.s.share->entryAddress(slot).isEmpty());
    CHECK(o.s.share->holderOf(slot).isEmpty());
    // In a booth, the level its owner chose when it joined.
    Booth b;
    CHECK_EQ(b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("gamer")).statusCode, 200);
    const int again = b.samJoins();
    CHECK(again >= 0);
    CHECK(b.s.share->entryLevel(again) == QStringLiteral("gamer"));
    // And a new seat in the slot an ended one left starts from its own join.
    Outside p;
    const int first = p.samJoins(nullptr, nullptr, QStringLiteral("192.0.2.30"));
    p.s.share->deactivate(first, ShareManager::EndReason::GuestLeft);
    const Browser kim = newBrowser();
    p.s.keys.insert(QStringLiteral("kim"), kim.spki);
    const HttpResponse kimJoined =
        p.s.join(kim, QStringLiteral("kim"), QString(), QStringLiteral("192.0.2.41"));
    const int reused = bodyOf(kimJoined).value(QStringLiteral("slot")).toInt(-1);
    CHECK_EQ(reused, first);
    CHECK(p.s.share->entryAddress(reused) == QStringLiteral("192.0.2.41"));
}

void testWhoSendsADeviceAway()
{
    SECTION("people: only the stream's owner sends a device away, signed for that seat");
    Outside o;
    const int slot = o.samJoins();
    CHECK(slot >= 0);
    const QString n = QString::number(slot);
    const QString samToken = QStringLiteral("sam");

    // No proof, a spent one, one for another seat or host, another key.
    HttpResponse r = o.s.sendAway(o.ownerToken, slot, QJsonObject());
    CHECK(errorOf(r) == QStringLiteral("owner_proof_required"));
    const QJsonObject other = o.s.seatProof(o.owner, o.ownerToken, QString::number(slot + 1));
    r = o.s.sendAway(o.ownerToken, slot, other);
    CHECK(errorOf(r) == QStringLiteral("owner_proof_refused"));
    r = o.s.sendAway(o.ownerToken, slot,
                     o.s.seatProof(o.owner, o.ownerToken, n, QStringLiteral("host-uuid-B")));
    CHECK(errorOf(r) == QStringLiteral("owner_proof_refused"));
    r = o.s.sendAway(o.ownerToken, slot, o.s.seatProof(o.sam, o.ownerToken, n));
    CHECK(errorOf(r) == QStringLiteral("owner_proof_refused"));
    // A level's proof never stands for it.
    r = o.s.sendAway(o.ownerToken, slot,
                     o.s.proof(o.owner, o.ownerToken, QStringLiteral("joined_level")));
    CHECK(errorOf(r) == QStringLiteral("owner_proof_refused"));
    // The device that joined, and a TV on plain HTTP.
    r = o.s.sendAway(samToken, slot, o.s.seatProof(o.sam, samToken, n));
    CHECK_EQ(r.statusCode, 403);
    CHECK(errorOf(r) == QStringLiteral("not_owner"));
    o.s.liveTvs.append(QStringLiteral("tv"));
    const QString seatsPath = QStringLiteral("/api/hosts/") + kHost + QStringLiteral("/joined");
    const QList<QPair<QString, QString>> tvAsks{
        {QStringLiteral("GET"), seatsPath},
        {QStringLiteral("POST"), QString(seatsPath + QStringLiteral("/level"))},
        {QStringLiteral("POST"),
         QString(seatsPath + QLatin1Char('/') + n + QStringLiteral("/level"))},
        {QStringLiteral("POST"),
         QString(seatsPath + QLatin1Char('/') + n + QStringLiteral("/send-away"))}};
    for (const QPair<QString, QString>& ask : tvAsks) {
        const HttpResponse tv = o.s.fromTv(ask.first, ask.second, QStringLiteral("tv"));
        CHECK_EQ(tv.statusCode, 403);
        CHECK(errorOf(tv) == QStringLiteral("plain_http"));
    }
    // Nothing happened on the way.
    CHECK(o.s.share->isBooth(slot));
    CHECK(o.s.ended.isEmpty());
    CHECK(o.s.levels.isEmpty());

    // The owner's proof for this seat: once.
    const QJsonObject good = o.s.seatProof(o.owner, o.ownerToken, n);
    r = o.s.sendAway(o.ownerToken, slot, good);
    CHECK_EQ(r.statusCode, 200);
    CHECK(o.s.sendAway(o.ownerToken, slot, good).statusCode != 200);
    // Any other seat answers the same 404.
    const int elsewhere =
        seatAt(o.s, QStringLiteral("robin"), QStringLiteral("full"), QStringLiteral("host-uuid-B"));
    const HttpResponse notHere = o.s.sendAway(
        o.ownerToken, elsewhere, o.s.seatProof(o.owner, o.ownerToken, QString::number(elsewhere)));
    CHECK_EQ(notHere.statusCode, 404);
    CHECK(errorOf(notHere) == QStringLiteral("not_found"));
    CHECK(o.s.share->isBooth(elsewhere));
}

void testNoPinOfItsOwn()
{
    SECTION("people: with one PIN for the server, a stream has none to see or to let see");
    for (const bool booth : {false, true}) {
        Outside o;
        o.s.booth = booth;
        const int slot = o.samJoins();
        CHECK(slot >= 0);
        const QString host = QStringLiteral("/api/hosts/") + kHost;
        const QString right = host + QStringLiteral("/joined/") + QString::number(slot) +
                              QStringLiteral("/pin-right");
        for (const QString& path : {QString(host + QStringLiteral("/stream-pin")), right}) {
            const QJsonObject body{
                {QStringLiteral("action"), QStringLiteral("read")},
                {QStringLiteral("allowed"), true},
                {QStringLiteral("stream"), QStringLiteral("7")},
                {QStringLiteral("seat"), QStringLiteral("9")},
                {QStringLiteral("owner_proof"), o.s.proof(o.owner, o.ownerToken)}};
            const HttpResponse r = o.s.post(path, body, o.ownerToken);
            CHECK_EQ(r.statusCode, 404);
            CHECK(errorOf(r) == QStringLiteral("not_found"));
        }
        // The list says nothing of one either.
        CHECK(!bodyOf(o.s.seats(o.ownerToken)).contains(QStringLiteral("per_stream")));
    }
}

void testADeviceSentAway()
{
    SECTION("people: a device sent away ends at once and does not come back on that stream");
    Outside o;
    o.s.pin = kPin;
    QString link;
    QString cookie;
    const HttpResponse first =
        o.s.join(o.sam, QStringLiteral("sam"), kPin, QStringLiteral("192.0.2.30"));
    CHECK_EQ(first.statusCode, 200);
    const int slot = bodyOf(first).value(QStringLiteral("slot")).toInt(-1);
    link = linkOf(first);
    cookie = playerCookieIn(first.headers.value(QStringLiteral("Set-Cookie")).section(';', 0, 0));
    CHECK(!cookie.isEmpty());

    const QJsonObject proof = o.s.seatProof(o.owner, o.ownerToken, QString::number(slot));
    const HttpResponse r = o.s.sendAway(o.ownerToken, slot, proof);
    CHECK_EQ(r.statusCode, 200);
    // Kept out before its end began; ended once.
    CHECK_EQ(o.s.ended.size(), 1);
    if (!o.s.ended.isEmpty()) {
        CHECK_EQ(o.s.ended.first().first, slot);
        CHECK(o.s.ended.first().second);
    }
    CHECK(bodyOf(r).value(QStringLiteral("seats")).toArray().isEmpty());
    // Its link and its cookie open nothing.
    CHECK(!o.s.share->isBooth(slot));
    CHECK_EQ(o.s.share->slotForToken(link), -1);
    CHECK_EQ(o.s.share->slotForCookie(cookie), -1);

    // Not again: its session, from anywhere, before the PIN and its count.
    for (int i = 0; i < 6; ++i) {
        const HttpResponse back = o.s.join(o.sam, QStringLiteral("sam"), QStringLiteral("0000"),
                                           QStringLiteral("192.0.2.%1").arg(60 + i));
        CHECK_EQ(back.statusCode, 403);
        CHECK(errorOf(back) == QStringLiteral("sent_away"));
    }
    // A new session from the address it joined from (a new sign-in).
    const Browser sam2 = newBrowser();
    o.s.keys.insert(QStringLiteral("sam-again"), sam2.spki);
    HttpResponse back =
        o.s.join(sam2, QStringLiteral("sam-again"), kPin, QStringLiteral("192.0.2.30"));
    CHECK(errorOf(back) == QStringLiteral("sent_away"));
    // The PIN's count was not touched.
    const Browser robin = newBrowser();
    o.s.keys.insert(QStringLiteral("robin"), robin.spki);
    const QString robinToken = QStringLiteral("robin");
    const QString wrongPin = QStringLiteral("0000");
    const QString robinAt = QStringLiteral("192.0.2.80");
    const HttpResponse wrong = o.s.join(robin, robinToken, wrongPin, robinAt);
    Server fresh;
    fresh.pin = kPin;
    fresh.keys.insert(robinToken, robin.spki);
    const HttpResponse firstWrong = fresh.join(robin, robinToken, wrongPin, robinAt);
    CHECK_EQ(wrong.statusCode, 401);
    CHECK_EQ(bodyOf(wrong).value(QStringLiteral("remaining")).toInt(-1),
             bodyOf(firstWrong).value(QStringLiteral("remaining")).toInt(-2));
    // Another device, from elsewhere, still joins.
    CHECK_EQ(o.s.join(robin, robinToken, kPin, QStringLiteral("192.0.2.81")).statusCode, 200);

    SECTION("people: the stream ends, and with it who was sent away");
    {
        Outside p;
        const int seat = p.samJoins();
        CHECK_EQ(p.s.sendAway(p.ownerToken, seat,
                              p.s.seatProof(p.owner, p.ownerToken, QString::number(seat)))
                     .statusCode,
                 200);
        CHECK(errorOf(p.s.join(p.sam, QStringLiteral("sam"))) == QStringLiteral("sent_away"));
        p.s.levels.forget(kHost);
        CHECK(p.s.levels.isEmpty());
        CHECK(p.samJoins() >= 0);
    }
    {
        // Another owner's stream on that host: the list is not theirs.
        Outside p;
        const int seat = p.samJoins();
        CHECK_EQ(p.s.sendAway(p.ownerToken, seat,
                              p.s.seatProof(p.owner, p.ownerToken, QString::number(seat)))
                     .statusCode,
                 200);
        p.s.stream.owner = StreamOwner::of(false, QStringLiteral("alex"));
        CHECK(p.samJoins() >= 0);
        CHECK(p.s.levels.isEmpty());
    }
}

void testATvSentAway()
{
    SECTION("people: a TV sent away loses its kept cookie and does not come back");
    Outside o;
    o.s.liveTvs.append(QStringLiteral("tv"));
    o.s.liveTvs.append(QStringLiteral("tv-new"));
    const HttpResponse joined = o.s.tvJoin(QStringLiteral("tv"));
    const int slot = bodyOf(joined).value(QStringLiteral("slot")).toInt(-1);
    const QString link = linkOf(joined);
    const QString cookie = o.s.keptSeats.value(QStringLiteral("tv")).second;
    CHECK(o.s.lanSeats.seatOf(QStringLiteral("tv")).held());

    CHECK_EQ(o.s.sendAway(o.ownerToken, slot,
                          o.s.seatProof(o.owner, o.ownerToken, QString::number(slot)))
                 .statusCode,
             200);
    CHECK(!o.s.lanSeats.seatOf(QStringLiteral("tv")).held());
    CHECK_EQ(o.s.share->slotForToken(link), -1);
    CHECK_EQ(o.s.share->slotForCookie(cookie), -1);
    // Its page loaded again: the same session, refused. A new session at its
    // address (approved again): refused too.
    CHECK(errorOf(o.s.tvJoin(QStringLiteral("tv"))) == QStringLiteral("sent_away"));
    CHECK(errorOf(o.s.tvJoin(QStringLiteral("tv-new"))) == QStringLiteral("sent_away"));
    CHECK(!o.s.lanSeats.seatOf(QStringLiteral("tv-new")).held());
}

void testWhyAPageLeaves()
{
    SECTION("seat: why a page leaves is read as exact booleans");
    using PlayerSeat::Leaving;
    using PlayerSeat::leavingOf;
    CHECK(leavingOf({}) == Leaving::Left);
    CHECK(leavingOf({{QStringLiteral("page_closed"), true}}) == Leaving::Closed);
    CHECK(leavingOf({{QStringLiteral("coming_back"), true}}) == Leaving::ComingBack);
    CHECK(leavingOf({{QStringLiteral("coming_back"), false}}) == Leaving::Left);
    CHECK(leavingOf({{QStringLiteral("coming_back"), QStringLiteral("true")}}) == Leaving::Left);
    CHECK(leavingOf({{QStringLiteral("coming_back"), 1}}) == Leaving::Left);
}

void testAPageThatComesBack()
{
    SECTION("seat: a joined device's page that comes back finds its seat, with no stream on it");
    Server s;
    const auto stop = [&s](int slot) { s.share->setStreaming(slot, false); };
    const int slot = ShareManager::kFirstSlot;
    const auto sit = [&s, slot]() {
        QString token;
        QString cookie;
        CHECK(s.share->activateBound(slot, kHost, 7, ShareManager::Permissions(),
                                     QStringLiteral("PC"), QStringLiteral("agent"), token, cookie));
        s.share->setStreaming(slot, true);
        return cookie;
    };

    QString cookie = sit();
    // Its own stream is in the way of a first rung, never of a replacement.
    CHECK(PlayerSeat::streamInTheWay(*s.share, slot, false));
    CHECK(!PlayerSeat::streamInTheWay(*s.share, slot, true));
    PlayerSeat::leave(*s.share, slot, PlayerSeat::Leaving::ComingBack, stop, nullptr);
    CHECK_EQ(s.share->slotForCookie(cookie), slot);
    CHECK(s.share->isBooth(slot));
    CHECK(!PlayerSeat::streamInTheWay(*s.share, slot, false));

    // A Leave gives the seat up, and so does a page that closed where one PIN
    // serves the server.
    for (const auto why : {PlayerSeat::Leaving::Left, PlayerSeat::Leaving::Closed}) {
        PlayerSeat::leave(*s.share, slot, why, stop, nullptr);
        CHECK_EQ(s.share->slotForCookie(cookie), -1);
        CHECK(!s.share->isStreaming(slot));
        cookie = sit();
    }

    // Where each stream has its own PIN, the stream says whether it waits.
    int asked = 0;
    bool waits = true;
    const auto seatWaits = [&asked, &waits, &s](int one) {
        // Asked once its stream has ended.
        CHECK(!s.share->isStreaming(one));
        ++asked;
        return waits;
    };
    PlayerSeat::leave(*s.share, slot, PlayerSeat::Leaving::ComingBack, stop, seatWaits);
    CHECK_EQ(s.share->slotForCookie(cookie), slot);
    PlayerSeat::leave(*s.share, slot, PlayerSeat::Leaving::Closed, stop, seatWaits);
    CHECK_EQ(s.share->slotForCookie(cookie), slot);
    CHECK_EQ(asked, 2);
    waits = false;
    PlayerSeat::leave(*s.share, slot, PlayerSeat::Leaving::ComingBack, stop, seatWaits);
    CHECK_EQ(s.share->slotForCookie(cookie), -1);
    waits = true;
    cookie = sit();
    PlayerSeat::leave(*s.share, slot, PlayerSeat::Leaving::Left, stop, seatWaits);
    CHECK_EQ(s.share->slotForCookie(cookie), -1);
    CHECK_EQ(asked, 3);
}

void testAnInvitedGuestThatComesBack()
{
    SECTION("seat: an invitation outlives its guest's stream, however the page leaves");
    Server s;
    const int slot = ShareManager::kFirstSlot;
    QString token;
    QString pin;
    ShareManager::SlotStatus status;
    CHECK(s.share->activate(slot, kHost, 7, ShareManager::kTtlSecs, token, pin, status));
    const ShareManager::PinOutcome in =
        s.share->redeemPin(token, pin, QStringLiteral("192.0.2.30"));
    CHECK(in.result == ShareManager::PinResult::Ok);
    int stopped = 0;
    const auto stop = [&s, &stopped](int one) {
        ++stopped;
        s.share->setStreaming(one, false);
    };
    const auto never = [](int) {
        CHECK(false);
        return true;
    };
    for (const auto why : {PlayerSeat::Leaving::Left, PlayerSeat::Leaving::Closed,
                           PlayerSeat::Leaving::ComingBack}) {
        s.share->setStreaming(slot, true);
        CHECK(PlayerSeat::streamInTheWay(*s.share, slot, false));
        PlayerSeat::leave(*s.share, slot, why, stop, never);
        CHECK_EQ(s.share->slotForCookie(in.cookie), slot);
        CHECK(!PlayerSeat::streamInTheWay(*s.share, slot, false));
    }
    CHECK_EQ(stopped, 3);
}

} // namespace

void run_join_routes_tests()
{
    testOnlyWithTheKey();
    testTheRoutesOfTheStreamPinAreGone();
    testWhoMayJoin();
    testAJoinAndItsSeat();
    testThePin();
    testTheAdministratorTypesNoPin();
    testTheAdministratorInABoothOrSentAway();
    testRoomFull();
    testEveryInputOutsideABooth();
    testTheBoardOfAJoinedDevice();
    testOnlyTheGuestRoutesWithoutASession();
    testWhereTheLevelRoutesAnswer();
    testWhoSetsTheLevels();
    testTheLevelsAndTheCeiling();
    testTheChoiceEndsWithItsStream();
    testOneSeatsLevel();
    testWhatTheListSays();
    testATvOnPlainHttpJoins();
    testATvWithoutAGoodSession();
    testATvSeatThatCannotBeKept();
    testHttpsJoinsAsBefore();
    testATvInABooth();
    testATvReachesItsOwnSeatOnly();
    testOneSeatsLevelOutsideABooth();
    testTheEntryIsSetOnce();
    testWhoSendsADeviceAway();
    testNoPinOfItsOwn();
    testADeviceSentAway();
    testATvSentAway();
    testWhyAPageLeaves();
    testAPageThatComesBack();
    testAnInvitedGuestThatComesBack();
}
