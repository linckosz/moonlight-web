/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The stream join PIN when a stream starts (server/StartPin.h, issue #68):
 * a new stream asks for it, a fallback, a standby or a restart of the same
 * stream shortly after does not, and the tries are the join route's.
 */
#include "test_framework.h"
#include "common/Logger.h"
#include "common/Types.h"
#include "server/MultiSessionGate.h"
#include "server/MultiSessionPin.h"
#include "server/StartPin.h"
#include "server/StreamOwner.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

namespace {

using Action = MultiSessionGate::Action;

const QString kPin = QStringLiteral("4829");
const QString kWrong = QStringLiteral("1111");
const QString kHost = QStringLiteral("host-one");
const QString kOtherHost = QStringLiteral("host-two");

struct Clock
{
    qint64 ms = 1'000'000'000'000;
};

/// A StartPin on its own MultiSessionPin, both on one clock.
struct Fixture
{
    Clock clock;
    MultiSessionPin pins;
    StartPin start{pins};

    Fixture()
    {
        pins.setClockForTesting([this]() { return clock.ms / 1000; });
        start.setClockForTesting([this]() { return clock.ms; });
    }

    void advanceSecs(qint64 s) { clock.ms += s * 1000; }
};

StreamOwner session(const QString& token)
{
    return StreamOwner::of(false, token);
}

StartPin::Key key(const StreamOwner& owner, const QString& host = kHost, int appId = 7)
{
    return StartPin::Key{owner, host, appId};
}

/// A start of @p action for @p k, with @p pin in its body when not null.
StartPin::Ask ask(Action action, const StartPin::Key& k, const QJsonValue& pin = QJsonValue(),
                  const QString& address = QStringLiteral("10.0.0.1"))
{
    StartPin::Ask a;
    a.action = action;
    a.key = k;
    a.expected = kPin;
    a.addressKey = address;
    if (!pin.isNull()) a.body.insert(QStringLiteral("pin"), pin);
    return a;
}

QString errorOf(const std::optional<HttpResponse>& r)
{
    if (!r) return QString();
    return QJsonDocument::fromJson(r->body).object().value(QStringLiteral("error")).toString();
}

bool noStore(const std::optional<HttpResponse>& r)
{
    return r && r->headers.value(QStringLiteral("Cache-Control")) == QLatin1String("no-store");
}

void testNoPinInForce()
{
    SECTION("StartPin: no PIN in force, or a TV on plain HTTP: nothing asked");
    Fixture f;
    const StartPin::Key k = key(session(QStringLiteral("tok-a")));
    for (const Action a : {Action::Fresh, Action::Fallback, Action::Standby, Action::Reconnect}) {
        StartPin::Ask none = ask(a, k);
        none.expected.clear();
        CHECK(!f.start.check(none, {}));
        StartPin::Ask tv = ask(a, k);
        tv.lanHttp = true;
        CHECK(!f.start.check(tv, {}));
    }
    // Nothing tried, no pass left.
    CHECK_EQ(f.start.size(), 0);
    CHECK_EQ(f.pins.heldFor(StartPin::bucketKey(k.owner), QStringLiteral("10.0.0.1")), 0);
}

void testFresh()
{
    SECTION("StartPin: a new stream asks for the PIN");
    Fixture f;
    const StartPin::Key k = key(session(QStringLiteral("tok-a")));

    // Not typed yet: asked for, and nothing counted however often.
    for (int i = 0; i < 6; ++i) {
        const auto r = f.start.check(ask(Action::Fresh, k), {});
        CHECK_EQ(r ? r->statusCode : 0, 401);
        CHECK_EQ(errorOf(r), QStringLiteral("pin_required"));
        CHECK(noStore(r));
    }
    CHECK_EQ(f.pins.heldFor(StartPin::bucketKey(k.owner), QStringLiteral("10.0.0.1")), 0);

    const auto wrong = f.start.check(ask(Action::Fresh, k, kWrong), {});
    CHECK_EQ(wrong ? wrong->statusCode : 0, 401);
    CHECK_EQ(errorOf(wrong), QStringLiteral("pin_invalid"));
    CHECK(noStore(wrong));
    const QJsonObject body = QJsonDocument::fromJson(wrong->body).object();
    CHECK(body.contains(QStringLiteral("remaining")));
    CHECK(body.contains(QStringLiteral("lockout_seconds")));
    CHECK(!wrong->body.contains(kPin.toUtf8()));
    CHECK_EQ(f.start.size(), 0);

    CHECK(!f.start.check(ask(Action::Fresh, k, kPin), {}));
    CHECK_EQ(f.start.size(), 1);

    // A pass spares no new stream.
    CHECK_EQ(errorOf(f.start.check(ask(Action::Fresh, k), {})), QStringLiteral("pin_required"));
}

void testShape()
{
    SECTION("StartPin: a PIN is a JSON string of four ASCII digits");
    Fixture f;
    const QList<QJsonValue> shaped = {
        QJsonValue(4829),
        QJsonValue(QStringLiteral("4829 ")),
        QJsonValue(QStringLiteral(" 4829")),
        QJsonValue(QStringLiteral("482")),
        // Arabic-Indic four, eight, two, nine.
        QJsonValue(QString::fromUtf8("\xd9\xa4\xd9\xa8\xd9\xa2\xd9\xa9")),
        QJsonValue(QJsonValue::Null),
        QJsonValue(QJsonObject{{QStringLiteral("pin"), kPin}}),
    };
    int n = 0;
    for (const QJsonValue& v : shaped) {
        // Each its own session and address: the buckets stay out of it.
        ++n;
        const StartPin::Key k = key(session(QStringLiteral("shape-%1").arg(n)));
        StartPin::Ask a = ask(Action::Fresh, k, QJsonValue(), QStringLiteral("10.1.0.%1").arg(n));
        a.body.insert(QStringLiteral("pin"), v);
        CHECK_EQ(errorOf(f.start.check(a, {})), QStringLiteral("pin_invalid"));
    }
    CHECK_EQ(f.start.size(), 0);
}

void testPassUse()
{
    SECTION("StartPin: the same stream again goes on its pass, and only it");
    Fixture f;
    const StreamOwner a = session(QStringLiteral("tok-a"));
    const StartPin::Key k = key(a);
    CHECK(!f.start.check(ask(Action::Fresh, k, kPin), {}));

    for (const Action act : {Action::Fallback, Action::Standby, Action::Reconnect})
        CHECK(!f.start.check(ask(act, k), {}));

    // Another app, another host, another asker: no pass.
    CHECK_EQ(errorOf(f.start.check(ask(Action::Fallback, key(a, kHost, 8)), {})),
             QStringLiteral("pin_required"));
    CHECK_EQ(errorOf(f.start.check(ask(Action::Reconnect, key(a, kOtherHost)), {})),
             QStringLiteral("pin_required"));
    CHECK_EQ(
        errorOf(f.start.check(ask(Action::Standby, key(session(QStringLiteral("tok-b")))), {})),
        QStringLiteral("pin_required"));
    CHECK_EQ(
        errorOf(f.start.check(ask(Action::Fallback, key(StreamOwner::of(true, QString()))), {})),
        QStringLiteral("pin_required"));

    // A non-Fresh without a pass that types the PIN leaves one.
    const StartPin::Key other = key(a, kHost, 9);
    CHECK(!f.start.check(ask(Action::Fallback, other, kPin), {}));
    CHECK(!f.start.check(ask(Action::Standby, other), {}));

    // An asker nobody can tell apart never holds a pass.
    const StartPin::Key nobody = key(StreamOwner{});
    const int before = f.start.size();
    CHECK(!f.start.check(ask(Action::Fresh, nobody, kPin, QStringLiteral("10.2.0.1")), {}));
    CHECK_EQ(f.start.size(), before);
    CHECK_EQ(errorOf(f.start.check(ask(Action::Fallback, nobody), {})),
             QStringLiteral("pin_required"));
}

void testCheckedUpstream()
{
    SECTION("StartPin: a PIN typed before startHost, and the pass it leaves there");
    Fixture f;
    const StreamOwner a = session(QStringLiteral("tok-a"));
    const StartPin::Key card = key(a, kHost, 50);
    const StartPin::Key screen = key(a, kHost, 51);

    // Said whether the right PIN was typed: only then.
    bool typed = true;
    CHECK(f.start.check(ask(Action::Fresh, card), {}, &typed).has_value());
    CHECK(!typed);
    typed = true;
    CHECK(f.start.check(ask(Action::Fresh, card, kWrong), {}, &typed).has_value());
    CHECK(!typed);
    CHECK(!f.start.check(ask(Action::Fresh, card, kPin), {}, &typed));
    CHECK(typed);
    // Gone through on its pass, or with no PIN in force: nothing typed.
    CHECK(!f.start.check(ask(Action::Fallback, card), {}, &typed));
    CHECK(!typed);
    StartPin::Ask none = ask(Action::Fresh, card);
    none.expected.clear();
    typed = true;
    CHECK(!f.start.check(none, {}, &typed));
    CHECK(!typed);

    // The screen the card streams gets its pass from startHost.
    CHECK_EQ(errorOf(f.start.check(ask(Action::Fallback, screen), {})),
             QStringLiteral("pin_required"));
    f.start.grant(screen);
    CHECK(!f.start.check(ask(Action::Fallback, screen), {}));
    CHECK(!f.start.check(ask(Action::Standby, screen), {screen}));
    // Nobody's, or no host: no pass.
    const int before = f.start.size();
    f.start.grant(key(StreamOwner{}));
    f.start.grant(key(a, QString()));
    CHECK_EQ(f.start.size(), before);
}

void testPassLifetime()
{
    SECTION("StartPin: a pass lasts while its stream runs, and 120 s after at most");
    // A stream that ran ten minutes, its last sweep the moment it ended.
    {
        Fixture f;
        const StartPin::Key k = key(session(QStringLiteral("tok-a")));
        CHECK(!f.start.check(ask(Action::Fresh, k, kPin), {}));
        for (int i = 0; i < 20; ++i) {
            f.advanceSecs(30);
            f.start.sweep({k});
        }
        f.advanceSecs(100);
        CHECK(!f.start.check(ask(Action::Fallback, k), {}));
        CHECK(!f.start.check(ask(Action::Reconnect, k), {}));
        f.advanceSecs(21);
        CHECK_EQ(errorOf(f.start.check(ask(Action::Fallback, k), {})),
                 QStringLiteral("pin_required"));
        f.start.sweep({});
        CHECK_EQ(f.start.size(), 0);
    }
    // Swept every 30 s: one that ended just before a sweep is gone within
    // 120 s of its end, from 90 s on.
    {
        Fixture f;
        const StartPin::Key k = key(session(QStringLiteral("tok-a")));
        CHECK(!f.start.check(ask(Action::Fresh, k, kPin), {}));
        f.advanceSecs(30);
        f.start.sweep({k});
        f.advanceSecs(29); // ended here, the next sweep sees nothing
        f.advanceSecs(1);
        f.start.sweep({});
        f.advanceSecs(30);
        f.start.sweep({});
        f.advanceSecs(30);
        f.start.sweep({});
        // 120 s after the last sweep that saw it, 91 after its end.
        f.advanceSecs(30);
        CHECK_EQ(f.start.size(), 1);
        CHECK(!f.start.check(ask(Action::Fallback, k), {}));
        f.advanceSecs(1);
        CHECK_EQ(errorOf(f.start.check(ask(Action::Fallback, k), {})),
                 QStringLiteral("pin_required"));
        f.start.sweep({});
        CHECK_EQ(f.start.size(), 0);
    }
    // A pass whose start never ran: 120 s.
    {
        Fixture f;
        const StartPin::Key k = key(session(QStringLiteral("tok-a")));
        CHECK(!f.start.check(ask(Action::Fresh, k, kPin), {}));
        f.advanceSecs(120);
        CHECK(!f.start.check(ask(Action::Fallback, k), {}));
        f.advanceSecs(1);
        CHECK_EQ(errorOf(f.start.check(ask(Action::Fallback, k), {})),
                 QStringLiteral("pin_required"));
    }
    // Seen running when asked, with no sweep in between.
    {
        Fixture f;
        const StartPin::Key k = key(session(QStringLiteral("tok-a")));
        CHECK(!f.start.check(ask(Action::Fresh, k, kPin), {}));
        f.advanceSecs(600);
        CHECK(!f.start.check(ask(Action::Standby, k), {k}));
        f.advanceSecs(120);
        CHECK(!f.start.check(ask(Action::Fallback, k), {}));
        f.advanceSecs(1);
        CHECK_EQ(errorOf(f.start.check(ask(Action::Fallback, k), {})),
                 QStringLiteral("pin_required"));
    }
}

void testBucketsAndLock()
{
    SECTION("StartPin: the tries' buckets, and a running stream out of their reach");
    Fixture f;
    const StartPin::Key held = key(session(QStringLiteral("tok-held")));
    CHECK(!f.start.check(ask(Action::Fresh, held, kPin), {}));

    QStringList lines;
    Logger::instance()->setTap(
        [&lines](Logger::Level, const QString& line) { lines.append(line); });

    // Ten wrong tries from ten sessions and ten addresses shut every try.
    for (int i = 0; i < MultiSessionPin::kGlobalFailures; ++i) {
        const StartPin::Key k = key(session(QStringLiteral("guess-%1").arg(i)));
        CHECK_EQ(errorOf(f.start.check(
                     ask(Action::Fresh, k, kWrong, QStringLiteral("10.3.0.%1").arg(i)), {})),
                 QStringLiteral("pin_invalid"));
    }
    const StartPin::Key newcomer = key(session(QStringLiteral("tok-new")));
    const auto shut =
        f.start.check(ask(Action::Fresh, newcomer, kPin, QStringLiteral("10.4.0.1")), {});
    CHECK_EQ(shut ? shut->statusCode : 0, 429);
    CHECK_EQ(errorOf(shut), QStringLiteral("rate_limited"));
    CHECK(noStore(shut));
    // Shut, it says so before asking for a PIN.
    CHECK_EQ(errorOf(f.start.check(
                 ask(Action::Fresh, newcomer, QJsonValue(), QStringLiteral("10.4.0.1")), {})),
             QStringLiteral("rate_limited"));

    // The stream that runs falls back, restarts and switches on its pass.
    CHECK(!f.start.check(ask(Action::Fallback, held), {held}));
    CHECK(!f.start.check(ask(Action::Standby, held), {held}));
    CHECK(!f.start.check(ask(Action::Reconnect, held), {held}));

    Logger::instance()->setTap({});
    int shutLines = 0;
    for (const QString& line : lines) {
        if (line.contains(QLatin1String("too many wrong tries"))) ++shutLines;
        CHECK(!line.contains(kPin));
        CHECK(!line.contains(kWrong));
        CHECK(!line.contains(QLatin1String("tok-")));
        CHECK(!line.contains(QLatin1String("guess-")));
        CHECK(!line.contains(QLatin1String("10.3.0.")));
        CHECK(!line.contains(QLatin1String("10.4.0.")));
        CHECK(!line.contains(kHost));
    }
    CHECK_EQ(shutLines, 1);

    // A new PIN opens the tries for everybody and leaves the passes alone.
    const int passes = f.start.size();
    f.pins.resetEveryone();
    CHECK_EQ(f.start.size(), passes);
    CHECK(!f.start.check(ask(Action::Fresh, newcomer, kPin, QStringLiteral("10.4.0.1")), {}));

    // One session's own bucket: three wrong tries hold it, from any address.
    const StartPin::Key c = key(session(QStringLiteral("tok-c")));
    for (int i = 0; i < 3; ++i)
        CHECK_EQ(errorOf(f.start.check(
                     ask(Action::Fresh, c, kWrong, QStringLiteral("10.5.0.%1").arg(i)), {})),
                 QStringLiteral("pin_invalid"));
    CHECK_EQ(errorOf(f.start.check(ask(Action::Fresh, c, kPin, QStringLiteral("10.5.1.1")), {})),
             QStringLiteral("rate_limited"));
}

void testBucketKeys()
{
    SECTION("StartPin: a session, this machine and an unknown asker count apart");
    const QString machine = StartPin::bucketKey(StreamOwner::of(true, QString()));
    const QString unknown = StartPin::bucketKey(StreamOwner{});
    // A token that spells the other two is still a session's.
    const QString spelled = StartPin::bucketKey(session(QStringLiteral("this-machine")));
    const QString spelled2 = StartPin::bucketKey(session(QStringLiteral("unknown")));
    CHECK(machine != unknown);
    CHECK(spelled != machine);
    CHECK(spelled2 != unknown);
    CHECK(spelled.startsWith(QLatin1String("session:")));
    CHECK(!machine.startsWith(QLatin1String("session:")));
    CHECK(!unknown.startsWith(QLatin1String("session:")));
    // This machine wins over a cookie it carries (StreamOwner::of).
    CHECK_EQ(StartPin::bucketKey(StreamOwner::of(true, QStringLiteral("tok-a"))), machine);
}

void testForget()
{
    SECTION("StartPin: a session's end takes its passes, a new PIN the idle ones");
    Fixture f;
    const StreamOwner a = session(QStringLiteral("tok-a"));
    const StreamOwner b = session(QStringLiteral("tok-b"));
    CHECK(!f.start.check(ask(Action::Fresh, key(a), kPin, QStringLiteral("10.6.0.1")), {}));
    CHECK(
        !f.start.check(ask(Action::Fresh, key(a, kHost, 8), kPin, QStringLiteral("10.6.0.1")), {}));
    CHECK(!f.start.check(ask(Action::Fresh, key(b), kPin, QStringLiteral("10.6.0.2")), {}));
    CHECK_EQ(f.start.size(), 3);

    f.start.forget([](const StreamOwner& o) {
        return o.kind == StreamOwner::Kind::Session && o.token == QLatin1String("tok-a");
    });
    CHECK_EQ(f.start.size(), 1);
    CHECK_EQ(errorOf(f.start.check(ask(Action::Fallback, key(a)), {})),
             QStringLiteral("pin_required"));
    CHECK(!f.start.check(ask(Action::Fallback, key(b)), {}));

    f.start.forgetAll();
    CHECK_EQ(f.start.size(), 0);

    // A new PIN, or the PIN turned on again: the running streams keep theirs.
    CHECK(!f.start.check(ask(Action::Fresh, key(a), kPin, QStringLiteral("10.6.0.1")), {}));
    CHECK(!f.start.check(ask(Action::Fresh, key(b), kPin, QStringLiteral("10.6.0.2")), {}));
    f.start.dropNotLive({key(b)});
    CHECK_EQ(f.start.size(), 1);
    CHECK(!f.start.check(ask(Action::Fallback, key(b)), {}));
    CHECK_EQ(errorOf(f.start.check(ask(Action::Fallback, key(a)), {})),
             QStringLiteral("pin_required"));
}

void testBound()
{
    SECTION("StartPin: the table is bounded");
    Fixture f;
    const StreamOwner a = session(QStringLiteral("tok-a"));
    // One right try each, spread over time so the buckets stay out of it.
    for (int app = 1; app <= StartPin::kMaxPasses + 6; ++app) {
        f.clock.ms += 1;
        CHECK(!f.start.check(ask(Action::Fresh, key(a, kHost, app), kPin), {}));
    }
    CHECK_EQ(f.start.size(), StartPin::kMaxPasses);
    // The oldest went, the newest stayed.
    CHECK_EQ(errorOf(f.start.check(ask(Action::Fallback, key(a, kHost, 1)), {})),
             QStringLiteral("pin_required"));
    CHECK(!f.start.check(ask(Action::Fallback, key(a, kHost, StartPin::kMaxPasses + 6)), {}));
}

/// A Fresh start the page makes again on its own, with @p same as its
/// "same_stream".
StartPin::Ask sameStream(const StartPin::Key& k, const QJsonValue& same = QJsonValue(true),
                         const QJsonValue& pin = QJsonValue(),
                         const QString& address = QStringLiteral("10.0.0.1"))
{
    StartPin::Ask a = ask(Action::Fresh, k, pin, address);
    a.body.insert(QStringLiteral("same_stream"), same);
    return a;
}

void testSameStream()
{
    SECTION("StartPin: a start the page makes again on its own goes on its pass");
    Fixture f;
    QStringList lines;
    Logger::instance()->setTap(
        [&lines](Logger::Level, const QString& line) { lines.append(line); });

    const StreamOwner a = session(QStringLiteral("tok-a"));
    const StartPin::Key k = key(a);
    CHECK(!f.start.check(ask(Action::Fresh, k, kPin), {}));

    // With its pass: nothing asked, running or shortly after.
    CHECK(StartPin::asksSameStream(sameStream(k)));
    CHECK(!f.start.check(sameStream(k), {k}));
    f.advanceSecs(100);
    CHECK(!f.start.check(sameStream(k), {}));
    f.advanceSecs(121);
    CHECK_EQ(errorOf(f.start.check(sameStream(k), {})), QStringLiteral("pin_required"));
    CHECK(!f.start.check(ask(Action::Fresh, k, kPin), {}));

    // A JSON true only: anything else is a new stream, which the pass spares not.
    const QList<QJsonValue> notTrue = {
        QJsonValue(QStringLiteral("true")),
        QJsonValue(1),
        QJsonValue(QJsonValue::Null),
        QJsonValue(false),
        QJsonValue(QJsonObject{{QStringLiteral("same_stream"), true}}),
    };
    for (const QJsonValue& v : notTrue) {
        CHECK(!StartPin::asksSameStream(sameStream(k, v)));
        CHECK_EQ(errorOf(f.start.check(sameStream(k, v), {k})), QStringLiteral("pin_required"));
    }

    // Another app, another host, another asker: no pass, asked as a new stream.
    CHECK_EQ(errorOf(f.start.check(sameStream(key(a, kHost, 8)), {})),
             QStringLiteral("pin_required"));
    CHECK_EQ(errorOf(f.start.check(sameStream(key(a, kOtherHost)), {})),
             QStringLiteral("pin_required"));
    const StartPin::Key b = key(session(QStringLiteral("tok-b")));
    CHECK_EQ(errorOf(f.start.check(sameStream(b), {k})), QStringLiteral("pin_required"));
    // Asked, not tried: nothing counted.
    CHECK_EQ(f.pins.heldFor(StartPin::bucketKey(b.owner), QStringLiteral("10.0.0.1")), 0);
    // Typed there, it counts like any start: wrong, then right.
    CHECK_EQ(errorOf(f.start.check(sameStream(b, QJsonValue(true), kWrong), {})),
             QStringLiteral("pin_invalid"));
    CHECK(!f.start.check(sameStream(b, QJsonValue(true), kPin), {}));
    CHECK(!f.start.check(sameStream(b), {}));

    // Bringing this PC's session back asks as a new stream does, whatever
    // the body says: a pass spares it not.
    const StartPin::Ask back = StartPin::asNewStream(sameStream(k));
    CHECK(back.action == Action::Fresh);
    CHECK(!back.body.contains(QStringLiteral("same_stream")));
    CHECK(!StartPin::asksSameStream(back));
    CHECK_EQ(errorOf(f.start.check(back, {k})), QStringLiteral("pin_required"));
    StartPin::Ask fallbackBack = ask(Action::Fallback, k);
    fallbackBack.body.insert(QStringLiteral("transport_index"), 1);
    CHECK_EQ(errorOf(f.start.check(StartPin::asNewStream(fallbackBack), {k})),
             QStringLiteral("pin_required"));
    CHECK(!f.start.check(StartPin::asNewStream(sameStream(k, QJsonValue(true), kPin)), {k}));

    // The gate reads none of it: the start stays Fresh for it.
    using MultiSessionGate::startAction;
    CHECK(startAction(sameStream(k).body, false) == Action::Fresh);
    CHECK(startAction(QJsonObject{}, false) == Action::Fresh);
    CHECK(startAction(QJsonObject{{QStringLiteral("transport_index"), 1}}, false) ==
          Action::Fallback);
    CHECK(startAction(QJsonObject{{QStringLiteral("reconnect_of"), QStringLiteral("s1")}}, false) ==
          Action::Reconnect);
    CHECK(startAction(QJsonObject{}, true) == Action::Standby);

    Logger::instance()->setTap({});
    for (const QString& line : lines)
        CHECK(!line.contains(QLatin1String("same_stream")));
}

void testSameStreamUnderLock()
{
    SECTION("StartPin: with every try shut, a start again without a pass is shut too");
    Fixture f;
    const StartPin::Key held = key(session(QStringLiteral("tok-held")));
    CHECK(!f.start.check(ask(Action::Fresh, held, kPin), {}));
    for (int i = 0; i < MultiSessionPin::kGlobalFailures; ++i) {
        const StartPin::Key g = key(session(QStringLiteral("guess-%1").arg(i)));
        CHECK_EQ(errorOf(f.start.check(
                     ask(Action::Fresh, g, kWrong, QStringLiteral("10.7.0.%1").arg(i)), {})),
                 QStringLiteral("pin_invalid"));
    }
    const StartPin::Key newcomer = key(session(QStringLiteral("tok-new")));
    const auto shut =
        f.start.check(sameStream(newcomer, QJsonValue(true), kPin, QStringLiteral("10.8.0.1")), {});
    CHECK_EQ(shut ? shut->statusCode : 0, 429);
    CHECK(noStore(shut));
    // The stream that has its pass goes on.
    CHECK(!f.start.check(sameStream(held), {held}));
}

void testAskTyped()
{
    SECTION("StartPin: sharing asks the PIN typed each time, on a start's tries");
    Fixture f;
    const StreamOwner owner = session(QStringLiteral("tok-share"));
    const QString address = QStringLiteral("10.9.0.1");
    const QJsonObject none;
    const QJsonObject wrong{{QStringLiteral("pin"), kWrong}};
    const QJsonObject right{{QStringLiteral("pin"), kPin}};
    const QJsonObject number{{QStringLiteral("pin"), 4829}};

    // No PIN in force: nothing asked, nothing counted.
    CHECK(!f.start.askTyped(owner, QString(), none, address));

    // Not typed: asked for, and nothing counted however often.
    for (int i = 0; i < 6; ++i) {
        const auto r = f.start.askTyped(owner, kPin, none, address);
        CHECK_EQ(r ? r->statusCode : 0, 401);
        CHECK_EQ(errorOf(r), QStringLiteral("pin_required"));
        CHECK(noStore(r));
    }
    CHECK_EQ(f.pins.heldFor(StartPin::bucketKey(owner), address), 0);

    const auto bad = f.start.askTyped(owner, kPin, wrong, address);
    CHECK_EQ(bad ? bad->statusCode : 0, 401);
    CHECK_EQ(errorOf(bad), QStringLiteral("pin_invalid"));
    CHECK(noStore(bad));
    CHECK(!bad->body.contains(kPin.toUtf8()));
    CHECK_EQ(errorOf(f.start.askTyped(owner, kPin, number, address)),
             QStringLiteral("pin_invalid"));

    CHECK(!f.start.askTyped(owner, kPin, right, address));
    // The right PIN leaves no pass: the next request asks again.
    CHECK_EQ(f.start.size(), 0);
    CHECK_EQ(errorOf(f.start.askTyped(owner, kPin, none, address)), QStringLiteral("pin_required"));

    // A start's pass opens nothing here.
    const StartPin::Key k = key(owner);
    CHECK(!f.start.check(ask(Action::Fresh, k, kPin, address), {}));
    CHECK_EQ(f.start.size(), 1);
    CHECK_EQ(errorOf(f.start.askTyped(owner, kPin, none, address)), QStringLiteral("pin_required"));
}

void testAskTypedUnderLock()
{
    SECTION("StartPin: with every try shut, sharing is shut too, the right PIN included");
    Fixture f;
    for (int i = 0; i < MultiSessionPin::kGlobalFailures; ++i) {
        const StartPin::Key g = key(session(QStringLiteral("guess-%1").arg(i)));
        CHECK_EQ(errorOf(f.start.check(
                     ask(Action::Fresh, g, kWrong, QStringLiteral("10.7.0.%1").arg(i)), {})),
                 QStringLiteral("pin_invalid"));
    }
    const auto shut =
        f.start.askTyped(session(QStringLiteral("tok-share")), kPin,
                         QJsonObject{{QStringLiteral("pin"), kPin}}, QStringLiteral("10.8.0.2"));
    CHECK_EQ(shut ? shut->statusCode : 0, 429);
    CHECK_EQ(errorOf(shut), QStringLiteral("rate_limited"));
    CHECK(noStore(shut));
}

void testTypedForLive()
{
    SECTION("StartPin: who typed the PIN to start a stream that runs shares it without typing");
    Fixture f;
    const StreamOwner owner = session(QStringLiteral("tok-in"));
    const StartPin::Key k = key(owner);
    CHECK(!f.start.check(ask(Action::Fresh, k, kPin), {}));
    const QList<StartPin::Key> live{k};

    CHECK(f.start.typedForLive(owner, kHost, kPin, live));
    // Only that host, that caller, while it runs, under that PIN.
    CHECK(!f.start.typedForLive(owner, kOtherHost, kPin, live));
    CHECK(!f.start.typedForLive(owner, QString(), kPin, live));
    CHECK(!f.start.typedForLive(session(QStringLiteral("tok-other")), kHost, kPin, live));
    CHECK(!f.start.typedForLive(StreamOwner{}, kHost, kPin, live));
    CHECK(!f.start.typedForLive(owner, kHost, kPin, {}));
    CHECK(!f.start.typedForLive(owner, kHost, kWrong, live));
    CHECK(!f.start.typedForLive(owner, kHost, QString(), live));

    // The stream ended: no grace, though the pass stays for a restart.
    f.advanceSecs(1);
    CHECK(!f.start.typedForLive(owner, kHost, kPin, {}));
    CHECK(f.start.size() == 1);
}

void testTypedForLiveNeedsTyping()
{
    SECTION("StartPin: a stream started with nothing typed shares only with the PIN");
    Fixture f;
    const StreamOwner owner = session(QStringLiteral("tok-off"));
    const StartPin::Key k = key(owner);

    // Started while no PIN was in force: no pass.
    StartPin::Ask off = ask(Action::Fresh, k);
    off.expected.clear();
    CHECK(!f.start.check(off, {}));
    CHECK(!f.start.typedForLive(owner, kHost, kPin, {k}));

    // Started by a TV on plain HTTP: no pass.
    StartPin::Ask tv = ask(Action::Fresh, k);
    tv.lanHttp = true;
    CHECK(!f.start.check(tv, {}));
    CHECK(!f.start.typedForLive(owner, kHost, kPin, {k}));

    // A pass left with nothing typed (Checked::Typed upstream) is no proof.
    f.start.grant(k);
    CHECK_EQ(f.start.size(), 1);
    CHECK(!f.start.typedForLive(owner, kHost, kPin, {k}));

    // This PC without a pass is asked as anyone.
    const StreamOwner pc = StreamOwner::of(true, QString());
    CHECK(!f.start.typedForLive(pc, kHost, kPin, {key(pc)}));
}

void testTypedForLiveNewEpoch()
{
    SECTION("StartPin: the PIN back in force or changed asks everyone sharing again");
    Fixture f;
    const StreamOwner owner = session(QStringLiteral("tok-epoch"));
    const StartPin::Key k = key(owner);
    const QList<StartPin::Key> live{k};
    CHECK(!f.start.check(ask(Action::Fresh, k, kPin), {}));
    CHECK(f.start.typedForLive(owner, kHost, kPin, live));

    // Off then on with the same code, or every try reset: asked again.
    f.start.newEpoch();
    CHECK(!f.start.typedForLive(owner, kHost, kPin, live));
    // The stream goes on its pass all the same.
    CHECK(!f.start.check(ask(Action::Reconnect, k), live));
    CHECK(!f.start.typedForLive(owner, kHost, kPin, live));

    // Typed again for a new start of it: shares again.
    CHECK(!f.start.check(ask(Action::Fresh, k, kPin), live));
    CHECK(f.start.typedForLive(owner, kHost, kPin, live));

    // A new code: the mark no longer matches.
    CHECK(!f.start.typedForLive(owner, kHost, QStringLiteral("5930"), live));
}

void testTypedForLiveThisMachine()
{
    SECTION("StartPin: this PC that typed the PIN to start shares its stream without typing");
    Fixture f;
    const StreamOwner pc = StreamOwner::of(true, QString());
    const StartPin::Key k = key(pc);
    CHECK(!f.start.check(ask(Action::Fresh, k, kPin), {}));
    CHECK(f.start.typedForLive(pc, kHost, kPin, {k}));
    CHECK(!f.start.typedForLive(session(QStringLiteral("tok-x")), kHost, kPin, {k}));
}

/// A request with the administrator's privilege outside a booth, over a socket.
HttpRequest adminRequest()
{
    HttpRequest req;
    req.isLocal = true;
    req.clientAddress = QStringLiteral("192.168.1.34");
    return req;
}

void testWaivedFor()
{
    SECTION("StartPin: the administrator's session types no PIN, and no one else");
    const StreamOwner admin = session(QStringLiteral("tok-admin"));
    // The administrator, by an authenticated session.
    CHECK(StartPin::waivedFor(adminRequest(), admin, false));
    // A paired device that is not the administrator.
    HttpRequest notAdmin = adminRequest();
    notAdmin.isLocal = false;
    CHECK(!StartPin::waivedFor(notAdmin, admin, false));
    // A booth, with or without sharing.
    for (const bool share : {false, true}) {
        HttpRequest booth = adminRequest();
        booth.adminLocked = true;
        booth.boothShare = share;
        CHECK(!StartPin::waivedFor(booth, admin, false));
    }
    // The command line, over the local channel.
    HttpRequest cli = adminRequest();
    cli.localChannel = true;
    CHECK(!StartPin::waivedFor(cli, admin, false));
    // A TV on plain HTTP.
    HttpRequest tv = adminRequest();
    tv.lanHttp = true;
    CHECK(!StartPin::waivedFor(tv, admin, false));
    // This machine with no session, and an unknown asker.
    CHECK(!StartPin::waivedFor(adminRequest(), StreamOwner::of(true, QString()), false));
    CHECK(!StartPin::waivedFor(adminRequest(), StreamOwner::of(true, QStringLiteral("tok-x")),
                               false));
    CHECK(!StartPin::waivedFor(adminRequest(), StreamOwner::of(false, QString()), false));
    // An ephemeral session, a guest's included.
    CHECK(!StartPin::waivedFor(adminRequest(), admin, true));

    // As a start asks it: no test of an ephemeral session, nobody goes
    // without the PIN; with one, the administrator's lasting session only.
    Fixture f;
    CHECK(!f.start.waives(adminRequest(), admin));
    f.start.setEphemeralTest([](const QString& token) { return token == "tok-brief"; });
    CHECK(f.start.waives(adminRequest(), admin));
    CHECK(!f.start.waives(adminRequest(), session(QStringLiteral("tok-brief"))));
}

void testWaivedStart()
{
    SECTION("StartPin: the administrator starts without the PIN, held by a lock-out as anyone");
    Fixture f;
    const StartPin::Key admin = key(session(QStringLiteral("tok-admin")));
    StartPin::Ask a = ask(Action::Fresh, admin);
    a.waived = true;
    bool typed = true;
    CHECK(!f.start.check(a, {}, &typed));
    // Nothing typed, no pass left.
    CHECK(!typed);
    CHECK_EQ(f.start.size(), 0);
    // A wrong PIN in the body counts nothing: it is not read.
    a.body.insert(QStringLiteral("pin"), kWrong);
    for (int i = 0; i < 5; ++i)
        CHECK(!f.start.check(a, {}));
    a.body.remove(QStringLiteral("pin"));

    // A session that is not the administrator's is still asked.
    const StartPin::Key phone = key(session(QStringLiteral("tok-phone")));
    CHECK_EQ(errorOf(f.start.check(ask(Action::Fresh, phone), {})), QStringLiteral("pin_required"));
    for (int i = 0; i < 3; ++i)
        CHECK_EQ(errorOf(f.start.check(ask(Action::Fresh, phone, kWrong), {})),
                 QStringLiteral("pin_invalid"));
    CHECK_EQ(errorOf(f.start.check(ask(Action::Fresh, phone, kPin), {})),
             QStringLiteral("rate_limited"));

    // Every try shut: the administrator is held too.
    for (int i = 0; i < MultiSessionPin::kGlobalFailures; ++i) {
        const StartPin::Key k = key(session(QStringLiteral("guess-%1").arg(i)));
        f.start.check(ask(Action::Fresh, k, kWrong, QStringLiteral("10.3.0.%1").arg(i)), {});
    }
    const auto held = f.start.check(a, {});
    CHECK_EQ(held ? held->statusCode : 0, 429);
    CHECK_EQ(errorOf(held), QStringLiteral("rate_limited"));
}

} // namespace

void run_start_pin_tests()
{
    testWaivedFor();
    testWaivedStart();
    testNoPinInForce();
    testFresh();
    testShape();
    testPassUse();
    testCheckedUpstream();
    testPassLifetime();
    testBucketsAndLock();
    testBucketKeys();
    testForget();
    testBound();
    testSameStream();
    testSameStreamUnderLock();
    testAskTyped();
    testAskTypedUnderLock();
    testTypedForLive();
    testTypedForLiveNeedsTyping();
    testTypedForLiveNewEpoch();
    testTypedForLiveThisMachine();
}
