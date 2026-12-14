/*
 * MoonlightWeb — browser-based Sunshine/GameStream client.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program. If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "SharedStream.h"
#include "StreamOwner.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QHash>
#include <QList>
#include <QString>

#include <optional>

/**
 * The owner of an app on the native host, on the shared stream (issue #68):
 * while the app is shared, the owner watches the one encode its guests watch
 * (SharedFeed) instead of an encoder of its own; 30 s after the last guest,
 * it is back on its own. Each way is the page's usual seamless switch: the new
 * leg starts beside the live one and takes over on its first picture, so the
 * owner never sees a cut.
 *
 * Pure rules, no Qt event loop: main.cpp feeds them and acts on what they say.
 */
namespace OwnerFeed {

/// The two owner slots: 0 the primary, 1 the standby (main.cpp kOwnerSlots).
inline constexpr int kOwnerSlots = 2;

/// Which stream the owner watches: its own encoder, or the shared feed.
enum class Leg
{
    Direct,
    Feed,
};

/**
 * The switch of one app: what the owner should watch, and when the page is
 * told. Shared at once with a guest, alone again SharedStream::kBackToSoloMs
 * after the last; at most one switch per SharedStream::kRestartWindowMs, an
 * order held back waiting for the window's end.
 */
class Switch
{
public:
    /// The number of guests on the app's feed, from the server's own set
    /// (SharedFeed), never from a page.
    void guests(int count, qint64 nowMs) { m_Shared.observe(count > 0, nowMs); }

    Leg wanted(qint64 nowMs) const { return m_Shared.on(nowMs) ? Leg::Feed : Leg::Direct; }

    /**
     * The order to give the owner's page now, if any. @p live is the leg the
     * owner watches (liveLeg): none while it is between two legs or has no
     * stream, and then nothing is ordered. An order given starts the window.
     */
    std::optional<Leg> due(qint64 nowMs, std::optional<Leg> live)
    {
        m_Shared.settle(nowMs);
        if (!live) return std::nullopt;
        const Leg want = wanted(nowMs);
        if (want == *live || !m_Budget.mayRestart(nowMs)) return std::nullopt;
        m_Budget.restarted(nowMs);
        return want;
    }

    /// When to ask due() again for the owner on @p live: the end of the
    /// shared state, or of the window an order waits for; -1 for never.
    qint64 nextCheck(qint64 nowMs, std::optional<Leg> live) const
    {
        qint64 next = m_Shared.offAt();
        if (live && wanted(nowMs) != *live) {
            const qint64 window = m_Budget.nextAt(nowMs);
            if (next < 0 || window < next) next = window;
        }
        return next;
    }

private:
    SharedStream::DelayedOff m_Shared{SharedStream::kBackToSoloMs};
    SharedStream::RestartBudget m_Budget;
};

/// An owner slot (0 or 1) as the server holds it.
struct OwnerSlot
{
    int slot = -1;
    bool live = false;
    QString hostUuid;
    int appId = 0;
    /// It watches the shared feed (SharedFeed holds it as a rider).
    bool onFeed = false;
};

/// The owner slots of @p hostUuid / @p appId that are live: only 0 and 1,
/// whatever else @p held holds — a guest's seat is never the owner.
inline QList<OwnerSlot> ownerSlotsOf(const QList<OwnerSlot>& held, const QString& hostUuid,
                                     int appId)
{
    QList<OwnerSlot> out;
    for (const OwnerSlot& s : held)
        if (s.slot >= 0 && s.slot < kOwnerSlots && s.live && !hostUuid.isEmpty() &&
            s.hostUuid == hostUuid && s.appId == appId)
            out.append(s);
    return out;
}

/// The leg the owner of @p hostUuid / @p appId watches: none with no owner
/// stream, or while two legs run (a switch on its way).
inline std::optional<Leg> liveLeg(const QList<OwnerSlot>& held, const QString& hostUuid, int appId)
{
    const QList<OwnerSlot> mine = ownerSlotsOf(held, hostUuid, appId);
    if (mine.size() != 1) return std::nullopt;
    return mine.first().onFeed ? Leg::Feed : Leg::Direct;
}

/// The one slot an order for @p hostUuid / @p appId goes to: the owner's
/// live slot, -1 when there is not exactly one. Never a guest's.
inline int orderTarget(const QList<OwnerSlot>& held, const QString& hostUuid, int appId)
{
    const QList<OwnerSlot> mine = ownerSlotsOf(held, hostUuid, appId);
    return mine.size() == 1 ? mine.first().slot : -1;
}

/**
 * The page's id for the other owner slot: slot 1's is slot 0's with its last
 * byte turned over (BackendClient.clientUniqueIdForSlot), and back. Empty
 * for an id that is not the page's 16 hex digits.
 */
inline QString pairedDevice(const QString& uid)
{
    if (uid.size() != 16) return QString();
    bool ok = false;
    const uint last = uid.right(2).toUInt(&ok, 16);
    if (!ok) return QString();
    for (const QChar c : uid)
        if (!c.isDigit() && !(c >= QLatin1Char('A') && c <= QLatin1Char('F')) &&
            !(c >= QLatin1Char('a') && c <= QLatin1Char('f')))
            return QString();
    return uid.left(14) + QStringLiteral("%1").arg(last ^ 0xffu, 2, 16, QLatin1Char('0')).toUpper();
}

/**
 * Which stream rides the feed on each owner slot, by its stream id (never
 * reused, unlike a worker's address): the one whose end gives
 * that slot's place on the feed back (SharedFeed::release, its token
 * withdrawn), and only that one — a newer worker on the slot has a token of
 * its own. At most one per slot: a new one replaces the last, never adds.
 */
class Riders
{
public:
    /// A worker is about to ride on @p slot: true when the slot had one,
    /// whose place goes first, so the new one gets a new token.
    bool replacing(int slot) { return m_Workers.remove(slot); }

