/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The streams that have a PIN of their own, tied to the server's slots and
 * seats (server/StreamDesk.h, issue #68), and the join route by that PIN: who
 * comes in and how, what a start finds, what goes when a role moves, a device
 * is removed or a session ends, and who shares by a link.
 */
#include "test_framework.h"
#include "common/PairingCrypto.h"
#include "server/JoinedLevels.h"
#include "server/LanSeats.h"
#include "server/MultiSessionGate.h"
#include "server/MultiSessionPin.h"
#include "server/OwnerProof.h"
#include "server/PlayerSeat.h"
#include "server/RestRouter.h"
#include "server/ShareManager.h"
#include "server/StreamDesk.h"
#include "server/routes/JoinRoutes.h"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QStandardPaths>

#include <functional>
#include <memory>
#include <optional>

namespace {

using Kind = StreamRoles::Kind;
using Number = StreamDesk::Number;
using LinkAnswer = StreamDesk::Link::Answer;

constexpr qint64 kNow = 1'700'000'000'000;
const QString kHost = QStringLiteral("host-uuid-A");
const QString kOther = QStringLiteral("host-uuid-B");
const QString kKeyId = QStringLiteral("host-key-id");
constexpr int kApp = 7;    // on screen-1
constexpr int kAppTwo = 8; // on screen-2

struct Browser
{
    QByteArray pem;
    QByteArray spki;
};

StreamOwner session(const char* token)
{
    return StreamOwner::of(false, QString::fromLatin1(token));
}

StreamOwner thisMachine()
{
    return StreamOwner::of(true, QString());
}

QJsonObject bodyOf(const HttpResponse& r)
{
    return QJsonDocument::fromJson(r.body).object();
}

QString errorOf(const HttpResponse& r)
{
    return bodyOf(r).value(QStringLiteral("error")).toString();
}

/// The server around the desk: its slots, its seats, its gate and its join
/// route, each in plain sight.
struct Server
{
    struct Slot
    {
        bool live = false;
        QString host;
        QString screen;
        int appId = 0;
        StreamOwner owner;
        StreamOwner streamOwner;
        Number stream = 0;
    };

    qint64 ms = 5'000'000;
    int drawn = 0;
    bool concurrent = true; ///< apps side by side, one stream a screen
    bool booth = false;
    bool asked = true;
    QString ceiling = QStringLiteral("desktop"); ///< multi_session_level
    QMap<int, Slot> pool; ///< 0..1 the owner's, 2.. the guests', 10.. owners' again
    MultiSessionGate::HeldStreams held;
    MultiSessionPin ladder;
    std::unique_ptr<ShareManager> share;
    std::unique_ptr<StreamDesk> desk;
    OwnerProof proofs;
    RestRouter router;
    JoinedLevels levels;
    LanSeats lanSeats;
    QHash<QString, Browser> browsers;
    QStringList liveTvs;
    QList<int> ended;          ///< the seats ended at once, in order
    QList<int> sentAway;       ///< those of them whose device was sent away
    QList<int> legs;           ///< the starter's streams another owner stopped
    QHash<int, QString> given; ///< what the starter's streams were given

    explicit Server(bool emptyBoard = true)
    {
        if (emptyBoard)
            QFile::remove(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                          QStringLiteral("/share.json"));
        share = std::make_unique<ShareManager>();
        StreamDesk::Deps d;
        d.live = [this]() {
            QList<StreamDesk::Live> live;
            for (auto it = pool.cbegin(); it != pool.cend(); ++it)
                if (it->live) live.append({it.key(), guest(it.key()), it->stream, it->owner});
            return live;
        };
        d.screenOf = [this](const QString&, int appId) { return screenOf(appId); };
        d.endSeat = [this](int slot) { endSeat(slot); };
        d.endSentAway = [this](int slot) {
            sentAway.append(slot);
            endSeat(slot);
        };
        d.endStarter = [this](Number stream) {
            for (int slot : pool.keys()) {
                if (guest(slot) || !pool[slot].live || pool[slot].stream != stream) continue;
                legs.append(slot);
                stop(slot);
            }
        };
        d.levelStarter = [this](Number stream, const QString& level) {
            for (auto it = pool.cbegin(); it != pool.cend(); ++it)
                if (!guest(it.key()) && it->live && it->stream == stream)
                    given.insert(it.key(), level);
        };
        d.disowned = [this](Number stream, const StreamDesk::Place& place) {
            held.forget(place.hostUuid, place.screen);
            for (auto it = pool.begin(); it != pool.end(); ++it)
                if (guest(it.key()) && it->stream == stream) it->streamOwner = StreamOwner{};
        };
        desk = std::make_unique<StreamDesk>(ladder, *share, d);
        desk->setClockForTesting([this]() { return ms; });
        desk->setDrawForTesting([this]() {
            return QStringLiteral("%1").arg(100000 + ++drawn, 6, 10, QLatin1Char('0'));
        });
        QObject::connect(share.get(), &ShareManager::slotChanged, share.get(),
                         [this](int slot) { desk->seatChanged(slot); });

        JoinRoutesDeps j;
        j.sessionToken = [](const HttpRequest& req) {
            return req.headers.value(QStringLiteral("x-session"));
        };
        j.pairingKey = [this](const QString& token) { return browsers.value(token).spki; };
        j.machineName = [](const QString& token) { return QStringLiteral("PC-") + token; };
        j.hostKeyId = []() { return kKeyId; };
        j.addressKey = [](const HttpRequest& req) { return req.clientAddress; };
        j.ownerStream = [this](const QString& hostUuid, int appId) {
            return joinable(hostUuid, appId);
        };
        j.ceiling = [this]() { return ceiling; };
        j.nowMs = []() { return kNow; };
        j.lanHttpToken = [this](const HttpRequest& req) {
            const QString token = req.headers.value(QStringLiteral("x-lan"));
            return req.lanHttp && liveTvs.contains(token) ? token : QString();
        };
        j.keepLanSeat = [this](const QString& token, int slot, const QString& cookie) {
            lanSeats.hold(token, slot, cookie);
            return true;
        };
        j.endSeat = [this](int slot) { endSeat(slot); };
        j.desk = desk.get();
        j.pinAsked = [this]() {
            desk->setPinAsked(asked);
            return asked;
        };
        // A server PIN that would refuse every join, were it asked.
        j.pin = []() { return QStringLiteral("-"); };
        registerJoinRoutes(router, *share, ladder, proofs, levels, j);
    }

    static bool guest(int slot) { return slot >= 2 && slot < 10; }
    QString screenOf(int appId) const
    {
        if (!concurrent) return QString();
        return appId == kAppTwo ? QStringLiteral("screen-2") : QStringLiteral("screen-1");
    }
    StreamDesk::Place place(int appId = kApp) const { return {kHost, screenOf(appId), appId}; }

    // What main.cpp does with a slot.

    void stop(int slot)
    {
        pool[slot] = Slot{};
        desk->refresh();
    }
    void endSeat(int slot)
    {
        ended.append(slot);
        if (pool.value(slot).live) stop(slot);
        share->deactivate(slot, ShareManager::EndReason::OwnerToggle);
        lanSeats.releaseSlot(slot);
    }
    /// The gate's answer to a start of @p who.
    MultiSessionGate::Verdict gate(const StreamOwner& who, const QJsonObject& body = {},
                                   int appId = kApp, bool standby = false)
    {
        desk->refresh();
        QList<MultiSessionGate::Candidate> all;
        for (auto it = pool.cbegin(); it != pool.cend(); ++it) {
            if (!it->live || it->host != kHost) continue;
            const bool g = guest(it.key());
            all.append(
                {{g ? it->streamOwner : it->owner, it->appId, it.key(),
                  g ? MultiSessionGate::Reach::GuestSlot : MultiSessionGate::Reach::OwnerSlot},
                 QString(),
                 it->screen});
        }
        MultiSessionGate::Input in;
        in.keyOn = true;
        in.requester = who;
        in.action = MultiSessionGate::startAction(body, standby);
        in.inReach = MultiSessionGate::collectInReach(
            true, in.action, all, [&](const MultiSessionGate::Candidate& c) {
                return !concurrent || MultiSessionGate::sameScreen(c.stream.appId, c.screen, appId,
                                                                   screenOf(appId));
            });
        return MultiSessionGate::decide(in).verdict;
    }
    static std::optional<StreamDesk::Entry> starter(const StreamOwner& who, Kind kind)
    {
        return StreamDesk::Entry{who, kind, QStringLiteral("full"), QStringLiteral("198.51.100.1")};
    }
    /// A start past the gate takes slot @p slot. False when it is refused.
    bool spawn(int slot, const std::optional<StreamDesk::Entry>& who, int appId = kApp)
    {
        const StreamDesk::Start s = desk->starting(place(appId), who);
        if (!s.allowed) return false;
        pool[slot] =
            Slot{true,          kHost,   screenOf(appId), appId, who ? who->who : StreamOwner{},
                 StreamOwner{}, s.stream};
        held.forget(kHost, screenOf(appId));
        desk->refresh();
        return true;
    }
    /// And is up.
    Number ready(int slot, const std::optional<StreamDesk::Entry>& who)
    {
        Slot& sl = pool[slot];
        if (!desk->runs(sl.stream)) sl.stream = desk->started({sl.host, sl.screen, sl.appId}, who);
        desk->refresh();
        return sl.stream;
    }
    Number start(const StreamOwner& who, int slot = 0, int appId = kApp, Kind kind = Kind::Session)
    {
        if (gate(who, {}, appId) != MultiSessionGate::Verdict::Allow) return 0;
        if (!spawn(slot, starter(who, kind), appId)) return 0;
        return ready(slot, starter(who, kind));
    }
    /// The device of seat @p slot starts its stream. False when refused.
    bool play(int slot, const QString& opening)
    {
        const int appId = share->appForSlot(slot);
        const auto stream = desk->seatStream(slot, opening, place(appId));
        if (!stream) return false;
        Slot sl{true, kHost, screenOf(appId), appId, StreamOwner{}, StreamOwner{}, *stream};
        sl.streamOwner = *stream != 0
                             ? desk->owner(*stream)
                             : MultiSessionGate::streamOwnerOf({}, held.ownerOf(kHost, sl.screen),
                                                               share->seatOwner(slot));
        held.note(kHost, sl.screen, sl.streamOwner);
        pool[slot] = sl;
        desk->refresh();
        return true;
    }
    bool play(int slot) { return play(slot, share->opening(slot)); }

    JoinRoutesDeps::Stream joinable(const QString& hostUuid, int appId)
    {
        JoinRoutesDeps::Stream s;
        QList<MultiSessionGate::Candidate> all;
        for (auto it = pool.cbegin(); it != pool.cend(); ++it)
            if (it->live && it->host == hostUuid)
                all.append({{guest(it.key()) ? it->streamOwner : it->owner, it->appId, it.key(),
                             guest(it.key()) ? MultiSessionGate::Reach::GuestSlot
                                             : MultiSessionGate::Reach::OwnerSlot},
                            QString(),
                            it->screen});
        const int pick =
            MultiSessionGate::joinableStream(all, appId, appId > 0 ? screenOf(appId) : QString());
        if (pick < 0) return s;
        s.live = true;
        s.appId = all.at(pick).stream.appId;
        s.number = pool.value(all.at(pick).stream.slot).stream;
        s.owner = desk->owner(s.number);
        return s;
    }

    /// What @p token's browser signs over a fresh challenge of its own, its key
    /// made the first time.
    QJsonObject signedBy(const QString& token,
                         const std::function<QByteArray(const QByteArray& nonce)>& message)
    {
        if (!browsers.contains(token)) {
            Browser b;
            b.pem = PairingCrypto::generatePrivateKeyPem();
            b.spki = PairingCrypto::publicKeySpkiFromPrivatePem(b.pem);
            browsers.insert(token, b);
        }
        const QByteArray nonce = proofs.issue(token, kNow);
        const QByteArray sig = PairingCrypto::sign(browsers.value(token).pem, message(nonce));
        return {{QStringLiteral("nonce"), QString::fromLatin1(nonce.toBase64())},
                {QStringLiteral("sig"), QString::fromLatin1(sig.toBase64())}};
    }

    // The routes of a stream's role.

    /// One request there: its body says what @p act does, signed as such.
    struct Doing
    {
        QString token;
        OwnerProof::StreamAct act;
        QJsonObject body;
        int slot = -1;
        bool proof = true;
        /// What is signed instead of @p act.
        std::optional<OwnerProof::StreamAct> signedAct;
        bool isThisMachine = false;
        bool viaTunnel = false;
        bool localChannel = false;
        bool lanHttp = false;
        bool multiSession = true;
        QString host = kHost;
    };
    static Doing doing(const char* token, const char* action, Number stream,
                       StreamRoles::Seat seat = 0, int slot = -1, const char* level = "")
    {
        Doing d;
        d.token = QString::fromLatin1(token);
        d.slot = slot;
        d.act = {QString::fromLatin1(action), QString::fromLatin1(level), kHost,
                 StreamDesk::written(stream), seat != 0 ? StreamDesk::written(seat) : QString()};
        return d;
    }
    HttpResponse route(const char* method, const QString& path, const Doing& d,
                       const QJsonObject& body)
    {
        HttpRequest req;
        req.method = QString::fromLatin1(method);
        req.path = QStringLiteral("/api/hosts/") + d.host + QLatin1Char('/') + path;
        req.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
        req.clientAddress = QStringLiteral("192.0.2.20");
        req.multiSession = d.multiSession;
        req.adminLocked = booth;
        req.isThisMachine = d.isThisMachine;
        req.viaTunnel = d.viaTunnel;
        req.localChannel = d.localChannel;
        req.lanHttp = d.lanHttp;
        if (!d.token.isEmpty()) req.headers.insert(QStringLiteral("x-session"), d.token);
        HttpResponse reply;
        reply.statusCode = 0;
        router.dispatchAsync(req, [&reply](HttpResponse r) { reply = std::move(r); });
        return reply;
    }
    HttpResponse does(const Doing& d)
    {
        const auto is = [&d](const char* action) { return d.act.action == QLatin1String(action); };
        QJsonObject body = d.body;
        body[QStringLiteral("stream")] = d.act.stream;
        QString path = QStringLiteral("stream-pin");
        if (d.slot >= 0) {
            path = QStringLiteral("joined/%1/").arg(d.slot);
        }
        if (!d.act.seat.isEmpty()) body[QStringLiteral("seat")] = d.act.seat;
        if (is(OwnerProof::kReadPin) || is(OwnerProof::kNewPin)) {
            if (!body.contains(QStringLiteral("action")))
                body[QStringLiteral("action")] =
                    is(OwnerProof::kNewPin) ? QStringLiteral("new") : QStringLiteral("read");
        } else if (is(OwnerProof::kLevel)) {
            path = d.slot >= 0            ? path + QStringLiteral("level")
                   : d.act.seat.isEmpty() ? QStringLiteral("joined/level")
                                          : QStringLiteral("stream-level");
            body[QStringLiteral("level")] = d.act.value;
        } else if (is(OwnerProof::kRemove)) {
            path = d.slot >= 0 ? path + QStringLiteral("send-away") : QStringLiteral("stream-stop");
        } else {
            path = QStringLiteral("stream-owner");
            body[QStringLiteral("owner")] = is(OwnerProof::kNameOwner);
        }
        if (d.proof && !d.token.isEmpty())
            body[QStringLiteral("owner_proof")] = signedBy(d.token, [&d](const QByteArray& nonce) {
                return OwnerProof::streamMessage(kKeyId, nonce, d.signedAct.value_or(d.act));
            });
        return route("POST", path, d, body);
    }
    HttpResponse does(const char* token, const char* action, Number stream,
                      StreamRoles::Seat seat = 0, int slot = -1, const char* level = "")
    {
        return does(doing(token, action, stream, seat, slot, level));
    }
    /// GET joined, as @p token.
    HttpResponse list(const char* token)
    {
        Doing d;
        d.token = QString::fromLatin1(token);
        return route("GET", QStringLiteral("joined"), d, {});
    }

    // The join route.

    struct Asking
    {
        QString token;
        QString typed;
        QString address = QStringLiteral("192.0.2.20");
        int appId = kApp;
        bool proof = true;
        bool isThisMachine = false;
        bool viaTunnel = false;
        bool localChannel = false;
        bool lanHttp = false;
    };
    HttpResponse join(const Asking& a)
    {
        HttpRequest req;
        req.method = QStringLiteral("POST");
        req.path = QStringLiteral("/api/hosts/") + kHost + QStringLiteral("/join");
        QJsonObject body;
        if (a.appId > 0) body[QStringLiteral("app_id")] = a.appId;
        if (!a.typed.isEmpty()) body[QStringLiteral("pin")] = a.typed;
        if (a.proof && !a.lanHttp && !a.token.isEmpty())
            body[QStringLiteral("owner_proof")] = signedBy(a.token, [](const QByteArray& nonce) {
                return OwnerProof::boothMessage(kKeyId, nonce, QStringLiteral("booth_join"), kHost);
            });
        req.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
        req.clientAddress = a.address;
        req.multiSession = true;
        req.adminLocked = booth;
        req.isThisMachine = a.isThisMachine;
        req.viaTunnel = a.viaTunnel;
        req.localChannel = a.localChannel;
        req.lanHttp = a.lanHttp;
        if (!a.token.isEmpty())
            req.headers.insert(a.lanHttp ? QStringLiteral("x-lan") : QStringLiteral("x-session"),
                               a.token);
        HttpResponse reply;
        reply.statusCode = 0;
        router.dispatchAsync(req, [&reply](HttpResponse r) { reply = std::move(r); });
        return reply;
    }
    HttpResponse join(const char* token, const QString& typed, int appId = kApp)
    {
        Asking a;
        a.token = QString::fromLatin1(token);
        a.typed = typed;
        a.appId = appId;
        return join(a);
    }
    HttpResponse tvJoin(const char* token, const QString& address = QStringLiteral("192.0.2.70"))
    {
        Asking a;
        a.token = QString::fromLatin1(token);
        a.address = address;
        a.lanHttp = true;
        if (!liveTvs.contains(a.token)) liveTvs.append(a.token);
        return join(a);
    }
    /// The PIN as whoever holds the role reads it.
    QString pin(Number stream, const char* holder)
    {
        StreamCaller c;
        c.session = QString::fromLatin1(holder);
        return desk->roles().readPin(stream, c).value_or(QString());
    }
    /// @p token joins by @p holder's PIN and plays: its slot, -1 when refused.
    int comeIn(Number stream, const char* holder, const char* token)
    {
        const HttpResponse r = join(token, pin(stream, holder));
        if (r.statusCode != 200) return -1;
        const int slot = bodyOf(r).value(QStringLiteral("slot")).toInt(-1);
        return play(slot) ? slot : -1;
    }
    struct Invitation
    {
        int slot = -1;
        QString token;
        QString pin;
    };
    /// Whoever runs the stream shares it by a link, as ShareRoutes does: slot
    /// -1 when refused.
    Invitation invite(const char* token, bool isBooth = false)
    {
        Invitation i;
        const StreamDesk::Link link = desk->newLink(caller(token, isBooth), kHost, kApp);
        if (link.answer != LinkAnswer::Yes) return i;
        int slot = ShareManager::kFirstSlot;
        while (slot < ShareManager::kLastSlot && share->state(slot) != ShareManager::State::Off)
            ++slot;
        ShareManager::SlotStatus st;
        if (!share->activate(slot, link.place.hostUuid, link.place.appId, ShareManager::kTtlSecs,
                             i.token, i.pin, st))
            return i;
        share->setSeatOwner(slot, link.owner);
        CHECK(desk->tieLink(slot, link.stream, caller(token, isBooth)));
        i.slot = slot;
        return i;
    }
    /// A guest opens it with its PIN.
    bool opened(const Invitation& i)
    {
        return share->redeemPin(i.token, i.pin, QStringLiteral("192.0.2.200")).result ==
               ShareManager::PinResult::Ok;
    }
    bool off(int slot) { return share->state(slot) == ShareManager::State::Off; }
    StreamRoles::Seat seatOf(Number stream, const char* token)
    {
        return desk->roles().seatOf(stream, session(token));
    }
    /// Whether @p token owns the stream, and alone.
    bool holds(Number stream, const char* token)
    {
        const StreamRoles::Seat s = seatOf(stream, token);
        return s != 0 && desk->roles().owners(stream) == QList<StreamRoles::Seat>{s};
    }
    bool ownerless(Number stream) { return desk->roles().owners(stream).isEmpty(); }
    static StreamCaller caller(const char* token, bool booth = false)
    {
        StreamCaller c;
        c.session = QString::fromLatin1(token);
        c.booth = booth;
        return c;
    }
};

constexpr auto kAllow = MultiSessionGate::Verdict::Allow;
constexpr auto kJoin = MultiSessionGate::Verdict::Join;
constexpr auto kRefuse = MultiSessionGate::Verdict::Refuse;
constexpr qint64 kGrace = StreamPins::kGraceMs;

void testAStreamIsBornOnceUp()
{
    SECTION("stream desk: a stream has a number and a PIN once its start is up");
    Server s;
    const auto a = Server::starter(session("A"), Kind::Session);
    CHECK_EQ(errorOf(s.join("B", QStringLiteral("100001"))), QStringLiteral("no_stream"));
    CHECK(s.spawn(0, a));
    // In its slot, not up yet: nothing to join.
    CHECK_EQ(errorOf(s.join("B", QStringLiteral("100001"))), QStringLiteral("no_stream"));
    CHECK_EQ(s.drawn, 0);
    const Number n = s.ready(0, a);
    CHECK(n != 0);
    CHECK_EQ(s.drawn, 1);
    CHECK_EQ(s.pin(n, "A").size(), 6);
    CHECK(s.holds(n, "A"));
    // The next rung of the same start, and its standby: the same stream.
    CHECK(s.spawn(0, a));
    CHECK_EQ(s.ready(0, a), n);
    CHECK(s.spawn(1, a));
    CHECK_EQ(s.ready(1, a), n);
    CHECK_EQ(s.drawn, 1);
}

void testAStarterNobodyKnows()
{
    SECTION("stream desk: a start by nobody known gives its stream no number");
    Server s;
    CHECK(s.spawn(0, std::nullopt));
    CHECK_EQ(s.ready(0, std::nullopt), Number(0));
    CHECK_EQ(s.drawn, 0);
    CHECK_EQ(errorOf(s.join("B", QStringLiteral("100001"))), QStringLiteral("no_stream"));

    HttpRequest req;
    const QString at = QStringLiteral("198.51.100.1");
    CHECK(!StreamDesk::starterOf(req, StreamOwner{}, at));
    CHECK(StreamDesk::starterOf(req, session("A"), at)->kind == Kind::Session);
    req.isThisMachine = true;
    CHECK(StreamDesk::starterOf(req, thisMachine(), at)->kind == Kind::ThisPc);
    req.localChannel = true;
    CHECK(!StreamDesk::starterOf(req, thisMachine(), at));
    req = HttpRequest();
    req.lanHttp = true;
    CHECK(StreamDesk::starterOf(req, session("tv"), at)->kind == Kind::PlainHttp);
}

void testWhatThisPcIs()
{
    SECTION("stream desk: this PC is asked for on it, by no other road");
    HttpRequest req;
    CHECK(!askedOnThisPc(req));
    req.isThisMachine = true;
    CHECK(askedOnThisPc(req));
    req.adminLocked = true;
    CHECK(askedOnThisPc(req));
    for (bool HttpRequest::* road :
         {&HttpRequest::localChannel, &HttpRequest::viaTunnel, &HttpRequest::lanHttp}) {
        HttpRequest other = req;
        other.*road = true;
        CHECK(!askedOnThisPc(other));
    }
}

void testADeviceComesInByThePin()
{
    SECTION("stream desk: a device joins by the stream's PIN, drawn again after it");
    Server s;
    const Number n = s.start(session("A"));
    const QString first = s.pin(n, "A");

    const HttpResponse none = s.join("B", QString());
    CHECK_EQ(none.statusCode, 401);
    CHECK_EQ(errorOf(none), QStringLiteral("pin_invalid"));
    // The server's own PIN is not asked, and opens nothing.
    CHECK_EQ(errorOf(s.join("B", QStringLiteral("-"))), QStringLiteral("pin_invalid"));
    CHECK_EQ(s.pin(n, "A"), first);

    const HttpResponse in = s.join("B", first);
    CHECK_EQ(in.statusCode, 200);
    CHECK(in.headers.contains(QStringLiteral("Set-Cookie")));
    CHECK_EQ(in.headers.value(QStringLiteral("Cache-Control")), QStringLiteral("no-store"));
    const int slot = bodyOf(in).value(QStringLiteral("slot")).toInt();
    CHECK(s.share->isBooth(slot));
    CHECK(s.pin(n, "A") != first);
    CHECK(s.play(slot));
    CHECK_EQ(s.pool.value(slot).stream, n);
    CHECK(s.pool.value(slot).streamOwner.sameAs(session("A")));

    // The PIN before this one: said so, and the try is not counted.
    for (int i = 0; i < 6; ++i)
        CHECK_EQ(errorOf(s.join("C", first)), QStringLiteral("pin_changed"));
    CHECK_EQ(s.join("C", s.pin(n, "A")).statusCode, 200);
    // Whoever runs the stream does not join it.
    CHECK_EQ(errorOf(s.join("A", s.pin(n, "A"))), QStringLiteral("own_stream"));
    // Nor does a joined device read the PIN.
    CHECK(s.pin(n, "B").isEmpty());
}

void testReloadingTypesNothing()
{
    SECTION("stream desk: a device that holds its seat is handed it back with no PIN");
    Server s;
    const Number n = s.start(session("A"));
    const int slot = s.comeIn(n, "A", "B");
    CHECK(slot >= 0);
    const QString before = s.pin(n, "A");
    s.stop(slot);
    CHECK(s.desk->waitsFor(slot));
    const HttpResponse again = s.join("B", QString());
    CHECK_EQ(again.statusCode, 200);
    CHECK_EQ(bodyOf(again).value(QStringLiteral("slot")).toInt(), slot);
    CHECK_EQ(s.pin(n, "A"), before);
    CHECK(s.play(slot));

    // It left: the seat is over, and the PIN is asked.
    s.stop(slot);
    s.share->deactivate(slot, ShareManager::EndReason::GuestLeft);
    CHECK(!s.desk->waitsFor(slot));
    CHECK_EQ(s.seatOf(n, "B"), StreamRoles::Seat(0));
    CHECK_EQ(errorOf(s.join("B", QString())), QStringLiteral("pin_invalid"));
}

void testBackInAnotherCodec()
{
    SECTION("stream desk: a page that comes back in another codec keeps its seat and its PIN");
    Server s;
    const Number n = s.start(session("A"));
    const int slot = s.comeIn(n, "A", "B");
    CHECK(slot >= 0);
    const QString before = s.pin(n, "A");
    const StreamRoles::Seat seat = s.seatOf(n, "B");
    CHECK(seat != StreamRoles::Seat(0));
    const auto leave = [&s, slot](PlayerSeat::Leaving why) {
        PlayerSeat::leave(
            *s.share, slot, why, [&s](int one) { s.stop(one); },
            [&s](int one) { return s.desk->waitsFor(one); });
    };
    leave(PlayerSeat::Leaving::ComingBack);
    CHECK(s.share->isBooth(slot));
    CHECK(s.play(slot));
    CHECK_EQ(s.seatOf(n, "B"), seat);
    CHECK_EQ(s.pin(n, "A"), before);

    // A Leave from there: the seat is over.
    leave(PlayerSeat::Leaving::Left);
    CHECK(!s.share->isBooth(slot));
    CHECK_EQ(s.seatOf(n, "B"), StreamRoles::Seat(0));
}

void testOneScreensPinOnly()
{
    SECTION("stream desk: one screen's PIN opens no other, and a seat keeps its stream");
    Server s;
    const Number one = s.start(session("A"), 0, kApp);
    const Number two = s.start(session("C"), 10, kAppTwo);
    CHECK(one != 0 && two != 0 && one != two);
    const QString pinOne = s.pin(one, "A");
    const QString pinTwo = s.pin(two, "C");
    CHECK(pinOne != pinTwo);
    CHECK_EQ(errorOf(s.join("B", pinOne, kAppTwo)), QStringLiteral("pin_invalid"));
    CHECK_EQ(s.pin(two, "C"), pinTwo);

    const int slot = s.comeIn(one, "A", "B");
    CHECK_EQ(s.pool.value(slot).stream, one);
    CHECK_EQ(s.desk->streamOf(slot), one);
    // Its start shows that stream, or nothing.
    CHECK(!s.desk->seatStream(slot, s.share->opening(slot), s.place(kAppTwo)));
    // Its seat on one stream is not a way onto the other.
    CHECK_EQ(errorOf(s.join("B", QString(), kAppTwo)), QStringLiteral("pin_invalid"));
    CHECK(s.pool.value(slot).live);
    // With the other's PIN it changes streams: one seat a host for each device.
    const HttpResponse moved = s.join("B", s.pin(two, "C"), kAppTwo);
    CHECK_EQ(moved.statusCode, 200);
    CHECK_EQ(s.seatOf(one, "B"), StreamRoles::Seat(0));
    CHECK(s.seatOf(two, "B") != 0);
    int seats = 0;
    for (int i = ShareManager::kFirstSlot; i <= ShareManager::kLastSlot; ++i)
        seats += s.share->isBooth(i) ? 1 : 0;
    CHECK_EQ(seats, 1);

    // No app named: the stream found is the one whose PIN is compared.
    Server only;
    const Number n = only.start(session("A"));
    CHECK_EQ(only.join("B", only.pin(n, "A"), 0).statusCode, 200);
    CHECK(only.seatOf(n, "B") != 0);
}

void testRoomFull()
{
    SECTION("stream desk: no seat left, and the PIN stays");
    Server s;
    const Number n = s.start(session("A"));
    QStringList names;
    for (int i = 0; i < ShareManager::kSlotCount; ++i) {
        names.append(QStringLiteral("d%1").arg(i));
        CHECK(s.comeIn(n, "A", names.last().toLatin1().constData()) >= 0);
    }
    const QString pin = s.pin(n, "A");
    const HttpResponse full = s.join("late", pin);
    CHECK_EQ(full.statusCode, 503);
    CHECK_EQ(errorOf(full), QStringLiteral("room_full"));
    CHECK_EQ(s.pin(n, "A"), pin);
}

void testTheTries()
{
    SECTION("stream desk: wrong tries hold their maker back, nobody else");
    Server s;
    const Number n = s.start(session("A"));
    for (int i = 0; i < 3; ++i)
        CHECK_EQ(errorOf(s.join("B", QStringLiteral("000000"))), QStringLiteral("pin_invalid"));
    const HttpResponse held = s.join("B", s.pin(n, "A"));
    CHECK_EQ(held.statusCode, 429);
    CHECK(s.seatOf(n, "B") == 0);
    Server::Asking c;
    c.token = QStringLiteral("C");
    c.address = QStringLiteral("192.0.2.99");
    c.typed = s.pin(n, "A");
    CHECK_EQ(s.join(c).statusCode, 200);
    // This PC and a TV type nothing: no try of theirs is looked at.
    Server::Asking here;
    here.isThisMachine = true;
    CHECK_EQ(s.join(here).statusCode, 200);
    CHECK_EQ(s.tvJoin("tv", QStringLiteral("192.0.2.20")).statusCode, 200);
}

void testTheKeyIsProven()
{
    SECTION("stream desk: the PIN alone opens nothing, the browser proves its key");
    Server s;
    const Number n = s.start(session("A"));
    Server::Asking b;
    b.token = QStringLiteral("B");
    b.proof = false;
    b.typed = s.pin(n, "A");
    CHECK_EQ(errorOf(s.join(b)), QStringLiteral("pairing_key_required"));
    b.proof = true;
    CHECK_EQ(s.join(b).statusCode, 200);
    Server::Asking anon;
    anon.typed = s.pin(n, "A");
    CHECK_EQ(errorOf(s.join(anon)), QStringLiteral("session_required"));
}

void testThisPcJoins()
{
    SECTION("stream desk: this PC joins with no PIN, in a booth too, by no other road");
    for (bool booth : {false, true}) {
        Server s;
        s.booth = booth;
        const Number n = s.start(session("A"));
        const QString before = s.pin(n, "A");

        Server::Asking tunnel;
        tunnel.isThisMachine = true;
        tunnel.viaTunnel = true;
        CHECK_EQ(errorOf(s.join(tunnel)), QStringLiteral("session_required"));
        Server::Asking channel;
        channel.isThisMachine = true;
        channel.localChannel = true;
        CHECK_EQ(errorOf(s.join(channel)), QStringLiteral("session_required"));
        channel.token = QStringLiteral("B");
        CHECK_EQ(errorOf(s.join(channel)), QStringLiteral("pin_invalid"));
        // A proxy in front of it: this machine is not who asks.
        Server::Asking proxied;
        proxied.address = QStringLiteral("127.0.0.1");
        CHECK_EQ(errorOf(s.join(proxied)), QStringLiteral("session_required"));
        CHECK_EQ(s.pin(n, "A"), before);

        Server::Asking here;
        here.isThisMachine = true;
        const HttpResponse in = s.join(here);
        CHECK_EQ(in.statusCode, 200);
        const int slot = bodyOf(in).value(QStringLiteral("slot")).toInt();
        CHECK(s.play(slot));
        CHECK(s.pin(n, "A") != before);
        CHECK_EQ(s.share->entryLevel(slot),
                 booth ? QStringLiteral("desktop") : QStringLiteral("full"));
        // One at a time: the same seat again.
        CHECK_EQ(bodyOf(s.join(here)).value(QStringLiteral("slot")).toInt(), slot);
        // A cookie nobody proved is not a session: still this PC's one seat.
        here.token = QStringLiteral("unproven");
        here.proof = false;
        CHECK_EQ(bodyOf(s.join(here)).value(QStringLiteral("slot")).toInt(), slot);
        CHECK_EQ(s.seatOf(n, "unproven"), StreamRoles::Seat(0));
        // It never receives the role, nor reads the PIN.
        s.stop(0);
        s.desk->leave(session("A"), kHost);
        CHECK(s.ownerless(n));
        StreamCaller pc;
        pc.thisPc = true;
        CHECK(!s.desk->roles().readPin(n, pc));

        // With its key proven, it is a session like another, spared the PIN.
        Server t;
        t.booth = booth;
        const Number m = t.start(session("A"));
        Server::Asking keyed;
        keyed.isThisMachine = true;
        keyed.token = QStringLiteral("B");
        const HttpResponse asSession = t.join(keyed);
        CHECK_EQ(asSession.statusCode, 200);
        CHECK(t.seatOf(m, "B") != 0);
        CHECK(t.play(bodyOf(asSession).value(QStringLiteral("slot")).toInt()));
        t.stop(0);
        t.desk->leave(session("A"), kHost);
        CHECK(t.holds(m, "B"));
    }
}

void testAWrongProofOnThisPc()
{
    SECTION("stream desk: a proof that does not hold is refused on this PC too");
    Server s;
    s.start(session("A"));
    Server::Asking b;
    b.token = QStringLiteral("B");
    b.isThisMachine = true;
    CHECK_EQ(s.join(b).statusCode, 200);
    // Another key under the same session.
    Browser other;
    other.pem = PairingCrypto::generatePrivateKeyPem();
    other.spki = PairingCrypto::publicKeySpkiFromPrivatePem(other.pem);
    s.browsers[QStringLiteral("B")].pem = other.pem;
    CHECK_EQ(errorOf(s.join(b)), QStringLiteral("owner_proof_refused"));
}

void testTheOneWhoStartedComesBack()
{
    SECTION("stream desk: a link that dropped keeps the role 60 s, and the PIN");
    Server s;
    const Number n = s.start(session("A"));
    const int b = s.comeIn(n, "A", "B");
    const QString pin = s.pin(n, "A");
    s.stop(0);
    s.ms += kGrace - 1000;
    CHECK(s.gate(session("A")) == kAllow);
    CHECK_EQ(s.start(session("A")), n);
    CHECK(s.holds(n, "A"));
    CHECK_EQ(s.pin(n, "A"), pin);
    CHECK(s.pool.value(b).streamOwner.sameAs(session("A")));
}

/// A started, B joined, and the role went to B as @p how says.
enum class How
{
    Stop,
    Grace,
    Ended
};

void moveToB(Server& s, How how)
{
    switch (how) {
    case How::Stop:
        s.stop(0);
        s.desk->leave(session("A"), kHost);
        break;
    case How::Grace:
        s.stop(0);
        s.ms += kGrace + 1000;
        break;
    case How::Ended:
        s.desk->sessionsEnded([](const StreamOwner& o) { return o.sameAs(session("A")); });
        s.stop(0);
        break;
    }
}

void testTheFormerOwner()
{
    SECTION("stream desk: once the role moved, the one who started joins like anyone");
    for (How how : {How::Stop, How::Grace, How::Ended}) {
        Server s;
        const Number n = s.start(session("A"));
        const int b = s.comeIn(n, "A", "B");
        const QString known = s.pin(n, "A");
        moveToB(s, how);
        // Every start it could make finds the stream somebody else's.
        const QString id = QStringLiteral("stream-id");
        CHECK(s.gate(session("A")) == kJoin);
        CHECK(s.gate(session("A"), {{QStringLiteral("transport_index"), 1}}) == kJoin);
        CHECK(s.gate(session("A"), {{QStringLiteral("same_stream"), true}}) == kJoin);
        CHECK(s.gate(session("A"), {{QStringLiteral("rejoin_of"), id}}) == kJoin);
        CHECK(s.gate(session("A"), {{QStringLiteral("reconnect_of"), id}}) == kRefuse);
        CHECK(s.gate(session("A"), {}, kApp, true) == kRefuse);
        CHECK(s.holds(n, "B"));
        // Nor does the one that runs it now start over it.
        CHECK(s.gate(session("B")) == kJoin);
        // The three places the gate reads an owner from are empty.
        CHECK_EQ(s.held.size(), 0);
        CHECK(s.pool.value(b).streamOwner.kind == StreamOwner::Kind::Unknown);
        CHECK(s.share->seatOwner(b).kind == StreamOwner::Kind::Unknown);
        // A start let through before the role moved is refused in its slot.
        CHECK(!s.spawn(0, Server::starter(session("A"), Kind::Session)));
        CHECK(s.pool.value(b).live);

        // The PIN it knew is over; with the current one it is in, with no role.
        CHECK(errorOf(s.join("A", known)).startsWith(QLatin1String("pin_")));
        CHECK_EQ(s.join("A", s.pin(n, "B")).statusCode, 200);
        CHECK(s.holds(n, "B"));
        CHECK(s.pin(n, "A").isEmpty());
        // A guest that starts after writes no owner back.
        const int c = s.comeIn(n, "B", "C");
        CHECK(c >= 0);
        CHECK(s.pool.value(c).streamOwner.kind == StreamOwner::Kind::Unknown);
        CHECK_EQ(s.held.size(), 0);
        CHECK(s.gate(session("A")) == kJoin);
    }
}

void testAHolderThatJoinedGoes()
{
    SECTION("stream desk: a holder that joined and went loses its seat with the role");
    Server s;
    const Number n = s.start(session("A"));
    const int b = s.comeIn(n, "A", "B");
    const int c = s.comeIn(n, "A", "C");
    moveToB(s, How::Stop);
    CHECK(s.holds(n, "B"));
    s.stop(b);
    s.ms += kGrace - 1000;
    s.desk->refresh();
    CHECK(s.holds(n, "B"));
    CHECK(s.share->isBooth(b));
    s.ms += 2000;
    s.desk->refresh();
    CHECK(s.holds(n, "C"));
    CHECK(!s.share->isBooth(b));
    CHECK(s.pool.value(c).live);
    CHECK_EQ(errorOf(s.join("B", QString())), QStringLiteral("pin_invalid"));
}

void testNobodyIsLeft()
{
    SECTION("stream desk: a stream nobody is on is over, and the next one is new");
    Server s;
    const Number n = s.start(session("A"));
    s.stop(0);
    s.desk->leave(session("A"), kHost);
    CHECK(!s.desk->runs(n));
    CHECK(s.gate(session("C")) == kAllow);

    // Its device lost its link, and somebody else starts there: a new stream.
    const Number m = s.start(session("A"));
    const QString pin = s.pin(m, "A");
    CHECK(m != n);
    const int b = s.comeIn(m, "A", "B");
    s.stop(b);
    s.stop(0);
    CHECK(s.gate(session("C")) == kAllow);
    const Number k = s.start(session("C"));
    CHECK(k != 0 && k != m);
    CHECK(!s.desk->runs(m));
    CHECK(!s.share->isBooth(b));
    CHECK(s.holds(k, "C"));
    CHECK_EQ(errorOf(s.join("B", QString())), QStringLiteral("pin_invalid"));
    CHECK(s.gate(session("A")) == kJoin);

    // Past its grace a stream is over by itself, its seats with it.
    const int d = s.comeIn(k, "C", "D");
    s.stop(d);
    s.stop(0);
    s.ms += kGrace - 1000;
    s.desk->refresh();
    CHECK(s.desk->runs(k));
    s.ms += 2000;
    s.desk->refresh();
    CHECK(!s.desk->runs(k));
    CHECK(!s.share->isBooth(d));
}

void testATvJoins()
{
    SECTION("stream desk: a TV on plain HTTP joins with no PIN, and never runs the stream");
    Server s;
    const Number n = s.start(session("A"));
    const QString before = s.pin(n, "A");
    const HttpResponse in = s.tvJoin("tv");
    CHECK_EQ(in.statusCode, 200);
    CHECK(!in.headers.contains(QStringLiteral("Set-Cookie")));
    CHECK(s.pin(n, "A") != before);
    const int slot = bodyOf(in).value(QStringLiteral("slot")).toInt();
    CHECK(s.share->isPlainHttpSeat(slot));
    CHECK(s.play(slot));
    // A TV whose session does not hold.
    Server::Asking dead;
    dead.lanHttp = true;
    dead.token = QStringLiteral("gone");
    CHECK_EQ(errorOf(s.join(dead)), QStringLiteral("session_required"));

    s.stop(0);
    s.desk->leave(session("A"), kHost);
    CHECK(s.ownerless(n));
    CHECK(s.gate(session("A")) == kJoin);
}

void testATvThatStarts()
{
    SECTION("stream desk: a TV that starts a stream leaves its role to the next session");
    Server s;
    const Number n = s.start(session("tv"), 0, kApp, Kind::PlainHttp);
    CHECK(n != 0);
    CHECK(s.ownerless(n));
    CHECK(s.desk->owner(n).sameAs(session("tv")));
    CHECK(s.gate(session("tv")) == kAllow);
    CHECK_EQ(s.tvJoin("tv2").statusCode, 200);
    // This PC with its key proven comes in with no PIN, and receives it.
    Server::Asking keyed;
    keyed.isThisMachine = true;
    keyed.token = QStringLiteral("B");
    const HttpResponse in = s.join(keyed);
    CHECK_EQ(in.statusCode, 200);
    CHECK(s.play(bodyOf(in).value(QStringLiteral("slot")).toInt()));
    CHECK(s.holds(n, "B"));
    CHECK(s.desk->owner(n).kind == StreamOwner::Kind::Unknown);

    // One that leaves a stream others hold comes back by joining.
    Server t;
    const Number m = t.start(session("tv"), 0, kApp, Kind::PlainHttp);
    Server::Asking here;
    here.isThisMachine = true;
    CHECK(t.play(bodyOf(t.join(here)).value(QStringLiteral("slot")).toInt()));
    t.stop(0);
    t.desk->leave(session("tv"), kHost);
    CHECK(t.desk->runs(m));
    CHECK(t.gate(session("tv")) == kJoin);
    CHECK_EQ(t.tvJoin("tv").statusCode, 200);
}

void testATvThatStartedDrops()
{
    SECTION("stream desk: a TV that started a stream joins it after its link dropped");
    for (const qint64 away : {qint64(1000), StreamPins::kGraceMs + 1}) {
        Server s;
        const Number n = s.start(session("tv"), 0, kApp, Kind::PlainHttp);
        Server::Asking keyed;
        keyed.isThisMachine = true;
        keyed.token = QStringLiteral("B");
        CHECK(s.play(bodyOf(s.join(keyed)).value(QStringLiteral("slot")).toInt()));
        CHECK(s.holds(n, "B"));
        CHECK(s.desk->roles().chooseLevel(n, Server::caller("B"), QStringLiteral("gamer"),
                                          QStringLiteral("full")) == StreamRoles::Answer::Done);
        // Its stream runs: no seat to open for it.
        CHECK_EQ(errorOf(s.tvJoin("tv")), QStringLiteral("room_full"));

        s.stop(0); // no Stop of its own
        s.ms += away;
        CHECK(s.desk->runs(n));
        CHECK(s.gate(session("tv")) == kJoin);
        const HttpResponse in = s.tvJoin("tv");
        CHECK_EQ(in.statusCode, 200);
        const int slot = bodyOf(in).value(QStringLiteral("slot")).toInt();
        CHECK(s.share->isPlainHttpSeat(slot));
        CHECK_EQ(s.share->entryLevel(slot), QStringLiteral("gamer"));
        CHECK(s.play(slot));
        // Once on the stream, by that seat, and the owner stays.
        CHECK_EQ(s.desk->roles().devices(n).size(), 2);
        CHECK_EQ(s.desk->slotOf(n, session("tv")), slot);
        CHECK(s.holds(n, "B"));
        // It dropped again: the same seat is handed back, however late.
        s.stop(slot);
        s.ms += StreamPins::kGraceMs + 1;
        CHECK_EQ(bodyOf(s.tvJoin("tv")).value(QStringLiteral("slot")).toInt(), slot);
    }
}

void testATvThatStartedIsStopped()
{
    SECTION("stream desk: the owner sees the TV that started the stream, and stops it");
    Server s;
    const Number n = s.start(session("tv"), 0, kApp, Kind::PlainHttp);
    Server::Asking keyed;
    keyed.isThisMachine = true;
    keyed.token = QStringLiteral("B");
    CHECK(s.play(bodyOf(s.join(keyed)).value(QStringLiteral("slot")).toInt()));
    CHECK(s.holds(n, "B"));
    const StreamRoles::Seat tv = s.seatOf(n, "tv");
    const QJsonArray seats = bodyOf(s.list("B")).value(QStringLiteral("seats")).toArray();
    CHECK_EQ(seats.size(), 1);
    const QJsonObject row = seats.at(0).toObject();
    CHECK_EQ(row.value(QStringLiteral("slot")).toInt(), -1);
    CHECK_EQ(row.value(QStringLiteral("seat")).toString(), StreamDesk::written(tv));
    CHECK(row.value(QStringLiteral("starter")).toBool());
    CHECK(row.value(QStringLiteral("plain_http")).toBool());
    CHECK(row.value(QStringLiteral("streaming")).toBool());
    CHECK(!row.value(QStringLiteral("owner")).toBool());
    CHECK(!row.value(QStringLiteral("may_own")).toBool());
    CHECK_EQ(row.value(QStringLiteral("highest_level")).toString(), QStringLiteral("desktop"));
    CHECK_EQ(s.does("B", OwnerProof::kLevel, n, tv, -1, "viewer").statusCode, 200);
    CHECK_EQ(s.given.value(0), QStringLiteral("viewer"));

    const QString pin = s.pin(n, "B");
    CHECK_EQ(s.does("B", OwnerProof::kRemove, n, tv).statusCode, 200);
    CHECK(s.legs == QList<int>{0});
    CHECK(!s.pool.value(0).live);
    CHECK(s.desk->runs(n));
    CHECK(s.holds(n, "B"));
    CHECK(s.pin(n, "B") != pin);
    CHECK_EQ(s.desk->seats(n).size(), 1);
    // Out for as long as the stream lasts, by its address too.
    CHECK(s.gate(session("tv")) == kJoin);
    CHECK_EQ(errorOf(s.tvJoin("tv")), QStringLiteral("sent_away"));
    CHECK_EQ(errorOf(s.tvJoin("tv2", QStringLiteral("198.51.100.1"))), QStringLiteral("sent_away"));
}

void testRemoved()
{
    SECTION("stream desk: a device removed is off at once, and comes back by the new PIN");
    Server s;
    const Number n = s.start(session("A"));
    const int b = s.comeIn(n, "A", "B");
    const QString opening = s.share->opening(b);
    const QString before = s.pin(n, "A");
    // Not by another device.
    s.comeIn(n, "A", "C");
    CHECK(s.desk->remove(n, Server::caller("C"), s.seatOf(n, "B")) ==
          StreamRoles::Answer::NotAllowed);
    CHECK(s.pool.value(b).live);

    const StreamRoles::Seat seat = s.seatOf(n, "B");
    CHECK(s.sentAway.isEmpty());
    CHECK(s.desk->hasPlace(n, session("B")));
    CHECK(s.desk->remove(n, Server::caller("A"), seat) == StreamRoles::Answer::Done);
    CHECK(s.sentAway == QList<int>{b}); // its page is told
    CHECK(!s.desk->hasPlace(n, session("B")));
    CHECK(!s.pool.value(b).live);
    CHECK(!s.share->isBooth(b));
    CHECK(s.pin(n, "A") != before);
    // A start of its own that was on its way takes no slot.
    CHECK(!s.play(b, opening));
    // Nor does one for a seat somebody else has since.
    const int d = s.comeIn(n, "A", "D");
    CHECK_EQ(d, b);
    CHECK(!s.play(b, opening));
    CHECK_EQ(errorOf(s.join("B", QString())), QStringLiteral("pin_invalid"));
    CHECK_EQ(s.join("B", s.pin(n, "A")).statusCode, 200);
    // The number of a device that went names nobody.
    CHECK(s.desk->remove(n, Server::caller("A"), seat) == StreamRoles::Answer::NoSeat);
}

void testARemovedTv()
{
    SECTION("stream desk: a TV removed stays out while the stream lasts, by its address too");
    Server s;
    const Number n = s.start(session("A"));
    const int slot = bodyOf(s.tvJoin("tv")).value(QStringLiteral("slot")).toInt();
    CHECK(s.play(slot));
    CHECK(s.desk->remove(n, Server::caller("A"), s.seatOf(n, "tv")) == StreamRoles::Answer::Done);
    CHECK_EQ(errorOf(s.tvJoin("tv", QStringLiteral("192.0.2.71"))), QStringLiteral("sent_away"));
    CHECK_EQ(errorOf(s.tvJoin("tv2", QStringLiteral("192.0.2.70"))), QStringLiteral("sent_away"));
    CHECK_EQ(s.tvJoin("tv2", QStringLiteral("192.0.2.72")).statusCode, 200);
    // A browser of the same home types the PIN, and comes in.
    Server::Asking near;
    near.token = QStringLiteral("B");
    near.address = QStringLiteral("192.0.2.70");
    near.typed = s.pin(n, "A");
    CHECK_EQ(s.join(near).statusCode, 200);
}

void testLevels()
{
    SECTION("stream desk: a level lowered stays when its device goes and comes back");
    Server s;
    s.booth = true;
    const Number n = s.start(session("A"));
    const int b = s.comeIn(n, "A", "B");
    CHECK_EQ(s.share->entryLevel(b), QStringLiteral("desktop"));
    CHECK(s.desk->roles().setLevel(n, Server::caller("A", true), s.seatOf(n, "B"),
                                   QStringLiteral("viewer"),
                                   QStringLiteral("desktop")) == StreamRoles::Answer::Done);
    s.stop(b);
    s.share->deactivate(b, ShareManager::EndReason::GuestLeft);
    const int again = s.comeIn(n, "A", "B");
    CHECK_EQ(s.share->entryLevel(again), QStringLiteral("viewer"));
    // Once it runs the stream, nobody comes in above it.
    moveToB(s, How::Stop);
    CHECK(s.holds(n, "B"));
    const int c = s.comeIn(n, "B", "C");
    CHECK_EQ(s.share->entryLevel(c), QStringLiteral("viewer"));
}

void testASessionThatEnds()
{
    SECTION("stream desk: a session that ends takes its seat, and its place in line");
    Server s;
    const Number n = s.start(session("A"));
    const int b = s.comeIn(n, "A", "B");
    const int c = s.comeIn(n, "A", "C");
    CHECK(s.desk->nameOwner(n, Server::caller("A"), s.seatOf(n, "C"), true) ==
          StreamRoles::Answer::Done);
    const QString before = s.pin(n, "A");
    s.desk->sessionsEnded([](const StreamOwner& o) { return o.sameAs(session("C")); });
    CHECK(!s.share->isBooth(c));
    CHECK(!s.pool.value(c).live);
    // It knew the PIN.
    CHECK(s.pin(n, "A") != before);
    moveToB(s, How::Ended);
    CHECK(s.holds(n, "B"));
    // Every session at once.
    s.desk->sessionsEnded(
        [](const StreamOwner& o) { return o.kind == StreamOwner::Kind::Session; });
    CHECK(!s.pool.value(b).live);
    CHECK(!s.desk->runs(n));
}

void testAHostThatEnds()
{
    SECTION("stream desk: a host being ended forgets its streams, and hands on nothing");
    Server s;
    const Number n = s.start(session("A"));
    const int b = s.comeIn(n, "A", "B");
    const int before = s.drawn;
    s.desk->hostEnded(kOther);
    CHECK(s.desk->runs(n));
    s.desk->hostEnded(kHost);
    CHECK(!s.desk->runs(n));
    s.stop(b);
    s.share->deactivateForHost(kHost, ShareManager::EndReason::OwnerStop);
    s.stop(0);
    CHECK_EQ(s.drawn, before);
    CHECK(s.start(session("C")) != 0);
}

void testLinks()
{
    SECTION("stream desk: links are for the owners of the stream, and end with them");
    Server s;
    CHECK(s.desk->newLink(Server::caller("A"), kHost, kApp).answer == LinkAnswer::NoStream);
    const Number n = s.start(session("A"));
    const int kept = s.invite("A").slot;
    CHECK(kept >= 0);
    CHECK(s.share->seatOwner(kept).sameAs(session("A")));
    CHECK_EQ(s.desk->streamOf(kept), n);
    CHECK(s.desk->linkOf(Server::caller("A"), kept).answer == LinkAnswer::Yes);

    const int b = s.comeIn(n, "A", "B");
    CHECK(s.desk->newLink(Server::caller("B"), kHost, kApp).answer == LinkAnswer::NotYours);
    CHECK(s.desk->linkOf(Server::caller("B"), kept).answer == LinkAnswer::NotYours);
    CHECK(s.desk->newLink(StreamCaller{}, kHost, kApp).answer == LinkAnswer::NotYours);
    // An entry leaves it; a removal ends it.
    CHECK(!s.off(kept));
    CHECK(s.desk->remove(n, Server::caller("A"), s.seatOf(n, "B")) == StreamRoles::Answer::Done);
    CHECK(s.off(kept));
    CHECK(!s.pool.value(b).live);

    const int second = s.invite("A").slot;
    CHECK(second >= 0);
    CHECK(s.comeIn(n, "A", "B") >= 0);
    moveToB(s, How::Stop);
    CHECK(s.off(second));
    CHECK(s.desk->newLink(Server::caller("A"), kHost, kApp).answer == LinkAnswer::NotYours);
    // Whoever runs it from there shares it with every input only, never in a
    // booth, and its guest is on nobody's stream for the gate.
    CHECK_EQ(s.invite("B", true).slot, -1);
    const int third = s.invite("B").slot;
    CHECK(third >= 0);
    CHECK(s.share->seatOwner(third).kind == StreamOwner::Kind::Unknown);
    CHECK(s.play(third));
    CHECK(s.gate(session("B")) == kJoin);
    CHECK(s.gate(session("A")) == kJoin);
}

void testALinkLeadsToOneStream()
{
    SECTION("stream desk: a link ends with its stream, opened or not, and leads to no other");
    {
        // Nobody else: its guest starts nothing on an idle screen.
        Server s;
        const Number n = s.start(session("A"));
        const Server::Invitation in = s.invite("A");
        CHECK(s.opened(in));
        const QString opening = s.share->opening(in.slot);
        s.stop(0);
        s.desk->leave(session("A"), kHost);
        CHECK(!s.desk->runs(n));
        CHECK(s.off(in.slot));
        CHECK(!s.play(in.slot, opening));
        CHECK_EQ(s.desk->streamOf(in.slot), Number(0));
    }
    {
        // The link dropped past its grace, and somebody else starts there.
        Server s;
        CHECK(s.start(session("A")) != 0);
        const Server::Invitation in = s.invite("A");
        CHECK(s.opened(in));
        const QString opening = s.share->opening(in.slot);
        s.stop(0);
        s.ms += kGrace - 1000;
        CHECK(s.start(session("C")) != 0);
        CHECK(s.off(in.slot));
        CHECK(!s.play(in.slot, opening));
    }
    {
        // A row that names no stream: its guest is refused, stream or not.
        Server s;
        QString token;
        QString pin;
        ShareManager::SlotStatus st;
        CHECK(s.share->activate(2, kHost, kApp, ShareManager::kTtlSecs, token, pin, st));
        CHECK(!s.play(2));
        CHECK(s.start(session("A")) != 0);
        CHECK(!s.play(2));
        CHECK_EQ(s.desk->streamOf(2), Number(0));
        CHECK(s.desk->linkOf(Server::caller("A"), 2).answer == LinkAnswer::NoStream);
        // Drawn again by who runs the stream, it leads there.
        s.share->deactivate(2, ShareManager::EndReason::OwnerToggle);
        CHECK_EQ(s.invite("A").slot, 2);
        CHECK(s.play(2));
    }
}

void testALinkOfAnEarlierRun()
{
    SECTION("stream desk: a link an earlier run left leads nowhere");
    Server::Invitation in;
    {
        Server before;
        CHECK(before.start(session("A")) != 0);
        in = before.invite("A");
        CHECK(before.opened(in));
    }
    Server s(false);
    CHECK(!s.off(in.slot));
    CHECK(!s.play(in.slot));
    const Number n = s.start(session("C"));
    CHECK(!s.play(in.slot));
    // It goes at once, but for one of a host where nothing is shared, and for
    // one of this run.
    s.desk->dropStrayLinks([](const QString&) { return false; });
    CHECK(!s.off(in.slot));
    const int own = s.invite("C").slot;
    s.desk->dropStrayLinks([](const QString&) { return true; });
    CHECK(s.off(in.slot));
    CHECK(!s.off(own));
    CHECK_EQ(s.desk->streamOf(own), n);
}

void testALinksGuestKeepsTheStream()
{
    SECTION("stream desk: a link's guest keeps the stream, and never runs it");
    Server s;
    const Number n = s.start(session("A"));
    const Server::Invitation in = s.invite("A");
    CHECK(s.opened(in));
    CHECK(s.play(in.slot));
    CHECK_EQ(s.pool.value(in.slot).stream, n);
    s.stop(0);
    s.desk->sessionsEnded([](const StreamOwner& o) { return o.sameAs(session("A")); });
    s.ms += 10 * kGrace;
    s.desk->refresh();
    CHECK(s.desk->runs(n));
    CHECK(s.ownerless(n));
    // The role moved: its stream and its link go on, whose they are does not.
    CHECK(s.pool.value(in.slot).live);
    CHECK(!s.off(in.slot));
    CHECK(s.share->seatOwner(in.slot).kind == StreamOwner::Kind::Unknown);
    CHECK(s.pool.value(in.slot).streamOwner.kind == StreamOwner::Kind::Unknown);
    // It starts its own again, on the same stream.
    s.stop(in.slot);
    CHECK(s.play(in.slot));
    CHECK_EQ(s.pool.value(in.slot).stream, n);
    // This PC comes in all the same.
    Server::Asking here;
    here.isThisMachine = true;
    CHECK_EQ(s.join(here).statusCode, 200);
}

/// A stream of A's with a link's guest on it, which A then leaves.
struct LeftToAGuest : Server
{
    Number n = 0;
    Invitation in;
    QString pinBefore;

    explicit LeftToAGuest(bool dropped)
    {
        n = start(session("A"));
        in = invite("A");
        CHECK(opened(in));
        CHECK(play(in.slot));
        pinBefore = pin(n, "A");
        stop(0);
        if (!dropped) desk->leave(session("A"), kHost);
        ms += 10 * kGrace;
        desk->refresh();
    }

    /// Whether nothing the gate reads an owner from names one.
    bool nobodys()
    {
        return pool.value(in.slot).streamOwner.kind == StreamOwner::Kind::Unknown &&
               share->seatOwner(in.slot).kind == StreamOwner::Kind::Unknown &&
               held.ownerOf(kHost, screenOf(kApp)).kind == StreamOwner::Kind::Unknown &&
               desk->owner(n).kind == StreamOwner::Kind::Unknown;
    }
};

void testAPlaceKept()
{
    SECTION("stream desk: with only a link's guest left, the one who started it comes back");
    for (const bool dropped : {false, true}) {
        LeftToAGuest s(dropped);
        CHECK(s.desk->runs(s.n));
        CHECK(s.holds(s.n, "A"));
        CHECK_EQ(s.pin(s.n, "A"), s.pinBefore);
        CHECK(!s.nobodys());
        CHECK(!s.off(s.in.slot));
        CHECK(s.gate(session("C")) == kJoin);
        CHECK(s.gate(session("A")) == kAllow);
        CHECK_EQ(s.start(session("A")), s.n);
        CHECK(s.holds(s.n, "A"));
        CHECK_EQ(s.pin(s.n, "A"), s.pinBefore);
        // It is there: a device that comes in receives nothing.
        CHECK(s.comeIn(s.n, "A", "B") >= 0);
        CHECK(s.holds(s.n, "A"));
    }

    SECTION("stream desk: a device that comes in takes the role, and the PIN and owner go");
    for (const bool dropped : {false, true}) {
        LeftToAGuest s(dropped);
        const HttpResponse r = s.join("B", s.pin(s.n, "A"));
        CHECK_EQ(r.statusCode, 200);
        const int b = bodyOf(r).value(QStringLiteral("slot")).toInt();
        CHECK(s.nobodys());
        CHECK(s.share->seatOwner(b).kind == StreamOwner::Kind::Unknown);
        CHECK(s.play(b));
        CHECK(s.holds(s.n, "B"));
        CHECK(s.nobodys());
        CHECK(s.pool.value(b).streamOwner.kind == StreamOwner::Kind::Unknown);
        CHECK(s.pin(s.n, "B") != s.pinBefore);
        CHECK(s.pin(s.n, "A").isEmpty());
        CHECK(s.gate(session("A")) == kJoin);
        // One of A's that the gate let through before takes no slot.
        CHECK(!s.spawn(0, Server::starter(session("A"), Kind::Session)));
        CHECK_EQ(errorOf(s.join("A", QString())), QStringLiteral("pin_invalid"));
        CHECK(s.pool.value(s.in.slot).live);
    }

    SECTION("stream desk: a TV or this PC that comes in ends the place too");
    for (const bool dropped : {false, true}) {
        for (const bool tv : {false, true}) {
            LeftToAGuest s(dropped);
            Server::Asking here;
            here.isThisMachine = true;
            const HttpResponse r = tv ? s.tvJoin("tv") : s.join(here);
            CHECK_EQ(r.statusCode, 200);
            CHECK(s.play(bodyOf(r).value(QStringLiteral("slot")).toInt()));
            CHECK(s.ownerless(s.n));
            CHECK(s.nobodys());
            CHECK(s.gate(session("A")) == kJoin);
        }
    }

    SECTION("stream desk: a device there when it leaves, up or not, and the place is not kept");
    for (const bool up : {false, true}) {
        Server s;
        const Number n = s.start(session("A"));
        const Server::Invitation in = s.invite("A");
        CHECK(s.opened(in));
        CHECK(s.play(in.slot));
        const int b = s.comeIn(n, "A", "B");
        if (!up) s.stop(b);
        s.stop(0);
        s.desk->leave(session("A"), kHost);
        CHECK(s.gate(session("A")) == kJoin);
        CHECK(s.holds(n, "B") == up);
        s.stop(b);
        CHECK(s.play(b));
        CHECK(s.holds(n, "B"));
    }

    SECTION("stream desk: the end of its session ends the place too");
    for (const bool dropped : {false, true}) {
        LeftToAGuest s(dropped);
        s.desk->sessionsEnded([](const StreamOwner& o) { return o.sameAs(session("A")); });
        CHECK(s.ownerless(s.n));
        CHECK(s.nobodys());
        CHECK(s.gate(session("A")) == kJoin);
        CHECK(s.pool.value(s.in.slot).live);
    }

    SECTION("stream desk: once the guest is gone too, the screen is anybody's");
    for (const bool dropped : {false, true}) {
        LeftToAGuest s(dropped);
        s.stop(s.in.slot);
        CHECK(s.gate(session("C")) == kAllow);
        const Number next = s.start(session("C"));
        CHECK(next != 0 && next != s.n);
        CHECK(!s.desk->runs(s.n));
        CHECK(s.off(s.in.slot));
        CHECK(s.gate(session("A")) == kJoin);
    }
}

void testAPlaceKeptByOneThatJoined()
{
    SECTION("stream desk: one that joined and runs the stream comes back with no PIN");
    LeftToAGuest s(false);
    const int b = s.comeIn(s.n, "A", "B");
    CHECK(s.holds(s.n, "B"));
    const QString level = s.share->entryLevel(b);
    // Stop: its seat ends.
    s.stop(b);
    s.share->deactivate(b, ShareManager::EndReason::GuestLeft);
    s.ms += 10 * kGrace;
    s.desk->refresh();
    CHECK(s.desk->runs(s.n));
    CHECK(s.holds(s.n, "B"));
    CHECK(s.gate(session("B")) == kJoin);
    // Its page asks for no PIN; anyone else's does.
    CHECK(s.desk->hasPlace(s.n, session("B")));
    CHECK(!s.desk->hasPlace(s.n, session("A")));
    CHECK(!s.desk->hasPlace(s.n, session("C")));
    CHECK(!s.desk->hasPlace(s.n + 1, session("B")));
    // It alone, its key proven.
    CHECK_EQ(errorOf(s.join("A", QString())), QStringLiteral("pin_invalid"));
    CHECK_EQ(errorOf(s.join("C", QString())), QStringLiteral("pin_invalid"));
    Server::Asking bare;
    bare.token = QStringLiteral("B");
    bare.proof = false;
    CHECK_EQ(errorOf(s.join(bare)), QStringLiteral("owner_proof_required"));
    const HttpResponse r = s.join("B", QString());
    CHECK_EQ(r.statusCode, 200);
    const int again = bodyOf(r).value(QStringLiteral("slot")).toInt();
    CHECK_EQ(s.share->entryLevel(again), level);
    CHECK(s.play(again));
    CHECK(s.holds(s.n, "B"));
    // Its seat once more is its own: handed back, never a second one.
    CHECK_EQ(bodyOf(s.join("B", QString())).value(QStringLiteral("slot")).toInt(), again);

    // Stop again, and a device comes in: it types the PIN like anyone.
    s.stop(again);
    s.share->deactivate(again, ShareManager::EndReason::GuestLeft);
    CHECK(s.comeIn(s.n, "B", "C") >= 0);
    CHECK(s.holds(s.n, "C"));
    CHECK(!s.desk->hasPlace(s.n, session("B")));
    CHECK_EQ(errorOf(s.join("B", QString())), QStringLiteral("pin_invalid"));
    CHECK(s.sentAway.isEmpty()); // no one was: its seat ended with the role

    // Its session ends while it is away.
    LeftToAGuest t(false);
    const int d = t.comeIn(t.n, "A", "D");
    t.stop(d);
    t.share->deactivate(d, ShareManager::EndReason::GuestLeft);
    CHECK(t.holds(t.n, "D"));
    t.desk->sessionsEnded([](const StreamOwner& o) { return o.sameAs(session("D")); });
    CHECK(t.ownerless(t.n));
    CHECK_EQ(errorOf(t.join("D", QString())), QStringLiteral("pin_invalid"));
}

// The routes of a stream's role.

QJsonObject rightsOf(const HttpResponse& r)
{
    return bodyOf(r).value(QStringLiteral("rights")).toObject();
}

bool mayRead(const HttpResponse& r)
{
    return rightsOf(r).value(QStringLiteral("read_pin")).toBool();
}

void testThePinRoute()
{
    for (const bool booth : {false, true}) {
        SECTION(booth ? "stream routes: who sees the PIN and draws it again, in a booth"
                      : "stream routes: who sees the PIN and draws it again");
        Server s;
        s.booth = booth;
        const Number n = s.start(session("A"));
        const int b = s.comeIn(n, "A", "B");
        const int c = s.comeIn(n, "A", "C");
        CHECK_EQ(s.does("A", OwnerProof::kNameOwner, n, s.seatOf(n, "C")).statusCode, 200);

        const HttpResponse read = s.does("A", OwnerProof::kReadPin, n);
        CHECK_EQ(read.statusCode, 200);
        CHECK_EQ(read.headers.value(QStringLiteral("Cache-Control")), QStringLiteral("no-store"));
        CHECK_EQ(bodyOf(read).value(QStringLiteral("pin")).toString(), s.pin(n, "A"));
        CHECK_EQ(bodyOf(read).value(QStringLiteral("generation")).toInt(),
                 static_cast<int>(s.desk->generation(n)));
        CHECK_EQ(
            bodyOf(s.does("C", OwnerProof::kReadPin, n)).value(QStringLiteral("pin")).toString(),
            s.pin(n, "A"));

        for (const char* token : {"A", "C"}) {
            const QString before = s.pin(n, "A");
            const HttpResponse drawn = s.does(token, OwnerProof::kNewPin, n);
            CHECK_EQ(drawn.statusCode, 200);
            CHECK(bodyOf(drawn).value(QStringLiteral("pin")).toString() == s.pin(n, "A"));
            CHECK(s.pin(n, "A") != before);
        }

        // Anybody else: a device on the stream, one that is not, no session, a
        // TV on plain HTTP, this PC for a stream it did not start.
        const quint64 generation = s.desk->generation(n);
        for (const char* action : {OwnerProof::kReadPin, OwnerProof::kNewPin}) {
            for (const char* token : {"B", "D"}) {
                const HttpResponse no = s.does(token, action, n);
                CHECK_EQ(no.statusCode, 403);
                CHECK_EQ(errorOf(no), QStringLiteral("not_owner"));
                CHECK(!bodyOf(no).contains(QStringLiteral("pin")));
            }
            CHECK_EQ(errorOf(s.does("", action, n)), QStringLiteral("session_required"));
            Server::Doing tv = Server::doing("tv", action, n);
            tv.lanHttp = true;
            CHECK_EQ(errorOf(s.does(tv)), QStringLiteral("plain_http"));
            Server::Doing here = Server::doing("", action, n);
            here.isThisMachine = true;
            CHECK_EQ(errorOf(s.does(here)), QStringLiteral("not_owner"));
            Server::Doing off = Server::doing("A", action, n);
            off.multiSession = false;
            CHECK_EQ(s.does(off).statusCode, 404);
        }
        CHECK_EQ(s.desk->generation(n), generation);
        CHECK(s.pool.value(b).live);

        // Another word than those two, and a stream that is not that one.
        Server::Doing other = Server::doing("A", OwnerProof::kReadPin, n);
        other.body[QStringLiteral("action")] = QStringLiteral("show");
        CHECK_EQ(errorOf(s.does(other)), QStringLiteral("bad_action"));
        const QStringList names{StreamDesk::written(n ^ 1),
                                QString(),
                                QStringLiteral("0"),
                                QStringLiteral("+") + StreamDesk::written(n),
                                QStringLiteral("0") + StreamDesk::written(n),
                                QStringLiteral(" ") + StreamDesk::written(n)};
        for (const QString& name : names) {
            Server::Doing wrong = Server::doing("A", OwnerProof::kReadPin, n);
            wrong.act.stream = name;
            CHECK_EQ(errorOf(s.does(wrong)), QStringLiteral("no_stream"));
        }
        Server::Doing elsewhere = Server::doing("A", OwnerProof::kReadPin, n);
        elsewhere.host = kOther;
        elsewhere.act.hostUuid = kOther;
        CHECK_EQ(errorOf(s.does(elsewhere)), QStringLiteral("no_stream"));

        // That owner goes: the PIN with it.
        s.stop(c);
        s.share->deactivate(c, ShareManager::EndReason::GuestLeft);
        CHECK(s.desk->generation(n) != generation);
        CHECK_EQ(errorOf(s.does("C", OwnerProof::kReadPin, n)), QStringLiteral("not_owner"));
    }
}

void testTheProofOfARole()
{
    SECTION("stream routes: each asks a proof made for that very thing");
    Server s;
    const Number n = s.start(session("A"));
    const int b = s.comeIn(n, "A", "B");
    const StreamRoles::Seat seat = s.seatOf(n, "B");
    const QList<Server::Doing> all{
        Server::doing("A", OwnerProof::kReadPin, n),
        Server::doing("A", OwnerProof::kNewPin, n),
        Server::doing("A", OwnerProof::kNameOwner, n, seat),
        Server::doing("A", OwnerProof::kUnnameOwner, n, seat),
        Server::doing("A", OwnerProof::kRemove, n, seat, b),
        Server::doing("A", OwnerProof::kLevel, n, seat, b, "viewer"),
    };
    // A's browser has its key from its first signature on.
    CHECK_EQ(s.does(all.first()).statusCode, 200);
    const quint64 generation = s.desk->generation(n);
    for (const Server::Doing& d : all) {
        Server::Doing bare = d;
        bare.proof = false;
        CHECK_EQ(errorOf(s.does(bare)), QStringLiteral("owner_proof_required"));
        // Made for any of the others.
        for (const Server::Doing& other : all) {
            if (other.act.action == d.act.action) continue;
            Server::Doing wrong = d;
            wrong.signedAct = other.act;
            CHECK_EQ(errorOf(s.does(wrong)), QStringLiteral("owner_proof_refused"));
        }
        // For another host, stream, device or level.
        for (int field = 0; field < 4; ++field) {
            Server::Doing wrong = d;
            wrong.signedAct = d.act;
            if (field == 0) wrong.signedAct->hostUuid = kOther;
            if (field == 1) wrong.signedAct->stream = StreamDesk::written(n ^ 1);
            if (field == 2) wrong.signedAct->seat = StreamDesk::written(seat ^ 1);
            if (field == 3) wrong.signedAct->value = QStringLiteral("full");
            CHECK_EQ(errorOf(s.does(wrong)), QStringLiteral("owner_proof_refused"));
        }
        // By another browser's key.
        Server::Doing stolen = d;
        stolen.proof = false;
        const QJsonObject proof = s.signedBy(QStringLiteral("B"), [&d](const QByteArray& nonce) {
            return OwnerProof::streamMessage(kKeyId, nonce, d.act);
        });
        stolen.body[QStringLiteral("owner_proof")] = proof;
        CHECK_EQ(errorOf(s.does(stolen)), QStringLiteral("owner_proof_refused"));
    }
    CHECK_EQ(s.desk->generation(n), generation);
    CHECK(s.pool.value(b).live);
    CHECK_EQ(s.share->permissions(b).accessLevel(), QStringLiteral("full"));

    // Once only.
    Server::Doing once = all.first();
    once.proof = false;
    once.body[QStringLiteral("owner_proof")] =
        s.signedBy(QStringLiteral("A"), [&once](const QByteArray& nonce) {
            return OwnerProof::streamMessage(kKeyId, nonce, once.act);
        });
    CHECK_EQ(s.does(once).statusCode, 200);
    CHECK_EQ(errorOf(s.does(once)), QStringLiteral("owner_proof_refused"));

    // A session with no key has nothing to prove with.
    s.browsers.remove(QStringLiteral("A"));
    CHECK_EQ(errorOf(s.does(once)), QStringLiteral("pairing_key_required"));
}

void testWhatEachIsTold()
{
    SECTION("stream routes: the list says what each may do, and never the PIN");
    Server s;
    s.booth = true;
    CHECK_EQ(errorOf(s.list("A")), QStringLiteral("no_stream"));
    const Number n = s.start(session("A"));
    const int b = s.comeIn(n, "A", "B");
    const int c = s.comeIn(n, "A", "C");
    const int tv = bodyOf(s.tvJoin("tv")).value(QStringLiteral("slot")).toInt();
    Server::Asking here;
    here.isThisMachine = true;
    const int pc = bodyOf(s.join(here)).value(QStringLiteral("slot")).toInt();
    CHECK_EQ(s.does("A", OwnerProof::kNameOwner, n, s.seatOf(n, "C")).statusCode, 200);

    const HttpResponse whole = s.list("A");
    CHECK_EQ(whole.statusCode, 200);
    const QJsonObject o = bodyOf(whole);
    CHECK(!o.contains(QStringLiteral("pin")));
    CHECK(o.value(QStringLiteral("per_stream")).toBool());
    CHECK(o.value(QStringLiteral("pin_asked")).toBool());
    // Numbers as strings: a JSON number would round them.
    CHECK_EQ(o.value(QStringLiteral("stream")).toString(), StreamDesk::written(n));
    CHECK_EQ(o.value(QStringLiteral("ceiling")).toString(), QStringLiteral("desktop"));
    CHECK_EQ(o.value(QStringLiteral("default_level")).toString(), QStringLiteral("desktop"));
    for (const char* right : {"read_pin", "new_pin", "name_owner", "remove", "lower", "give_link"})
        CHECK(rightsOf(whole).value(QLatin1String(right)).toBool());
    const QJsonArray seats = o.value(QStringLiteral("seats")).toArray();
    CHECK_EQ(seats.size(), 4);
    for (const QJsonValue& v : seats) {
        const QJsonObject seat = v.toObject();
        const int slot = seat.value(QStringLiteral("slot")).toInt();
        CHECK(seat.value(QStringLiteral("seat")).isString());
        CHECK_EQ(seat.value(QStringLiteral("plain_http")).toBool(), slot == tv);
        CHECK_EQ(seat.value(QStringLiteral("this_pc")).toBool(), slot == pc);
        CHECK_EQ(seat.value(QStringLiteral("owner")).toBool(), slot == c);
        CHECK_EQ(seat.value(QStringLiteral("may_own")).toBool(), slot == b || slot == c);
        CHECK(!seat.value(QStringLiteral("starter")).toBool());
        CHECK_EQ(seat.value(QStringLiteral("highest_level")).toString(), QStringLiteral("desktop"));
        if (slot == b)
            CHECK_EQ(seat.value(QStringLiteral("seat")).toString(),
                     StreamDesk::written(s.seatOf(n, "B")));
    }

    // Another owner: the same, with the one who started the stream, whose
    // streams there hold no seat, and without itself.
    const HttpResponse part = s.list("C");
    CHECK(mayRead(part));
    CHECK(rightsOf(part).value(QStringLiteral("remove")).toBool());
    CHECK(!rightsOf(part).value(QStringLiteral("give_link")).toBool());
    CHECK_EQ(bodyOf(part).value(QStringLiteral("stream")).toString(), StreamDesk::written(n));
    const QJsonArray others = bodyOf(part).value(QStringLiteral("seats")).toArray();
    CHECK_EQ(others.size(), 4);
    int starters = 0;
    for (const QJsonValue& v : others) {
        const QJsonObject seat = v.toObject();
        CHECK(seat.value(QStringLiteral("slot")).toInt() != c);
        if (!seat.value(QStringLiteral("starter")).toBool()) continue;
        starters++;
        CHECK_EQ(seat.value(QStringLiteral("slot")).toInt(), -1);
        CHECK_EQ(seat.value(QStringLiteral("label")).toString(), QStringLiteral("PC-A"));
        CHECK(seat.value(QStringLiteral("owner")).toBool());
        CHECK(seat.value(QStringLiteral("may_own")).toBool());
        CHECK(seat.value(QStringLiteral("streaming")).toBool());
        CHECK(!seat.contains(QStringLiteral("highest_level")));
    }
    CHECK_EQ(starters, 1);
    // Another device: that it may do nothing. One that is not there: nothing.
    const HttpResponse none = s.list("B");
    CHECK_EQ(none.statusCode, 200);
    CHECK(!mayRead(none));
    CHECK(!bodyOf(none).contains(QStringLiteral("stream")));
    CHECK(!bodyOf(none).contains(QStringLiteral("seats")));
    CHECK_EQ(errorOf(s.list("D")), QStringLiteral("not_owner"));
    CHECK_EQ(errorOf(s.list("")), QStringLiteral("session_required"));

    // The one who started it goes: the other owner goes on, in a booth without links.
    moveToB(s, How::Stop);
    CHECK_EQ(errorOf(s.list("A")), QStringLiteral("not_owner"));
    CHECK(mayRead(s.list("C")));
    CHECK(rightsOf(s.list("C")).value(QStringLiteral("remove")).toBool());
    CHECK(!rightsOf(s.list("C")).value(QStringLiteral("give_link")).toBool());
    CHECK_EQ(bodyOf(s.list("C")).value(QStringLiteral("seats")).toArray().size(), 3);
}

void testTheOwnerRoute()
{
    SECTION("stream routes: an owner makes a device an owner, and takes it back");
    Server s;
    const Number n = s.start(session("A"));
    const int b = s.comeIn(n, "A", "B");
    CHECK(s.comeIn(n, "A", "C") >= 0);
    const StreamRoles::Seat seatA = s.seatOf(n, "A");
    const StreamRoles::Seat seatB = s.seatOf(n, "B");
    const StreamRoles::Seat seatC = s.seatOf(n, "C");
    CHECK_EQ(errorOf(s.does("B", OwnerProof::kNameOwner, n, seatB)), QStringLiteral("not_owner"));
    const HttpResponse last = s.does("A", OwnerProof::kUnnameOwner, n, seatA);
    CHECK_EQ(last.statusCode, 409);
    CHECK_EQ(errorOf(last), QStringLiteral("last_owner"));
    CHECK_EQ(s.does("A", OwnerProof::kNameOwner, n, seatC).statusCode, 200);
    CHECK(mayRead(s.list("C")));
    CHECK(!mayRead(s.list("B")));
    // Its equal, the one who started the stream included.
    CHECK_EQ(s.does("C", OwnerProof::kNameOwner, n, seatB).statusCode, 200);
    quint64 generation = s.desk->generation(n);
    CHECK_EQ(s.does("B", OwnerProof::kUnnameOwner, n, seatC).statusCode, 200);
    CHECK_EQ(s.desk->generation(n), ++generation);
    CHECK(!mayRead(s.list("C")));
    const HttpResponse r = s.does("B", OwnerProof::kUnnameOwner, n, seatA);
    CHECK_EQ(r.statusCode, 200);
    CHECK_EQ(s.desk->generation(n), ++generation);
    CHECK(s.holds(n, "B"));
    CHECK_EQ(s.list("A").statusCode, 200);
    CHECK(!mayRead(s.list("A")));
    for (const char* action : {OwnerProof::kReadPin, OwnerProof::kNewPin})
        CHECK_EQ(errorOf(s.does("A", action, n)), QStringLiteral("not_owner"));
    CHECK_EQ(errorOf(s.does("A", OwnerProof::kRemove, n, seatB)), QStringLiteral("not_owner"));

    Server::Doing vague = Server::doing("B", OwnerProof::kNameOwner, n, seatC);
    const QJsonObject body{{QStringLiteral("stream"), vague.act.stream},
                           {QStringLiteral("seat"), vague.act.seat},
                           {QStringLiteral("owner"), 1}};
    CHECK_EQ(errorOf(s.route("POST", QStringLiteral("stream-owner"), vague, body)),
             QStringLiteral("bad_request"));
    // Signed for other things a page asks, or under a name no action has.
    for (const char* name : {"stream_pin_allow", "stream_pin_take_back", "stream_owner"}) {
        Server::Doing other = vague;
        other.signedAct = vague.act;
        other.signedAct->action = QString::fromLatin1(name);
        CHECK_EQ(errorOf(s.does(other)), QStringLiteral("owner_proof_refused"));
    }
    CHECK_EQ(s.route("POST", QStringLiteral("joined/%1/pin-right").arg(b), vague, body).statusCode,
             404);

    // Not a TV on plain HTTP, nor this PC.
    CHECK(s.play(bodyOf(s.tvJoin("tv")).value(QStringLiteral("slot")).toInt()));
    CHECK_EQ(errorOf(s.does("B", OwnerProof::kNameOwner, n, s.seatOf(n, "tv"))),
             QStringLiteral("not_eligible"));
    Server::Asking here;
    here.isThisMachine = true;
    CHECK(s.play(bodyOf(s.join(here)).value(QStringLiteral("slot")).toInt()));
    CHECK_EQ(
        errorOf(s.does("B", OwnerProof::kNameOwner, n, s.desk->roles().seatOf(n, thisMachine()))),
        QStringLiteral("not_eligible"));
    const int d = s.comeIn(n, "B", "D");
    const StreamRoles::Seat seatD = s.seatOf(n, "D");
    s.stop(d);
    // One whose stream is away is an owner once it is back, in the same seat.
    const auto rowOf = [](const HttpResponse& r, StreamRoles::Seat seat) {
        for (const QJsonValue& v : bodyOf(r).value(QStringLiteral("seats")).toArray())
            if (v.toObject().value(QStringLiteral("seat")).toString() == StreamDesk::written(seat))
                return v.toObject();
        return QJsonObject();
    };
    const HttpResponse named = s.does("B", OwnerProof::kNameOwner, n, seatD);
    CHECK_EQ(named.statusCode, 200);
    CHECK(rowOf(named, seatD).value(QStringLiteral("owner_awaited")).toBool());
    CHECK(!rowOf(named, seatD).value(QStringLiteral("owner")).toBool());
    CHECK(!mayRead(s.list("D")));
    CHECK_EQ(errorOf(s.does("D", OwnerProof::kReadPin, n)), QStringLiteral("not_owner"));
    CHECK(s.play(d));
    CHECK(mayRead(s.list("D")));
    CHECK(!rowOf(s.list("B"), seatD).value(QStringLiteral("owner_awaited")).toBool());
    CHECK_EQ(s.does("B", OwnerProof::kUnnameOwner, n, seatD).statusCode, 200);
    s.stop(d);
    CHECK_EQ(s.does("B", OwnerProof::kNameOwner, n, seatD).statusCode, 200);
    // Its place gone, it joins by the PIN as any other.
    s.share->deactivate(d, ShareManager::EndReason::GuestLeft);
    CHECK_EQ(s.comeIn(n, "B", "D"), d);
    CHECK(!mayRead(s.list("D")));
    CHECK(!rowOf(s.list("B"), s.seatOf(n, "D")).value(QStringLiteral("owner_awaited")).toBool());
    CHECK(!s.list("D").body.contains("owner_awaited"));

    // A device is known by its number: not the one that has its seat since,
    // nor one of another stream.
    s.share->deactivate(d, ShareManager::EndReason::GuestLeft);
    CHECK_EQ(s.comeIn(n, "B", "E"), d);
    CHECK_EQ(errorOf(s.does("B", OwnerProof::kNameOwner, n, seatD)), QStringLiteral("not_found"));
    CHECK(!mayRead(s.list("E")));
    const Number two = s.start(session("F"), 10, kAppTwo);
    CHECK(two != 0);
    const StreamRoles::Seat seatF = s.seatOf(two, "F");
    for (const char* action :
         {OwnerProof::kNameOwner, OwnerProof::kUnnameOwner, OwnerProof::kRemove}) {
        CHECK_EQ(errorOf(s.does("B", action, n, seatF)), QStringLiteral("not_found"));
        CHECK_EQ(errorOf(s.does("B", action, two, seatF)), QStringLiteral("not_owner"));
    }
    CHECK(s.pool.value(10).live);
}

/// A stream A started, that B owns with it, or alone.
struct TwoOwners : Server
{
    Number n = 0;
    int b = -1;

    explicit TwoOwners(bool alone = false)
    {
        n = start(session("A"));
        b = comeIn(n, "A", "B");
        CHECK(desk->nameOwner(n, caller("A"), seatOf(n, "B"), true) == StreamRoles::Answer::Done);
        if (alone) {
            CHECK(desk->nameOwner(n, caller("B"), seatOf(n, "A"), false) ==
                  StreamRoles::Answer::Done);
            CHECK(holds(n, "B"));
        }
    }
};

void testTheStarterNoOwner()
{
    SECTION("stream desk: the one who started a stream, an owner no more, goes on with its own");
    {
        TwoOwners s(true);
        CHECK(s.pool.value(0).live);
        CHECK(s.ended.isEmpty() && s.legs.isEmpty());
        CHECK(s.desk->owner(s.n).sameAs(session("A")));
        CHECK(s.pool.value(s.b).streamOwner.sameAs(session("A")));
        // Its next rung and its standby.
        CHECK(s.gate(session("A")) == kAllow);
        CHECK_EQ(s.start(session("A")), s.n);
        CHECK(s.spawn(1, Server::starter(session("A"), Kind::Session)));
        CHECK_EQ(s.ready(1, Server::starter(session("A"), Kind::Session)), s.n);
        CHECK(s.holds(s.n, "B"));
        CHECK_EQ(s.invite("A").slot, -1);
        // Cut for less than the grace, then for more.
        s.stop(0);
        s.stop(1);
        s.ms += kGrace - 1000;
        CHECK_EQ(s.start(session("A")), s.n);
        s.stop(0);
        s.ms += kGrace + 1000;
        CHECK(s.gate(session("A")) == kJoin);
        CHECK(!s.spawn(0, Server::starter(session("A"), Kind::Session)));
        CHECK(!s.desk->hasPlace(s.n, session("A")));
        CHECK_EQ(errorOf(s.join("A", QString())), QStringLiteral("pin_invalid"));
        CHECK(s.pool.value(s.b).streamOwner.kind == StreamOwner::Kind::Unknown);
        // Back by the PIN, and made an owner: one that joined all the same.
        CHECK(s.comeIn(s.n, "B", "A") >= 0);
        CHECK(s.desk->nameOwner(s.n, Server::caller("B"), s.seatOf(s.n, "A"), true) ==
              StreamRoles::Answer::Done);
        CHECK(s.desk->owner(s.n).kind == StreamOwner::Kind::Unknown);
        CHECK(s.gate(session("A")) == kJoin);
    }

    SECTION("stream desk: with that owner gone, another device before the starter");
    {
        TwoOwners s(true);
        const int c = s.comeIn(s.n, "B", "C");
        CHECK(c >= 0);
        s.stop(s.b);
        s.share->deactivate(s.b, ShareManager::EndReason::GuestLeft);
        CHECK(s.holds(s.n, "C"));
        CHECK(s.pool.value(0).live);
        CHECK(s.gate(session("A")) == kAllow);
        s.stop(c);
        s.share->deactivate(c, ShareManager::EndReason::GuestLeft);
        CHECK(s.holds(s.n, "A"));
    }

    SECTION("stream desk: nobody closes the app of another owner, cut or not");
    for (const bool alone : {false, true}) {
        TwoOwners s(alone);
        CHECK(s.desk->ownedByAnother(session("A"), kHost));
        CHECK(!s.desk->ownedByAnother(session("A"), kOther));
        CHECK(s.desk->ownedByAnother(StreamOwner{}, kHost));
        CHECK_EQ(s.desk->ownedByAnother(session("B"), kHost), !alone);
        s.stop(s.b);
        s.ms += kGrace;
        CHECK(s.desk->ownedByAnother(session("A"), kHost));
        s.ms += 1;
        CHECK(!s.desk->ownedByAnother(session("A"), kHost));
        CHECK(s.holds(s.n, "A"));
        CHECK(!s.share->isBooth(s.b));
    }
}

void testAnOwnerStopsAnother()
{
    for (const bool alone : {false, true}) {
        SECTION(alone ? "stream routes: an owner stops the starter, an owner no more"
                      : "stream routes: an owner stops the starter, an owner too");
        TwoOwners s(alone);
        const auto a = Server::starter(session("A"), Kind::Session);
        // Its two legs, and a stream of its own on another screen.
        CHECK(s.spawn(1, a));
        CHECK_EQ(s.ready(1, a), s.n);
        const Number two = s.start(session("A"), 10, kAppTwo);
        CHECK(two != 0);
        const StreamRoles::Seat seat = s.seatOf(s.n, "A");
        const QString before = s.pin(s.n, "B");
        // A start of its own that the gate has let through already.
        CHECK(s.gate(session("A")) == kAllow);
        const HttpResponse r = s.does("B", OwnerProof::kRemove, s.n, seat);
        CHECK_EQ(r.statusCode, 200);
        CHECK_EQ(bodyOf(r).value(QStringLiteral("seats")).toArray().size(), 0);
        CHECK(s.legs == (QList<int>{0, 1}));
        CHECK(!s.spawn(0, a));
        CHECK(s.gate(session("A")) == kJoin);
        CHECK(s.pool.value(10).live);
        CHECK(s.desk->runs(two));
        CHECK(s.holds(two, "A"));
        // Nobody else is touched, and nothing names it for the gate.
        CHECK(s.pool.value(s.b).live);
        CHECK(s.pool.value(s.b).streamOwner.kind == StreamOwner::Kind::Unknown);
        CHECK(s.held.ownerOf(kHost, s.screenOf(kApp)).kind == StreamOwner::Kind::Unknown);
        CHECK(s.holds(s.n, "B"));
        CHECK(s.pin(s.n, "B") != before);
        CHECK_EQ(errorOf(s.join("A", QString())), QStringLiteral("pin_invalid"));
        CHECK(s.comeIn(s.n, "B", "A") >= 0);
        CHECK_EQ(errorOf(s.does("B", OwnerProof::kRemove, s.n, seat)), QStringLiteral("not_found"));
    }

    SECTION("stream routes: the starter stops another owner, and nobody the last one");
    {
        TwoOwners s;
        const StreamRoles::Seat a = s.seatOf(s.n, "A");
        const StreamRoles::Seat b = s.seatOf(s.n, "B");
        CHECK_EQ(errorOf(s.does("A", OwnerProof::kRemove, s.n, a)), QStringLiteral("not_eligible"));
        // B's stream dropped: A's is the only one that runs.
        s.stop(s.b);
        CHECK_EQ(errorOf(s.does("B", OwnerProof::kRemove, s.n, a)), QStringLiteral("last_owner"));
        CHECK_EQ(errorOf(s.does("B", OwnerProof::kUnnameOwner, s.n, a)),
                 QStringLiteral("last_owner"));
        CHECK(s.pool.value(0).live);
        CHECK(s.play(s.b));
        CHECK_EQ(s.does("A", OwnerProof::kRemove, s.n, b).statusCode, 200);
        CHECK(s.sentAway == QList<int>{s.b});
        CHECK(s.legs.isEmpty());
        CHECK(s.holds(s.n, "A"));
        CHECK_EQ(errorOf(s.does("B", OwnerProof::kRemove, s.n, a)), QStringLiteral("not_owner"));
    }
}

void testTheLinksOfAnOwner()
{
    SECTION("stream desk: an owner no more loses the links it was given, and no other");
    enum class Way
    {
        Withdrawn,
        Stopped,
        Left,
        Lowered,
    };
    for (const Way way : {Way::Withdrawn, Way::Stopped, Way::Left, Way::Lowered}) {
        TwoOwners s;
        const int others = s.invite("A").slot;
        const int own = s.invite("B").slot;
        const int seen = s.invite("A").slot;
        const Server::Invitation in = s.invite("B");
        CHECK(others >= 0 && own >= 0 && seen >= 0);
        CHECK(s.desk->linkGiven(seen, Server::caller("B")));
        // Somebody who owns nothing is not to have it; a row that leads to no
        // stream has nothing to keep.
        CHECK(!s.desk->linkGiven(others, Server::caller("C")));
        CHECK(!s.desk->tieLink(others, s.n, Server::caller("C")));
        CHECK(s.desk->tieLink(others, s.n, Server::caller("A")));
        CHECK(s.desk->linkGiven(ShareManager::kLastSlot, Server::caller("B")));
        CHECK(s.desk->tieLink(ShareManager::kLastSlot, 0, Server::caller("B")));
        CHECK(s.opened(in));
        const StreamRoles::Seat seat = s.seatOf(s.n, "B");
        const StreamCaller a = Server::caller("A");
        if (way == Way::Withdrawn)
            CHECK(s.desk->nameOwner(s.n, a, seat, false) == StreamRoles::Answer::Done);
        if (way == Way::Stopped) CHECK(s.desk->remove(s.n, a, seat) == StreamRoles::Answer::Done);
        if (way == Way::Left) {
            s.stop(s.b);
            s.share->deactivate(s.b, ShareManager::EndReason::GuestLeft);
        }
        if (way == Way::Lowered)
            CHECK(s.desk->setLevel(s.n, a, seat, QStringLiteral("gamer"), QStringLiteral("full")) ==
                  StreamRoles::Answer::Done);
        CHECK(!s.off(others));
        CHECK(s.off(own));
        CHECK(s.off(seen));
        CHECK(!s.off(in.slot));
        CHECK_EQ(s.invite("B").slot, -1);
        // Run by the owners that are left.
        CHECK(s.desk->mayEndLink(a, in.slot) == std::optional<bool>(true));
        CHECK_EQ(s.desk->mayEndLink(Server::caller("B"), in.slot).value_or(false),
                 way == Way::Lowered);
    }

    SECTION("stream desk: a link given on this PC is its session's and the PC's own");
    for (const bool session_ : {false, true}) {
        Server s;
        const Number n = s.start(thisMachine(), 0, kApp, Kind::ThisPc);
        StreamCaller pc;
        pc.thisPc = true;
        const HttpResponse in = s.join("B", s.desk->roles().readPin(n, pc).value_or(QString()));
        CHECK(s.play(bodyOf(in).value(QStringLiteral("slot")).toInt()));
        CHECK(s.desk->nameOwner(n, pc, s.seatOf(n, "B"), true) == StreamRoles::Answer::Done);
        CHECK(s.comeIn(n, "B", "C") >= 0);
        CHECK(s.desk->nameOwner(n, pc, s.seatOf(n, "C"), true) == StreamRoles::Answer::Done);
        const int link = s.invite("C").slot;
        const int kept = s.invite("C").slot;
        StreamCaller both = Server::caller("B");
        both.thisPc = true;
        CHECK(s.desk->linkGiven(link, both));
        const StreamRoles::Seat seat =
            session_ ? s.seatOf(n, "B") : s.desk->roles().seatOf(n, thisMachine());
        CHECK(s.desk->nameOwner(n, Server::caller("C"), seat, false) == StreamRoles::Answer::Done);
        CHECK(s.off(link));
        CHECK(!s.off(kept));
    }
}

void testWhatAnOwnerGives()
{
    SECTION("stream desk: with an owner that only watches, nobody comes in above it");
    TwoOwners s;
    CHECK(s.desk->setLevel(s.n, Server::caller("A"), s.seatOf(s.n, "B"), QStringLiteral("viewer"),
                           QStringLiteral("full")) == StreamRoles::Answer::Done);
    CHECK_EQ(s.share->entryLevel(s.comeIn(s.n, "B", "C")), QStringLiteral("viewer"));
    CHECK_EQ(s.share->entryLevel(s.comeIn(s.n, "A", "D")), QStringLiteral("viewer"));
    // The one who started the stream is an owner: no level to set.
    CHECK(s.desk->setLevel(s.n, Server::caller("B"), s.seatOf(s.n, "A"), QStringLiteral("viewer"),
                           QStringLiteral("full")) == StreamRoles::Answer::Ineligible);
}

void testTheLevelOfTheStarter()
{
    for (const bool booth : {false, true}) {
        SECTION(booth ? "stream routes: the starter, no owner, is given a level, in a booth"
                      : "stream routes: the starter, no owner, is given a level");
        TwoOwners s;
        s.booth = booth;
        const StreamRoles::Seat a = s.seatOf(s.n, "A");
        const auto rowOfA = [&s]() {
            return bodyOf(s.list("B")).value(QStringLiteral("seats")).toArray().at(0).toObject();
        };
        CHECK(!rowOfA().contains(QStringLiteral("highest_level")));
        CHECK_EQ(errorOf(s.does("B", OwnerProof::kLevel, s.n, a, -1, "viewer")),
                 QStringLiteral("not_eligible"));
        CHECK(s.given.isEmpty());
        CHECK_EQ(s.does("B", OwnerProof::kUnnameOwner, s.n, a).statusCode, 200);
        CHECK(rowOfA().contains(QStringLiteral("highest_level")));
        CHECK_EQ(errorOf(s.does("A", OwnerProof::kLevel, s.n, a, -1, "viewer")),
                 QStringLiteral("not_owner"));
        CHECK_EQ(errorOf(s.does("B", OwnerProof::kLevel, s.n, a, -1, "root")),
                 QStringLiteral("bad_level"));
        // Signed for that level, and for that device.
        Server::Doing other = Server::doing("B", OwnerProof::kLevel, s.n, a, -1, "viewer");
        other.signedAct = Server::doing("B", OwnerProof::kLevel, s.n, a, -1, "gamer").act;
        CHECK_EQ(errorOf(s.does(other)), QStringLiteral("owner_proof_refused"));
        CHECK(s.given.isEmpty());

        // Both its streams follow, and no seat does.
        CHECK(s.spawn(1, Server::starter(session("A"), Kind::Session)));
        const QString seatB = s.share->permissions(s.b).accessLevel();
        const HttpResponse r = s.does("B", OwnerProof::kLevel, s.n, a, -1, "viewer");
        CHECK_EQ(r.statusCode, 200);
        CHECK_EQ(s.given.value(0), QStringLiteral("viewer"));
        CHECK_EQ(s.given.value(1), QStringLiteral("viewer"));
        CHECK_EQ(s.given.size(), 2);
        CHECK_EQ(s.share->permissions(s.b).accessLevel(), seatB);
        CHECK_EQ(rowOfA().value(QStringLiteral("level")).toString(), QStringLiteral("viewer"));
        CHECK(s.pool.value(0).live && s.pool.value(1).live);

        // Its next start on that stream has it, and nothing is told twice.
        s.given.clear();
        s.stop(0);
        s.ms += kGrace - 1000;
        CHECK_EQ(s.start(session("A")), s.n);
        CHECK(s.given.isEmpty());
        CHECK_EQ(s.desk->roles().levelGiven(s.n, session("A")), QStringLiteral("viewer"));
        s.desk->holdStarter(s.n);
        CHECK_EQ(s.given.value(0), QStringLiteral("viewer"));
        s.given.clear();
        s.desk->holdStarter(s.n + 1);
        CHECK(s.given.isEmpty());

        // An owner again: both its streams have all their rights, at once.
        CHECK_EQ(s.does("B", OwnerProof::kNameOwner, s.n, a).statusCode, 200);
        CHECK(s.desk->roles().levelGiven(s.n, session("A")).isEmpty());
        CHECK_EQ(s.given.size(), 2);
        CHECK(s.given.contains(0) && s.given.value(0).isEmpty());
        CHECK(s.given.contains(1) && s.given.value(1).isEmpty());
        CHECK_EQ(rowOfA().value(QStringLiteral("level")).toString(), QStringLiteral("full"));
        s.given.clear();
        s.desk->refresh();
        CHECK(s.given.isEmpty());

        // Taken back once more, it keeps them until its level is set.
        CHECK_EQ(s.does("B", OwnerProof::kUnnameOwner, s.n, a).statusCode, 200);
        CHECK(s.given.isEmpty());
        CHECK_EQ(rowOfA().value(QStringLiteral("level")).toString(), QStringLiteral("full"));
        CHECK_EQ(s.does("B", OwnerProof::kLevel, s.n, a, -1, "viewer").statusCode, 200);
        CHECK_EQ(s.given.value(1), QStringLiteral("viewer"));
    }
}

void testTheStarterOwnerAgain()
{
    using Answer = StreamRoles::Answer;
    const auto lower = [](TwoOwners& s) {
        CHECK(s.desk->setLevel(s.n, Server::caller("B"), s.seatOf(s.n, "A"),
                               QStringLiteral("viewer"), QStringLiteral("full")) == Answer::Done);
        CHECK_EQ(s.given.value(0), QStringLiteral("viewer"));
        s.given.clear();
    };

    SECTION("stream desk: named while away, the starter's stream has its rights once up");
    {
        TwoOwners s(true);
        lower(s);
        const StreamRoles::Seat a = s.seatOf(s.n, "A");
        s.stop(0);
        CHECK(s.desk->nameOwner(s.n, Server::caller("B"), a, true) == Answer::Done);
        CHECK(s.given.isEmpty());
        CHECK_EQ(s.desk->roles().levelGiven(s.n, session("A")), QStringLiteral("viewer"));
        CHECK_EQ(s.start(session("A")), s.n);
        CHECK(s.given.contains(0) && s.given.value(0).isEmpty());
        CHECK(s.desk->roles().levelGiven(s.n, session("A")).isEmpty());
    }

    SECTION("stream desk: the first left, the starter's stream stays at the level given");
    {
        TwoOwners s(true);
        lower(s);
        s.stop(s.b);
        s.ms += kGrace;
        s.desk->refresh();
        CHECK(s.given.isEmpty());
        s.ms += 1;
        CHECK(s.holds(s.n, "A"));
        s.desk->refresh();
        CHECK(s.given.isEmpty());
        s.desk->holdStarter(s.n);
        CHECK_EQ(s.given.value(0), QStringLiteral("viewer"));
        // Alone, it stops: the next stream it starts is a new one, with all its
        // rights.
        s.given.clear();
        s.stop(0);
        s.desk->leave(session("A"), kHost);
        CHECK(!s.desk->runs(s.n));
        const Number next = s.start(session("A"));
        CHECK(next != 0 && next != s.n);
        CHECK(s.desk->roles().levelGiven(next, session("A")).isEmpty());
        s.desk->holdStarter(next);
        CHECK(s.given.isEmpty());
    }

    SECTION("stream desk: off the stream, the starter joins at the level it was given");
    {
        TwoOwners s(true);
        lower(s);
        s.stop(0);
        s.ms += kGrace + 1000;
        const int slot = s.comeIn(s.n, "B", "A");
        CHECK(slot >= 0);
        CHECK_EQ(s.share->permissions(slot).accessLevel(), QStringLiteral("viewer"));
        CHECK(s.desk->nameOwner(s.n, Server::caller("B"), s.seatOf(s.n, "A"), true) ==
              Answer::Done);
        CHECK_EQ(s.share->permissions(slot).accessLevel(), QStringLiteral("viewer"));
        CHECK(s.given.isEmpty());
    }
}

void testALevelRaisedAfterAJoin()
{
    // One that B lowered, that stopped and joined again by the PIN.
    const auto lowerAndJoinAgain = [](TwoOwners& s, const char* token, int slot) {
        CHECK_EQ(
            s.does("B", OwnerProof::kLevel, s.n, s.seatOf(s.n, token), slot, "viewer").statusCode,
            200);
        s.stop(qMax(slot, 0));
        if (slot >= 0)
            s.share->deactivate(slot, ShareManager::EndReason::GuestLeft);
        else
            s.desk->leave(session(token), kHost);
        const int again = s.comeIn(s.n, "B", token);
        CHECK(again >= 0);
        CHECK_EQ(s.share->entryLevel(again), QStringLiteral("viewer"));
        CHECK_EQ(s.share->permissions(again).accessLevel(), QStringLiteral("viewer"));
        return again;
    };
    const auto highestOf = [](TwoOwners& s, const char* owner, int slot) {
        const QJsonArray seats = bodyOf(s.list(owner)).value(QStringLiteral("seats")).toArray();
        for (const QJsonValue& row : seats)
            if (row.toObject().value(QStringLiteral("slot")).toInt() == slot)
                return row.toObject().value(QStringLiteral("highest_level")).toString();
        return QString();
    };

    for (const bool starter : {true, false}) {
        SECTION(starter ? "stream routes: the starter lowered, stopped and back is raised to full"
                        : "stream routes: a device lowered, stopped and back is raised to full");
        TwoOwners s(true);
        s.ceiling = QStringLiteral("full");
        const char* token = starter ? "A" : "C";
        const int slot = lowerAndJoinAgain(s, token, starter ? -1 : s.comeIn(s.n, "B", token));
        CHECK_EQ(highestOf(s, "B", slot), QStringLiteral("full"));
        // The server's limit holds.
        s.ceiling = QStringLiteral("desktop");
        CHECK_EQ(highestOf(s, "B", slot), QStringLiteral("desktop"));
        CHECK_EQ(errorOf(s.does("B", OwnerProof::kLevel, s.n, s.seatOf(s.n, token), slot, "full")),
                 QStringLiteral("above_ceiling"));
        s.ceiling = QStringLiteral("full");
        CHECK_EQ(
            s.does("B", OwnerProof::kLevel, s.n, s.seatOf(s.n, token), slot, "full").statusCode,
            200);
        CHECK_EQ(s.share->permissions(slot).accessLevel(), QStringLiteral("full"));
        // Out and in once more, it has the level given last.
        s.stop(slot);
        s.share->deactivate(slot, ShareManager::EndReason::GuestLeft);
        const int again = s.comeIn(s.n, "B", token);
        CHECK_EQ(s.share->permissions(again).accessLevel(), QStringLiteral("full"));
    }

    SECTION("stream routes: a named owner raises a device no higher than its own level");
    {
        TwoOwners s;
        s.ceiling = QStringLiteral("full");
        const int c = lowerAndJoinAgain(s, "C", s.comeIn(s.n, "A", "C"));
        CHECK_EQ(s.does("A", OwnerProof::kLevel, s.n, s.seatOf(s.n, "B"), s.b, "gamer").statusCode,
                 200);
        CHECK_EQ(highestOf(s, "B", c), QStringLiteral("gamer"));
        CHECK_EQ(highestOf(s, "A", c), QStringLiteral("full"));
        const StreamRoles::Seat seat = s.seatOf(s.n, "C");
        CHECK_EQ(errorOf(s.does("B", OwnerProof::kLevel, s.n, seat, c, "full")),
                 QStringLiteral("above_join_level"));
        CHECK_EQ(s.does("B", OwnerProof::kLevel, s.n, seat, c, "gamer").statusCode, 200);
        CHECK_EQ(s.share->permissions(c).accessLevel(), QStringLiteral("gamer"));
    }

    SECTION("stream routes: a device that joined under a lower owner is raised by a higher one");
    {
        TwoOwners s;
        s.ceiling = QStringLiteral("full");
        CHECK_EQ(s.does("A", OwnerProof::kLevel, s.n, s.seatOf(s.n, "B"), s.b, "gamer").statusCode,
                 200);
        const int c = s.comeIn(s.n, "A", "C");
        CHECK_EQ(s.share->entryLevel(c), QStringLiteral("gamer"));
        const StreamRoles::Seat seat = s.seatOf(s.n, "C");
        CHECK_EQ(errorOf(s.does("B", OwnerProof::kLevel, s.n, seat, c, "full")),
                 QStringLiteral("above_join_level"));
        CHECK_EQ(s.share->permissions(c).accessLevel(), QStringLiteral("gamer"));
        CHECK_EQ(s.does("A", OwnerProof::kLevel, s.n, seat, c, "full").statusCode, 200);
        CHECK_EQ(s.share->permissions(c).accessLevel(), QStringLiteral("full"));
    }

    SECTION("stream routes: an owner that nobody named raises no device");
    {
        Server s;
        s.ceiling = QStringLiteral("full");
        const Number n = s.start(session("A"));
        CHECK(s.comeIn(n, "A", "B") >= 0);
        const int c = s.comeIn(n, "A", "C");
        const StreamRoles::Seat seat = s.seatOf(n, "C");
        CHECK_EQ(s.does("A", OwnerProof::kLevel, n, seat, c, "viewer").statusCode, 200);
        moveToB(s, How::Stop);
        CHECK(s.holds(n, "B"));
        for (const char* level : {"gamer", "desktop", "full"})
            CHECK_EQ(errorOf(s.does("B", OwnerProof::kLevel, n, seat, c, level)),
                     QStringLiteral("above_join_level"));
        CHECK_EQ(s.share->permissions(c).accessLevel(), QStringLiteral("viewer"));
    }
}

void testTheSendAwayRoute()
{
    for (const bool booth : {false, true}) {
        SECTION(booth ? "stream routes: an owner removes a device, in a booth"
                      : "stream routes: an owner removes a device");
        Server s;
        s.booth = booth;
        const Number n = s.start(session("A"));
        const int b = s.comeIn(n, "A", "B");
        const int c = s.comeIn(n, "A", "C");
        const StreamRoles::Seat seat = s.seatOf(n, "B");
        const int link = s.invite("A", booth).slot;
        CHECK(link >= 0);
        CHECK_EQ(errorOf(s.does("C", OwnerProof::kRemove, n, seat, b)),
                 QStringLiteral("not_owner"));
        CHECK_EQ(errorOf(s.does("B", OwnerProof::kRemove, n, s.seatOf(n, "C"), c)),
                 QStringLiteral("not_owner"));
        Server::Doing here = Server::doing("", OwnerProof::kRemove, n, seat, b);
        here.isThisMachine = true;
        CHECK_EQ(errorOf(s.does(here)), QStringLiteral("not_owner"));
        CHECK(s.pool.value(b).live);

        const QString before = s.pin(n, "A");
        const HttpResponse r = s.does("A", OwnerProof::kRemove, n, seat, b);
        CHECK_EQ(r.statusCode, 200);
        CHECK_EQ(bodyOf(r).value(QStringLiteral("seats")).toArray().size(), 1);
        CHECK(!s.pool.value(b).live);
        CHECK(!s.share->isBooth(b));
        CHECK(s.off(link));
        CHECK(s.pin(n, "A") != before);
        CHECK_EQ(errorOf(s.join("B", before)), QStringLiteral("pin_changed"));
        CHECK_EQ(errorOf(s.does("A", OwnerProof::kRemove, n, seat, b)),
                 QStringLiteral("not_found"));
        // It comes back by the new PIN; its old number removes it no more.
        CHECK_EQ(s.comeIn(n, "A", "B"), b);
        CHECK_EQ(errorOf(s.does("A", OwnerProof::kRemove, n, seat, b)),
                 QStringLiteral("not_found"));
        CHECK(s.pool.value(b).live);

        // A TV types no PIN: it stays out.
        const int tv = bodyOf(s.tvJoin("tv")).value(QStringLiteral("slot")).toInt();
        CHECK(s.play(tv));
        CHECK_EQ(s.does("A", OwnerProof::kRemove, n, s.seatOf(n, "tv"), tv).statusCode, 200);
        CHECK(!s.lanSeats.seatOf(QStringLiteral("tv")).held());
        CHECK_EQ(errorOf(s.tvJoin("tv")), QStringLiteral("sent_away"));
        // Nobody removes itself.
        moveToB(s, How::Stop);
        CHECK(s.holds(n, "C"));
        CHECK_EQ(errorOf(s.does("C", OwnerProof::kRemove, n, s.seatOf(n, "C"), c)),
                 QStringLiteral("not_eligible"));
        CHECK_EQ(errorOf(s.does("A", OwnerProof::kRemove, n, s.seatOf(n, "C"), c)),
                 QStringLiteral("not_owner"));
    }
}

void testTheLevelRoutes()
{
    SECTION("stream routes: a level goes to the seat and stays with the stream, in a booth");
    {
        Server s;
        s.booth = true;
        const Number n = s.start(session("A"));
        const int b = s.comeIn(n, "A", "B");
        const auto levelOf = [&s, n](const char* token) {
            return s.desk->roles().device(n, s.seatOf(n, token))->level;
        };
        CHECK_EQ(errorOf(s.does("B", OwnerProof::kLevel, n, s.seatOf(n, "B"), b, "viewer")),
                 QStringLiteral("not_owner"));
        CHECK_EQ(errorOf(s.does("B", OwnerProof::kLevel, n, 0, -1, "viewer")),
                 QStringLiteral("not_owner"));
        CHECK_EQ(errorOf(s.does("A", OwnerProof::kLevel, n, s.seatOf(n, "B"), b, "full")),
                 QStringLiteral("above_ceiling"));
        CHECK_EQ(errorOf(s.does("A", OwnerProof::kLevel, n, s.seatOf(n, "B"), b, "root")),
                 QStringLiteral("bad_level"));
        CHECK_EQ(levelOf("B"), QStringLiteral("desktop"));
        for (const char* level : {"viewer", "desktop", "viewer"}) {
            CHECK_EQ(s.does("A", OwnerProof::kLevel, n, s.seatOf(n, "B"), b, level).statusCode,
                     200);
            CHECK_EQ(levelOf("B"), QString::fromLatin1(level));
            CHECK_EQ(s.share->permissions(b).accessLevel(), QString::fromLatin1(level));
        }
        s.stop(b);
        s.share->deactivate(b, ShareManager::EndReason::GuestLeft);
        const int again = s.comeIn(n, "A", "B");
        CHECK_EQ(s.share->permissions(again).accessLevel(), QStringLiteral("viewer"));
        const int c = s.comeIn(n, "A", "C");
        CHECK_EQ(s.share->permissions(c).accessLevel(), QStringLiteral("desktop"));
        const HttpResponse next = s.does("A", OwnerProof::kLevel, n, 0, -1, "viewer");
        CHECK_EQ(next.statusCode, 200);
        CHECK_EQ(bodyOf(next).value(QStringLiteral("default_level")).toString(),
                 QStringLiteral("viewer"));
        CHECK_EQ(s.share->permissions(s.comeIn(n, "A", "D")).accessLevel(),
                 QStringLiteral("viewer"));

        // The first one left, B coming last, lowers and raises nothing.
        for (const char* action : {OwnerProof::kNameOwner, OwnerProof::kUnnameOwner})
            CHECK_EQ(s.does("A", action, n, s.seatOf(n, "B")).statusCode, 200);
        moveToB(s, How::Stop);
        CHECK(s.holds(n, "C"));
        CHECK_EQ(bodyOf(s.list("C")).value(QStringLiteral("ceiling")).toString(),
                 QStringLiteral("viewer"));
        CHECK_EQ(errorOf(s.does("C", OwnerProof::kLevel, n, 0, -1, "desktop")),
                 QStringLiteral("above_ceiling"));
        CHECK_EQ(errorOf(s.does("C", OwnerProof::kLevel, n, s.seatOf(n, "B"), again, "desktop")),
                 QStringLiteral("above_join_level"));
        CHECK_EQ(s.share->permissions(again).accessLevel(), QStringLiteral("viewer"));
    }

    SECTION("stream routes: outside a booth an owner that nobody named only lowers a level");
    {
        Server s;
        const Number n = s.start(session("A"));
        const int b = s.comeIn(n, "A", "B");
        CHECK_EQ(s.does("A", OwnerProof::kLevel, n, 0, -1, "viewer").statusCode, 404);
        CHECK_EQ(s.does("A", OwnerProof::kLevel, n, s.seatOf(n, "B"), b, "desktop").statusCode,
                 200);
        // It receives the role at that level, and opens no link.
        moveToB(s, How::Stop);
        CHECK(s.holds(n, "B"));
        CHECK(!rightsOf(s.list("B")).value(QStringLiteral("give_link")).toBool());
        CHECK(s.desk->newLink(Server::caller("B"), kHost, kApp).answer == LinkAnswer::NotYours);
        // Down is the way a device that joins it goes, never above it.
        const int c = s.comeIn(n, "B", "C");
        CHECK_EQ(s.share->permissions(c).accessLevel(), QStringLiteral("desktop"));
        CHECK_EQ(s.does("B", OwnerProof::kLevel, n, s.seatOf(n, "C"), c, "viewer").statusCode, 200);
        CHECK_EQ(errorOf(s.does("B", OwnerProof::kLevel, n, s.seatOf(n, "C"), c, "desktop")),
                 QStringLiteral("above_join_level"));
    }
}

void testThisPcRunsItsStream()
{
    for (const bool booth : {false, true}) {
        SECTION(booth ? "stream routes: this PC runs the stream it started, in a booth"
                      : "stream routes: this PC runs the stream it started");
        Server s;
        s.booth = booth;
        const Number n = s.start(thisMachine(), 0, kApp, Kind::ThisPc);
        CHECK(n != 0);
        Server::Doing here = Server::doing("", OwnerProof::kReadPin, n);
        here.isThisMachine = true;
        const HttpResponse read = s.does(here);
        CHECK_EQ(read.statusCode, 200);
        CHECK_EQ(s.join("B", bodyOf(read).value(QStringLiteral("pin")).toString()).statusCode, 200);
        // Whatever cookie its browser has; a proof it sends has to hold.
        Server::Doing cookie = here;
        cookie.token = QStringLiteral("old");
        cookie.proof = false;
        CHECK_EQ(s.does(cookie).statusCode, 200);
        cookie.proof = true;
        cookie.signedAct = Server::doing("old", OwnerProof::kNewPin, n).act;
        CHECK_EQ(errorOf(s.does(cookie)), QStringLiteral("owner_proof_refused"));
        // By no other road.
        for (int road = 0; road < 3; ++road) {
            Server::Doing far = here;
            far.isThisMachine = road != 0;
            far.viaTunnel = road == 1;
            far.localChannel = road == 2;
            CHECK_EQ(errorOf(s.does(far)), QStringLiteral("session_required"));
            far.token = QStringLiteral("B");
            CHECK_EQ(errorOf(s.does(far)), QStringLiteral("not_owner"));
        }
        CHECK(mayRead(s.route("GET", QStringLiteral("joined"), here, {})));
        CHECK(!mayRead(s.list("B")));
    }
}

void testWhoEndsALink()
{
    SECTION("stream desk: a link is ended by whoever runs its stream, and by this PC");
    Server s;
    StreamCaller pc;
    pc.thisPc = true;
    const Number n = s.start(session("A"));
    const Server::Invitation in = s.invite("A");
    CHECK(s.opened(in));
    CHECK(s.play(in.slot));
    CHECK(s.desk->mayEndLink(Server::caller("A"), in.slot) == std::optional<bool>(true));
    CHECK(s.desk->mayEndLink(pc, in.slot) == std::optional<bool>(true));
    CHECK(s.comeIn(n, "A", "B") >= 0);
    // Not another device on it, nor a session whose key is not proven.
    CHECK(s.desk->mayEndLink(Server::caller("B"), in.slot) == std::optional<bool>(false));
    CHECK(s.desk->mayEndLink(Server::caller("C"), in.slot) == std::optional<bool>(false));
    CHECK(s.desk->mayEndLink(StreamCaller{}, in.slot) == std::optional<bool>(false));
    moveToB(s, How::Stop);
    // The one it went to, in a booth too: it removes, where it opens none.
    CHECK(s.desk->mayEndLink(Server::caller("B", true), in.slot) == std::optional<bool>(true));
    CHECK(s.desk->mayEndLink(Server::caller("A"), in.slot) == std::optional<bool>(false));
    // Nobody runs it: not for the role to say.
    s.desk->sessionsEnded([](const StreamOwner& o) { return o.sameAs(session("B")); });
    CHECK(s.desk->runs(n));
    CHECK(!s.desk->mayEndLink(Server::caller("A"), in.slot));
    CHECK(!s.desk->mayEndLink(Server::caller("A"), ShareManager::kLastSlot));
}

void testThePinIsAskedAgain()
{
    SECTION("stream desk: the PIN turned off is not typed, turned on it is a new one");
    Server s;
    const Number n = s.start(session("A"));
    const QString before = s.pin(n, "A");
    s.asked = false;
    CHECK_EQ(s.join("B", QString()).statusCode, 200);
    const QString off = s.pin(n, "A");
    CHECK(off != before);
    s.asked = true;
    CHECK(errorOf(s.join("C", off)).startsWith(QLatin1String("pin_")));
    CHECK(s.pin(n, "A") != off);
    CHECK_EQ(s.join("C", s.pin(n, "A")).statusCode, 200);
}

void testAHostOfOneApp()
{
    SECTION("stream desk: a host of one app at a time has one stream, whatever the app");
    Server s;
    s.concurrent = false;
    const Number n = s.start(session("A"), 0, kApp);
    CHECK_EQ(s.start(session("A"), 0, kAppTwo), n);
    const HttpResponse in = s.join("B", s.pin(n, "A"), kAppTwo);
    CHECK_EQ(in.statusCode, 200);
    CHECK(s.play(bodyOf(in).value(QStringLiteral("slot")).toInt()));
    CHECK_EQ(s.start(session("C"), 10, kApp), Number(0));
}

} // namespace

void run_stream_desk_tests()
{
    testAStreamIsBornOnceUp();
    testAStarterNobodyKnows();
    testWhatThisPcIs();
    testADeviceComesInByThePin();
    testReloadingTypesNothing();
    testBackInAnotherCodec();
    testOneScreensPinOnly();
    testRoomFull();
    testTheTries();
    testTheKeyIsProven();
    testThisPcJoins();
    testAWrongProofOnThisPc();
    testTheOneWhoStartedComesBack();
    testTheFormerOwner();
    testAHolderThatJoinedGoes();
    testNobodyIsLeft();
    testATvJoins();
    testATvThatStarts();
    testATvThatStartedDrops();
    testATvThatStartedIsStopped();
    testRemoved();
    testARemovedTv();
    testLevels();
    testASessionThatEnds();
    testAHostThatEnds();
    testLinks();
    testALinkLeadsToOneStream();
    testALinkOfAnEarlierRun();
    testALinksGuestKeepsTheStream();
    testAPlaceKept();
    testAPlaceKeptByOneThatJoined();
    testThePinRoute();
    testTheProofOfARole();
    testWhatEachIsTold();
    testTheOwnerRoute();
    testTheStarterNoOwner();
    testAnOwnerStopsAnother();
    testTheLinksOfAnOwner();
    testWhatAnOwnerGives();
    testTheLevelOfTheStarter();
    testTheStarterOwnerAgain();
    testALevelRaisedAfterAJoin();
    testTheSendAwayRoute();
    testTheLevelRoutes();
    testThisPcRunsItsStream();
    testWhoEndsALink();
    testThePinIsAskedAgain();
    testAHostOfOneApp();
}
