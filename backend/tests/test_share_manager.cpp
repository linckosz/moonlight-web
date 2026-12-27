/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * Session sharing: the state machine and the credentials that guard it.
 *
 * A share link is expected to travel over chat apps and screenshots, so what is
 * verified here is mostly what must NOT happen: a wrong PIN never gets in, a
 * revoked activation never comes back, a stream dropping never ends a share,
 * and permissions never change once a player could be acting on them.
 */
#include "test_framework.h"

#include "server/ShareManager.h"

#include <QDateTime>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QStandardPaths>
#include <QString>
#include <QVector>

#include <type_traits>
#include <utility>

namespace {

const int kSlot = ShareManager::kFirstSlot;

// A share is always bound to the host the owner is streaming; these stand in for
// that context wherever a test does not care which host it is.
const QString kHost = QStringLiteral("host-uuid-A");
const int kApp = 42;
/// The lifetime every test but the TTL one takes for granted.
const qint64 kTtl = ShareManager::kTtlSecs;

/// A manager as it would be on a fresh install. The state file is removed
/// first, so remembered permissions from an earlier test — or from an earlier
/// run of this binary — cannot leak in. (The caller runs with QStandardPaths
/// test mode on, so this never touches the real profile.)
ShareManager* freshManager()
{
    QFile::remove(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                  QStringLiteral("/share.json"));
    return new ShareManager();
}

void test_activation_mints_distinct_secrets()
{
    SECTION("share: activation mints a distinct link and PIN each time");
    ShareManager* mgr = freshManager();

    QString token1, pin1;
    ShareManager::SlotStatus st1;
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, token1, pin1, st1));
    CHECK(st1.state == ShareManager::State::Shared);
    // 32 random bytes, base64url, unpadded.
    CHECK(token1.size() >= 40);
    CHECK_EQ(pin1.size(), 6);
    CHECK(pin1.toInt() >= 0);

    QString token2, pin2;
    ShareManager::SlotStatus st2;
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, token2, pin2, st2));
    CHECK(token1 != token2);
    // Re-sharing kills the old link outright — that is the only way to change
    // the permissions, so it must not leave the previous one usable.
    CHECK(!mgr->tokenIsLive(token1));
    CHECK(mgr->tokenIsLive(token2));

    // A slot outside the player range is not a slot.
    QString t3, p3;
    ShareManager::SlotStatus s3;
    CHECK(!mgr->activate(0, kHost, kApp, kTtl, t3, p3, s3));
    CHECK(!mgr->activate(ShareManager::kLastSlot + 1, kHost, kApp, kTtl, t3, p3, s3));
    // And an activation with no host to bind to is refused: an unbound link is
    // exactly the cross-host hole the binding closes.
    CHECK(!mgr->activate(kSlot, QString(), kApp, kTtl, t3, p3, s3));

    delete mgr;
}

void test_pin_is_required_and_bound_to_the_link()
{
    SECTION("share: the PIN is the second factor, and it is per-activation");
    ShareManager* mgr = freshManager();

    QString token, pin;
    ShareManager::SlotStatus st;
    mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st);

    // The link alone opens nothing.
    ShareManager::PinOutcome wrong = mgr->redeemPin(token, QStringLiteral("000000"), "1.2.3.4");
    if (pin == QStringLiteral("000000")) wrong.result = ShareManager::PinResult::Invalid; // 1e-6
    CHECK(wrong.result != ShareManager::PinResult::Ok);
    CHECK(wrong.cookie.isEmpty());

    // The PIN alone opens nothing either.
    const ShareManager::PinOutcome noToken = mgr->redeemPin(QStringLiteral("nope"), pin, "1.2.3.5");
    CHECK(noToken.result == ShareManager::PinResult::Invalid);

    // Both together do.
    const ShareManager::PinOutcome ok = mgr->redeemPin(token, pin, "1.2.3.6");
    CHECK(ok.result == ShareManager::PinResult::Ok);
    CHECK_EQ(ok.slot, kSlot);
    CHECK(!ok.cookie.isEmpty());
    CHECK_EQ(mgr->slotForCookie(ok.cookie), kSlot);

    // Who joins: this activation on this device. Another cookie is someone else.
    const QString joiner = mgr->joinIdentity(kSlot, ok.cookie);
    CHECK(!joiner.isEmpty());
    CHECK_EQ(mgr->joinIdentity(kSlot, ok.cookie), joiner);
    CHECK(mgr->joinIdentity(kSlot, QStringLiteral("another-device")) != joiner);
    CHECK(mgr->joinIdentity(kSlot, QString()).isEmpty());

    // A cookie is worthless once the owner re-shares, and the new activation
    // is a new joiner even for the same cookie: the last guest's Sunshine
    // session is never handed on (startPlayerStream).
    QString token2, pin2;
    mgr->activate(kSlot, kHost, kApp, kTtl, token2, pin2, st);
    CHECK_EQ(mgr->slotForCookie(ok.cookie), -1);
    CHECK(mgr->joinIdentity(kSlot, ok.cookie) != joiner);

    delete mgr;
}

void test_pin_bruteforce_kills_the_activation()
{
    SECTION("share: repeated wrong PINs destroy the invitation, never open it");
    ShareManager* mgr = freshManager();

    QString token, pin;
    ShareManager::SlotStatus st;
    mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st);

    // Each attempt comes from its own bucket so the per-caller lockout never
    // fires — this is the attacker with a botnet, and the per-activation
    // counter is what stops them.
    for (int i = 0; i < ShareManager::kMaxPinFailures; ++i) {
        const QString wrong =
            QStringLiteral("%1").arg((pin.toInt() + i + 1) % 1000000, 6, 10, QLatin1Char('0'));
        const ShareManager::PinOutcome out =
            mgr->redeemPin(token, wrong, QStringLiteral("10.0.0.%1").arg(i));
        CHECK(out.result != ShareManager::PinResult::Ok);
    }

    // The invitation is gone — even the real PIN is now useless.
    CHECK(!mgr->tokenIsLive(token));
    CHECK(mgr->state(kSlot) == ShareManager::State::Off);
    const ShareManager::PinOutcome late = mgr->redeemPin(token, pin, "10.0.1.1");
    CHECK(late.result == ShareManager::PinResult::Invalid);

    delete mgr;
}

void test_rate_limit_locks_a_single_caller()
{
    SECTION("share: one caller hammering gets locked out");
    ShareManager* mgr = freshManager();

    QString token, pin;
    ShareManager::SlotStatus st;
    mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st);

    bool sawLockout = false;
    for (int i = 0; i < 4; ++i) {
        const QString wrong =
            QStringLiteral("%1").arg((pin.toInt() + i + 1) % 1000000, 6, 10, QLatin1Char('0'));
        const ShareManager::PinOutcome out = mgr->redeemPin(token, wrong, "203.0.113.9");
        if (out.result == ShareManager::PinResult::RateLimited) sawLockout = true;
    }
    CHECK(sawLockout);

    // And the lockout answers before the PIN is even looked at, so a correct
    // PIN does not slip through the tier.
    const ShareManager::PinOutcome blocked = mgr->redeemPin(token, pin, "203.0.113.9");
    CHECK(blocked.result == ShareManager::PinResult::RateLimited);

    delete mgr;
}

void test_access_level_reads_both_flags()
{
    SECTION("share: the access badge is a table over both flags");
    ShareManager::Permissions p;
    CHECK_EQ(p.accessLevel(), QStringLiteral("viewer"));
    p.gamepad = true;
    CHECK_EQ(p.accessLevel(), QStringLiteral("gamer"));
    // Keyboard and mouse without a gamepad is its own thing. Reporting it as
    // "full" promised the owner a gamepad they had not granted.
    p.gamepad = false;
    p.keyboardMouse = true;
    CHECK_EQ(p.accessLevel(), QStringLiteral("desktop"));
    p.gamepad = true;
    CHECK_EQ(p.accessLevel(), QStringLiteral("full"));
}

