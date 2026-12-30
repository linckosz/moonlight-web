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
    /// The owner that came in first, 0 without one.
    Seat holder()
    {
        const QList<Seat> all = roles.owners(stream);
        return all.isEmpty() ? 0 : all.first();
    }
    bool owns(const char* token) { return !roles.ownersOf(stream, asks(token)).isEmpty(); }
    bool on(const char* token) { return roles.seatOf(stream, session(token)) != 0; }
};

void testTheStarter()
{
    SECTION("stream roles: the one who starts a stream owns it");
    Bench b;
    CHECK(b.a != 0);
    CHECK(b.holder() == b.a);
    CHECK(b.roles.starter(b.stream) == b.a);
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
    CHECK(b.roles.nameOwner(b.stream, asks("a"), first, true) == Answer::NoSeat);
    CHECK(b.roles.remove(b.stream, asks("a"), first) == Answer::NoSeat);
    CHECK(b.roles.setLevel(b.stream, asks("a"), first, kViewer, kFull) == Answer::NoSeat);
    CHECK(b.on("b"));
}

void testWhoReceivesIt()
{
    SECTION("stream roles: who the owner is once none is left");
    struct Case
    {
        const char* what;
        QStringList takenBack; ///< b, c, d: owners for a while
        QStringList lost;
        const char* to; ///< empty: nobody
    };
    const QList<Case> cases{
        {"the first that came in", {}, {}, "b"},
        {"one it was taken back from comes last", {"b"}, {}, "c"},
        {"the first of those, with no other", {"d", "c", "b"}, {}, "b"},
        {"the first one dropped", {}, {"b"}, "c"},
        {"the only other one dropped", {"b", "c"}, {"d"}, "b"},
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
            for (const QString& d : c.takenBack)
                for (const bool owner : {true, false})
                    CHECK(b.roles.nameOwner(b.stream, asks("a"), seat(d), owner) == Answer::Done);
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
            CHECK(b.told.at(0).owners == QList<Seat>{b.a});
            CHECK(b.told.at(0).off == QList<Seat>{b.a});
            CHECK(b.told.at(0).to == to);
            CHECK_EQ(b.generation(), generation + 1);
            CHECK(!b.on("a"));
            CHECK_EQ(b.roles.starter(b.stream), Seat(0));
            // Decided once.
            b.pastGrace();
            b.roles.sweep();
            CHECK_EQ(b.told.size(), 1);
        }
    }
}

