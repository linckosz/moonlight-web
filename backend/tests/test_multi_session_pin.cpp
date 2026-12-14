/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The tries at the stream join PIN (server/MultiSessionPin.h, issue #68): the
 * PIN is the settings file's; what is kept is who tried it, in three buckets
 * — the session's, the address's, and everybody's.
 */
#include "test_framework.h"
#include "server/MultiSessionPin.h"

namespace {

using Result = MultiSessionPin::Result;

const QString kPin = QStringLiteral("4829");
const QString kWrong = QStringLiteral("1111");

struct Clock
{
    qint64 now = 1'800'000'000;
};

void testRightAndWrong()
{
    SECTION("multi-session PIN: right, wrong, none set");
    Clock c;
    MultiSessionPin p;
    p.setClockForTesting([&c]() { return c.now; });

    CHECK(p.check(kPin, kPin, QStringLiteral("s1"), QStringLiteral("a1")).result == Result::Ok);
    const auto wrong =
        p.check(kPin, QStringLiteral("0000"), QStringLiteral("s1"), QStringLiteral("a1"));
    CHECK(wrong.result == Result::Wrong);
    CHECK_EQ(wrong.remainingAttempts, 2);
    CHECK(!wrong.shutForEveryone);
    // Nothing typed is a wrong try, never a match.
    CHECK(p.check(kPin, QString(), QStringLiteral("s2"), QStringLiteral("a2")).result ==
          Result::Wrong);
    // A longer or shorter string that starts with the PIN is not it.
    CHECK(p.check(kPin, kPin + QStringLiteral("0"), QStringLiteral("s3"), QStringLiteral("a3"))
              .result == Result::Wrong);
    CHECK(p.check(kPin, kPin.left(3), QStringLiteral("s4"), QStringLiteral("a4")).result ==
          Result::Wrong);
    // Four ASCII digits or a wrong try: a space anywhere is not ignored. Each
    // from a session and an address of its own, below any lockout.
    for (const char* shaped : {"48 29", " 4829", "4829 ", "48\t29"}) {
        const QString who = QStringLiteral("shape-") + QString::fromLatin1(shaped);
        CHECK(p.check(kPin, QString::fromLatin1(shaped), who, who).result == Result::Wrong);
    }
    // No PIN set: nothing to try, nothing counted.
    CHECK(p.check(QString(), QStringLiteral("1234"), QStringLiteral("s5"), QStringLiteral("a5"))
              .result == Result::NoPin);
    CHECK_EQ(p.heldFor(QStringLiteral("s5"), QStringLiteral("a5")), 0);
    // A stored PIN out of shape matches nothing, itself included.
    for (const char* stored : {"-", "12345", "482", "48a9"})
        CHECK(p.check(QString::fromLatin1(stored), QString::fromLatin1(stored),
                      QStringLiteral("s7"), QStringLiteral("a7"))
                  .result != Result::Ok);

    CHECK_EQ(MultiSessionPin::kDigits, 4);
    CHECK(MultiSessionPin::wellFormed(QStringLiteral("0000")));
    CHECK(MultiSessionPin::wellFormed(QStringLiteral("0427")));
    CHECK(!MultiSessionPin::wellFormed(QStringLiteral("427")));
    CHECK(!MultiSessionPin::wellFormed(QStringLiteral("04270")));
    CHECK(!MultiSessionPin::wellFormed(QString(QChar(0x0664)) + QChar(0x0662) + QChar(0x0667) +
                                       QChar(0x0660)));
}

void testTheLadder()
{
    SECTION("multi-session PIN: the session's and the address's ladder");
    Clock c;
    MultiSessionPin p;
    p.setClockForTesting([&c]() { return c.now; });

    for (int i = 0; i < 3; ++i)
        p.check(kPin, kWrong, QStringLiteral("s"), QStringLiteral("a"));
    // Shut 30 s, for the session from anywhere, and for the address whoever asks.
    CHECK_EQ(p.heldFor(QStringLiteral("s"), QStringLiteral("elsewhere")), 30);
    CHECK_EQ(p.heldFor(QStringLiteral("other"), QStringLiteral("a")), 30);
    CHECK_EQ(p.heldFor(QStringLiteral("other"), QStringLiteral("elsewhere")), 0);
    // While shut, the right PIN is not even tried, and nothing is counted.
    const auto held = p.check(kPin, kPin, QStringLiteral("s"), QStringLiteral("a"));
    CHECK(held.result == Result::RateLimited);
    CHECK_EQ(held.lockoutSeconds, 30);

    c.now += 31;
    CHECK_EQ(p.heldFor(QStringLiteral("s"), QStringLiteral("a")), 0);
    // A right PIN empties no bucket: the next wrong try shuts it again at once,
    // and while it is shut nothing more is tried nor counted...
    CHECK(p.check(kPin, kPin, QStringLiteral("s"), QStringLiteral("a")).result == Result::Ok);
    CHECK(p.check(kPin, kWrong, QStringLiteral("s"), QStringLiteral("a")).result == Result::Wrong);
    CHECK_EQ(p.heldFor(QStringLiteral("s"), QStringLiteral("a")), 30);
    CHECK(p.check(kPin, kWrong, QStringLiteral("s"), QStringLiteral("a")).result ==
          Result::RateLimited);
    // ...so the fifth wrong try, once it opens, reaches the next rung.
    c.now += 31;
    CHECK(p.check(kPin, kWrong, QStringLiteral("s"), QStringLiteral("a")).result == Result::Wrong);
    CHECK_EQ(p.heldFor(QStringLiteral("s"), QStringLiteral("a")), 120);

    // The buckets age out an hour after their last failure.
    c.now += 3601;
    CHECK_EQ(p.heldFor(QStringLiteral("s"), QStringLiteral("a")), 0);
    const auto fresh = p.check(kPin, kWrong, QStringLiteral("s"), QStringLiteral("a"));
    CHECK_EQ(fresh.remainingAttempts, 2);
}

void testEverybodysBucket()
{
    SECTION("multi-session PIN: everybody's bucket, over many sessions and addresses");
    Clock c;
    MultiSessionPin p;
    p.setClockForTesting([&c]() { return c.now; });

    // Each wrong try from a session and an address of its own: no ladder of
    // theirs ever shuts, only everybody's.
    for (int i = 0; i < MultiSessionPin::kGlobalFailures - 1; ++i) {
        const QString who = QStringLiteral("x%1").arg(i);
        CHECK(p.check(kPin, kWrong, who, who).result == Result::Wrong);
        c.now += 1;
    }
    CHECK_EQ(p.heldFor(QStringLiteral("new"), QStringLiteral("new")), 0);
    const qint64 firstAt = 1'800'000'000;
    const auto last = p.check(kPin, kWrong, QStringLiteral("x-last"), QStringLiteral("x-last"));
    CHECK(last.result == Result::Wrong);
    // Ten wrong tries in ten minutes, the tenth says it shut everybody out.
    CHECK_EQ(MultiSessionPin::kGlobalFailures, 10);
    CHECK_EQ(MultiSessionPin::kGlobalWindowSecs, 600);
    CHECK(last.shutForEveryone);
    const int expected = static_cast<int>(firstAt + MultiSessionPin::kGlobalWindowSecs - c.now);
    CHECK_EQ(last.lockoutSeconds, expected);
    // Everyone waits, the right PIN included, and nothing more is counted.
    CHECK_EQ(p.heldFor(QStringLiteral("new"), QStringLiteral("new")), expected);
    CHECK(p.check(kPin, kPin, QStringLiteral("new"), QStringLiteral("new")).result ==
          Result::RateLimited);
    // Until the oldest wrong try has left the window.
    c.now = firstAt + MultiSessionPin::kGlobalWindowSecs;
    CHECK_EQ(p.heldFor(QStringLiteral("new"), QStringLiteral("new")), 0);
    CHECK(p.check(kPin, kPin, QStringLiteral("new"), QStringLiteral("new")).result == Result::Ok);
}

void testResetEveryone()
{
    SECTION("multi-session PIN: a new code opens everybody's bucket, and only it");
    Clock c;
    MultiSessionPin p;
    p.setClockForTesting([&c]() { return c.now; });

    // A session's own ladder shut (3 wrong tries)...
    for (int i = 0; i < 3; ++i)
        p.check(kPin, kWrong, QStringLiteral("s"), QStringLiteral("a"));
    // ...and everybody's, by others.
    for (int i = 0; i < MultiSessionPin::kGlobalFailures; ++i) {
        const QString who = QStringLiteral("y%1").arg(i);
        p.check(kPin, kWrong, who, who);
    }
    CHECK(p.heldFor(QStringLiteral("new"), QStringLiteral("new")) > 0);

    p.resetEveryone();
    // Open for everybody again...
    CHECK_EQ(p.heldFor(QStringLiteral("new"), QStringLiteral("new")), 0);
    CHECK(p.check(kPin, kPin, QStringLiteral("new"), QStringLiteral("new")).result == Result::Ok);
    // ...but the session and the address that failed are still held.
    CHECK_EQ(p.heldFor(QStringLiteral("s"), QStringLiteral("elsewhere")), 30);
    CHECK_EQ(p.heldFor(QStringLiteral("other"), QStringLiteral("a")), 30);
    // And the count starts again: one wrong try does not shut everybody.
    const auto one = p.check(kPin, kWrong, QStringLiteral("z"), QStringLiteral("z"));
    CHECK(one.result == Result::Wrong);
    CHECK(!one.shutForEveryone);
    CHECK_EQ(p.heldFor(QStringLiteral("new"), QStringLiteral("new")), 0);
}

} // namespace

void run_multi_session_pin_tests()
{
    testRightAndWrong();
    testTheLadder();
    testEverybodysBucket();
    testResetEveryone();
}