void test_permissions_follow_the_board_live()
{
    SECTION("share: permissions move at any time, and the worker is told");
    ShareManager* mgr = freshManager();

    QVector<QPair<bool, bool>> pushed;
    QObject::connect(mgr, &ShareManager::permissionsChanged,
                     [&pushed](int, bool gamepad, bool km, bool) { pushed.append({gamepad, km}); });

    QString token, pin;
    ShareManager::SlotStatus st;
    mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st);

    // A fresh share starts as viewer — the safe default, not the last one.
    CHECK(!st.permissions.gamepad);
    CHECK(!st.permissions.keyboardMouse);

    ShareManager::Permissions gamer;
    gamer.gamepad = true;
    CHECK(mgr->setPermissions(kSlot, gamer));
    CHECK_EQ(mgr->permissions(kSlot).accessLevel(), QStringLiteral("gamer"));
    CHECK_EQ(pushed.size(), 1);

    // Nothing freezes on a join any more: the guest streaming is precisely when
    // the owner is most likely to want to hand them the keyboard — or take it
    // back — and neither should cost them their picture.
    mgr->setStreaming(kSlot, true);
    ShareManager::Permissions full;
    full.gamepad = true;
    full.keyboardMouse = true;
    CHECK(mgr->setPermissions(kSlot, full));
    CHECK_EQ(mgr->permissions(kSlot).accessLevel(), QStringLiteral("full"));
    CHECK_EQ(pushed.size(), 2);

    // Demotion travels the same way, and is what releases the held keys.
    CHECK(mgr->setPermissions(kSlot, ShareManager::Permissions{}));
    CHECK_EQ(mgr->permissions(kSlot).accessLevel(), QStringLiteral("viewer"));
    CHECK_EQ(pushed.size(), 3);

    // Setting the same thing twice is not a change: a worker woken for nothing
    // would release the guest's held keys for nothing.
    CHECK(mgr->setPermissions(kSlot, ShareManager::Permissions{}));
    CHECK_EQ(pushed.size(), 3);

    // An Off slot takes the choice too: it is what the next START will be
    // minted with. Refusing it here is what let the board's poll repaint a tick
    // the owner had just made — the server had never been told.
    const int idle = ShareManager::kFirstSlot + 1;
    CHECK(mgr->setPermissions(idle, full));
    CHECK_EQ(mgr->permissions(idle).accessLevel(), QStringLiteral("full"));
    // No worker exists on an idle slot, so nothing was pushed anywhere.
    CHECK_EQ(pushed.size(), 3);

    QString idleToken, idlePin;
    ShareManager::SlotStatus idleStatus;
    mgr->activate(idle, kHost, kApp, kTtl, idleToken, idlePin, idleStatus);
    CHECK_EQ(idleStatus.permissions.accessLevel(), QStringLiteral("full"));

    // The next share remembers the last choice as its starting point.
    mgr->setStreaming(kSlot, false);
    CHECK(mgr->setPermissions(kSlot, gamer));
    QString token2, pin2;
    ShareManager::SlotStatus st2;
    mgr->activate(kSlot, kHost, kApp, kTtl, token2, pin2, st2);
    CHECK(st2.permissions.gamepad);
    CHECK(!st2.permissions.keyboardMouse);

    delete mgr;
}

void test_hid_box_rides_with_the_gamepad()
{
    SECTION("share: the HID box travels to the worker, and only with the gamepad");

    // Absent (a file or a page from before the box) is no passthrough, and so
    // is one without the gamepad: the device would reach the game while the
    // guest's own controller is refused.
    CHECK(!ShareManager::Permissions::fromJson(QJsonObject{{"gamepad", true}}).hid);
    CHECK(!ShareManager::Permissions::fromJson(QJsonObject{{"hid", true}}).hid);
    const ShareManager::Permissions wheel =
        ShareManager::Permissions::fromJson(QJsonObject{{"gamepad", true}, {"hid", true}});
    CHECK(wheel.hid);
    CHECK(ShareManager::Permissions::fromJson(wheel.toJson()) == wheel);
    // Not a badge of its own: a gamer with a wheel is still a gamer.
    CHECK_EQ(wheel.accessLevel(), QStringLiteral("gamer"));

    ShareManager* mgr = freshManager();
    QVector<bool> pushed;
    QObject::connect(mgr, &ShareManager::permissionsChanged,
                     [&pushed](int, bool, bool, bool hid) { pushed.append(hid); });

    QString token, pin;
    ShareManager::SlotStatus st;
    mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st);
    CHECK(!st.permissions.hid);

    ShareManager::Permissions gamer;
    gamer.gamepad = true;
    CHECK(mgr->setPermissions(kSlot, gamer));
    // The box alone is a change, and the worker hears it: it is what plugs
    // the guest's wheel in on the host, or pulls it out.
    CHECK(mgr->setPermissions(kSlot, wheel));
    CHECK(mgr->setPermissions(kSlot, gamer));
    CHECK_EQ(pushed.size(), 3);
    CHECK(!pushed.at(0));
    CHECK(pushed.at(1));
    CHECK(!pushed.at(2));

    // Remembered for the next opening and across a restart, like the others.
    CHECK(mgr->setPermissions(kSlot, wheel));
    delete mgr;
    auto* restarted = new ShareManager();
    CHECK(restarted->permissions(kSlot).hid);
    restarted->deactivateAll(ShareManager::EndReason::OwnerStop);
    delete restarted;
}

void test_one_device_per_invitation()
{
    SECTION("share: a forwarded link buys no second seat, and shows up");
    ShareManager* mgr = freshManager();

    QString token, pin;
    ShareManager::SlotStatus st;
    mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st);
    CHECK(mgr->state(kSlot) == ShareManager::State::Shared);

    // Nobody has spent the PIN yet, so the join page still has a PIN to ask for.
    CHECK(!mgr->isBound(kSlot));

    const ShareManager::PinOutcome first =
        mgr->redeemPin(token, pin, "192.0.2.10", QStringLiteral("Mozilla/5.0 Chrome Windows"));
    CHECK(first.result == ShareManager::PinResult::Ok);
    // From here every correct PIN is answered AlreadyBound, so the join page
    // stops offering the form and shows the dead-link screen instead.
    CHECK(mgr->isBound(kSlot));
    // Spending the PIN is what makes a row Binded — not streaming.
    CHECK(mgr->state(kSlot) == ShareManager::State::Binded);
    CHECK(!mgr->isStreaming(kSlot));

    // The same PIN, elsewhere. Right secret, wrong device: refused, and not
    // counted as a wrong PIN — ten of these must not destroy the invitation the
    // legitimate guest is using.
    for (int i = 0; i < ShareManager::kMaxPinFailures + 2; ++i) {
        const ShareManager::PinOutcome again =
            mgr->redeemPin(token, pin, QStringLiteral("192.0.2.%1").arg(20 + i),
                           QStringLiteral("Mozilla/5.0 Firefox Linux"));
        CHECK(again.result == ShareManager::PinResult::AlreadyBound);
        CHECK(again.cookie.isEmpty());
    }
    CHECK(mgr->tokenIsLive(token));
    CHECK_EQ(mgr->slotForCookie(first.cookie), kSlot);

    // And the owner can see it happened — the thing that was invisible before.
    const ShareManager::SlotStatus row = mgr->status().at(kSlot - ShareManager::kFirstSlot);
    CHECK_EQ(row.devices.size(), 1);
    CHECK(row.devices.at(0).userAgent.contains(QStringLiteral("Chrome")));
    CHECK(row.lastRefusedAt > 0);
    CHECK(row.lastRefusedAgent.contains(QStringLiteral("Firefox")));

    // Re-opening the row clears the binding: that is how a guest who changed
    // browser gets back in.
    QString token2, pin2;
    mgr->activate(kSlot, kHost, kApp, kTtl, token2, pin2, st);
    CHECK(mgr->state(kSlot) == ShareManager::State::Shared);
    CHECK_EQ(mgr->slotForCookie(first.cookie), -1);
    CHECK(!mgr->isBound(kSlot));
    const ShareManager::PinOutcome fresh = mgr->redeemPin(token2, pin2, "192.0.2.99");
    CHECK(fresh.result == ShareManager::PinResult::Ok);

    delete mgr;
}