    void rode(int slot, const QString& streamId)
    {
        if (!streamId.isEmpty()) m_Workers.insert(slot, streamId);
    }

    /// The stream @p streamId on @p slot ended, failed or was refused, whenever: true when
    /// it was that slot's rider, and its place on the feed goes back now.
    bool ended(int slot, const QString& streamId)
    {
        if (streamId.isEmpty() || m_Workers.value(slot) != streamId) return false;
        m_Workers.remove(slot);
        return true;
    }

private:
    QHash<int, QString> m_Workers;
};

/// A stream leaving its slot by a detach (stopped, taken over, started again
/// on a standby, ended from the tray or by the idle sweep), a door that skips
/// its worker's ended handler: whether that slot's place on the shared feed
/// goes back now. A guest's always: a later join of the slot takes a new one.
/// Any other slot's only when that very stream rode the feed (Riders::ended).
inline bool placeBackOnDetach(bool guestSlot, Riders& riders, int slot, const QString& streamId)
{
    if (guestSlot) return true;
    return riders.ended(slot, streamId);
}

/// Two secrets, both set and equal, compared in constant time.
inline bool sameSecret(const QString& a, const QString& b)
{
    if (a.isEmpty() || b.isEmpty()) return false;
    const QByteArray x = a.toUtf8();
    const QByteArray y = b.toUtf8();
    if (x.size() != y.size()) return false;
    unsigned char diff = 0;
    for (qsizetype i = 0; i < x.size(); ++i)
        diff |= static_cast<unsigned char>(x.at(i) ^ y.at(i));
    return diff == 0;
}

/// A standby launch, as the launch handler read it.
struct StandbyAsk
{
    /// The multi-session gate let it through as a standby (GateAction::Standby).
    bool passedGate = false;
    /// AuthManager::fromThisLan on this request.
    bool fromThisLan = false;
    /// Its slot (0 or 1), and who asks, from the request's authentication.
    int slot = -1;
    StreamOwner requester;
    /// The page's device id for that slot.
    QString device;
    QString hostUuid;
    int appId = 0;
    /// The authenticated device behind the request (its stream token): a
    /// secret, compared in constant time, never logged. Empty on localhost.
    QString sessionToken;
};

/// The owner slot the standby is to take over from, as the server holds it.
struct LiveOwner
{
    bool live = false;
    int slot = -1;
    QString hostUuid;
    int appId = 0;
    /// Who started it (SessionPool::Slot::owner), and its device id.
    StreamOwner owner;
    QString device;
    /// The authenticated device behind it (SessionPool::Slot::sessionToken).
    QString sessionToken;
};

/**
 * Whether the standby @p ask rides the shared feed: only as the seamless
 * successor of the owner's own live stream, @p live — the other owner slot,
 * on the same host and app, started by the same owner from the same page
 * and the same authenticated device (a localhost stream has none: direct) —
 * on this network, while @p switchWants says Feed. Anything else is a direct
 * standby, as before. The feed running is the caller's last check
 * (SharedFeed::join).
 */
inline bool mayJoin(const StandbyAsk& ask, const LiveOwner& live, Leg switchWants)
{
    if (!ask.passedGate || !ask.fromThisLan) return false;
    if (ask.slot < 0 || ask.slot >= kOwnerSlots) return false;
    if (!live.live || live.slot < 0 || live.slot >= kOwnerSlots || live.slot == ask.slot)
        return false;
    if (ask.hostUuid.isEmpty() || live.hostUuid != ask.hostUuid || live.appId != ask.appId)
        return false;
    if (!ask.requester.sameAs(live.owner)) return false;
    // The very device behind the live stream, not one the page names.
    if (!sameSecret(ask.sessionToken, live.sessionToken)) return false;
    const QString twin = pairedDevice(live.device);
    if (twin.isEmpty() || twin.compare(ask.device, Qt::CaseInsensitive) != 0) return false;
    return switchWants == Leg::Feed;
}

/// The order line to the owner's worker: the boolean and nothing else.
inline QJsonObject order(bool feed)
{
    return QJsonObject{{QStringLiteral("cmd"), QStringLiteral("feedMode")},
                       {QStringLiteral("feed"), feed}};
}

/// The worker's reading of a line: the boolean of a feedMode order, nothing
/// for any other line or any value that is not a boolean.
inline std::optional<bool> orderOf(const QJsonObject& msg)
{
    if (msg.value(QStringLiteral("cmd")).toString() != QLatin1String("feedMode"))
        return std::nullopt;
    const QJsonValue feed = msg.value(QStringLiteral("feed"));
    if (!feed.isBool()) return std::nullopt;
    return feed.toBool();
}

/// How soon after a standby's start the live stream ending reads as the host
/// taking over instead of adding a session.
inline constexpr qint64 kTakeOverWindowMs = 3000;

/// Whether a stream's end keeps its host to one session: the live slot (0),
/// ended within kTakeOverWindowMs of a standby's start (sinceStandbyMs < 0:
/// no standby started), and not a leg on the shared feed (rode). The page
/// retires a leg on the feed as soon as the leg beside it shows a picture,
/// which can come within that window, and the feed says nothing of the
/// host's two sessions. A standby on the feed starts no timer either.
inline bool marksHostOneSession(bool rode, int slot, qint64 sinceStandbyMs)
{
    return !rode && slot == 0 && sinceStandbyMs >= 0 && sinceStandbyMs < kTakeOverWindowMs;
}

} // namespace OwnerFeed
