/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The tries at multi_session_pin (server/MultiSessionPin.h, issue #68): the
 * PIN is the settings file's and never moves; what is kept is who tried it,
 * in three buckets — the session's, the address's, and everybody's.
 */
#include "test_framework.h"
#include "server/MultiSessionPin.h"

namespace {

using Result = MultiSessionPin::Result;

const QString kPin = QStringLiteral("482913");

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
    // Spaces are ignored, as the page shows the PIN in two groups.
    CHECK(p.check(kPin, QStringLiteral("482 913"), QStringLiteral("s1"), QStringLiteral("a1"))
              .result == Result::Ok);
    const auto wrong =
        p.check(kPin, QStringLiteral("000000"), QStringLiteral("s1"), QStringLiteral("a1"));
    CHECK(wrong.result == Result::Wrong);
    CHECK_EQ(wrong.remainingAttempts, 2);
    // Nothing typed is a wrong try, never a match.
    CHECK(p.check(kPin, QString(), QStringLiteral("s2"), QStringLiteral("a2")).result ==
          Result::Wrong);
    // A longer or shorter string that starts with the PIN is not it.
    CHECK(p.check(kPin, kPin + QStringLiteral("0"), QStringLiteral("s3"), QStringLiteral("a3"))
              .result == Result::Wrong);
    CHECK(p.check(kPin, kPin.left(5), QStringLiteral("s4"), QStringLiteral("a4")).result ==
          Result::Wrong);
    // No PIN set: nothing to try, nothing counted.
    CHECK(p.check(QString(), QStringLiteral("123456"), QStringLiteral("s5"), QStringLiteral("a5"))
              .result == Result::NoPin);
    CHECK_EQ(p.heldFor(QStringLiteral("s5"), QStringLiteral("a5")), 0);
}

void testTheLadder()
{
    SECTION("multi-session PIN: the session's and the address's ladder");
    Clock c;
    MultiSessionPin p;
    p.setClockForTesting([&c]() { return c.now; });

    for (int i = 0; i < 3; ++i)
        p.check(kPin, QStringLiteral("111111"), QStringLiteral("s"), QStringLiteral("a"));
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
    CHECK(
        p.check(kPin, QStringLiteral("111111"), QStringLiteral("s"), QStringLiteral("a")).result ==
        Result::Wrong);
    CHECK_EQ(p.heldFor(QStringLiteral("s"), QStringLiteral("a")), 30);
    CHECK(
        p.check(kPin, QStringLiteral("111111"), QStringLiteral("s"), QStringLiteral("a")).result ==
        Result::RateLimited);
    // ...so the fifth wrong try, once it opens, reaches the next rung.
    c.now += 31;
    CHECK(
        p.check(kPin, QStringLiteral("111111"), QStringLiteral("s"), QStringLiteral("a")).result ==
        Result::Wrong);
    CHECK_EQ(p.heldFor(QStringLiteral("s"), QStringLiteral("a")), 120);

    // The buckets age out an hour after their last failure.
    c.now += 3601;
    CHECK_EQ(p.heldFor(QStringLiteral("s"), QStringLiteral("a")), 0);
    const auto fresh =
        p.check(kPin, QStringLiteral("111111"), QStringLiteral("s"), QStringLiteral("a"));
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
        CHECK(p.check(kPin, QStringLiteral("111111"), who, who).result == Result::Wrong);
        c.now += 1;
    }
    CHECK_EQ(p.heldFor(QStringLiteral("new"), QStringLiteral("new")), 0);
    const qint64 firstAt = 1'800'000'000;
    const auto last =
        p.check(kPin, QStringLiteral("111111"), QStringLiteral("x-last"), QStringLiteral("x-last"));
    CHECK(last.result == Result::Wrong);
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

} // namespace

void run_multi_session_pin_tests()
{
    testRightAndWrong();
    testTheLadder();
    testEverybodysBucket();
}