void test_lifetime_is_per_player()
{
    SECTION("share: each invitation carries its own lifetime");
    ShareManager* mgr = freshManager();

    QString token, pin;
    ShareManager::SlotStatus st;

    // Only the offered lifetimes. Anything else arrives from a browser.
    CHECK(!mgr->activate(kSlot, kHost, kApp, 1234, token, pin, st));
    CHECK(!ShareManager::isValidTtl(7200));
    CHECK(ShareManager::isValidTtl(3600));
    CHECK(ShareManager::isValidTtl(48 * 3600));
    CHECK(ShareManager::isValidTtl(0));

    CHECK(mgr->activate(kSlot, kHost, kApp, 24 * 3600, token, pin, st));
    CHECK_EQ(st.ttlSecs, qint64(24 * 3600));
    CHECK(st.expiresAt > 0);

    const qint64 now = QDateTime::currentSecsSinceEpoch();

    // Counted from now, so a fresh 24 h invitation set to 8 h has 8 h left.
    CHECK(mgr->setTtl(kSlot, 8 * 3600));
    CHECK(qAbs(mgr->expiresAt(kSlot) - (now + 8 * 3600)) <= 2);

    // And it only ever shortens. Asking for 24 h back does not buy the link a
    // day it never had; measuring from the opening instead would make the same
    // gesture mean "expire now" on an old invitation and "add hours" on a new
    // one.
    CHECK(mgr->setTtl(kSlot, 24 * 3600));
    CHECK(qAbs(mgr->expiresAt(kSlot) - (now + 8 * 3600)) <= 2);
    CHECK_EQ(mgr->ttlSecs(kSlot), qint64(24 * 3600)); // the slider still moved

    // Unlimited on a dated invitation is an extension, so it is refused the
    // same way. It stays reachable at START, which is where it belongs.
    CHECK(mgr->setTtl(kSlot, 0));
    CHECK(qAbs(mgr->expiresAt(kSlot) - (now + 8 * 3600)) <= 2);

    CHECK(!mgr->setTtl(kSlot, 99));

    // An invitation opened unlimited has no deadline for the sweep to invent,
    // and can still be cut short afterwards.
    QString t2, p2;
    CHECK(mgr->activate(kSlot, kHost, kApp, 0, t2, p2, st));
    CHECK_EQ(mgr->expiresAt(kSlot), qint64(0));
    CHECK(mgr->tokenIsLive(t2));
    CHECK(mgr->setTtl(kSlot, 4 * 3600));
    CHECK(qAbs(mgr->expiresAt(kSlot) - (now + 4 * 3600)) <= 2);
    delete mgr;

    // The deadline survives a restart, not just the lifetime that produced it.
    auto* restarted = new ShareManager();
    CHECK(qAbs(restarted->expiresAt(kSlot) - (now + 4 * 3600)) <= 2);
    CHECK_EQ(restarted->ttlSecs(kSlot), qint64(4 * 3600));
    restarted->deactivateAll(ShareManager::EndReason::OwnerStop);
    delete restarted;
}

void test_rows_can_be_named()
{
    SECTION("share: the board's rows carry the owner's own labels");
    ShareManager* mgr = freshManager();

    CHECK(mgr->name(kSlot).isEmpty()); // empty means "Player N"
    CHECK(mgr->setName(kSlot, QStringLiteral("  Léo  ")));
    CHECK_EQ(mgr->name(kSlot), QStringLiteral("Léo"));

    // Long enough for a name, and no longer.
    mgr->setName(kSlot, QString(200, QLatin1Char('x')));
    CHECK_EQ(mgr->name(kSlot).size(), ShareManager::kMaxNameLength);

    // Control characters never reach the board's markup.
    mgr->setName(kSlot, QStringLiteral("a\nb\tc"));
    CHECK_EQ(mgr->name(kSlot), QStringLiteral("a b c"));

    mgr->setName(kSlot, QStringLiteral("Marie"));
    CHECK(!mgr->setName(0, QStringLiteral("nope"))); // the owner slots are not ours
    delete mgr;

    // Names are settings, not credentials: they outlive both restarts and the
    // invitations they were typed next to.
    auto* restarted = new ShareManager();
    CHECK_EQ(restarted->name(kSlot), QStringLiteral("Marie"));
    delete restarted;
}

void test_a_dropped_stream_does_not_end_the_share()
{
    SECTION("share: only an owner action ends an invitation");
    ShareManager* mgr = freshManager();

    QString token, pin;
    ShareManager::SlotStatus st;
    mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st);

    mgr->setStreaming(kSlot, true);
    CHECK(mgr->isStreaming(kSlot));
    CHECK_EQ(mgr->streamingCount(), 1);

    // The player's connection drops (tab closed, ICE dead, host hiccup).
    mgr->setStreaming(kSlot, false);
    CHECK(!mgr->isStreaming(kSlot));
    CHECK_EQ(mgr->streamingCount(), 0);
    CHECK(mgr->tokenIsLive(token));

    // The owner clicking the row is what ends it.
    CHECK(mgr->deactivate(kSlot, ShareManager::EndReason::OwnerToggle));
    CHECK(mgr->state(kSlot) == ShareManager::State::Off);
    CHECK(!mgr->tokenIsLive(token));
    CHECK(!mgr->deactivate(kSlot, ShareManager::EndReason::OwnerToggle));

    delete mgr;
}

void test_revoking_a_live_stream_asks_for_a_disconnect()
{
    SECTION("share: revoking a streaming slot tells the stream to end");
    ShareManager* mgr = freshManager();

    QVector<QPair<int, int>> disconnects;
    QObject::connect(mgr, &ShareManager::playerMustDisconnect,
                     [&disconnects](int slot, int reason) { disconnects.append({slot, reason}); });

    QString token, pin;
    ShareManager::SlotStatus st;
    mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st);

    // Nothing streaming → nothing to disconnect.
    mgr->deactivate(kSlot, ShareManager::EndReason::OwnerToggle);
    CHECK_EQ(disconnects.size(), 0);

    mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st);
    mgr->setStreaming(kSlot, true);
    mgr->deactivate(kSlot, ShareManager::EndReason::OwnerStop);
    CHECK_EQ(disconnects.size(), 1);
    if (disconnects.size() == 1) {
        CHECK_EQ(disconnects.at(0).first, kSlot);
        CHECK_EQ(disconnects.at(0).second, static_cast<int>(ShareManager::EndReason::OwnerStop));
    }

    delete mgr;
}

void test_slots_are_independent()
{
    SECTION("share: one player's link never opens another's slot");
    ShareManager* mgr = freshManager();

    QString tokenA, pinA, tokenB, pinB;
    ShareManager::SlotStatus st;
    mgr->activate(ShareManager::kFirstSlot, kHost, kApp, kTtl, tokenA, pinA, st);
    mgr->activate(ShareManager::kFirstSlot + 1, kHost, kApp, kTtl, tokenB, pinB, st);

    // The right link with the wrong PIN is still refused.
    const ShareManager::PinOutcome crossed = mgr->redeemPin(tokenA, pinB, "198.51.100.1");
    CHECK(crossed.result == ShareManager::PinResult::Invalid);

    const ShareManager::PinOutcome a = mgr->redeemPin(tokenA, pinA, "198.51.100.2");
    const ShareManager::PinOutcome b = mgr->redeemPin(tokenB, pinB, "198.51.100.3");
    CHECK_EQ(a.slot, ShareManager::kFirstSlot);
    CHECK_EQ(b.slot, ShareManager::kFirstSlot + 1);
    CHECK_EQ(mgr->slotForCookie(a.cookie), ShareManager::kFirstSlot);
    CHECK_EQ(mgr->slotForCookie(b.cookie), ShareManager::kFirstSlot + 1);

    // The link, not the cookie, is what names the player: the routes resolve
    // the slot from the token and then demand that the cookie agree. Without
    // that, a browser still holding A's cookie would be read as A when it
    // opens B's link — and shown A's state.
    CHECK_EQ(mgr->slotForToken(tokenA), ShareManager::kFirstSlot);
    CHECK_EQ(mgr->slotForToken(tokenB), ShareManager::kFirstSlot + 1);
    CHECK(mgr->slotForCookie(a.cookie) != mgr->slotForToken(tokenB));
    CHECK_EQ(mgr->slotForToken(QStringLiteral("not-a-token")), -1);

    // Ending everything ends everything.
    mgr->deactivateAll(ShareManager::EndReason::OwnerStop);
    CHECK_EQ(mgr->slotForCookie(a.cookie), -1);
    CHECK_EQ(mgr->slotForCookie(b.cookie), -1);

    delete mgr;
}

void test_persistence_survives_a_restart()
{
    SECTION("share: a live invitation outlives a restart");
    ShareManager* mgr = freshManager();

    QString token, pin;
    ShareManager::SlotStatus st;
    mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st);
    ShareManager::Permissions p;
    p.gamepad = true;
    mgr->setPermissions(kSlot, p);
    const ShareManager::PinOutcome ok = mgr->redeemPin(token, pin, "192.0.2.7");
    CHECK(ok.result == ShareManager::PinResult::Ok);
    mgr->setStreaming(kSlot, true);
    delete mgr;

    // A restart is not an owner action, so the link keeps working — but the
    // worker died with the process, so nothing is streaming any more.
    auto* restarted = new ShareManager();
    CHECK(restarted->tokenIsLive(token));
    // Still Binded: the device that spent the PIN is remembered, so the guest
    // comes back without being asked for it again.
    CHECK(restarted->state(kSlot) == ShareManager::State::Binded);
    CHECK_EQ(restarted->streamingCount(), 0);
    CHECK_EQ(restarted->slotForCookie(ok.cookie), kSlot);
    CHECK(restarted->permissions(kSlot).gamepad);

    restarted->deactivateAll(ShareManager::EndReason::OwnerStop);
    delete restarted;

    // Revoked before the restart stays revoked after it.
    auto* again = new ShareManager();
    CHECK(!again->tokenIsLive(token));
    delete again;
}

