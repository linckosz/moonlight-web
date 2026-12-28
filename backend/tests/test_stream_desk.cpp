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
#include "server/RestRouter.h"
#include "server/ShareManager.h"
#include "server/StreamDesk.h"
#include "server/routes/JoinRoutes.h"

#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QStandardPaths>

#include <memory>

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
    QList<int> ended; ///< the seats ended at once, in order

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
        j.ceiling = []() { return QStringLiteral("desktop"); };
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
        if (a.proof && !a.lanHttp && !a.token.isEmpty()) {
            if (!browsers.contains(a.token)) {
                Browser b;
                b.pem = PairingCrypto::generatePrivateKeyPem();
                b.spki = PairingCrypto::publicKeySpkiFromPrivatePem(b.pem);
                browsers.insert(a.token, b);
            }
            const QByteArray nonce = proofs.issue(a.token, kNow);
            const QByteArray sig = PairingCrypto::sign(
                browsers.value(a.token).pem,
                OwnerProof::boothMessage(kKeyId, nonce, QStringLiteral("booth_join"), kHost));
            body[QStringLiteral("owner_proof")] =
                QJsonObject{{QStringLiteral("nonce"), QString::fromLatin1(nonce.toBase64())},
                            {QStringLiteral("sig"), QString::fromLatin1(sig.toBase64())}};
        }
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
        desk->tieLink(slot, link.stream);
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
    bool holds(Number stream, const char* token)
    {
        const StreamRoles::Seat s = seatOf(stream, token);
        return s != 0 && desk->roles().holder(stream) == s;
    }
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
        CHECK_EQ(s.desk->roles().holder(n), StreamRoles::Seat(0));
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
    CHECK_EQ(s.desk->roles().holder(n), StreamRoles::Seat(0));
    CHECK(s.gate(session("A")) == kJoin);
}

void testATvThatStarts()
{
    SECTION("stream desk: a TV that starts a stream leaves its role to the next session");
    Server s;
    const Number n = s.start(session("tv"), 0, kApp, Kind::PlainHttp);
    CHECK(n != 0);
    CHECK_EQ(s.desk->roles().holder(n), StreamRoles::Seat(0));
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
    CHECK(s.desk->remove(n, Server::caller("A"), seat) == StreamRoles::Answer::Done);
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
    CHECK(s.desk->roles().allowPin(n, Server::caller("A"), s.seatOf(n, "C"), true) ==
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
    SECTION("stream desk: links are for whoever runs the stream, and end with its role");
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
    s.ms += 10 * kGrace;
    s.desk->refresh();
    CHECK(s.desk->runs(n));
    CHECK_EQ(s.desk->roles().holder(n), StreamRoles::Seat(0));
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
    testRemoved();
    testARemovedTv();
    testLevels();
    testASessionThatEnds();
    testAHostThatEnds();
    testLinks();
    testALinkLeadsToOneStream();
    testALinkOfAnEarlierRun();
    testALinksGuestKeepsTheStream();
    testWhoEndsALink();
    testThePinIsAskedAgain();
    testAHostOfOneApp();
}
