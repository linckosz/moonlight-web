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
    bool booth = false; ///< --noadmin: what every request says (adminLocked)
    JoinedLevels levels;
    JoinRoutesDeps deps;
    /// TVs on plain HTTP: the tokens whose sessions hold, and the seats kept
    /// for them (token → slot, cookie).
    QStringList liveTvs;
    QHash<QString, QPair<int, QString>> keptSeats;
    bool keepSeats = true;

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
                return true;
            };
        }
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

void testTheLevelRoutesOnlyInABooth()
{
    SECTION("levels: only in a booth, with the key, for a host with a stream");
    Booth b;
    b.s.booth = false;
    CHECK_EQ(b.s.seats(b.ownerToken).statusCode, 404);
    CHECK(errorOf(b.s.seats(b.ownerToken)) == QStringLiteral("not_found"));
    CHECK_EQ(b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer")).statusCode, 404);
    CHECK_EQ(b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer"), QStringLiteral("8"))
                 .statusCode,
             404);
    CHECK(b.s.levels.isEmpty());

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
    // And the off-booth 404 is that same answer too.
    b.s.booth = false;
    const HttpResponse offBooth =
        b.s.setLevel(b.owner, b.ownerToken, QStringLiteral("viewer"), QString::number(slot));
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
    CHECK(keys == (QStringList{QStringLiteral("ceiling"), QStringLiteral("default_level"),
                               QStringLiteral("seats")}));
    CHECK(o.value(QStringLiteral("ceiling")).toString() == QStringLiteral("desktop"));
    CHECK(o.value(QStringLiteral("default_level")).toString() == QStringLiteral("desktop"));
    const QJsonArray seats = o.value(QStringLiteral("seats")).toArray();
    // Sam's seat only: not the other host's, not the other owner's, not the link.
    CHECK_EQ(seats.size(), 1);
    if (!seats.isEmpty()) {
        const QJsonObject seat = seats.first().toObject();
        QStringList seatKeys = seat.keys();
        seatKeys.sort();
        CHECK(seatKeys == (QStringList{QStringLiteral("label"), QStringLiteral("level"),
                                       QStringLiteral("plain_http"), QStringLiteral("slot"),
                                       QStringLiteral("streaming")}));
        CHECK_EQ(seat.value(QStringLiteral("slot")).toInt(), slot);
        CHECK(!seat.value(QStringLiteral("plain_http")).toBool(true));
        CHECK(seat.value(QStringLiteral("level")).toString() == QStringLiteral("desktop"));
        CHECK(seat.value(QStringLiteral("label")).toString() == QStringLiteral("PC-sam"));
    }
    // No holder, no link, no PIN of anybody's.
    CHECK(!r.body.contains(multiSessionHolderOf(QStringLiteral("sam")).toUtf8()));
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

} // namespace

void run_join_routes_tests()
{
    testOnlyWithTheKey();
    testTheRoutesOfTheStreamPinAreGone();
    testWhoMayJoin();
    testAJoinAndItsSeat();
    testThePin();
    testRoomFull();
    testEveryInputOutsideABooth();
    testTheBoardOfAJoinedDevice();
    testOnlyTheGuestRoutesWithoutASession();
    testTheLevelRoutesOnlyInABooth();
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
}