void test_clear_secrets_are_memory_only()
{
    SECTION("share: the clear link and PIN never touch the disk");
    ShareManager* mgr = freshManager();

    QString token, pin;
    ShareManager::SlotStatus st;
    mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st);

    // The owner reopening the popin gets the same pair back, not a new one.
    QString again, againPin;
    CHECK(mgr->secrets(kSlot, again, againPin));
    CHECK_EQ(again, token);
    CHECK_EQ(againPin, pin);

    // Another slot has nothing to show.
    QString other, otherPin;
    CHECK(!mgr->secrets(ShareManager::kFirstSlot + 1, other, otherPin));
    delete mgr;

    // The invitation itself survives a restart — its clear pair does not,
    // because share.json only ever held the digests.
    auto* restarted = new ShareManager();
    CHECK(restarted->tokenIsLive(token));
    QString lostToken, lostPin;
    CHECK(!restarted->secrets(kSlot, lostToken, lostPin));
    CHECK(lostToken.isEmpty());
    CHECK(lostPin.isEmpty());

    // Revoking wipes them for good.
    restarted->deactivateAll(ShareManager::EndReason::OwnerStop);
    CHECK(!restarted->secrets(kSlot, lostToken, lostPin));
    delete restarted;
}

void test_share_is_bound_to_its_host()
{
    SECTION("share: an activation is bound to one host, and only that host");
    ShareManager* mgr = freshManager();

    // Off slots name no host.
    CHECK(mgr->hostForSlot(kSlot).isEmpty());
    CHECK_EQ(mgr->appForSlot(kSlot), -1);

    QString token, pin;
    ShareManager::SlotStatus st;
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st));
    CHECK_EQ(mgr->hostForSlot(kSlot), kHost);
    CHECK_EQ(mgr->appForSlot(kSlot), kApp);

    // Re-sharing rebinds to whatever host is up at that moment.
    QString token2, pin2;
    CHECK(mgr->activate(kSlot, QStringLiteral("host-uuid-B"), 7, kTtl, token2, pin2, st));
    CHECK_EQ(mgr->hostForSlot(kSlot), QStringLiteral("host-uuid-B"));
    CHECK_EQ(mgr->appForSlot(kSlot), 7);
    delete mgr;

    // The binding outlives a restart — a link handed out on host B must still
    // resolve to host B, never to whatever is up next.
    auto* restarted = new ShareManager();
    CHECK_EQ(restarted->hostForSlot(kSlot), QStringLiteral("host-uuid-B"));
    CHECK_EQ(restarted->appForSlot(kSlot), 7);

    // Revoking drops the binding with everything else.
    restarted->deactivate(kSlot, ShareManager::EndReason::OwnerToggle);
    CHECK(restarted->hostForSlot(kSlot).isEmpty());
    CHECK_EQ(restarted->appForSlot(kSlot), -1);
    delete restarted;
}

/// Whether ShareManager still has a way to set the guests' picture height.
template <typename T, typename = void> struct HasFeedHeightSetter : std::false_type
{};
template <typename T>
struct HasFeedHeightSetter<T, std::void_t<decltype(std::declval<T&>().setFeedHeight(1440))>>
    : std::true_type
{};

void test_guests_picture_height()
{
    SECTION("share: the guests' picture is always Auto, with nothing to set it");
    static_assert(!HasFeedHeightSetter<ShareManager>::value,
                  "the guests' picture height has no setter");
    ShareManager* mgr = freshManager();
    CHECK_EQ(mgr->feedHeight(), ShareManager::kFeedAuto);
    CHECK(mgr->setName(kSlot, QStringLiteral("Den"))); // anything that saves
    delete mgr;

    // What it writes reads as Auto to a build from before, too.
    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                         QStringLiteral("/share.json");
    QFile f(path);
    CHECK(f.open(QIODevice::ReadOnly));
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
    CHECK_EQ(root.value(QStringLiteral("feedAuto")).toBool(false), true);
    CHECK_EQ(root.value(QStringLiteral("feedHeight")).toInt(), 1080);

    auto* restarted = new ShareManager();
    CHECK_EQ(restarted->feedHeight(), ShareManager::kFeedAuto);
    delete restarted;
}

void test_guests_picture_height_from_any_file()
{
    SECTION("share: any feedHeight a file holds, valid or not, reads as Auto");
    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                         QStringLiteral("/share.json");
    const auto written = [&path](const QJsonObject& extra) {
        QJsonObject root{{QStringLiteral("slots"), QJsonArray()}};
        for (auto it = extra.begin(); it != extra.end(); ++it)
            root.insert(it.key(), it.value());
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        f.write(QJsonDocument(root).toJson());
        return true;
    };
    const QList<QJsonObject> files{
        {{QStringLiteral("feedHeight"), 720}},
        {{QStringLiteral("feedHeight"), 1440}},
        {{QStringLiteral("feedHeight"), 1440}, {QStringLiteral("feedAuto"), false}},
        {{QStringLiteral("feedHeight"), 1080}},
        {{QStringLiteral("feedHeight"), 2160}},
        {{QStringLiteral("feedHeight"), -1}},
        {{QStringLiteral("feedHeight"), 1e12}},
        {{QStringLiteral("feedHeight"), QStringLiteral("1440")}},
        {{QStringLiteral("feedHeight"), QJsonArray{1440}}},
        {{QStringLiteral("feedAuto"), QStringLiteral("no")}},
        {},
    };
    for (const QJsonObject& extra : files) {
        CHECK(written(extra));
        auto* mgr = new ShareManager();
        CHECK_EQ(mgr->feedHeight(), ShareManager::kFeedAuto);
        delete mgr;
    }
    QFile::remove(path);
}

void test_guest_ladder_steps_once_a_minute()
{
    SECTION("share: a guest's ladder relaunches its leg once a minute at most");
    ShareManager* mgr = freshManager();
    const qint64 t0 = 1000000;
    // Off: no joiner, no step.
    CHECK(!mgr->takeLadderStep(kSlot, QStringLiteral("cookie-1"), t0));
    QString token, pin;
    ShareManager::SlotStatus st;
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st));
    CHECK(mgr->takeLadderStep(kSlot, QStringLiteral("cookie-1"), t0));
    CHECK(!mgr->takeLadderStep(kSlot, QStringLiteral("cookie-1"), t0 + 1));
    CHECK(!mgr->takeLadderStep(kSlot, QStringLiteral("cookie-1"),
                               t0 + ShareManager::kLadderStepGapMs - 1));
    // Another device of the invitation is another joiner.
    CHECK(mgr->takeLadderStep(kSlot, QStringLiteral("cookie-2"), t0 + 5));
    CHECK(mgr->takeLadderStep(kSlot, QStringLiteral("cookie-1"),
                              t0 + ShareManager::kLadderStepGapMs));
    CHECK(!mgr->takeLadderStep(kSlot, QString(), t0 + 10 * ShareManager::kLadderStepGapMs));
    delete mgr;
}

void test_guest_ladder_steps_stay_in_their_row()
{
    SECTION("share: a guest's ladder step counts for its own row only, never an owner's");
    ShareManager* mgr = freshManager();
    const qint64 t0 = 2000000;
    QString token2, pin2, token3, pin3;
    ShareManager::SlotStatus st2, st3;
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, token2, pin2, st2));
    CHECK(mgr->activate(kSlot + 1, kHost, kApp, kTtl, token3, pin3, st3));
    // The owner's slots are no guest's: no joiner there, no step.
    for (int owner = 0; owner < ShareManager::kFirstSlot; ++owner)
        CHECK(!mgr->takeLadderStep(owner, QStringLiteral("cookie-1"), t0));
    // Past the rows, and a row that is not open: none either.
    CHECK(!mgr->takeLadderStep(ShareManager::kLastSlot + 1, QStringLiteral("cookie-1"), t0));
    CHECK(!mgr->takeLadderStep(kSlot + 2, QStringLiteral("cookie-1"), t0));
    // One guest's step leaves the next row's guest its own, even under the
    // same cookie value: the joiner is the row's activation and the cookie.
    CHECK(mgr->takeLadderStep(kSlot, QStringLiteral("cookie-1"), t0));
    CHECK(mgr->takeLadderStep(kSlot + 1, QStringLiteral("cookie-1"), t0 + 1));
    CHECK(!mgr->takeLadderStep(kSlot, QStringLiteral("cookie-1"), t0 + 2));
    // The row closed and opened again is a new activation: a new joiner.
    mgr->deactivate(kSlot, ShareManager::EndReason::OwnerToggle);
    CHECK(!mgr->takeLadderStep(kSlot, QStringLiteral("cookie-1"), t0 + 3));
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, token2, pin2, st2));
    CHECK(mgr->takeLadderStep(kSlot, QStringLiteral("cookie-1"), t0 + 4));
    delete mgr;
}

