/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * Who runs a stream that has a PIN of its own (server/StreamRoles.h, issue
 * #68): the role, who receives it and when, what each caller may do, and the
 * levels that stay with the stream.
 */
#include "test_framework.h"
#include "server/JoinedLevels.h"
#include "server/MultiSessionPin.h"
#include "server/StreamPins.h"
#include "server/StreamRoles.h"

#include <QList>
#include <QStringList>

namespace {

/// A check of a table: the row it failed on.
#define CHECK_MSG(cond, row) mw_check((cond), row, __FILE__, __LINE__)

using Answer = StreamRoles::Answer;
using Kind = StreamRoles::Kind;
using Seat = StreamRoles::Seat;
using State = StreamRoles::State;

const QString kKey = QStringLiteral("host\nscreen-1");
const QString kViewer = QStringLiteral("viewer");
const QString kGamer = QStringLiteral("gamer");
const QString kDesktop = QStringLiteral("desktop");
const QString kFull = QStringLiteral("full");

StreamOwner session(const char* token)
{
    return StreamOwner::of(false, QString::fromLatin1(token));
}

StreamCaller asks(const char* token, bool booth = false)
{
    StreamCaller c;
    c.session = QString::fromLatin1(token);
    c.booth = booth;
    return c;
}

StreamCaller thisPc()
{
    StreamCaller c;
    c.thisPc = true;
    return c;
}

StreamCaller tv(const char* token)
{
    StreamCaller c = asks(token);
    c.plainHttp = true;
    return c;
}

/// A stream started by A, whose devices come in one after the other.
struct Bench
{
    qint64 ms = 5'000'000;
    int drawn = 0;
    MultiSessionPin ladder;
    StreamPins pins{ladder};
    StreamRoles roles{pins};
    StreamPins::Number stream = 0;
    Seat a = 0;
    QList<StreamRoles::Passage> told;

    explicit Bench(bool start = true)
    {
        pins.setClockForTesting([this]() { return ms; });
        pins.setDrawForTesting(
            [this]() { return QStringLiteral("%1").arg(++drawn, 6, 10, QLatin1Char('0')); });
        roles.onPassage([this](const StreamRoles::Passage& p) { told.append(p); });
        stream = pins.born(kKey);
        if (start) a = roles.started(stream, {session("a"), Kind::Session, kFull, "addr-a"});
    }

    Seat comes(const char* token, Kind kind = Kind::Session, const QString& level = kFull)
    {
        const StreamOwner who =
            kind == Kind::ThisPc ? StreamOwner::of(true, QString()) : session(token);
        return roles.entered(stream,
                             {who, kind, level, QStringLiteral("addr-") + QLatin1String(token)});
    }

    Seat plays(const char* token, Kind kind = Kind::Session, const QString& level = kFull)
    {
        const Seat seat = comes(token, kind, level);
        CHECK(roles.up(stream, seat));
        return seat;
    }

    /// Time goes by, the stream seen alive all along.
    void wait(qint64 forMs)
    {
        ms += forMs;
        CHECK(pins.sweep({kKey}).isEmpty());
    }

    void pastGrace() { wait(StreamPins::kGraceMs + 1); }
    quint64 generation() const { return pins.generation(stream); }
    Seat holder() { return roles.holder(stream); }
    bool on(const char* token) { return roles.seatOf(stream, session(token)) != 0; }
};

void testTheStarter()
{
    SECTION("stream roles: the one who starts a stream holds its role");
    Bench b;
    CHECK(b.a != 0);
    CHECK(b.holder() == b.a);
    CHECK_EQ(b.roles.passages(b.stream), quint64(0));
    CHECK_EQ(b.generation(), quint64(1));
    // Up again (quality, restart): the same place.
    CHECK(b.roles.started(b.stream, {session("a"), Kind::Session, kFull, {}}) == b.a);
    // A second start on that stream has to join.
    CHECK_EQ(b.roles.started(b.stream, {session("b"), Kind::Session, kFull, {}}), Seat(0));
    CHECK(!b.on("b"));
    CHECK(b.holder() == b.a);
    // One that has joined may start again, and holds nothing more for it.
    const Seat c = b.comes("c");
    CHECK(b.roles.started(b.stream, {session("c"), Kind::Session, kFull, {}}) == c);
    CHECK(b.roles.device(b.stream, c)->state == State::Up);
    CHECK(b.holder() == b.a);
    CHECK(b.told.isEmpty());

    // This PC holds the role of the stream it starts.
    Bench pc(false);
    const Seat here =
        pc.roles.started(pc.stream, {StreamOwner::of(true, {}), Kind::ThisPc, kFull, {}});
    CHECK(here != 0);
    CHECK(pc.holder() == here);
    CHECK(pc.roles.rights(pc.stream, thisPc()).remove);

    // Nobody can tell who that is, or its kind says something else.
    Bench none(false);
    CHECK_EQ(none.roles.started(none.stream, {StreamOwner{}, Kind::Session, kFull, {}}), Seat(0));
    CHECK_EQ(none.roles.started(none.stream, {session("x"), Kind::ThisPc, kFull, {}}), Seat(0));
    CHECK_EQ(none.roles.started(none.stream, {StreamOwner::of(true, {}), Kind::Session, kFull, {}}),
             Seat(0));
    CHECK_EQ(none.roles.started(0, {session("x"), Kind::Session, kFull, {}}), Seat(0));
    CHECK_EQ(none.comes("x"), Seat(0)); // no start yet, nothing to join
}

void testComingIn()
{
    SECTION("stream roles: a device has one place on a stream");
    Bench b;
    const Seat first = b.comes("b");
    CHECK(first != 0);
    CHECK(first != b.a);
    CHECK(b.comes("b") == first);
    CHECK(b.roles.seatOf(b.stream, session("b")) == first);
    CHECK_EQ(b.roles.seatOf(b.stream, StreamOwner{}), Seat(0));
    CHECK_EQ(b.roles.entered(b.stream, {StreamOwner{}, Kind::Session, kFull, {}}), Seat(0));
    // The same session as another kind of device: not that one's place.
    CHECK_EQ(b.comes("b", Kind::PlainHttp), Seat(0));
    CHECK_EQ(b.roles.started(b.stream, {session("b"), Kind::PlainHttp, kFull, {}}), Seat(0));
    CHECK_EQ(b.roles.devices(b.stream).size(), 2);

    // Left, then in again: another number, and the old one is nobody's.
    b.roles.left(b.stream, first);
    CHECK(!b.on("b"));
    const Seat second = b.comes("b");
    CHECK(second != first);
    CHECK(!b.roles.up(b.stream, first));
    CHECK(b.roles.allowPin(b.stream, asks("a"), first, true) == Answer::NoSeat);
    CHECK(b.roles.remove(b.stream, asks("a"), first) == Answer::NoSeat);
    CHECK(b.roles.setLevel(b.stream, asks("a"), first, kViewer, kFull) == Answer::NoSeat);
    CHECK(b.on("b"));
}

void testWhoReceivesIt()
{
    SECTION("stream roles: who receives the role, by how its holder goes");
    struct Case
    {
        const char* what;
        QStringList delegates; ///< b, c, d
        QStringList lost;
        const char* to; ///< empty: vacant
    };
    const QList<Case> cases{
        {"the first that came in", {}, {}, "b"},
        {"a delegate before it", {"c"}, {}, "c"},
        {"the first delegate that came in", {"d", "c"}, {}, "c"},
        {"a delegate that dropped is skipped", {"c", "d"}, {"c"}, "d"},
        {"no delegate left: the first that came in", {"c"}, {"c"}, "b"},
        {"the first one dropped", {}, {"b"}, "c"},
        {"everybody dropped", {"c"}, {"b", "c", "d"}, ""},
    };
    for (const Case& c : cases) {
        for (const bool dropped : {false, true}) {
            Bench b;
            for (const char* token : {"b", "c", "d"})
                b.plays(token);
            const auto seat = [&b](const QString& token) {
                return b.roles.seatOf(b.stream, session(token.toLatin1().constData()));
            };
            for (const QString& d : c.delegates)
                CHECK(b.roles.allowPin(b.stream, asks("a"), seat(d), true) == Answer::Done);
            for (const QString& l : c.lost)
                b.roles.lost(b.stream, seat(l));
            const quint64 generation = b.generation();
            if (dropped) {
                b.roles.lost(b.stream, b.a);
                b.wait(StreamPins::kGraceMs); // at the grace, not past it
                CHECK(b.holder() == b.a);
                CHECK_EQ(b.generation(), generation);
                CHECK(b.told.isEmpty());
                b.wait(1);
            } else {
                b.roles.left(b.stream, b.a);
            }
            const Seat to = *c.to ? seat(QString::fromLatin1(c.to)) : 0;
            CHECK_MSG(b.holder() == to, c.what);
            CHECK_EQ(b.told.size(), 1);
            CHECK(b.told.at(0).stream == b.stream);
            CHECK(b.told.at(0).from == b.a);
            CHECK(b.told.at(0).to == to);
            CHECK_EQ(b.roles.passages(b.stream), quint64(1));
            CHECK_EQ(b.generation(), generation + 1);
            CHECK(!b.on("a"));
            // The other delegates keep the PIN in sight.
            for (const QString& d : c.delegates)
                CHECK(b.roles.rights(b.stream, asks(d.toLatin1().constData())).readPin);
            // Decided once.
            b.pastGrace();
            b.roles.sweep();
            CHECK_EQ(b.told.size(), 1);
        }
    }
}

void testNeverReceivesIt()
{
    SECTION("stream roles: a TV on plain HTTP and this PC never receive the role");
    Bench b;
    const Seat screen = b.plays("tv", Kind::PlainHttp);
    const Seat here = b.plays("pc", Kind::ThisPc);
    CHECK(b.roles.allowPin(b.stream, asks("a"), screen, true) == Answer::Ineligible);
    CHECK(b.roles.allowPin(b.stream, asks("a"), here, true) == Answer::Ineligible);
    b.roles.left(b.stream, b.a);
    CHECK_EQ(b.holder(), Seat(0));
    CHECK_EQ(b.told.size(), 1);
    for (const StreamCaller& c : {tv("tv"), thisPc(), asks("a"), asks("tv")}) {
        const StreamRights r = b.roles.rights(b.stream, c);
        CHECK(!r.readPin && !r.newPin && !r.delegate && !r.remove && !r.lower && !r.giveLink);
        CHECK(!b.roles.readPin(b.stream, c));
    }
    // Vacant until a browser's stream is up, not when it is only let in.
    const Seat next = b.comes("b");
    CHECK_EQ(b.holder(), Seat(0));
    const quint64 generation = b.generation();
    CHECK(b.roles.up(b.stream, next));
    CHECK(b.holder() == next);
    CHECK_EQ(b.generation(), generation + 1);
    CHECK_EQ(b.told.size(), 2);
    CHECK(b.told.at(1).from == 0 && b.told.at(1).to == next);

    // A TV that starts a stream leaves its role vacant from the start.
    Bench t(false);
    CHECK(t.roles.started(t.stream, {session("tv"), Kind::PlainHttp, kFull, {}}) != 0);
    CHECK_EQ(t.holder(), Seat(0));
    CHECK(!t.roles.rights(t.stream, tv("tv")).readPin);
    t.plays("pc", Kind::ThisPc);
    CHECK_EQ(t.holder(), Seat(0));
    CHECK(t.told.isEmpty());
    CHECK_EQ(t.generation(), quint64(1));
    const Seat browser = t.plays("b");
    CHECK(t.holder() == browser);
}

void testAHolderAlone()
{
    // A guest of a link is not known here: the stream lives, and the holder is
    // the only device on it.
    SECTION("stream roles: a holder that leaves only guests of links keeps its place");
    for (const bool dropped : {false, true}) {
        Bench b;
        if (dropped)
            b.roles.lost(b.stream, b.a);
        else
            b.roles.stopped(b.stream, b.a);
        b.pastGrace();
        b.pastGrace();
        b.roles.sweep();
        CHECK(b.holder() == b.a);
        CHECK(b.told.isEmpty());
        CHECK_EQ(b.generation(), quint64(1));
        CHECK(b.roles.readPin(b.stream, asks("a")).has_value());
        CHECK_EQ(b.roles.mayComeBack(b.stream, session("a")), !dropped);
        CHECK(!b.roles.mayComeBack(b.stream, session("b")));
        CHECK(b.roles.started(b.stream, {session("a"), Kind::Session, kFull, {}}) == b.a);
        CHECK(b.roles.device(b.stream, b.a)->state == State::Up);
        CHECK(!b.roles.mayComeBack(b.stream, session("a")));
        CHECK_EQ(b.generation(), quint64(1));
    }

    SECTION("stream roles: one device, TV or seat of this PC, and its place is not kept");
    for (const Kind kind : {Kind::Session, Kind::PlainHttp, Kind::ThisPc}) {
        for (const State state : {State::Coming, State::Up, State::Lost}) {
            for (const bool dropped : {false, true}) {
                Bench b;
                const Seat other = b.comes("b", kind);
                if (state != State::Coming) CHECK(b.roles.up(b.stream, other));
                if (state == State::Lost) b.roles.lost(b.stream, other);
                if (dropped) {
                    b.roles.lost(b.stream, b.a);
                    b.pastGrace();
                } else {
                    b.roles.stopped(b.stream, b.a);
                }
                const bool receives = kind == Kind::Session && state == State::Up;
                CHECK(b.holder() == (receives ? other : Seat(0)));
                CHECK_EQ(b.told.size(), 1);
                CHECK_EQ(b.generation(), quint64(2));
                CHECK(!b.on("a"));
                CHECK(!b.roles.mayComeBack(b.stream, session("a")));
            }
        }
    }

    SECTION("stream roles: a device that comes in ends the place that was kept");
    for (const Kind kind : {Kind::Session, Kind::PlainHttp, Kind::ThisPc}) {
        for (const bool dropped : {false, true}) {
            Bench b;
            if (dropped)
                b.roles.lost(b.stream, b.a);
            else
                b.roles.stopped(b.stream, b.a);
            b.pastGrace();
            const Seat other = b.comes("b", kind);
            CHECK(other != 0);
            CHECK_EQ(b.holder(), Seat(0));
            CHECK(!b.on("a"));
            CHECK(!b.roles.readPin(b.stream, asks("a")));
            CHECK_EQ(b.roles.started(b.stream, {session("a"), Kind::Session, kFull, {}}), Seat(0));
            CHECK(b.roles.up(b.stream, other));
            CHECK(b.holder() == (kind == Kind::Session ? other : Seat(0)));
            CHECK_EQ(b.generation(), quint64(kind == Kind::Session ? 3 : 2));
        }
    }

    SECTION("stream roles: a holder that is back before a device comes in has the role");
    {
        Bench b;
        b.roles.stopped(b.stream, b.a);
        CHECK(b.roles.up(b.stream, b.a));
        b.plays("b");
        CHECK(b.holder() == b.a);
        CHECK(b.told.isEmpty());
        // Within its grace as well, the device being there already.
        b.roles.lost(b.stream, b.a);
        b.wait(StreamPins::kGraceMs);
        CHECK(b.roles.up(b.stream, b.a));
        CHECK(b.holder() == b.a);
    }

    SECTION("stream roles: the end of its session ends the place that was kept");
    for (const bool dropped : {false, true}) {
        Bench b;
        if (dropped)
            b.roles.lost(b.stream, b.a);
        else
            b.roles.stopped(b.stream, b.a);
        b.roles.left(b.stream, b.a);
        CHECK_EQ(b.holder(), Seat(0));
        CHECK_EQ(b.told.size(), 1);
        CHECK_EQ(b.generation(), quint64(2));
        CHECK(!b.on("a"));
    }

    SECTION("stream roles: one that joined and runs the stream keeps its place the same way");
    {
        Bench b;
        const Seat other = b.plays("b", Kind::Session, kGamer);
        b.roles.stopped(b.stream, b.a);
        CHECK(b.holder() == other);
        CHECK(b.roles.chooseLevel(b.stream, asks("b"), kViewer, kFull) == Answer::Done);
        const quint64 generation = b.generation();
        b.roles.stopped(b.stream, other);
        b.pastGrace();
        CHECK(b.holder() == other);
        CHECK(b.roles.device(b.stream, other)->state == State::Stopped);
        CHECK(b.roles.mayComeBack(b.stream, session("b")));
        CHECK(!b.roles.mayComeBack(b.stream, session("a")));
        // At its own level, not the one of the next devices.
        const QString level = b.roles.entryLevel(b.stream, session("b"), kFull);
        CHECK_EQ(level, kGamer);
        CHECK_EQ(b.roles.entryLevel(b.stream, session("b"), kDesktop), kViewer);
        CHECK_EQ(b.roles.entryLevel(b.stream, session("c"), kFull), kViewer);
        CHECK_EQ(b.comes("b", Kind::PlainHttp), Seat(0));
        CHECK(b.comes("b", Kind::Session, level) == other);
        CHECK(!b.roles.mayComeBack(b.stream, session("b")));
        CHECK_EQ(b.generation(), generation);
        // Let in again and never up: the role does not wait for it.
        const Seat third = b.plays("c", Kind::Session, kViewer);
        CHECK(b.holder() == other);
        b.pastGrace();
        CHECK(b.holder() == third);
    }

    // Stop is its last word only: a device that is not the holder just leaves.
    {
        Bench b;
        const Seat other = b.plays("b");
        b.roles.stopped(b.stream, other);
        CHECK(!b.on("b"));
        CHECK(b.told.isEmpty());
        CHECK(!b.roles.mayComeBack(b.stream, session("b")));
    }
}

void testDropAndBack()
{
    SECTION("stream roles: a holder that dropped comes back within the grace");
    Bench b;
    const Seat other = b.plays("b");
    const Seat friendly = b.plays("c");
    CHECK(b.roles.allowPin(b.stream, asks("a"), friendly, true) == Answer::Done);
    const quint64 generation = b.generation();
    b.roles.lost(b.stream, b.a);
    b.wait(StreamPins::kGraceMs / 2);
    // Meanwhile nobody else runs the stream, and a delegate sees the PIN.
    CHECK(b.roles.remove(b.stream, asks("b"), friendly) == Answer::NotAllowed);
    CHECK(b.roles.remove(b.stream, asks("c"), other) == Answer::NotAllowed);
    CHECK(b.roles.allowPin(b.stream, asks("c"), other, true) == Answer::NotAllowed);
    CHECK(b.roles.readPin(b.stream, asks("c")).has_value());
    // Lost again: counted from the first time.
    b.roles.lost(b.stream, b.a);
    b.wait(StreamPins::kGraceMs / 2);
    CHECK(b.roles.up(b.stream, b.a));
    b.pastGrace();
    CHECK(b.holder() == b.a);
    CHECK_EQ(b.generation(), generation);
    CHECK(b.told.isEmpty());

    // Past the grace it is too late, though no sweep ran.
    b.roles.lost(b.stream, b.a);
    b.pastGrace();
    CHECK(!b.roles.up(b.stream, b.a));
    CHECK_EQ(b.roles.started(b.stream, {session("a"), Kind::Session, kFull, {}}), Seat(0));
    CHECK(b.holder() == friendly);
    CHECK_EQ(b.told.size(), 1);
    CHECK_EQ(b.generation(), generation + 1);

    // It joins as any other, and the role stays where it is.
    const Seat again = b.plays("a");
    CHECK(again != b.a);
    CHECK(b.holder() == friendly);
    CHECK(!b.roles.rights(b.stream, asks("a")).readPin);
    CHECK(b.roles.allowPin(b.stream, asks("c"), again, true) == Answer::Done);
    CHECK(b.roles.readPin(b.stream, asks("a")).has_value());

    // Another device that drops keeps its place, and what it was let see.
    b.roles.lost(b.stream, again);
    b.pastGrace();
    CHECK(b.roles.seatOf(b.stream, session("a")) == again);
    CHECK(b.roles.readPin(b.stream, asks("a")).has_value());
    CHECK(b.roles.up(b.stream, again));
}

void testDelegates()
{
    SECTION("stream roles: letting a device see the PIN, and taking it back");
    Bench b;
    const Seat first = b.comes("b");
    // Its stream has to be up.
    CHECK(b.roles.allowPin(b.stream, asks("a"), first, true) == Answer::Ineligible);
    CHECK(b.roles.up(b.stream, first));
    quint64 generation = b.generation();
    CHECK(b.roles.allowPin(b.stream, asks("b"), first, true) == Answer::NotAllowed);
    CHECK(b.roles.allowPin(b.stream, asks("a"), b.a, true) == Answer::Ineligible);
    CHECK(b.roles.allowPin(b.stream, asks("a"), first, true) == Answer::Done);
    CHECK(b.roles.allowPin(b.stream, asks("a"), first, true) == Answer::Done);
    CHECK_EQ(b.generation(), generation);
    CHECK(b.roles.device(b.stream, first)->delegate);

    // It sees the PIN and draws it again, and nothing more.
    CHECK_EQ(*b.roles.readPin(b.stream, asks("b")), b.pins.pin(b.stream));
    CHECK(b.roles.newPin(b.stream, asks("b")));
    CHECK_EQ(b.generation(), ++generation);
    const Seat second = b.plays("c");
    CHECK(b.roles.allowPin(b.stream, asks("b"), second, true) == Answer::NotAllowed);
    CHECK(b.roles.remove(b.stream, asks("b"), second) == Answer::NotAllowed);
    CHECK(b.roles.setLevel(b.stream, asks("b"), second, kViewer, kFull) == Answer::NotAllowed);
    CHECK(b.roles.chooseLevel(b.stream, asks("b"), kViewer, kFull) == Answer::NotAllowed);
    CHECK(!b.roles.newPin(b.stream, asks("c")));

    // Taken back: it knew the PIN, which is drawn again.
    CHECK(b.roles.allowPin(b.stream, asks("a"), first, false) == Answer::Done);
    CHECK_EQ(b.generation(), ++generation);
    CHECK(!b.roles.readPin(b.stream, asks("b")));
    CHECK(b.roles.allowPin(b.stream, asks("a"), first, false) == Answer::Done);
    CHECK_EQ(b.generation(), generation);

    // The same when a delegate goes, not when another device does; in again,
    // it sees nothing.
    CHECK(b.roles.allowPin(b.stream, asks("a"), first, true) == Answer::Done);
    b.roles.left(b.stream, second);
    CHECK_EQ(b.generation(), generation);
    b.roles.left(b.stream, first);
    CHECK_EQ(b.generation(), ++generation);
    b.plays("b");
    CHECK(!b.roles.readPin(b.stream, asks("b")));
}

void testRemoving()
{
    SECTION("stream roles: a device removed is off the stream at once");
    Bench b;
    const Seat first = b.plays("b");
    const Seat screen = b.plays("tv", Kind::PlainHttp);
    const Seat here = b.plays("pc", Kind::ThisPc);
    quint64 generation = b.generation();
    CHECK(b.roles.remove(b.stream, asks("b"), screen) == Answer::NotAllowed);
    CHECK(b.roles.remove(b.stream, thisPc(), screen) == Answer::NotAllowed);
    CHECK(b.roles.remove(b.stream, asks("a"), b.a) == Answer::Ineligible);
    CHECK_EQ(b.generation(), generation);

    CHECK(b.roles.remove(b.stream, asks("a"), first) == Answer::Done);
    CHECK_EQ(b.generation(), ++generation);
    // No place to take back while its stream is being ended.
    CHECK_EQ(b.roles.seatOf(b.stream, session("b")), Seat(0));
    CHECK(!b.roles.up(b.stream, first));
    CHECK_EQ(b.roles.started(b.stream, {session("b"), Kind::Session, kFull, {}}), Seat(0));
    // Its end is told again when its seat goes: nothing more happens.
    b.roles.left(b.stream, first);
    CHECK_EQ(b.generation(), generation);
    // The new PIN keeps it out, and it alone.
    CHECK(!b.roles.sentAway(b.stream, session("b"), QStringLiteral("addr-b")));

    CHECK(b.roles.remove(b.stream, asks("a"), here) == Answer::Done);
    CHECK_EQ(b.generation(), ++generation);
    CHECK(b.comes("pc", Kind::ThisPc) != 0);

    // A TV types no PIN: kept out by its session and its address, whoever
    // holds the role, as long as the stream lasts.
    CHECK(b.roles.remove(b.stream, asks("a"), screen) == Answer::Done);
    b.plays("c");
    b.roles.left(b.stream, b.a);
    CHECK(b.roles.sentAway(b.stream, session("tv"), QStringLiteral("elsewhere")));
    CHECK(b.roles.sentAway(b.stream, session("tv-2"), QStringLiteral("addr-tv")));
    CHECK(!b.roles.sentAway(b.stream, session("tv-2"), QStringLiteral("elsewhere")));
    CHECK(!b.roles.sentAway(b.stream, StreamOwner{}, QString()));
    b.pins.end(kKey);
    CHECK(!b.roles.sentAway(b.pins.born(kKey), session("tv"), QStringLiteral("addr-tv")));
}

void testLevels()
{
    SECTION("stream roles: the levels stay with the stream, and only go down");
    CHECK_EQ(JoinedLevels::both(kFull, kGamer), kGamer);
    CHECK_EQ(JoinedLevels::both(kGamer, kFull), kGamer);
    CHECK_EQ(JoinedLevels::both(kGamer, kDesktop), kViewer);
    CHECK_EQ(JoinedLevels::both(kDesktop, kDesktop), kDesktop);
    CHECK_EQ(JoinedLevels::both(QStringLiteral("root"), kFull), kViewer);
    CHECK_EQ(JoinedLevels::both(QStringLiteral("root"), QString()), kViewer);

    Bench b;
    const auto next = [&b](const char* token, const QString& ceiling = kFull) {
        return b.roles.entryLevel(b.stream, session(token), ceiling);
    };
    CHECK_EQ(next("b"), kFull);
    CHECK_EQ(next("b", kGamer), kGamer);
    CHECK_EQ(next("b", QString()), kViewer);
    // The one who started the stream goes down and up again, within the limit.
    CHECK(b.roles.chooseLevel(b.stream, asks("a"), kFull, kGamer) == Answer::AboveLimit);
    CHECK(b.roles.chooseLevel(b.stream, asks("a"), QStringLiteral("root"), kFull) ==
          Answer::AboveLimit);
    CHECK(b.roles.chooseLevel(b.stream, asks("a"), kViewer, kFull) == Answer::Done);
    CHECK_EQ(next("b"), kViewer);
    CHECK(b.roles.chooseLevel(b.stream, asks("a"), kFull, kFull) == Answer::Done);
    const Seat first = b.plays("b", Kind::Session, kGamer);
    const Seat second = b.plays("c");
    CHECK(b.roles.setLevel(b.stream, asks("a"), b.a, kViewer, kFull) == Answer::Ineligible);
    CHECK(b.roles.setLevel(b.stream, asks("a"), second, kFull, kGamer) == Answer::AboveLimit);
    CHECK(b.roles.setLevel(b.stream, asks("a"), second, kViewer, kFull) == Answer::Done);
    CHECK(b.roles.setLevel(b.stream, asks("a"), second, kGamer, kFull) == Answer::Done);
    CHECK_EQ(b.roles.device(b.stream, second)->level, kGamer);
    CHECK(b.roles.setLevel(b.stream, asks("a"), second, kViewer, kFull) == Answer::Done);
    // A device lowered keeps it when it leaves and joins again.
    b.roles.left(b.stream, second);
    CHECK_EQ(next("c"), kViewer);
    CHECK_EQ(next("d"), kFull);
    const Seat back = b.plays("c", Kind::Session, next("c"));
    const Seat third = b.plays("d");
    // What it may be asked for, as the page is told.
    CHECK_EQ(b.roles.highestLevel(b.stream, kGamer), kGamer);
    CHECK_EQ(b.roles.highestLevelOf(b.stream, back, kFull), kFull);
    CHECK_EQ(b.roles.highestLevelOf(b.stream, Seat(1), kFull), kViewer);

    // The role moves: its new holder keeps its level, and gives no more.
    b.roles.left(b.stream, b.a);
    CHECK(b.holder() == first);
    CHECK_EQ(b.roles.device(b.stream, first)->level, kGamer);
    CHECK_EQ(next("e"), kGamer);
    CHECK_EQ(next("e", kDesktop), kViewer);
    CHECK_EQ(next("c"), kViewer);
    CHECK_EQ(b.roles.highestLevel(b.stream, kFull), kGamer);
    CHECK_EQ(b.roles.highestLevelOf(b.stream, back, kFull), kViewer);
    CHECK_EQ(b.roles.highestLevelOf(b.stream, third, kGamer), kGamer);
    CHECK(b.roles.chooseLevel(b.stream, asks("b"), kFull, kFull) == Answer::AboveLimit);
    CHECK(b.roles.chooseLevel(b.stream, asks("b"), kViewer, kFull) == Answer::Done);
    CHECK(b.roles.chooseLevel(b.stream, asks("b"), kGamer, kFull) == Answer::AboveLimit);
    CHECK_EQ(next("e"), kViewer);
    CHECK(b.roles.setLevel(b.stream, asks("b"), back, kGamer, kFull) == Answer::AboveLimit);
    CHECK(b.roles.setLevel(b.stream, asks("b"), third, kDesktop, kFull) == Answer::Done);
    CHECK(b.roles.setLevel(b.stream, asks("b"), third, kFull, kFull) == Answer::AboveLimit);
    // Vacant or not, what the last holder had is the most.
    b.roles.lost(b.stream, back);
    b.roles.lost(b.stream, third);
    b.roles.left(b.stream, first);
    CHECK_EQ(b.holder(), Seat(0));
    CHECK_EQ(next("e"), kViewer);
}

void testTheLowestHolder()
{
    SECTION("stream roles: a role that moves on gives no more than it did");
    Bench b;
    const Seat first = b.plays("b", Kind::Session, kGamer);
    const Seat second = b.plays("c");
    b.roles.left(b.stream, b.a);
    CHECK(b.holder() == first);
    b.roles.left(b.stream, first);
    CHECK(b.holder() == second);
    CHECK_EQ(b.roles.device(b.stream, second)->level, kFull);
    // Its own level is full, and what it gives is what the one before it gave.
    CHECK_EQ(b.roles.entryLevel(b.stream, session("d"), kFull), kGamer);
    CHECK_EQ(b.roles.entryLevel(b.stream, session("b"), kFull), kGamer);
    CHECK(b.roles.chooseLevel(b.stream, asks("c"), kFull, kFull) == Answer::AboveLimit);
    CHECK(b.roles.chooseLevel(b.stream, asks("c"), kGamer, kFull) == Answer::Done);
    b.plays("d", Kind::Session, kGamer);
    b.roles.left(b.stream, second);
    CHECK_EQ(b.roles.entryLevel(b.stream, session("c"), kFull), kGamer);
}

void testRights()
{
    SECTION("stream roles: what each caller may do");
    struct Row
    {
        const char* who;
        StreamCaller caller;
        StreamStanding standing;
        const char* may; ///< read, new, delegate, remove, lower, link, enter, stop
    };
    StreamCaller booth = asks("s", true);
    StreamCaller boothPc = thisPc();
    boothPc.booth = true;
    StreamCaller screen = tv("s");
    StreamCaller screenHere = screen;
    screenHere.thisPc = true;
    const QList<Row> rows{
        {"starter", asks("s"), {true, true, false, kFull}, "yyyyyy.."},
        {"starter in a booth", booth, {true, true, false, kFull}, "yyyyyy.."},
        {"holder, full", asks("s"), {true, false, false, kFull}, "yyyyyy.."},
        {"holder, gamer", asks("s"), {true, false, false, kGamer}, "yyyyy..."},
        {"holder, full, in a booth", booth, {true, false, false, kFull}, "yyyyy..."},
        {"delegate", asks("s"), {false, false, true, kFull}, "yy......"},
        {"another device", asks("s"), {false, false, false, kFull}, "........"},
        {"nobody", StreamCaller{}, {}, "........"},
        {"this PC", thisPc(), {}, "......yy"},
        {"this PC in a booth", boothPc, {}, "......yy"},
        {"this PC that started it", thisPc(), {true, true, false, kFull}, "yyyyyyyy"},
        {"a TV on plain HTTP", screen, {}, "......y."},
        {"a TV, whatever it holds", screen, {true, true, true, kFull}, "......y."},
        {"a TV on this PC", screenHere, {true, true, true, kFull}, "......y."},
    };
    for (const Row& row : rows) {
        const StreamRights r = StreamRights::of(row.caller, row.standing);
        QByteArray may;
        for (const bool one : {r.readPin, r.newPin, r.delegate, r.remove, r.lower, r.giveLink,
                               r.enterFree, r.stopAll})
            may += one ? 'y' : '.';
        CHECK_MSG(may == row.may, row.who);
    }

    // On the stream, whatever it may do there.
    {
        Bench b;
        b.comes("b");
        CHECK(b.roles.isOn(b.stream, asks("a")));
        CHECK(b.roles.isOn(b.stream, asks("b")));
        CHECK(!b.roles.isOn(b.stream, asks("c")));
        CHECK(!b.roles.isOn(b.stream, thisPc()));
        CHECK(!b.roles.isOn(b.stream, StreamCaller{}));
        CHECK(!b.roles.isOn(0, asks("a")));
        b.comes("pc", Kind::ThisPc);
        CHECK(b.roles.isOn(b.stream, thisPc()));
    }

    // Who a caller is: its session, or this PC, and nothing by default.
    CHECK(asks("s").is(session("s")));
    CHECK(!asks("s").is(session("t")));
    CHECK(!asks("s").is(StreamOwner::of(true, {})));
    CHECK(thisPc().is(StreamOwner::of(true, {})));
    CHECK(!StreamCaller{}.is(StreamOwner{}));
    CHECK(!thisPc().is(StreamOwner{}));

    // A stream this PC started is not run through the CLI's channel or the
    // tunnel, which are not "this PC".
    Bench b(false);
    b.roles.started(b.stream, {StreamOwner::of(true, {}), Kind::ThisPc, kFull, {}});
    CHECK(b.roles.readPin(b.stream, thisPc()).has_value());
    CHECK(!b.roles.readPin(b.stream, StreamCaller{}));
    CHECK(!b.roles.readPin(b.stream, asks("s")));
}

void testTheEnd()
{
    SECTION("stream roles: nothing outlives its stream");
    Bench b;
    const Seat other = b.plays("b");
    CHECK(b.roles.chooseLevel(b.stream, asks("a"), kViewer, kFull) == Answer::Done);
    b.pins.end(kKey);
    const auto next = b.pins.born(kKey);
    CHECK(next != b.stream);
    CHECK_EQ(b.holder(), Seat(0));
    CHECK(!b.roles.readPin(b.stream, asks("a")));
    CHECK(!b.roles.newPin(b.stream, asks("a")));
    CHECK(b.roles.remove(b.stream, asks("a"), other) == Answer::NotAllowed);
    CHECK_EQ(b.comes("c"), Seat(0));
    CHECK(b.roles.devices(b.stream).isEmpty());
    // The next one on that screen is somebody else's, with nothing kept.
    CHECK(b.roles.started(next, {session("b"), Kind::Session, kFull, {}}) != 0);
    CHECK(!b.roles.readPin(next, asks("a")));
    CHECK(b.roles.readPin(next, asks("b")).has_value());
    CHECK_EQ(b.roles.entryLevel(next, session("c"), kFull), kFull);
    CHECK(b.told.isEmpty());
}

void testToldInThePass()
{
    SECTION("stream roles: a passage is told once it is written");
    Bench b;
    const Seat other = b.plays("b");
    int calls = 0;
    b.roles.onPassage([&](const StreamRoles::Passage& p) {
        calls++;
        CHECK(b.holder() == p.to);
        CHECK(p.to == other);
        CHECK_EQ(b.roles.passages(p.stream), quint64(1));
        CHECK(b.roles.readPin(p.stream, asks("b")).has_value());
        // The seat that goes is said to be left, as its end does.
        b.roles.left(p.stream, p.from);
    });
    // Asked by a caller, not by a sweep: the answer is the new state's.
    b.roles.lost(b.stream, b.a);
    b.pastGrace();
    CHECK(!b.roles.readPin(b.stream, asks("a")));
    CHECK_EQ(calls, 1);

    // The stream ends while it is told: nothing is left, and nothing breaks.
    Bench e;
    e.plays("b");
    e.roles.onPassage([&e](const StreamRoles::Passage&) { e.pins.end(kKey); });
    e.roles.left(e.stream, e.a);
    CHECK_EQ(e.holder(), Seat(0));
    CHECK(e.roles.devices(e.stream).isEmpty());
}

} // namespace

void run_stream_roles_tests()
{
    testTheStarter();
    testComingIn();
    testWhoReceivesIt();
    testNeverReceivesIt();
    testAHolderAlone();
    testDropAndBack();
    testDelegates();
    testRemoving();
    testLevels();
    testTheLowestHolder();
    testRights();
    testTheEnd();
    testToldInThePass();
}