void testNeverReceivesIt()
{
    SECTION("stream roles: a TV on plain HTTP and this PC that joined own no stream");
    Bench b;
    const Seat screen = b.plays("tv", Kind::PlainHttp);
    const Seat here = b.plays("pc", Kind::ThisPc);
    CHECK(b.roles.nameOwner(b.stream, asks("a"), screen, true) == Answer::Ineligible);
    CHECK(b.roles.nameOwner(b.stream, asks("a"), here, true) == Answer::Ineligible);
    b.roles.left(b.stream, b.a);
    CHECK_EQ(b.holder(), Seat(0));
    CHECK_EQ(b.told.size(), 1);
    for (const StreamCaller& c : {tv("tv"), thisPc(), asks("a"), asks("tv")}) {
        const StreamRights r = b.roles.rights(b.stream, c);
        CHECK(!r.readPin && !r.newPin && !r.nameOwner && !r.remove && !r.lower && !r.giveLink);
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
    CHECK(b.told.at(1).owners.isEmpty() && b.told.at(1).off.isEmpty() && b.told.at(1).to == next);

    // A stream a TV starts has no owner from the start.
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
    CHECK_EQ(t.roles.starter(t.stream), Seat(0));
}

void testATvThatStartedDrops()
{
    SECTION("stream roles: a TV that started a stream another device owns has the grace");
    Bench t(false);
    const Seat screen = t.roles.started(t.stream, {session("tv"), Kind::PlainHttp, kFull, {}});
    // With no owner the stream is its own, however long it is away.
    t.plays("pc", Kind::ThisPc);
    t.roles.lost(t.stream, screen);
    t.pastGrace();
    CHECK(t.on("tv"));
    CHECK(!t.roles.joinsAfresh(t.stream, session("tv")));
    CHECK(t.roles.up(t.stream, screen));

    const Seat browser = t.plays("b");
    CHECK(t.holder() == browser);
    const quint64 generation = t.generation();
    CHECK(!t.roles.joinsAfresh(t.stream, session("tv"))); // its stream runs
    // It shows as the one who started them, and was given no level yet.
    CHECK(t.roles.device(t.stream, screen)->starter);
    CHECK(t.roles.levelGiven(t.stream, session("tv")).isEmpty());
    CHECK(t.roles.chooseLevel(t.stream, asks("b"), kGamer, kFull) == Answer::Done);
    CHECK_EQ(t.roles.entryLevel(t.stream, session("tv"), kFull), kFull);
    t.roles.lost(t.stream, screen);
    CHECK(t.roles.joinsAfresh(t.stream, session("tv")));
    // It comes in at the level of any next device.
    CHECK_EQ(t.roles.entryLevel(t.stream, session("tv"), kFull), kGamer);
    CHECK(!t.roles.joinsAfresh(t.stream, session("b")));
    t.wait(StreamPins::kGraceMs / 2);
    CHECK(t.roles.up(t.stream, screen)); // back in time
    t.roles.lost(t.stream, screen);
    t.told.clear();
    t.pastGrace();
    CHECK(!t.on("tv"));
    CHECK_EQ(t.roles.entryLevel(t.stream, session("tv"), kFull), kGamer);
    CHECK(!t.roles.up(t.stream, screen));
    CHECK_EQ(t.told.size(), 1);
    CHECK(t.told.at(0).off == QList<Seat>{screen});
    CHECK(t.told.at(0).owners.isEmpty() && t.told.at(0).to == 0);
    // It never knew the PIN, which stays, and so does the owner.
    CHECK_EQ(t.generation(), generation);
    CHECK(t.holder() == browser);
}

void testAHolderAlone()
{
    // A guest of a link is not known here: the stream lives, and the holder is
    // the only device on it.
    SECTION("stream roles: an owner that leaves only guests of links keeps its place");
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
        CHECK(b.roles.starter(b.stream) == b.a);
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

    SECTION("stream roles: an owner that is back before a device comes in is one still");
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
    SECTION("stream roles: an owner that dropped comes back within the grace");
    Bench b;
    const Seat other = b.plays("b");
    b.plays("c");
    const quint64 generation = b.generation();
    b.roles.lost(b.stream, b.a);
    b.wait(StreamPins::kGraceMs / 2);
    // Meanwhile nobody else runs the stream.
    CHECK(b.roles.remove(b.stream, asks("c"), other) == Answer::NotAllowed);
    CHECK(b.roles.nameOwner(b.stream, asks("c"), other, true) == Answer::NotAllowed);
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
    CHECK(b.holder() == other);
    CHECK_EQ(b.told.size(), 1);
    CHECK_EQ(b.generation(), generation + 1);

    // It joins as any other: an owner again when one makes it so, and never
    // again the one who started the stream.
    const Seat again = b.plays("a");
    CHECK(again != b.a);
    CHECK(b.holder() == other);
    CHECK(!b.owns("a"));
    CHECK(b.roles.nameOwner(b.stream, asks("b"), again, true) == Answer::Done);
    CHECK(b.roles.readPin(b.stream, asks("a")).has_value());
    CHECK_EQ(b.roles.starter(b.stream), Seat(0));

    // Another device that drops keeps its place.
    const Seat third = b.roles.seatOf(b.stream, session("c"));
    b.roles.lost(b.stream, third);
    b.pastGrace();
    CHECK(b.roles.seatOf(b.stream, session("c")) == third);
    CHECK(b.roles.up(b.stream, third));
}

void testSeveralOwners()
{
    SECTION("stream roles: an owner makes others, its equals");
    Bench b;
    const Seat first = b.comes("b");
    // Its stream has to be up, or have been.
    CHECK(b.roles.nameOwner(b.stream, asks("a"), first, true) == Answer::Ineligible);
    CHECK(b.roles.up(b.stream, first));
    quint64 generation = b.generation();
    CHECK(b.roles.nameOwner(b.stream, asks("b"), first, true) == Answer::NotAllowed);
    CHECK(b.roles.nameOwner(b.stream, asks("a"), first, true) == Answer::Done);
    CHECK(b.roles.nameOwner(b.stream, asks("a"), first, true) == Answer::Done);
    CHECK_EQ(b.generation(), generation);
    CHECK(b.roles.device(b.stream, first)->owner);
    CHECK(b.roles.owners(b.stream) == (QList<Seat>{b.a, first}));

    CHECK_EQ(*b.roles.readPin(b.stream, asks("b")), b.pins.pin(b.stream));
    CHECK(b.roles.newPin(b.stream, asks("b")));
    CHECK_EQ(b.generation(), ++generation);
    const Seat second = b.plays("c");
    CHECK(b.roles.setLevel(b.stream, asks("b"), second, kViewer, kFull) == Answer::Done);
    CHECK(b.roles.setLevel(b.stream, asks("b"), second, kFull, kFull) == Answer::Done);
    CHECK(b.roles.nameOwner(b.stream, asks("b"), second, true) == Answer::Done);
    CHECK(!b.roles.newPin(b.stream, asks("d")));

    // Taken back: it knew the PIN, which is drawn again.
    CHECK(b.roles.nameOwner(b.stream, asks("c"), first, false) == Answer::Done);
    CHECK_EQ(b.generation(), ++generation);
    CHECK(!b.owns("b"));
    CHECK(b.on("b"));
    CHECK(b.roles.nameOwner(b.stream, asks("c"), first, false) == Answer::Done);
    CHECK_EQ(b.generation(), generation);
    CHECK(b.told.isEmpty());

    // The same when an owner goes, not when another device does; in again, it
    // is one no more. The others go on, with nobody taking its place.
    b.roles.left(b.stream, first);
    CHECK_EQ(b.generation(), generation);
    CHECK(b.told.isEmpty());
    b.roles.stopped(b.stream, second);
    CHECK_EQ(b.generation(), ++generation);
    CHECK(b.roles.owners(b.stream) == QList<Seat>{b.a});
    CHECK_EQ(b.told.size(), 1);
    CHECK(b.told.at(0).owners == QList<Seat>{second});
    CHECK_EQ(b.told.at(0).to, Seat(0));
    b.plays("c");
    CHECK(!b.owns("c"));

    SECTION("stream roles: the one who started the stream is an owner as the others");
    {
        Bench s;
        const Seat other = s.plays("b");
        CHECK(s.roles.nameOwner(s.stream, asks("a"), other, true) == Answer::Done);
        const quint64 before = s.generation();
        CHECK(s.roles.nameOwner(s.stream, asks("b"), s.a, false) == Answer::Done);
        CHECK_EQ(s.generation(), before + 1);
        CHECK(!s.owns("a"));
        CHECK(!s.roles.readPin(s.stream, asks("a")));
        // Still on it, as the one who started it: its streams go on.
        CHECK(s.roles.starter(s.stream) == s.a);
        s.roles.lost(s.stream, s.a);
        s.wait(StreamPins::kGraceMs);
        CHECK(s.roles.started(s.stream, {session("a"), Kind::Session, kFull, {}}) == s.a);
        CHECK(!s.owns("a"));
        // Made an owner again, by an owner.
        CHECK(s.roles.nameOwner(s.stream, asks("b"), s.a, true) == Answer::Done);
        CHECK(s.roles.rights(s.stream, asks("a")).giveLink);
        CHECK(s.roles.nameOwner(s.stream, asks("b"), s.a, false) == Answer::Done);
        // Longer than the grace: off, though it was no owner, and for good. It
        // knew no PIN.
        const quint64 known = s.generation();
        s.roles.lost(s.stream, s.a);
        s.pastGrace();
        CHECK_EQ(s.roles.started(s.stream, {session("a"), Kind::Session, kFull, {}}), Seat(0));
        CHECK(!s.on("a"));
        CHECK_EQ(s.roles.starter(s.stream), Seat(0));
        CHECK_EQ(s.generation(), known);
        CHECK_EQ(s.told.size(), 1);
        CHECK(s.told.at(0).owners.isEmpty());
        CHECK(s.told.at(0).off == QList<Seat>{s.a});
        const Seat again = s.plays("a");
        CHECK(s.roles.nameOwner(s.stream, asks("b"), again, true) == Answer::Done);
        CHECK_EQ(s.roles.starter(s.stream), Seat(0));
    }

    SECTION("stream roles: one owner always stays, whose stream is up");
    {
        Bench s;
        const Seat other = s.plays("b");
        CHECK(s.roles.nameOwner(s.stream, asks("a"), s.a, false) == Answer::LastOwner);
        CHECK(s.roles.nameOwner(s.stream, asks("a"), other, true) == Answer::Done);
        const quint64 before = s.generation();
        // Another than the one it is taken from: the caller's own has to run.
        s.roles.lost(s.stream, other);
        CHECK(s.roles.nameOwner(s.stream, asks("b"), s.a, false) == Answer::LastOwner);
        CHECK(s.roles.remove(s.stream, asks("b"), s.a) == Answer::LastOwner);
        CHECK(s.roles.nameOwner(s.stream, asks("a"), s.a, false) == Answer::LastOwner);
        CHECK_EQ(s.generation(), before);
        // One whose stream dropped may be taken off the list.
        CHECK(s.roles.nameOwner(s.stream, asks("a"), other, false) == Answer::Done);
        CHECK(s.roles.up(s.stream, other));
        CHECK(s.roles.nameOwner(s.stream, asks("a"), other, true) == Answer::Done);
        // Each asks for the other: the first one is heard.
        CHECK(s.roles.nameOwner(s.stream, asks("b"), s.a, false) == Answer::Done);
        CHECK(s.roles.nameOwner(s.stream, asks("a"), other, false) == Answer::NotAllowed);
        CHECK(s.roles.owners(s.stream) == QList<Seat>{other});
        // Its own right, given up while another has it.
        CHECK(s.roles.nameOwner(s.stream, asks("b"), s.a, true) == Answer::Done);
        CHECK(s.roles.nameOwner(s.stream, asks("b"), other, false) == Answer::Done);
        CHECK(s.roles.owners(s.stream) == QList<Seat>{s.a});
    }

    SECTION("stream roles: owners that drop are each counted on their own");
    {
        Bench s;
        const Seat other = s.plays("b");
        const Seat third = s.plays("c");
        CHECK(s.roles.nameOwner(s.stream, asks("a"), other, true) == Answer::Done);
        s.roles.lost(s.stream, s.a);
        s.wait(StreamPins::kGraceMs / 2);
        s.roles.lost(s.stream, other);
        s.wait(StreamPins::kGraceMs / 2 + 1);
        CHECK(s.roles.owners(s.stream) == QList<Seat>{other});
        CHECK_EQ(s.told.size(), 1);
        CHECK_EQ(s.told.at(0).to, Seat(0));
        s.wait(StreamPins::kGraceMs / 2);
        CHECK(s.roles.owners(s.stream) == QList<Seat>{third});
        CHECK_EQ(s.told.size(), 2);
        CHECK(s.told.at(1).to == third);

        // Two alone that dropped, looked at late: the last to go has its place
        // kept, as it would have had.
        Bench l;
        const Seat last = l.plays("b");
        CHECK(l.roles.nameOwner(l.stream, asks("a"), last, true) == Answer::Done);
        l.roles.lost(l.stream, l.a);
        l.wait(1);
        l.roles.lost(l.stream, last);
        l.pastGrace();
        l.pastGrace();
        CHECK(l.roles.owners(l.stream) == QList<Seat>{last});
        CHECK(!l.on("a"));
    }

    SECTION("stream roles: the starter is the last one to be the owner again");
    {
        Bench s;
        const Seat other = s.plays("b");
        const Seat third = s.plays("c");
        CHECK(s.roles.nameOwner(s.stream, asks("a"), other, true) == Answer::Done);
        CHECK(s.roles.nameOwner(s.stream, asks("b"), s.a, false) == Answer::Done);
        s.roles.stopped(s.stream, other);
        CHECK(s.roles.owners(s.stream) == QList<Seat>{third});
        CHECK(s.roles.starter(s.stream) == s.a);
        s.roles.stopped(s.stream, third);
        CHECK(s.roles.owners(s.stream) == QList<Seat>{s.a});
    }

    SECTION("stream roles: this PC is an owner of the stream it started, and may be again");
    {
        Bench s(false);
        const Seat here =
            s.roles.started(s.stream, {StreamOwner::of(true, {}), Kind::ThisPc, kFull, {}});
        const Seat other = s.plays("b");
        CHECK(s.roles.nameOwner(s.stream, thisPc(), other, true) == Answer::Done);
        CHECK(s.roles.nameOwner(s.stream, asks("b"), here, false) == Answer::Done);
        const StreamRights left = s.roles.rights(s.stream, thisPc());
        CHECK(!left.readPin && !left.remove && left.stopAll && left.enterFree);
        CHECK(s.roles.nameOwner(s.stream, asks("b"), here, true) == Answer::Done);
        // One request there may be its session's too: both, and the most.
        StreamCaller both = asks("b");
        both.thisPc = true;
        CHECK(s.roles.ownersOf(s.stream, both) == (QList<Seat>{here, other}));
        CHECK(s.roles.ownersOf(s.stream, thisPc()) == QList<Seat>{here});
        // Neither of them removes itself.
        CHECK(s.roles.remove(s.stream, both, here) == Answer::Ineligible);
        CHECK(s.roles.remove(s.stream, both, other) == Answer::Ineligible);
    }
}

void testAnOwnerToBe()
{
    SECTION("stream roles: a device named after it dropped owns the stream once back in time");
    // How long after the drop it is named, and back.
    for (const auto& [named, back] : {std::pair<qint64, qint64>{0, 59'000},
                                      {55'000, 59'000},
                                      {55'000, 60'000},
                                      {55'000, 60'001},
                                      {60'000, 61'000}}) {
        Bench b;
        const Seat seat = b.plays("b");
        const quint64 generation = b.generation();
        b.roles.lost(b.stream, seat);
        b.ms += named;
        CHECK(b.roles.nameOwner(b.stream, asks("a"), seat, true) == Answer::Done);
        // No right yet, and it counts for nobody.
        CHECK(b.roles.device(b.stream, seat)->awaited);
        CHECK(!b.roles.device(b.stream, seat)->owner);
        const StreamRights r = b.roles.rights(b.stream, asks("b"));
        CHECK(!r.readPin && !r.newPin && !r.nameOwner && !r.remove && !r.lower && !r.giveLink);
        CHECK(!b.roles.readPin(b.stream, asks("b")));
        CHECK(b.roles.owners(b.stream) == QList<Seat>{b.a});
        CHECK(b.roles.nameOwner(b.stream, asks("a"), b.a, false) == Answer::LastOwner);
        // No sweep in between.
        b.ms += back - named;
        CHECK(b.roles.up(b.stream, seat));
        const bool inTime = back <= StreamPins::kGraceMs;
        CHECK_EQ(b.owns("b"), inTime);
        CHECK_EQ(b.roles.readPin(b.stream, asks("b")).has_value(), inTime);
        CHECK(!b.roles.device(b.stream, seat)->awaited);
        CHECK_EQ(b.generation(), generation);
        CHECK(b.told.isEmpty());
    }

    SECTION("stream roles: a device not in yet, or gone too long, is not named");
    {
        Bench b;
        const Seat coming = b.comes("b");
        CHECK(!b.roles.device(b.stream, coming)->present);
        CHECK(b.roles.nameOwner(b.stream, asks("a"), coming, true) == Answer::Ineligible);
        CHECK(b.roles.up(b.stream, coming));
        b.roles.lost(b.stream, coming);
        CHECK(b.roles.device(b.stream, coming)->present);
        CHECK(b.roles.nameOwner(b.stream, asks("a"), coming, true) == Answer::Done);
        // Named again, by another owner: the time stays the drop's.
        const Seat other = b.plays("c");
        CHECK(b.roles.nameOwner(b.stream, asks("a"), other, true) == Answer::Done);
        b.wait(StreamPins::kGraceMs - 1000);
        CHECK(b.roles.nameOwner(b.stream, asks("c"), coming, true) == Answer::Done);
        b.wait(1001);
        CHECK(!b.roles.device(b.stream, coming)->present);
        CHECK(!b.roles.device(b.stream, coming)->awaited);
        CHECK(b.roles.nameOwner(b.stream, asks("a"), coming, true) == Answer::Ineligible);
        CHECK(b.roles.up(b.stream, coming));
        CHECK(!b.owns("b"));
        for (const Kind kind : {Kind::PlainHttp, Kind::ThisPc}) {
            const Seat never = b.plays("n", kind);
            b.roles.lost(b.stream, never);
            CHECK(b.roles.nameOwner(b.stream, asks("a"), never, true) == Answer::Ineligible);
            b.roles.left(b.stream, never);
        }
    }

    SECTION("stream roles: taken back before it is, the PIN stays");
    {
        Bench b;
        const Seat seat = b.plays("b");
        b.roles.lost(b.stream, seat);
        const quint64 generation = b.generation();
        CHECK(b.roles.nameOwner(b.stream, asks("a"), seat, true) == Answer::Done);
        CHECK(b.roles.nameOwner(b.stream, asks("a"), seat, false) == Answer::Done);
        CHECK(!b.roles.device(b.stream, seat)->awaited);
        CHECK(b.roles.up(b.stream, seat));
        CHECK(!b.owns("b"));
        CHECK_EQ(b.generation(), generation);
    }

    SECTION("stream roles: an owner to be goes with the one who named it");
    enum class How
    {
        TakenBack,
        Removed,
        Stopped,
        Left,
        Lost,
        Away
    };
    for (const How how :
         {How::TakenBack, How::Removed, How::Stopped, How::Left, How::Lost, How::Away}) {
        Bench b;
        const Seat namer = b.plays("b");
        const Seat seat = b.plays("c");
        CHECK(b.roles.nameOwner(b.stream, asks("a"), namer, true) == Answer::Done);
        if (how == How::Lost || how == How::Away) b.roles.lost(b.stream, namer);
        b.wait(StreamPins::kGraceMs / 2);
        b.roles.lost(b.stream, seat);
        CHECK(b.roles.nameOwner(b.stream, asks("b"), seat, true) == Answer::Done);
        switch (how) {
        case How::TakenBack:
            CHECK(b.roles.nameOwner(b.stream, asks("a"), namer, false) == Answer::Done);
            // An owner again: what it asked before does not come back.
            CHECK(b.roles.nameOwner(b.stream, asks("a"), namer, true) == Answer::Done);
            break;
        case How::Removed: CHECK(b.roles.remove(b.stream, asks("a"), namer) == Answer::Done); break;
        case How::Stopped: b.roles.stopped(b.stream, namer); break;
        case How::Left: b.roles.left(b.stream, namer); break;
        case How::Lost: b.wait(StreamPins::kGraceMs / 2 + 1); break;
        case How::Away: break; // in its own grace: an owner still
        }
        CHECK(b.roles.up(b.stream, seat));
        CHECK_EQ(b.owns("c"), how == How::Away);
    }
    {
        // With no owner left, the first one up is, not the one that was named.
        Bench b;
        const Seat seat = b.plays("b");
        const Seat other = b.plays("c");
        b.roles.lost(b.stream, seat);
        CHECK(b.roles.nameOwner(b.stream, asks("a"), seat, true) == Answer::Done);
        b.roles.left(b.stream, b.a);
        CHECK(b.roles.up(b.stream, seat));
        CHECK(b.roles.owners(b.stream) == QList<Seat>{other});
    }

    SECTION("stream roles: an owner to be goes with its place");
    for (const bool removed : {true, false}) {
        Bench b;
        const Seat seat = b.plays("b");
        b.roles.lost(b.stream, seat);
        CHECK(b.roles.nameOwner(b.stream, asks("a"), seat, true) == Answer::Done);
        if (removed)
            CHECK(b.roles.remove(b.stream, asks("a"), seat) == Answer::Done);
        else
            b.roles.stopped(b.stream, seat);
        b.plays("b");
        CHECK(!b.owns("b"));
    }
    {
        // The one who started the stream, an owner no more: off with its grace.
        Bench b;
        const Seat other = b.plays("b");
        CHECK(b.roles.nameOwner(b.stream, asks("a"), other, true) == Answer::Done);
        CHECK(b.roles.nameOwner(b.stream, asks("b"), b.a, false) == Answer::Done);
        b.roles.lost(b.stream, b.a);
        b.wait(StreamPins::kGraceMs - 1000);
        CHECK(b.roles.nameOwner(b.stream, asks("b"), b.a, true) == Answer::Done);
        b.wait(1001);
        CHECK(!b.on("a"));
        b.plays("a");
        CHECK(!b.owns("a"));
    }

    SECTION("stream roles: an owner to be gives no more than the one who named it");
    {
        Bench b;
        const Seat heir = b.plays("b");
        const Seat seat = b.plays("c");
        const Seat other = b.plays("d", Kind::Session, kViewer);
        b.roles.left(b.stream, b.a);
        CHECK(b.holder() == heir);
        b.roles.lost(b.stream, seat);
        CHECK(b.roles.nameOwner(b.stream, asks("b"), seat, true) == Answer::Done);
        CHECK(b.roles.up(b.stream, seat));
        CHECK(b.owns("c"));
        CHECK(b.roles.setLevel(b.stream, asks("c"), other, kGamer, kFull) == Answer::AboveLimit);
    }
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
    // owns the stream, as long as it lasts.
    CHECK(b.roles.remove(b.stream, asks("a"), screen) == Answer::Done);
    b.plays("c");
    b.roles.left(b.stream, b.a);
    CHECK(b.roles.sentAway(b.stream, session("tv"), QStringLiteral("elsewhere")));
    CHECK(b.roles.sentAway(b.stream, session("tv-2"), QStringLiteral("addr-tv")));
    CHECK(!b.roles.sentAway(b.stream, session("tv-2"), QStringLiteral("elsewhere")));
    CHECK(!b.roles.sentAway(b.stream, StreamOwner{}, QString()));
    b.pins.end(kKey);
    CHECK(!b.roles.sentAway(b.pins.born(kKey), session("tv"), QStringLiteral("addr-tv")));

    SECTION("stream roles: an owner removes another, the starter too");
    for (const bool owner : {true, false}) {
        Bench s;
        const Seat other = s.plays("b");
        CHECK(s.roles.nameOwner(s.stream, asks("a"), other, true) == Answer::Done);
        if (!owner) CHECK(s.roles.nameOwner(s.stream, asks("b"), s.a, false) == Answer::Done);
        const quint64 before = s.generation();
        CHECK(s.roles.remove(s.stream, asks("b"), s.a) == Answer::Done);
        CHECK_EQ(s.generation(), before + 1);
        CHECK(!s.on("a"));
        CHECK_EQ(s.roles.starter(s.stream), Seat(0));
        CHECK(s.roles.owners(s.stream) == QList<Seat>{other});
        CHECK_EQ(s.roles.started(s.stream, {session("a"), Kind::Session, kFull, {}}), Seat(0));
        CHECK(s.told.isEmpty());
        // The last one stays.
        const Seat third = s.plays("c");
        CHECK(s.roles.remove(s.stream, asks("b"), other) == Answer::Ineligible);
        CHECK(s.roles.remove(s.stream, asks("c"), other) == Answer::NotAllowed);
        CHECK(s.roles.remove(s.stream, asks("b"), third) == Answer::Done);
    }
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
    CHECK_EQ(b.roles.highestLevel(b.stream, asks("a"), kGamer), kGamer);
    CHECK_EQ(b.roles.highestLevelOf(b.stream, asks("a"), back, kFull), kFull);
    CHECK_EQ(b.roles.highestLevelOf(b.stream, asks("a"), Seat(1), kFull), kViewer);

    // The first one left owns the stream: it keeps its level, and gives no more.
    b.roles.left(b.stream, b.a);
    CHECK(b.holder() == first);
    CHECK_EQ(b.roles.device(b.stream, first)->level, kGamer);
    CHECK_EQ(next("e"), kGamer);
    CHECK_EQ(next("e", kDesktop), kViewer);
    CHECK_EQ(next("c"), kViewer);
    CHECK_EQ(b.roles.highestLevel(b.stream, asks("b"), kFull), kGamer);
    CHECK_EQ(b.roles.highestLevelOf(b.stream, asks("b"), back, kFull), kViewer);
    CHECK_EQ(b.roles.highestLevelOf(b.stream, asks("b"), third, kGamer), kGamer);
    CHECK(b.roles.chooseLevel(b.stream, asks("b"), kFull, kFull) == Answer::AboveLimit);
    CHECK(b.roles.chooseLevel(b.stream, asks("b"), kViewer, kFull) == Answer::Done);
    CHECK(b.roles.chooseLevel(b.stream, asks("b"), kGamer, kFull) == Answer::AboveLimit);
    CHECK_EQ(next("e"), kViewer);
    CHECK(b.roles.setLevel(b.stream, asks("b"), back, kGamer, kFull) == Answer::AboveLimit);
    // Keyboard and mouse are not its own to give, though that one has them.
    CHECK(b.roles.setLevel(b.stream, asks("b"), third, kDesktop, kFull) == Answer::AboveLimit);
    CHECK(b.roles.setLevel(b.stream, asks("b"), third, kGamer, kFull) == Answer::Done);
    CHECK(b.roles.setLevel(b.stream, asks("b"), third, kFull, kFull) == Answer::AboveLimit);
    // With an owner or not, what the last one had is the most.
    b.roles.lost(b.stream, back);
    b.roles.lost(b.stream, third);
    b.roles.left(b.stream, first);
    CHECK_EQ(b.holder(), Seat(0));
    CHECK_EQ(next("e"), kViewer);
}

void testLevelsOfOwners()
{
    SECTION("stream roles: an owner gives no more than its own level");
    Bench b;
    const Seat low = b.plays("b", Kind::Session, kGamer);
    const Seat other = b.plays("c");
    CHECK(b.roles.nameOwner(b.stream, asks("a"), low, true) == Answer::Done);
    CHECK(b.roles.setLevel(b.stream, asks("b"), other, kFull, kFull) == Answer::AboveLimit);
    CHECK(b.roles.setLevel(b.stream, asks("b"), other, kViewer, kFull) == Answer::Done);
    CHECK(b.roles.setLevel(b.stream, asks("b"), other, kGamer, kFull) == Answer::Done);
    CHECK_EQ(b.roles.highestLevelOf(b.stream, asks("b"), other, kFull), kGamer);
    CHECK_EQ(b.roles.highestLevelOf(b.stream, asks("a"), other, kFull), kFull);
    // Not its own, and not the starter's, which is an owner.
    CHECK(b.roles.setLevel(b.stream, asks("b"), low, kViewer, kFull) == Answer::Ineligible);
    CHECK(b.roles.setLevel(b.stream, asks("b"), b.a, kViewer, kFull) == Answer::Ineligible);
    // The next devices: no more than the lowest of the owners there.
    CHECK_EQ(b.roles.entryLevel(b.stream, session("d"), kFull), kGamer);
    CHECK_EQ(b.roles.highestLevel(b.stream, asks("a"), kFull), kGamer);
    CHECK(b.roles.chooseLevel(b.stream, asks("a"), kFull, kFull) == Answer::AboveLimit);
    CHECK(b.roles.setLevel(b.stream, asks("a"), low, kViewer, kFull) == Answer::Done);
    CHECK_EQ(b.roles.entryLevel(b.stream, session("d"), kFull), kViewer);
    CHECK(b.roles.nameOwner(b.stream, asks("a"), low, false) == Answer::Done);
    CHECK_EQ(b.roles.entryLevel(b.stream, session("d"), kFull), kFull);

    // One nobody made an owner only lowers, and so do those it makes owners.
    b.roles.left(b.stream, b.a);
    CHECK(b.holder() == other);
    const Seat third = b.plays("d", Kind::Session, kGamer);
    const Seat last = b.plays("e", Kind::Session, kViewer);
    CHECK(b.roles.nameOwner(b.stream, asks("c"), third, true) == Answer::Done);
    CHECK(b.roles.setLevel(b.stream, asks("d"), last, kGamer, kFull) == Answer::AboveLimit);
    CHECK(b.roles.setLevel(b.stream, asks("d"), last, kViewer, kFull) == Answer::Done);
}

void testLevelOfTheStarter()
{
    SECTION("stream roles: the one who started the stream is given a level while no owner");
    Bench b;
    const Seat other = b.plays("b");
    const Seat low = b.plays("c", Kind::Session, kGamer);
    for (const Seat seat : {other, low})
        CHECK(b.roles.nameOwner(b.stream, asks("a"), seat, true) == Answer::Done);
    const auto level = [&b]() { return b.roles.device(b.stream, b.a)->level; };
    CHECK(b.roles.setLevel(b.stream, asks("b"), b.a, kViewer, kFull) == Answer::Ineligible);
    CHECK(b.roles.levelGiven(b.stream, session("a")).isEmpty());
    CHECK(b.roles.nameOwner(b.stream, asks("b"), b.a, false) == Answer::Done);
    CHECK_EQ(level(), kFull);
    // Within the limit, and no more than the owner's own.
    CHECK(b.roles.setLevel(b.stream, asks("b"), b.a, kFull, kGamer) == Answer::AboveLimit);
    CHECK(b.roles.setLevel(b.stream, asks("c"), b.a, kDesktop, kFull) == Answer::AboveLimit);
    CHECK(b.roles.setLevel(b.stream, asks("a"), b.a, kViewer, kFull) == Answer::NotAllowed);
    CHECK(b.roles.levelGiven(b.stream, session("a")).isEmpty());
    CHECK(b.roles.setLevel(b.stream, asks("b"), b.a, kViewer, kFull) == Answer::Done);
    CHECK_EQ(b.roles.levelGiven(b.stream, session("a")), kViewer);
    CHECK(b.roles.levelGiven(b.stream, session("b")).isEmpty());
    CHECK(b.roles.levelGiven(StreamRoles::Stream(0), session("a")).isEmpty());

    // A drop and a start of its leave it as it is.
    b.roles.lost(b.stream, b.a);
    CHECK(b.roles.started(b.stream, {session("a"), Kind::Session, kFull, {}}) == b.a);
    CHECK_EQ(level(), kViewer);
    CHECK_EQ(b.roles.levelGiven(b.stream, session("a")), kViewer);
    // An owner again, by one below "full": all it came in with.
    CHECK(b.roles.nameOwner(b.stream, asks("c"), b.a, true) == Answer::Done);
    CHECK_EQ(level(), kFull);
    CHECK(b.roles.levelGiven(b.stream, session("a")).isEmpty());
    CHECK(b.roles.setLevel(b.stream, asks("b"), b.a, kViewer, kFull) == Answer::Ineligible);
    CHECK(b.roles.setLevel(b.stream, asks("a"), low, kGamer, kFull) == Answer::Done);
    CHECK(b.roles.rights(b.stream, asks("a")).giveLink);
    CHECK_EQ(b.roles.entryLevel(b.stream, session("d"), kFull), kGamer);

    // Taken back once more: full, until an owner sets it.
    CHECK(b.roles.nameOwner(b.stream, asks("b"), b.a, false) == Answer::Done);
    CHECK_EQ(level(), kFull);
    CHECK(b.roles.levelGiven(b.stream, session("a")).isEmpty());
    CHECK(b.roles.setLevel(b.stream, asks("b"), b.a, kViewer, kFull) == Answer::Done);
    CHECK_EQ(level(), kViewer);
    CHECK(b.roles.setLevel(b.stream, asks("b"), b.a, kFull, kFull) == Answer::Done);
    CHECK_EQ(level(), kFull);
    CHECK_EQ(b.roles.levelGiven(b.stream, session("a")), kFull);
    CHECK(b.roles.setLevel(b.stream, asks("b"), b.a, kGamer, kFull) == Answer::Done);
    // Off the stream, it joins at that level.
    CHECK(b.roles.remove(b.stream, asks("b"), b.a) == Answer::Done);
    CHECK_EQ(b.roles.entryLevel(b.stream, session("a"), kFull), kGamer);
}

void testTheStarterOwnerAgain()
{
    // B owns the stream, and A, who started it, only watches.
    const auto lowered = [](Bench& b) {
        const Seat other = b.plays("b");
        CHECK(b.roles.nameOwner(b.stream, asks("a"), other, true) == Answer::Done);
        CHECK(b.roles.nameOwner(b.stream, asks("b"), b.a, false) == Answer::Done);
        CHECK(b.roles.setLevel(b.stream, asks("b"), b.a, kViewer, kFull) == Answer::Done);
        return other;
    };
    const auto level = [](Bench& b) { return b.roles.device(b.stream, b.a)->level; };
    const auto given = [](Bench& b) { return b.roles.levelGiven(b.stream, session("a")); };

    SECTION("stream roles: named while away, the starter has its level once it is up");
    for (const qint64 away : {StreamPins::kGraceMs - 1000, StreamPins::kGraceMs + 1000}) {
        Bench b;
        lowered(b);
        b.roles.lost(b.stream, b.a);
        CHECK(b.roles.nameOwner(b.stream, asks("b"), b.a, true) == Answer::Done);
        CHECK_EQ(level(b), kViewer);
        CHECK_EQ(given(b), kViewer);
        b.wait(away);
        const bool inTime = away <= StreamPins::kGraceMs;
        CHECK_EQ(b.roles.up(b.stream, b.a), inTime);
        CHECK_EQ(b.owns("a"), inTime);
        CHECK_EQ(given(b), inTime ? QString() : kViewer);
        if (inTime) CHECK_EQ(level(b), kFull);
    }

    SECTION("stream roles: named, then taken back before it is up, the starter keeps the level");
    {
        Bench b;
        lowered(b);
        b.roles.lost(b.stream, b.a);
        CHECK(b.roles.nameOwner(b.stream, asks("b"), b.a, true) == Answer::Done);
        CHECK(b.roles.nameOwner(b.stream, asks("b"), b.a, false) == Answer::Done);
        CHECK(b.roles.up(b.stream, b.a));
        CHECK_EQ(level(b), kViewer);
        CHECK_EQ(given(b), kViewer);
    }

    SECTION("stream roles: the first left, the starter keeps the level until it is named");
    {
        Bench b;
        const Seat other = lowered(b);
        b.roles.lost(b.stream, other);
        b.wait(StreamPins::kGraceMs - 1000);
        CHECK(!b.owns("a"));
        b.wait(1001);
        CHECK(b.holder() == b.a);
        CHECK_EQ(level(b), kViewer);
        CHECK_EQ(given(b), kViewer);
        CHECK(!b.roles.rights(b.stream, asks("a")).giveLink);
        // Its next start, and naming itself, leave it there.
        CHECK(b.roles.started(b.stream, {session("a"), Kind::Session, kFull, {}}) == b.a);
        CHECK(b.roles.nameOwner(b.stream, asks("a"), b.a, true) == Answer::Done);
        CHECK(b.roles.setLevel(b.stream, asks("a"), b.a, kFull, kFull) == Answer::Ineligible);
        CHECK_EQ(level(b), kViewer);
        CHECK_EQ(given(b), kViewer);

        // The other one joins again and is an owner: an owner already, the
        // starter has to be made one anew.
        const Seat back = b.plays("b", Kind::Session, kViewer);
        CHECK(b.roles.nameOwner(b.stream, asks("a"), back, true) == Answer::Done);
        CHECK(b.roles.nameOwner(b.stream, asks("b"), b.a, true) == Answer::Done);
        CHECK_EQ(level(b), kViewer);
        CHECK(b.roles.nameOwner(b.stream, asks("b"), b.a, false) == Answer::Done);
        CHECK_EQ(level(b), kViewer);
        CHECK(b.roles.nameOwner(b.stream, asks("b"), b.a, true) == Answer::Done);
        CHECK_EQ(level(b), kFull);
        CHECK(given(b).isEmpty());
        CHECK_EQ(b.roles.device(b.stream, back)->level, kViewer);
    }

    SECTION("stream roles: the first left, a starter given no level has its own");
    {
        Bench b;
        const Seat other = b.plays("b");
        CHECK(b.roles.nameOwner(b.stream, asks("a"), other, true) == Answer::Done);
        CHECK(b.roles.nameOwner(b.stream, asks("b"), b.a, false) == Answer::Done);
        b.roles.left(b.stream, other);
        CHECK(b.holder() == b.a);
        CHECK_EQ(level(b), kFull);
        CHECK(given(b).isEmpty());
    }

    SECTION("stream roles: no drop, start or PIN gives the starter its level");
    {
        Bench b;
        lowered(b);
        const StreamRoles::Entry a{session("a"), Kind::Session, kFull, {}};
        for (int i = 0; i < 2; ++i) {
            b.roles.lost(b.stream, b.a);
            b.wait(StreamPins::kGraceMs - 1000);
            CHECK(b.roles.started(b.stream, a) == b.a);
            CHECK_EQ(level(b), kViewer);
            CHECK_EQ(given(b), kViewer);
        }
        CHECK(b.roles.entered(b.stream, a) == b.a);
        CHECK_EQ(level(b), kViewer);
        b.roles.lost(b.stream, b.a);
        b.pastGrace();
        CHECK(!b.on("a"));
        CHECK_EQ(b.roles.started(b.stream, a), Seat(0));
        CHECK_EQ(given(b), kViewer);
        CHECK_EQ(b.roles.entryLevel(b.stream, session("a"), kFull), kViewer);
        // It joined: an owner again, it keeps its level as the others do.
        const Seat back = b.plays("a", Kind::Session, kViewer);
        CHECK(b.roles.nameOwner(b.stream, asks("b"), back, true) == Answer::Done);
        CHECK_EQ(b.roles.device(b.stream, back)->level, kViewer);
        CHECK_EQ(given(b), kViewer);
    }

    SECTION("stream roles: a device that joined keeps its level as an owner");
    {
        Bench b;
        const Seat other = b.plays("b");
        CHECK(b.roles.setLevel(b.stream, asks("a"), other, kViewer, kFull) == Answer::Done);
        CHECK(b.roles.nameOwner(b.stream, asks("a"), other, true) == Answer::Done);
        CHECK_EQ(b.roles.device(b.stream, other)->level, kViewer);
        b.roles.left(b.stream, b.a);
        CHECK(b.holder() == other);
        CHECK_EQ(b.roles.device(b.stream, other)->level, kViewer);
        CHECK_EQ(b.roles.levelGiven(b.stream, session("b")), kViewer);
    }
}

void testTheLowestHolder()
{
    SECTION("stream roles: the first one left gives no more than those before it");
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
        const char* may; ///< read, new, name, remove, lower, link, enter, stop
    };
    StreamCaller booth = asks("s", true);
    StreamCaller boothPc = thisPc();
    boothPc.booth = true;
    StreamCaller screen = tv("s");
    StreamCaller screenHere = screen;
    screenHere.thisPc = true;
    const QList<Row> rows{
        {"starter", asks("s"), {true, true, kFull}, "yyyyyy.."},
        {"starter in a booth", booth, {true, true, kFull}, "yyyyyy.."},
        {"owner, full", asks("s"), {true, false, kFull}, "yyyyyy.."},
        {"owner, gamer", asks("s"), {true, false, kGamer}, "yyyyy..."},
        {"owner, full, in a booth", booth, {true, false, kFull}, "yyyyy..."},
        {"another device", asks("s"), {false, false, kFull}, "........"},
        {"nobody", StreamCaller{}, {}, "........"},
        {"this PC", thisPc(), {}, "......yy"},
        {"this PC in a booth", boothPc, {}, "......yy"},
        {"this PC that started it", thisPc(), {true, true, kFull}, "yyyyyyyy"},
        {"a TV on plain HTTP", screen, {}, "......y."},
        {"a TV, whatever it holds", screen, {true, true, kFull}, "......y."},
        {"a TV on this PC", screenHere, {true, true, kFull}, "......y."},
    };
    for (const Row& row : rows) {
        const StreamRights r = StreamRights::of(row.caller, row.standing);
        QByteArray may;
        for (const bool one : {r.readPin, r.newPin, r.nameOwner, r.remove, r.lower, r.giveLink,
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
        CHECK(b.roles.readPin(p.stream, asks("b")).has_value());
        // The seat that goes is said to be left, as its end does.
        for (const Seat seat : p.off)
            b.roles.left(p.stream, seat);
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
    testATvThatStartedDrops();
    testAHolderAlone();
    testDropAndBack();
    testSeveralOwners();
    testAnOwnerToBe();
    testRemoving();
    testLevels();
    testLevelsOfOwners();
    testLevelOfTheStarter();
    testTheStarterOwnerAgain();
    testTheLowestHolder();
    testRights();
    testTheEnd();
    testToldInThePass();
}