void test_link_address_is_per_host_and_kept()
{
    SECTION("share: each host's link address is the owner's pick, kept");
    ShareManager* mgr = freshManager();
    CHECK_EQ(mgr->linkAddress(QStringLiteral("host-A")), QStringLiteral("auto")); // the default
    // Only the forms the board offers, and only for a named host.
    CHECK(!mgr->setLinkAddress(QStringLiteral("host-A"), QStringLiteral("192.168.1.66")));
    CHECK(!mgr->setLinkAddress(QString(), QStringLiteral("lan")));
    CHECK(mgr->setLinkAddress(QStringLiteral("host-A"), QStringLiteral("tailscale")));
    CHECK(mgr->setLinkAddress(QStringLiteral("host-B"), QStringLiteral("iface:wg0")));
    CHECK_EQ(mgr->linkAddress(QStringLiteral("host-A")), QStringLiteral("tailscale"));
    CHECK_EQ(mgr->linkAddress(QStringLiteral("host-B")), QStringLiteral("iface:wg0"));
    CHECK_EQ(mgr->linkAddress(QStringLiteral("host-C")), QStringLiteral("auto"));
    delete mgr;

    // Picks outlive a restart; Automatic forgets the host's entry.
    auto* restarted = new ShareManager();
    CHECK_EQ(restarted->linkAddress(QStringLiteral("host-A")), QStringLiteral("tailscale"));
    CHECK(restarted->setLinkAddress(QStringLiteral("host-B"), QStringLiteral("auto")));
    delete restarted;
    auto* again = new ShareManager();
    CHECK_EQ(again->linkAddress(QStringLiteral("host-B")), QStringLiteral("auto"));
    CHECK_EQ(again->linkAddress(QStringLiteral("host-A")), QStringLiteral("tailscale"));
    delete again;
}

void test_each_opening_is_named()
{
    SECTION("share: each opening of a row has a name of its own, kept");
    ShareManager* mgr = freshManager();
    const auto openingOf = [mgr](int slot) {
        return mgr->status().at(slot - ShareManager::kFirstSlot).opening;
    };

    // Off: no opening.
    CHECK(openingOf(kSlot).isEmpty());
    CHECK(mgr->opening(kSlot).isEmpty());

    QString token, pin;
    ShareManager::SlotStatus st;
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, token, pin, st));
    const QString first = st.opening;
    CHECK(!first.isEmpty());
    CHECK_EQ(openingOf(kSlot), first);
    CHECK_EQ(mgr->opening(kSlot), first);
    // Short, and nothing like a secret of the row.
    CHECK(first.size() <= 16);
    CHECK(first != token && first != pin);

    // Rights and lifetime moving keep the opening; opening it again does not.
    ShareManager::Permissions gamer;
    gamer.gamepad = true;
    CHECK(mgr->setPermissions(kSlot, gamer));
    CHECK_EQ(openingOf(kSlot), first);
    QString token2, pin2;
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, token2, pin2, st));
    CHECK(st.opening != first);
    CHECK_EQ(openingOf(kSlot), st.opening);
    const QString second = st.opening;
    // Another row has its own.
    CHECK(mgr->activate(kSlot + 1, kHost, kApp, kTtl, token, pin, st));
    CHECK(st.opening != second);
    delete mgr;

    // A restart keeps it: the row is the same opening, its board need not
    // drop what it shows.
    auto* restarted = new ShareManager();
    CHECK_EQ(restarted->opening(kSlot), second);
    restarted->deactivate(kSlot, ShareManager::EndReason::OwnerToggle);
    CHECK(restarted->opening(kSlot).isEmpty());
    restarted->deactivateAll(ShareManager::EndReason::OwnerStop);
    delete restarted;
}

void test_revoking_one_hosts_guests()
{
    SECTION("share: a host's guests are revoked without another host's");
    ShareManager* mgr = freshManager();
    const QString hostB = QStringLiteral("host-uuid-B");

    QString tA, pA, tB, pB, tA2, pA2;
    ShareManager::SlotStatus st;
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, tA, pA, st));
    CHECK(mgr->activate(kSlot + 1, hostB, 7, kTtl, tB, pB, st));
    CHECK(mgr->activate(kSlot + 2, kHost, kApp, kTtl, tA2, pA2, st));

    QVector<int> disconnects;
    QObject::connect(mgr, &ShareManager::playerMustDisconnect,
                     [&disconnects](int slot, int) { disconnects.append(slot); });
    mgr->deactivateForHost(kHost, ShareManager::EndReason::OwnerStop);
    CHECK(!mgr->tokenIsLive(tA));
    CHECK(!mgr->tokenIsLive(tA2));
    CHECK(mgr->tokenIsLive(tB));
    CHECK_EQ(mgr->hostForSlot(kSlot + 1), hostB);
    CHECK(!disconnects.contains(kSlot + 1));

    // No host names nothing, and touches nothing.
    mgr->deactivateForHost(QString(), ShareManager::EndReason::OwnerStop);
    CHECK(mgr->tokenIsLive(tB));
    delete mgr;

    // What was revoked stays revoked, what was kept stays kept.
    auto* restarted = new ShareManager();
    CHECK(!restarted->tokenIsLive(tA));
    CHECK(restarted->tokenIsLive(tB));
    restarted->deactivateAll(ShareManager::EndReason::OwnerStop);
    delete restarted;
}

void test_unused_invitations_are_revoked_alone()
{
    SECTION("share: the invitations no device came in by are revoked, the others stay");
    ShareManager* mgr = freshManager();

    QString tUnused, pUnused, tUsed, pUsed, seatToken, seatCookie;
    ShareManager::SlotStatus st;
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, tUnused, pUnused, st));
    CHECK(mgr->activate(kSlot + 1, kHost, kApp, kTtl, tUsed, pUsed, st));
    const ShareManager::PinOutcome in =
        mgr->redeemPin(tUsed, pUsed, "192.0.2.11", QStringLiteral("Mozilla/5.0 Chrome Windows"));
    CHECK(in.result == ShareManager::PinResult::Ok);
    CHECK(mgr->activateBound(ShareManager::kLastSlot, kHost, kApp, ShareManager::Permissions{},
                             QStringLiteral("LAPTOP-SAM"), QStringLiteral("Mozilla/5.0"), seatToken,
                             seatCookie));

    CHECK_EQ(mgr->deactivateUnjoined(ShareManager::EndReason::OwnerToggle), 1);
    CHECK(!mgr->tokenIsLive(tUnused));
    CHECK(mgr->state(kSlot) == ShareManager::State::Off);
    // Its PIN opens nothing any more.
    CHECK(mgr->redeemPin(tUnused, pUnused, "192.0.2.12", QStringLiteral("Mozilla/5.0")).result !=
          ShareManager::PinResult::Ok);
    CHECK(mgr->tokenIsLive(tUsed));
    CHECK_EQ(mgr->slotForCookie(in.cookie), kSlot + 1);
    CHECK_EQ(mgr->slotForCookie(seatCookie), ShareManager::kLastSlot);

    // Nothing left to revoke: nothing goes.
    CHECK_EQ(mgr->deactivateUnjoined(ShareManager::EndReason::OwnerToggle), 0);
    CHECK(mgr->tokenIsLive(tUsed));
    delete mgr;

    // What was revoked stays revoked.
    auto* restarted = new ShareManager();
    CHECK(!restarted->tokenIsLive(tUnused));
    CHECK(restarted->tokenIsLive(tUsed));
    restarted->deactivateAll(ShareManager::EndReason::OwnerStop);
    delete restarted;
}

