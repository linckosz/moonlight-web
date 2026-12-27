/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The PIN of each stream (server/StreamPins.h, issue #68): when it is drawn,
 * what draws it again, and what a device types to come in.
 */
#include "test_framework.h"
#include "server/MultiSessionPin.h"
#include "server/StreamPins.h"

#include <QSet>
#include <QStringList>

namespace {

using Result = StreamPins::Result;

const QString kA = QStringLiteral("host\nscreen-1");
const QString kB = QStringLiteral("host\nscreen-2");

/// The PINs drawn, in this order: 000001, 000002, ...
struct Bench
{
    qint64 ms = 5'000'000;
    int drawn = 0;
    MultiSessionPin ladder;
    StreamPins pins{ladder};

    Bench()
    {
        ladder.setClockForTesting([this]() { return ms / 1000; });
        pins.setClockForTesting([this]() { return ms; });
        pins.setDrawForTesting(
            [this]() { return QStringLiteral("%1").arg(++drawn, 6, 10, QLatin1Char('0')); });
    }

    StreamPins::Outcome enter(StreamPins::Number number, const QString& typed,
                              const QString& who = QStringLiteral("s"), bool seat = true)
    {
        return pins.enter(number, {typed, who, who, true}, [seat]() { return seat; });
    }
};

const QString kNever = QStringLiteral("999999");

void testShape()
{
    SECTION("stream PINs: six ASCII digits");
    CHECK(StreamPins::wellFormed(QStringLiteral("000000")));
    CHECK(StreamPins::wellFormed(QStringLiteral("042719")));
    for (const char* bad : {"", "0427", "04271", "0427190", "04271a", " 04271", "04271 ", "-42719"})
        CHECK(!StreamPins::wellFormed(QString::fromLatin1(bad)));
    CHECK(!StreamPins::wellFormed(QString(6, QChar(0x0664))));
    QSet<QString> seen;
    for (int i = 0; i < 200; ++i) {
        const QString pin = StreamPins::draw();
        CHECK(StreamPins::wellFormed(pin));
        seen.insert(pin);
    }
    CHECK(seen.size() > 150);
}

void testBirthAndEnd()
{
    SECTION("stream PINs: a stream's number and PIN, from its birth to its end");
    Bench b;
    CHECK(!b.pins.find(kA));
    CHECK(b.pins.pin(0).isEmpty());
    CHECK_EQ(b.pins.generation(0), quint64(0));
    CHECK(!b.pins.redraw(0));

    const auto a = b.pins.born(kA);
    const auto other = b.pins.born(kB);
    CHECK(a != 0);
    CHECK(a != other);
    CHECK(b.pins.find(kA) == a);
    CHECK(b.pins.pin(a) != b.pins.pin(other));
    CHECK_EQ(b.pins.generation(a), quint64(1));
    // Up again while it lives (quality, restart): the same stream.
    const QString pin = b.pins.pin(a);
    CHECK(b.pins.born(kA) == a);
    CHECK_EQ(b.pins.pin(a), pin);

    // Over, then another one on the same screen: nothing of the first.
    b.pins.end(kA);
    CHECK(!b.pins.find(kA));
    CHECK(b.pins.pin(a).isEmpty());
    const auto next = b.pins.born(kA);
    CHECK(next != a);
    CHECK(b.pins.pin(next) != pin);
    CHECK(b.enter(a, b.pins.pin(next)).result == Result::NoStream);
    CHECK_EQ(b.pins.size(), 2);
}

void testSweep()
{
    SECTION("stream PINs: a stream unseen is kept for the grace");
    Bench b;
    const auto a = b.pins.born(kA);
    const auto other = b.pins.born(kB);
    const QString pin = b.pins.pin(a);
    b.ms += StreamPins::kGraceMs;
    CHECK(b.pins.sweep({kB}).isEmpty()); // at the grace, not past it
    CHECK_EQ(b.pins.pin(a), pin);
    // Seen again: the count starts over.
    CHECK(b.pins.sweep({kA, kB}).isEmpty());
    b.ms += StreamPins::kGraceMs;
    CHECK(b.pins.sweep({kB}).isEmpty());
    b.ms += 1;
    const auto ended = b.pins.sweep({kB});
    CHECK_EQ(ended.size(), 1);
    CHECK(ended.contains(a));
    CHECK(!b.pins.find(kA));
    CHECK(b.pins.find(kB) == other);
}

void testEntering()
{
    SECTION("stream PINs: one PIN lets one device in");
    Bench b;
    const auto a = b.pins.born(kA);
    const auto other = b.pins.born(kB);
    const QString pin = b.pins.pin(a);

    // A screen's PIN does not open another's.
    CHECK(b.enter(other, pin, QStringLiteral("x")).result == Result::Wrong);
    // No seat left: the PIN stays.
    CHECK(b.enter(a, pin, QStringLiteral("s1"), false).result == Result::NoSeat);
    CHECK_EQ(b.pins.pin(a), pin);

    // Two devices with the same PIN: the first enters, the second is told it
    // changed, and that try counts nowhere.
    CHECK(b.enter(a, pin, QStringLiteral("s1")).result == Result::Entered);
    CHECK(b.pins.pin(a) != pin);
    CHECK_EQ(b.pins.generation(a), quint64(2));
    int seats = 0;
    for (int i = 0; i < 5; ++i) {
        const auto late = b.pins.enter(a, {pin, QStringLiteral("s2"), QStringLiteral("s2"), true},
                                       [&seats]() { return ++seats > 0; });
        CHECK(late.result == Result::Changed);
    }
    CHECK_EQ(seats, 0);
    CHECK_EQ(b.ladder.ladderHeldFor(QStringLiteral("s2"), QStringLiteral("s2")), 0);

    // Only for a minute, and only the one just before.
    b.ms += StreamPins::kChangedMs;
    CHECK(b.enter(a, pin, QStringLiteral("s3")).result == Result::Changed);
    b.ms += 1;
    CHECK(b.enter(a, pin, QStringLiteral("s3")).result == Result::Wrong);
    const QString second = b.pins.pin(a);
    CHECK(b.pins.redraw(a));
    CHECK(b.pins.redraw(a));
    CHECK(b.enter(a, second, QStringLiteral("s4")).result == Result::Wrong);

    // Who types nothing enters, and the PIN is drawn again all the same.
    const QString before = b.pins.pin(a);
    CHECK(b.pins.enter(a, {QString(), QStringLiteral("tv"), QStringLiteral("tv"), false}, []() {
              return true;
          }).result == Result::Entered);
    CHECK(b.pins.pin(a) != before);
}

void testNeverTheSameTwice()
{
    SECTION("stream PINs: a new PIN is never the one it replaces");
    Bench b;
    QStringList draws{QStringLiteral("111111"), QStringLiteral("111111"),
                      QStringLiteral("111111"), QStringLiteral("222222"),
                      QStringLiteral("333333")};
    b.pins.setDrawForTesting([&draws]() { return draws.takeFirst(); });
    const auto a = b.pins.born(kA);
    CHECK_EQ(b.pins.pin(a), QStringLiteral("111111"));
    CHECK(b.pins.redraw(a));
    CHECK_EQ(b.pins.pin(a), QStringLiteral("222222"));
    b.pins.redrawAll();
    CHECK_EQ(b.pins.pin(a), QStringLiteral("333333"));
    CHECK_EQ(b.pins.generation(a), quint64(3));
}

void testWrongTries()
{
    SECTION("stream PINs: ten wrong tries have a PIN drawn again");
    Bench b;
    const auto a = b.pins.born(kA);
    const auto other = b.pins.born(kB);
    const QString pin = b.pins.pin(a);
    const QString otherPin = b.pins.pin(other);
    // Each from a session and an address of its own, below any lockout.
    for (int i = 1; i <= StreamPins::kTriesPerPin; ++i) {
        CHECK_EQ(b.pins.pin(a), pin);
        const auto out = b.enter(a, kNever, QStringLiteral("w%1").arg(i));
        CHECK(out.result == Result::Wrong);
        CHECK_EQ(out.remainingAttempts, 2);
        CHECK_EQ(out.redrawn, i == StreamPins::kTriesPerPin);
    }
    CHECK(b.pins.pin(a) != pin);
    CHECK_EQ(b.pins.pin(other), otherPin);
    // Nobody else waits: the new PIN opens at once.
    CHECK(b.enter(a, b.pins.pin(a), QStringLiteral("friend")).result == Result::Entered);

    // The count is the current PIN's: a new one starts at none.
    for (int i = 0; i < StreamPins::kTriesPerPin - 1; ++i)
        b.enter(a, kNever, QStringLiteral("v%1").arg(i));
    CHECK(b.pins.redraw(a));
    CHECK(!b.enter(a, kNever, QStringLiteral("v-last")).redrawn);
}

void testTheLadder()
{
    SECTION("stream PINs: one ladder for every stream");
    Bench b;
    const auto a = b.pins.born(kA);
    const auto other = b.pins.born(kB);
    // Out of shape is a wrong try too.
    CHECK(b.enter(a, QString()).result == Result::Wrong);
    CHECK(b.enter(other, b.pins.pin(other).left(4)).result == Result::Wrong);
    CHECK_EQ(b.enter(a, kNever).lockoutSeconds, 30);
    // Held on both, the right PIN untried and nothing counted.
    const auto held = b.enter(other, b.pins.pin(other));
    CHECK(held.result == Result::RateLimited);
    CHECK_EQ(held.lockoutSeconds, 30);
    // A caller that types nothing is not held by it.
    CHECK(b.pins.enter(other, {QString(), QStringLiteral("s"), QStringLiteral("s"), false}, []() {
              return true;
          }).result == Result::Entered);
    b.ms += 31'000;
    CHECK(b.enter(other, b.pins.pin(other)).result == Result::Entered);
    // A right PIN empties nothing: the next wrong one shuts it again.
    CHECK_EQ(b.enter(a, kNever).lockoutSeconds, 30);

    // These tries leave the count for everybody alone.
    for (int i = 0; i < 2 * MultiSessionPin::kGlobalFailures; ++i)
        b.enter(a, kNever, QStringLiteral("many%1").arg(i));
    CHECK_EQ(b.ladder.heldFor(QStringLiteral("new"), QStringLiteral("new")), 0);
}

} // namespace

void run_stream_pins_tests()
{
    testShape();
    testBirthAndEnd();
    testSweep();
    testEntering();
    testNeverTheSameTwice();
    testWrongTries();
    testTheLadder();
}
