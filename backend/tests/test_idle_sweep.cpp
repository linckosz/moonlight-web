/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The idle timeout (server/IdleSweep.h, issue #68): a stream nobody used for
 * session_idle_timeout_minutes ends under --noadmin, with everything that
 * shares its app; and the seat of a device that joined and went without
 * leaving is freed.
 */
#include "test_framework.h"
#include "server/IdleSweep.h"

namespace {

constexpr qint64 kMin = 60 * 1000;

// A stream on a host where everyone shares the app.
IdleSweep::Stream shared(const char* host, qint64 lastInputMs, qint64 startedMs)
{
    IdleSweep::Stream s;
    s.group = IdleSweep::groupOf(QString::fromLatin1(host), false, true, QString());
    s.lastInputMs = lastInputMs;
    s.startedMs = startedMs;
    return s;
}

// A stream on a host where each device runs its own app: a device's own, or a
// guest's (an invitation's, or a device that joined).
IdleSweep::Stream onSeat(const char* host, bool ownerSlot, const char* uid, qint64 lastInputMs,
                         qint64 startedMs)
{
    IdleSweep::Stream s;
    s.group =
        IdleSweep::groupOf(QString::fromLatin1(host), true, ownerSlot, QString::fromLatin1(uid));
    s.lastInputMs = lastInputMs;
    s.startedMs = startedMs;
    return s;
}

void testScope()
{
    SECTION("idle sweep: the timeout applies under --noadmin only");
    CHECK_EQ(IdleSweep::effectiveMinutes(true, 30), 30);
    CHECK_EQ(IdleSweep::effectiveMinutes(false, 30), 0);
    CHECK_EQ(IdleSweep::effectiveMinutes(true, 0), 0);
    CHECK_EQ(IdleSweep::effectiveMinutes(false, 0), 0);
    // 0: never, whatever the streams.
    CHECK(IdleSweep::expiredGroups({shared("host-A", 0, 1)}, 1000 * kMin, 0, {}).isEmpty());
}

void testGroups()
{
    SECTION("idle sweep: a group ends when nobody used any of its streams for the time");
    using IdleSweep::expiredGroups;
    const qint64 now = 1000 * kMin;

    // Started 31 min ago, never used: ended. Used 10 min ago: kept.
    CHECK(expiredGroups({shared("host-A", 0, now - 31 * kMin)}, now, 30, {}) ==
          QStringList({"host-A"}));
    CHECK(
        expiredGroups({shared("host-A", now - 10 * kMin, now - 60 * kMin)}, now, 30, {}).isEmpty());
    // Exactly the time: ended; a moment before: kept.
    CHECK(expiredGroups({shared("host-A", now - 30 * kMin, 0)}, now, 30, {}) ==
          QStringList({"host-A"}));
    CHECK(expiredGroups({shared("host-A", now - 30 * kMin + 1, 0)}, now, 30, {}).isEmpty());

    // One device using the stream keeps everyone on the host up.
    CHECK(expiredGroups({shared("host-A", 0, now - 90 * kMin),
                         shared("host-A", now - kMin, now - 50 * kMin),
                         shared("host-A", now - 80 * kMin, now - 85 * kMin)},
                        now, 30, {})
              .isEmpty());

    // A view-only guest presses keys all along, but none of it is let through
    // and none of it counts (InputActivity): its stream reads as never used,
    // and with the owner idle, the host's stream ends.
    CHECK(expiredGroups({shared("host-A", now - 45 * kMin, now - 90 * kMin),
                         shared("host-A", 0, now - 40 * kMin)},
                        now, 30, {}) == QStringList({"host-A"}));

    // A start under way: nothing of its group ends.
    CHECK(expiredGroups({shared("host-A", 0, now - 40 * kMin)}, now, 30, {"host-A"}).isEmpty());

    // A time ahead of now (none should be: one clock, the server's) ends nothing.
    CHECK(expiredGroups({shared("host-A", now + 60 * kMin, 0)}, now, 30, {}).isEmpty());
    CHECK(expiredGroups({shared("host-A", 0, now + 60 * kMin)}, now, 30, {}).isEmpty());
    // Nothing up: nothing ends.
    CHECK(expiredGroups({}, now, 30, {}).isEmpty());
}

void testSeats()
{
    SECTION("idle sweep: where each device runs its own app, each seat on its own, guests keep "
            "them");
    using IdleSweep::expiredGroups;
    using IdleSweep::groupOf;
    const qint64 now = 1000 * kMin;
    const QString seat1 = QStringLiteral("host-B\ndev-1");
    const QString guests = QStringLiteral("host-B\n*");

    // The groups: a device's own seat by its uid, a guest by its host alone,
    // whatever its own uid (a guest's uid is its own, never the seat's).
    CHECK(groupOf("host-B", true, true, "dev-1").key == seat1);
    CHECK(!groupOf("host-B", true, true, "dev-1").guests);
    CHECK(groupOf("host-B", true, false, "guest-uid").key == guests);
    CHECK(groupOf("host-B", true, false, "other-guest").key ==
          groupOf("host-B", true, false, "guest-uid").key);
    CHECK(groupOf("host-B", true, false, "guest-uid").guests);
    CHECK(groupOf("host-A", false, false, "guest-uid").key == QStringLiteral("host-A"));
    CHECK(!groupOf("host-A", false, false, "guest-uid").guests);
    CHECK(IdleSweep::hostOf(guests) == QStringLiteral("host-B"));
    CHECK(IdleSweep::hostOf(seat1) == QStringLiteral("host-B"));

    // Two seats, one idle: that one alone ends, beside a shared host.
    CHECK(expiredGroups({onSeat("host-B", true, "dev-1", 0, now - 40 * kMin),
                         onSeat("host-B", true, "dev-2", now - 2 * kMin, now - 40 * kMin),
                         shared("host-A", 0, now - 40 * kMin)},
                        now, 30, {}) == QStringList({seat1, QStringLiteral("host-A")}));

    // The seat's owner idle, a guest of it busy: the seat stays, the guest too.
    CHECK(expiredGroups({onSeat("host-B", true, "dev-1", 0, now - 40 * kMin),
                         onSeat("host-B", false, "guest-uid", now - kMin, now - 40 * kMin)},
                        now, 30, {})
              .isEmpty());

    // The guests idle, a seat busy: the guests stay, as they may be watching it.
    CHECK(expiredGroups({onSeat("host-B", true, "dev-1", now - kMin, now - 40 * kMin),
                         onSeat("host-B", false, "guest-uid", 0, now - 40 * kMin)},
                        now, 30, {})
              .isEmpty());

    // Everybody idle on the host: the seat and the guests end.
    CHECK(expiredGroups({onSeat("host-B", true, "dev-1", 0, now - 40 * kMin),
                         onSeat("host-B", false, "guest-uid", 0, now - 40 * kMin)},
                        now, 30, {}) == QStringList({seat1, guests}));

    // A guest on another host keeps nothing here.
    CHECK(expiredGroups({onSeat("host-B", true, "dev-1", 0, now - 40 * kMin),
                         onSeat("host-C", false, "guest-uid", now - kMin, now - 40 * kMin)},
                        now, 30, {}) == QStringList({seat1}));
}

void testEmptySeats()
{
    SECTION("idle sweep: a joined seat with no stream for two minutes is freed");
    using IdleSweep::kEmptySeatMs;
    using IdleSweep::Seat;
    const qint64 t0 = 500 * kMin;
    const qint64 joined = 1'800'000'000;

    IdleSweep::EmptySeats watch;
    // Counted from the first sweep that finds it empty.
    CHECK(watch.abandoned({{5, false, false, joined}}, t0).isEmpty());
    CHECK(watch.abandoned({{5, false, false, joined}}, t0 + kEmptySeatMs - 1).isEmpty());
    CHECK(watch.abandoned({{5, false, false, joined}}, t0 + kEmptySeatMs) == QList<int>({5}));

    // A stream on it counts again from zero.
    IdleSweep::EmptySeats live;
    live.abandoned({{6, false, false, joined}}, t0);
    live.abandoned({{6, true, false, joined}}, t0 + kEmptySeatMs / 2);
    CHECK(live.abandoned({{6, false, false, joined}}, t0 + kEmptySeatMs).isEmpty());
    CHECK(live.abandoned({{6, false, false, joined}}, t0 + kEmptySeatMs + kEmptySeatMs / 2 - 1)
              .isEmpty());
    CHECK(live.abandoned({{6, false, false, joined}}, t0 + 2 * kEmptySeatMs) == QList<int>({6}));

    // A start under way for it: never freed, and counted again from zero.
    IdleSweep::EmptySeats pending;
    pending.abandoned({{7, false, false, joined}}, t0);
    CHECK(pending.abandoned({{7, false, true, joined}}, t0 + kEmptySeatMs).isEmpty());
    CHECK(pending.abandoned({{7, false, false, joined}}, t0 + kEmptySeatMs + 1).isEmpty());
    CHECK(pending.abandoned({{7, false, false, joined}}, t0 + 2 * kEmptySeatMs + 1) ==
          QList<int>({7}));

    // A new join on the seat counts again from zero.
    IdleSweep::EmptySeats again;
    again.abandoned({{8, false, false, joined}}, t0);
    CHECK(again.abandoned({{8, false, false, joined + 90}}, t0 + kEmptySeatMs).isEmpty());
    CHECK(again.abandoned({{8, false, false, joined + 90}}, t0 + 2 * kEmptySeatMs) ==
          QList<int>({8}));

    // A seat gone from the list is forgotten: back later, counted anew.
    IdleSweep::EmptySeats gone;
    gone.abandoned({{9, false, false, joined}}, t0);
    gone.abandoned({}, t0 + kEmptySeatMs / 2);
    CHECK(gone.abandoned({{9, false, false, joined}}, t0 + kEmptySeatMs).isEmpty());

    // Only the empty ones, among several.
    IdleSweep::EmptySeats several;
    several.abandoned({{2, false, false, joined}, {3, true, false, joined}}, t0);
    CHECK(several.abandoned({{2, false, false, joined}, {3, true, false, joined}},
                            t0 + kEmptySeatMs) == QList<int>({2}));
}

/// T24: outside a kiosk, with several devices on one stream, a stream its owner
/// left to its guests (held) ends after the idle time; the owner's own never;
/// nor one used since, nor a host with a start under way.
void testHeldStreamsOutsideAKiosk()
{
    const qint64 now = 1000 * kMin;
    const QSet<QString> none;
    // host-A: the owner streams still, nobody used it for 40 minutes.
    // host-B: held by guests, unused for 31 minutes. host-C: held, used 10 minutes ago.
    const QList<IdleSweep::Stream> live = {shared("host-A", now - 40 * kMin, now - 50 * kMin),
                                           shared("host-B", now - 31 * kMin, now - 60 * kMin),
                                           shared("host-C", now - 10 * kMin, now - 60 * kMin)};
    const QSet<QString> held = {QStringLiteral("host-B"), QStringLiteral("host-C")};
    CHECK(IdleSweep::sweptMinutes(false, true, 30) == 30);
    CHECK(IdleSweep::sweptGroups(false, true, 30, live, held, now, none) ==
          QStringList({QStringLiteral("host-B")}));
    // A start under way on host-B keeps it.
    CHECK(IdleSweep::sweptGroups(false, true, 30, live, held, now, {QStringLiteral("host-B")})
              .isEmpty());
}

/// T24b: never with 0 minutes, nor with the key off outside a kiosk.
void testHeldStreamsNever()
{
    const qint64 now = 1000 * kMin;
    const QList<IdleSweep::Stream> live = {shared("host-B", now - 90 * kMin, now - 90 * kMin)};
    const QSet<QString> held = {QStringLiteral("host-B")};
    CHECK(IdleSweep::sweptMinutes(false, true, 0) == 0);
    CHECK(IdleSweep::sweptGroups(false, true, 0, live, held, now, {}).isEmpty());
    CHECK(IdleSweep::sweptMinutes(false, false, 30) == 0);
    CHECK(IdleSweep::sweptGroups(false, false, 30, live, held, now, {}).isEmpty());
}

/// T24c: under --noadmin, as before: every group nobody used, held or not,
/// the key on or off.
void testAKioskAsBefore()
{
    const qint64 now = 1000 * kMin;
    const QList<IdleSweep::Stream> live = {shared("host-A", now - 40 * kMin, now - 50 * kMin),
                                           shared("host-B", now - 31 * kMin, now - 60 * kMin)};
    const QStringList before = IdleSweep::expiredGroups(live, now, 30, {});
    CHECK(before == QStringList({QStringLiteral("host-A"), QStringLiteral("host-B")}));
    for (const bool keyOn : {true, false}) {
        CHECK(IdleSweep::sweptMinutes(true, keyOn, 30) == 30);
        CHECK(IdleSweep::sweptGroups(true, keyOn, 30, live, {}, now, {}) == before);
    }
    CHECK(IdleSweep::sweptMinutes(true, true, 0) == 0);
}

} // namespace

void run_idle_sweep_tests()
{
    testScope();
    testGroups();
    testSeats();
    testEmptySeats();
    testHeldStreamsOutsideAKiosk();
    testHeldStreamsNever();
    testAKioskAsBefore();
}