void test_a_booth_join_is_bound_at_once()
{
    SECTION("share: a booth's stream PIN opens a free row, bound to its device at once");
    ShareManager* mgr = freshManager();
    ShareManager::Permissions viewer;
    ShareManager::Permissions gamer;
    gamer.gamepad = true;
    gamer.hid = true;

    // A join is offered the highest free seat, above the invitation rows.
    CHECK_EQ(mgr->freeSlot(), ShareManager::kLastSlot);
    QString token, cookie;
    CHECK(mgr->activateBound(kSlot, kHost, kApp, viewer, QStringLiteral("LAPTOP-SAM"),
                             QStringLiteral("Mozilla/5.0 (Windows NT 10.0)"), token, cookie));
    CHECK(token.size() >= 40);
    CHECK(cookie.size() >= 40);
    CHECK(token != cookie);
    CHECK(mgr->isBooth(kSlot));
    CHECK(mgr->isBound(kSlot));
    CHECK(mgr->state(kSlot) == ShareManager::State::Binded);
    CHECK_EQ(mgr->slotForToken(token), kSlot);
    CHECK_EQ(mgr->slotForCookie(cookie), kSlot);
    CHECK(mgr->hostForSlot(kSlot) == kHost);
    CHECK_EQ(mgr->appForSlot(kSlot), kApp);
    CHECK(mgr->permissions(kSlot) == viewer);
    // As long as the stream: no deadline of its own.
    CHECK_EQ(mgr->ttlSecs(kSlot), qint64(0));
    CHECK_EQ(mgr->expiresAt(kSlot), qint64(0));
    // The row goes by the machine that joined, and says it is a booth's.
    const ShareManager::SlotStatus st = mgr->status().at(0);
    CHECK(st.name == QStringLiteral("LAPTOP-SAM"));
    CHECK(st.booth);
    CHECK(st.state == ShareManager::State::Binded);
    CHECK_EQ(st.devices.size(), 1);

    // It has no PIN of its own: its link answers none, and tries count for
    // nothing — never enough to end it.
    for (int i = 0; i < ShareManager::kMaxPinFailures + 2; ++i) {
        const ShareManager::PinOutcome o =
            mgr->redeemPin(token, QStringLiteral("000000"), QStringLiteral("10.0.%1.1").arg(i));
        CHECK(o.result == ShareManager::PinResult::Invalid ||
              o.result == ShareManager::PinResult::RateLimited);
    }
    CHECK(mgr->isBooth(kSlot));
    CHECK_EQ(mgr->slotForCookie(cookie), kSlot);

    // A taken row is never replaced.
    CHECK_EQ(mgr->freeSlot(), ShareManager::kLastSlot);
    QString t2, c2;
    CHECK(!mgr->activateBound(kSlot, kHost, kApp, gamer, QStringLiteral("IPAD-ALEX"), QString(), t2,
                              c2));
    CHECK_EQ(mgr->slotForCookie(cookie), kSlot);
    CHECK(mgr->activateBound(kSlot + 1, kHost, kApp, gamer, QStringLiteral("IPAD-ALEX"), QString(),
                             t2, c2));
    CHECK(mgr->permissions(kSlot + 1) == gamer);
    // A board invitation is not one: an activation by the board is no booth's.
    QString t3, p3;
    ShareManager::SlotStatus s3;
    CHECK(mgr->activate(kSlot + 2, kHost, kApp, kTtl, t3, p3, s3));
    CHECK(!mgr->isBooth(kSlot + 2));
    CHECK(!mgr->status().at(2).booth);
    // Every row taken: nowhere to join.
    for (int slot = kSlot + 3; slot <= ShareManager::kLastSlot; ++slot) {
        QString t, c;
        CHECK(mgr->activateBound(slot, kHost, kApp, viewer, QStringLiteral("X"), QString(), t, c));
    }
    CHECK_EQ(mgr->freeSlot(), -1);

    // Refused: no host, a slot that is no player's.
    QString t4, c4;
    mgr->deactivate(kSlot, ShareManager::EndReason::GuestLeft);
    CHECK(!mgr->activateBound(kSlot, QString(), kApp, viewer, QStringLiteral("X"), QString(), t4,
                              c4));
    CHECK(!mgr->activateBound(0, kHost, kApp, viewer, QStringLiteral("X"), QString(), t4, c4));
    CHECK(!mgr->activateBound(ShareManager::kLastSlot + 1, kHost, kApp, viewer, QStringLiteral("X"),
                              QString(), t4, c4));

    // Left: the row is free again, its cookie and link dead.
    CHECK_EQ(mgr->freeSlot(), kSlot);
    CHECK_EQ(mgr->slotForCookie(cookie), -1);
    CHECK_EQ(mgr->slotForToken(token), -1);
    CHECK(!mgr->isBooth(kSlot));

    mgr->deactivateAll(ShareManager::EndReason::OwnerStop);
    delete mgr;
}

void test_links_and_joins_share_the_seats()
{
    SECTION("share: every guest seat is a row; links take it from below, joins from above");
    CHECK_EQ(ShareManager::kInviteSlotCount, ShareManager::kSlotCount);
    CHECK_EQ(ShareManager::kLastInviteSlot, ShareManager::kLastSlot);
    CHECK(ShareManager::isInviteSlot(ShareManager::kFirstSlot));
    CHECK(ShareManager::isInviteSlot(ShareManager::kLastSlot));
    CHECK(!ShareManager::isInviteSlot(ShareManager::kLastSlot + 1));
    CHECK(!ShareManager::isInviteSlot(ShareManager::kFirstSlot - 1));

    ShareManager* mgr = freshManager();
    // The board lists every seat, empty ones included.
    int listed = 0;
    for (const ShareManager::SlotStatus& row : mgr->status())
        if (ShareManager::onBoard(row)) ++listed;
    CHECK_EQ(listed, ShareManager::kSlotCount);
    CHECK(mgr->boardRow(ShareManager::kFirstSlot));
    CHECK(mgr->boardRow(ShareManager::kLastSlot));
    CHECK(!mgr->boardRow(0));
    CHECK(!mgr->boardRow(ShareManager::kLastSlot + 1));

    // A link may go on any seat, the top one included; none outside them.
    QString t, p;
    ShareManager::SlotStatus st;
    CHECK(!mgr->activate(ShareManager::kLastSlot + 1, kHost, kApp, kTtl, t, p, st));
    CHECK(!mgr->activate(ShareManager::kFirstSlot - 1, kHost, kApp, kTtl, t, p, st));
    CHECK(mgr->activate(ShareManager::kLastSlot, kHost, kApp, kTtl, t, p, st));

    // Joins: the highest free seat first, down to the lowest; never the one
    // a link holds, opened or not.
    ShareManager::Permissions viewer;
    QList<int> taken;
    for (int slot = mgr->freeSlot(); slot >= 0; slot = mgr->freeSlot()) {
        QString tok, cookie;
        CHECK(mgr->activateBound(slot, kHost, kApp, viewer, QStringLiteral("X"), QString(), tok,
                                 cookie));
        taken.append(slot);
    }
    QList<int> expected;
    for (int slot = ShareManager::kLastSlot - 1; slot >= ShareManager::kFirstSlot; --slot)
        expected.append(slot);
    CHECK(taken == expected);
    CHECK(!mgr->isBooth(ShareManager::kLastSlot));
    CHECK(mgr->tokenIsLive(t));

    // A joined device keeps its seat: the board can neither open the row
    // again over it nor give it a deadline.
    const int joinedRow = ShareManager::kFirstSlot;
    CHECK(mgr->isBooth(joinedRow));
    CHECK(!mgr->activate(joinedRow, kHost, kApp, kTtl, t, p, st));
    CHECK(mgr->isBooth(joinedRow));
    CHECK(mgr->state(joinedRow) == ShareManager::State::Binded);
    CHECK(!mgr->setTtl(joinedRow, kTtl));
    CHECK_EQ(mgr->expiresAt(joinedRow), qint64(0));
    CHECK_EQ(mgr->ttlSecs(joinedRow), qint64(0));
    // The link beside it still takes both.
    CHECK(mgr->setTtl(ShareManager::kLastSlot, kTtl));

    // Once its device has left, the seat is an empty row of the board again.
    mgr->deactivate(joinedRow, ShareManager::EndReason::GuestLeft);
    CHECK(!mgr->isBooth(joinedRow));
    CHECK(mgr->boardRow(joinedRow));
    CHECK_EQ(mgr->status().size(), ShareManager::kSlotCount);

    mgr->deactivateAll(ShareManager::EndReason::OwnerStop);
    delete mgr;
}

void test_a_start_never_takes_a_live_link()
{
    SECTION("share: a START ends a live link only when it names that link's opening");
    ShareManager* mgr = freshManager();
    const QJsonValue none;

    // A free row: nothing in the way.
    CHECK(mgr->startRefusal(kSlot, none).isEmpty());

    QString first, pin;
    ShareManager::SlotStatus st;
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, first, pin, st));
    const QString opening = mgr->opening(kSlot);
    CHECK(!opening.isEmpty());

    // A second board that saw the row free: refused, the first link intact.
    CHECK_EQ(mgr->startRefusal(kSlot, none), QStringLiteral("slot_taken"));
    CHECK_EQ(mgr->startRefusal(kSlot, QJsonValue(QStringLiteral("not-it"))),
             QStringLiteral("slot_taken"));
    CHECK_EQ(mgr->startRefusal(kSlot, QJsonValue(1)), QStringLiteral("slot_taken"));
    CHECK(mgr->tokenIsLive(first));
    CHECK_EQ(mgr->opening(kSlot), opening);

    // The board that opened it regenerates it by naming its opening.
    CHECK(mgr->startRefusal(kSlot, QJsonValue(opening)).isEmpty());
    QString second;
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, second, pin, st));
    CHECK(!mgr->tokenIsLive(first));
    CHECK(mgr->tokenIsLive(second));
    // The old opening names nothing any more.
    CHECK_EQ(mgr->startRefusal(kSlot, QJsonValue(opening)), QStringLiteral("slot_taken"));
    CHECK(mgr->startRefusal(kSlot, QJsonValue(mgr->opening(kSlot))).isEmpty());

    // Every other seat held, by links or joined devices: no seat left.
    for (int slot = kSlot + 1; slot <= ShareManager::kLastSlot - 2; ++slot) {
        QString tok, p2;
        CHECK(mgr->activate(slot, kHost, kApp, kTtl, tok, p2, st));
    }
    ShareManager::Permissions viewer;
    for (int slot = mgr->freeSlot(); slot >= 0; slot = mgr->freeSlot()) {
        QString tok, cookie;
        CHECK(mgr->activateBound(slot, kHost, kApp, viewer, QStringLiteral("X"), QString(), tok,
                                 cookie));
    }
    CHECK_EQ(mgr->startRefusal(kSlot, none), QStringLiteral("room_full"));
    CHECK(mgr->tokenIsLive(second));

    mgr->deactivateAll(ShareManager::EndReason::OwnerStop);
    delete mgr;

    // A live link read back from a file without an id has no opening: no
    // START names it, an empty one included. Stop, then START, still works.
    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                         QStringLiteral("/share.json");
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const QJsonObject act{{QStringLiteral("tokenHash"), QStringLiteral("t")},
                          {QStringLiteral("pinHash"), QStringLiteral("p")},
                          {QStringLiteral("ttlSecs"), 3600},
                          {QStringLiteral("expiresAt"), double(now + 3600)},
                          {QStringLiteral("activatedAt"), double(now)},
                          {QStringLiteral("hostUuid"), kHost},
                          {QStringLiteral("appId"), kApp}};
    const QJsonObject row{{QStringLiteral("slot"), kSlot}, {QStringLiteral("activation"), act}};
    {
        QFile f(path);
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QJsonDocument(QJsonObject{{QStringLiteral("slots"), QJsonArray{row}}}).toJson());
    }
    auto* fromFile = new ShareManager();
    CHECK(fromFile->state(kSlot) != ShareManager::State::Off);
    CHECK(fromFile->opening(kSlot).isEmpty());
    CHECK_EQ(fromFile->startRefusal(kSlot, none), QStringLiteral("slot_taken"));
    CHECK_EQ(fromFile->startRefusal(kSlot, QJsonValue(QString())), QStringLiteral("slot_taken"));
    CHECK(fromFile->deactivate(kSlot, ShareManager::EndReason::OwnerToggle));
    CHECK(fromFile->startRefusal(kSlot, none).isEmpty());
    delete fromFile;
    QFile::remove(path);
}

void test_delete_forgets_the_row()
{
    SECTION("share: Delete forgets a row's name, rights and lifetime, and nothing else");
    // Only the boolean true asks for it.
    CHECK(ShareManager::forgetAsked(QByteArrayLiteral("{\"forget\":true}")));
    CHECK(!ShareManager::forgetAsked(QByteArrayLiteral("{\"forget\":false}")));
    CHECK(!ShareManager::forgetAsked(QByteArrayLiteral("{\"forget\":\"true\"}")));
    CHECK(!ShareManager::forgetAsked(QByteArrayLiteral("{\"forget\":1}")));
    CHECK(!ShareManager::forgetAsked(QByteArrayLiteral("{}")));
    CHECK(!ShareManager::forgetAsked(QByteArrayLiteral("forget")));
    CHECK(!ShareManager::forgetAsked(QByteArray()));

    ShareManager* mgr = freshManager();
    const int other = kSlot + 1;
    CHECK(mgr->setName(kSlot, QStringLiteral("Row A")));
    CHECK(mgr->setName(other, QStringLiteral("Row B")));
    ShareManager::Permissions gamer;
    gamer.gamepad = true;
    CHECK(mgr->setPermissions(kSlot, gamer));
    CHECK(mgr->setTtl(kSlot, 3600));
    CHECK(mgr->setLinkAddress(kHost, QStringLiteral("lan")));

    // Live: Stop first. A row cannot forget under a link.
    QString token, pin;
    ShareManager::SlotStatus st;
    CHECK(mgr->activate(kSlot, kHost, kApp, 3600, token, pin, st));
    CHECK(!mgr->forget(kSlot));
    CHECK_EQ(mgr->name(kSlot), QStringLiteral("Row A"));
    CHECK(mgr->tokenIsLive(token));

    // Stopped: the row may forget, and only it.
    CHECK(mgr->deactivate(kSlot, ShareManager::EndReason::OwnerToggle));
    CHECK(mgr->forget(kSlot));
    const ShareManager::SlotStatus row = mgr->status().at(kSlot - ShareManager::kFirstSlot);
    CHECK(row.name.isEmpty());
    CHECK(row.permissions == ShareManager::Permissions{});
    CHECK_EQ(row.ttlSecs, ShareManager::kTtlSecs);
    CHECK_EQ(mgr->name(other), QStringLiteral("Row B"));
    CHECK_EQ(mgr->linkAddress(kHost), QStringLiteral("lan"));

    // Never a joined device's seat, and nothing outside the board.
    const int seat = mgr->freeSlot();
    QString tok, cookie;
    CHECK(
        mgr->activateBound(seat, kHost, kApp, gamer, QStringLiteral("X"), QString(), tok, cookie));
    CHECK(!mgr->forget(seat));
    CHECK(mgr->isBooth(seat));
    CHECK(!mgr->forget(0));
    CHECK(!mgr->forget(ShareManager::kLastSlot + 1));
    delete mgr;

    // What a row forgot stays forgotten after a restart.
    auto* restarted = new ShareManager();
    CHECK(restarted->name(kSlot).isEmpty());
    CHECK_EQ(restarted->name(other), QStringLiteral("Row B"));
    restarted->deactivateAll(ShareManager::EndReason::OwnerStop);
    delete restarted;
}

void test_the_top_seats_are_read_back_like_the_others()
{
    SECTION("share: a row above the old four is read back with the same checks");
    ShareManager* mgr = freshManager();
    CHECK(mgr->setName(ShareManager::kLastSlot, QStringLiteral("Top")));
    QString token, pin;
    ShareManager::SlotStatus st;
    CHECK(mgr->activate(ShareManager::kLastSlot, kHost, kApp, 3600, token, pin, st));
    delete mgr;

    auto* restarted = new ShareManager();
    CHECK_EQ(restarted->name(ShareManager::kLastSlot), QStringLiteral("Top"));
    CHECK(restarted->tokenIsLive(token));
    restarted->deactivateAll(ShareManager::EndReason::OwnerStop);
    delete restarted;

    // A file with an expired link, an overlong name and a lifetime off the
    // list on that seat: the link is gone, the name cut, the lifetime the
    // default, as on any other row.
    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                         QStringLiteral("/share.json");
    const qint64 past = QDateTime::currentSecsSinceEpoch() - 7200;
    const QJsonObject act{{QStringLiteral("id"), QStringLiteral("act-old")},
                          {QStringLiteral("tokenHash"), QStringLiteral("t")},
                          {QStringLiteral("pinHash"), QStringLiteral("p")},
                          {QStringLiteral("ttlSecs"), 3600},
                          {QStringLiteral("expiresAt"), double(past + 3600)},
                          {QStringLiteral("activatedAt"), double(past)},
                          {QStringLiteral("hostUuid"), kHost},
                          {QStringLiteral("appId"), kApp}};
    const QJsonObject row{{QStringLiteral("slot"), ShareManager::kLastSlot},
                          {QStringLiteral("name"), QString(80, QLatin1Char('n'))},
                          {QStringLiteral("lastTtlSecs"), 123},
                          {QStringLiteral("activation"), act}};
    {
        QFile f(path);
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QJsonDocument(QJsonObject{{QStringLiteral("slots"), QJsonArray{row}}}).toJson());
    }
    auto* fromFile = new ShareManager();
    CHECK(fromFile->state(ShareManager::kLastSlot) == ShareManager::State::Off);
    CHECK(fromFile->name(ShareManager::kLastSlot).size() <= ShareManager::kMaxNameLength);
    CHECK_EQ(fromFile->status().last().ttlSecs, ShareManager::kTtlSecs);
    delete fromFile;
    QFile::remove(path);
}

void test_a_booth_join_is_never_saved()
{
    SECTION("share: a booth's guest is never written, so a restart never brings it back");
    ShareManager* mgr = freshManager();
    ShareManager::Permissions viewer;
    QString token, cookie;
    CHECK(mgr->activateBound(kSlot, kHost, kApp, viewer, QStringLiteral("LAPTOP-SAM"), QString(),
                             token, cookie));
    // A board invitation beside it is saved as before.
    QString t2, p2;
    ShareManager::SlotStatus s2;
    CHECK(mgr->activate(kSlot + 1, kHost, kApp, kTtl, t2, p2, s2));
    delete mgr;

    ShareManager* restarted = new ShareManager();
    CHECK_EQ(restarted->slotForCookie(cookie), -1);
    CHECK(!restarted->tokenIsLive(token));
    CHECK(!restarted->isBooth(kSlot));
    CHECK(restarted->state(kSlot) == ShareManager::State::Off);
    CHECK(restarted->tokenIsLive(t2));
    restarted->deactivateAll(ShareManager::EndReason::OwnerStop);
    delete restarted;
}

void test_a_booth_guests_level_is_not_the_rows()
{
    SECTION("share: a booth guest's level moves live, and leaves the row's choice alone");
    ShareManager* mgr = freshManager();
    ShareManager::Permissions remembered;
    remembered.keyboardMouse = true;
    CHECK(mgr->setPermissions(kSlot, remembered)); // the row's choice, nothing shared
    ShareManager::Permissions viewer;
    QString token, cookie;
    CHECK(mgr->activateBound(kSlot, kHost, kApp, viewer, QStringLiteral("LAPTOP-SAM"), QString(),
                             token, cookie));
    // Joined at the booth's level, not at the row's remembered one.
    CHECK(mgr->permissions(kSlot) == viewer);

    int pushed = 0;
    QObject::connect(mgr, &ShareManager::permissionsChanged,
                     [&pushed](int, bool, bool, bool) { ++pushed; });
    ShareManager::Permissions gamer;
    gamer.gamepad = true;
    CHECK(mgr->setPermissions(kSlot, gamer));
    CHECK(mgr->permissions(kSlot) == gamer);
    CHECK_EQ(pushed, 1);

    // Gone: the row offers what its owner chose for it, not the guest's level.
    mgr->deactivate(kSlot, ShareManager::EndReason::GuestLeft);
    CHECK(mgr->status().at(0).permissions == remembered);
    delete mgr;
}

} // namespace

void test_the_streams_end_sends_a_joined_device_back()
{
    SECTION("share: the stream's end sends a joined device back to the apps, a guest as ever");
    ShareManager* mgr = freshManager();
    const QString hostB = QStringLiteral("host-uuid-B");
    ShareManager::Permissions viewer;

    // An invitation and a joined device on this host, a joined device on another.
    QString tInvite, pInvite;
    ShareManager::SlotStatus st;
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, tInvite, pInvite, st));
    const int here = ShareManager::kLastSlot;
    const int there = ShareManager::kLastSlot - 1;
    QString tHere, cHere, tThere, cThere;
    CHECK(mgr->activateBound(here, kHost, kApp, viewer, QStringLiteral("LAPTOP-SAM"), QString(),
                             tHere, cHere));
    CHECK(mgr->activateBound(there, hostB, 7, viewer, QStringLiteral("IPAD-ALEX"), QString(),
                             tThere, cThere));
    for (int slot : {kSlot, here, there})
        mgr->setStreaming(slot, true);

    // When each joined, for a stop-session to tell a start under way; an
    // invitation is no joined device's.
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    CHECK(mgr->joinedAt(here) >= now - 5 && mgr->joinedAt(here) <= now);
    CHECK_EQ(mgr->joinedAt(kSlot), qint64(0));
    QString againToken, againCookie;
    CHECK(mgr->reissueBound(here, againToken, againCookie));
    CHECK(mgr->joinedAt(here) >= now);

    QHash<int, int> reasons;
    QObject::connect(mgr, &ShareManager::playerMustDisconnect,
                     [&reasons](int slot, int reason) { reasons.insert(slot, reason); });

    // This host's stream ended, whoever ended it: the joined device goes as
    // the stream's end, the invited guest as the owner's doing.
    mgr->deactivateForHost(kHost, ShareManager::EndReason::OwnerStop);
    CHECK_EQ(reasons.value(here, -1), static_cast<int>(ShareManager::EndReason::StreamEnded));
    CHECK_EQ(reasons.value(kSlot, -1), static_cast<int>(ShareManager::EndReason::OwnerStop));
    CHECK(!reasons.contains(there));
    CHECK(mgr->isBooth(there));
    CHECK_EQ(mgr->slotForCookie(againCookie), -1);

    // Every stream ending at once: the same.
    mgr->deactivateAll(ShareManager::EndReason::OwnerStop);
    CHECK_EQ(reasons.value(there, -1), static_cast<int>(ShareManager::EndReason::StreamEnded));
    CHECK_EQ(mgr->slotForCookie(cThere), -1);
    delete mgr;
}

void test_the_idle_end_and_an_empty_joined_seat()
{
    SECTION("share: nobody used the stream: the guest goes as idle, a joined device as the end");
    ShareManager* mgr = freshManager();
    ShareManager::Permissions viewer;
    QString tInvite, pInvite;
    ShareManager::SlotStatus st;
    CHECK(mgr->activate(kSlot, kHost, kApp, kTtl, tInvite, pInvite, st));
    const int joined = ShareManager::kLastSlot;
    const int empty = ShareManager::kLastSlot - 1;
    QString tJoined, cJoined, tEmpty, cEmpty;
    CHECK(mgr->activateBound(joined, kHost, kApp, viewer, QStringLiteral("LAPTOP-SAM"), QString(),
                             tJoined, cJoined));
    CHECK(mgr->activateBound(empty, QStringLiteral("host-uuid-B"), 7, viewer,
                             QStringLiteral("IPAD-ALEX"), QString(), tEmpty, cEmpty));
    for (int slot : {kSlot, joined})
        mgr->setStreaming(slot, true);

    QHash<int, int> reasons;
    QObject::connect(mgr, &ShareManager::playerMustDisconnect,
                     [&reasons](int slot, int reason) { reasons.insert(slot, reason); });

    // The seat of a device that went without leaving: freed alone, as a
    // device that left, with no stream to cut.
    CHECK(mgr->deactivate(empty, ShareManager::EndReason::GuestLeft));
    CHECK(!reasons.contains(empty));
    CHECK(!mgr->isBooth(empty));
    CHECK_EQ(mgr->slotForCookie(cEmpty), -1);
    CHECK(!reasons.contains(kSlot));
    CHECK(!reasons.contains(joined));

    // Nobody used the host's stream: the invitation ends as idle, the joined
    // device as the stream's end.
    mgr->deactivateForHost(kHost, ShareManager::EndReason::IdleTimeout);
    CHECK_EQ(reasons.value(kSlot, -1), static_cast<int>(ShareManager::EndReason::IdleTimeout));
    CHECK_EQ(reasons.value(joined, -1), static_cast<int>(ShareManager::EndReason::StreamEnded));
    CHECK_EQ(mgr->slotForCookie(cJoined), -1);
    delete mgr;
}

void run_share_manager_tests()
{
    test_activation_mints_distinct_secrets();
    test_pin_is_required_and_bound_to_the_link();
    test_pin_bruteforce_kills_the_activation();
    test_rate_limit_locks_a_single_caller();
    test_access_level_reads_both_flags();
    test_permissions_follow_the_board_live();
    test_hid_box_rides_with_the_gamepad();
    test_one_device_per_invitation();
    test_lifetime_is_per_player();
    test_rows_can_be_named();
    test_a_dropped_stream_does_not_end_the_share();
    test_revoking_a_live_stream_asks_for_a_disconnect();
    test_slots_are_independent();
    test_persistence_survives_a_restart();
    test_clear_secrets_are_memory_only();
    test_share_is_bound_to_its_host();
    test_guests_picture_height();
    test_guests_picture_height_from_any_file();
    test_guest_ladder_steps_once_a_minute();
    test_guest_ladder_steps_stay_in_their_row();
    test_link_address_is_per_host_and_kept();
    test_each_opening_is_named();
    test_revoking_one_hosts_guests();
    test_unused_invitations_are_revoked_alone();
    test_a_booth_join_is_bound_at_once();
    test_links_and_joins_share_the_seats();
    test_a_start_never_takes_a_live_link();
    test_delete_forgets_the_row();
    test_the_top_seats_are_read_back_like_the_others();
    test_a_booth_join_is_never_saved();
    test_a_booth_guests_level_is_not_the_rows();
    test_the_streams_end_sends_a_joined_device_back();
    test_the_idle_end_and_an_empty_joined_seat();
}
