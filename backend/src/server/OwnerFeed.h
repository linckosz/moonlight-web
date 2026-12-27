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
 * The owner of an app on the shared stream (issue #68): while the app is
 * shared, the owner watches the one stream its guests watch (SharedFeed)
 * instead of a stream of its own; 30 s after the last guest, it is back on its
 * own. On the native host, and on a GameStream host that takes a second
 * session (wayFor), each way is the page's usual seamless switch: the new leg
 * starts beside the live one and takes over on its first picture, so the
 * owner never sees a cut. On a GameStream host that takes one session, the
 * owner's stream is cut instead: its guests' feed waits for that cut, and the
 * owner's start that follows rides the feed (Relaunch). The owner then stays
 * on the feed until it stops. A feed given up on (it died again and again)
 * sends the owner back to its own encoder the same way, behind a relaunch.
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
 * order held back waiting for the window's end. The way back after an order
 * to the feed is the exception: it goes at its time, and starts the window.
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
     * stream, and then nothing is ordered. An order given starts the window;
     * the first way back after an order to the feed does not wait for it.
     */
    std::optional<Leg> due(qint64 nowMs, std::optional<Leg> live)
    {
        m_Shared.settle(nowMs);
        if (!live) return std::nullopt;
        const Leg want = wanted(nowMs);
        if (want == *live) return std::nullopt;
        if (!backIsFree(want) && !m_Budget.mayRestart(nowMs)) return std::nullopt;
        m_Budget.restarted(nowMs);
        m_BackFree = want == Leg::Feed;
        return want;
    }

    /**
     * due() where the owner's stream is cut to ride the feed (Way::Cut): the
     * order to the feed alone, for an owner on its own encoder. The owner
     * stays on the feed until it stops, so the way back is never ordered and
     * never spends the window.
     */
    std::optional<Leg> dueToFeed(qint64 nowMs, std::optional<Leg> live)
    {
        m_Shared.settle(nowMs);
        if (!live || *live != Leg::Direct || wanted(nowMs) != Leg::Feed) return std::nullopt;
        return due(nowMs, live);
    }

    /// When to ask due() again for the owner on @p live: the end of the
    /// shared state, or of the window an order waits for; -1 for never.
    qint64 nextCheck(qint64 nowMs, std::optional<Leg> live) const
    {
        qint64 next = m_Shared.offAt();
        const Leg want = wanted(nowMs);
        if (live && want != *live) {
            const qint64 window = backIsFree(want) ? nowMs : m_Budget.nextAt(nowMs);
            if (next < 0 || window < next) next = window;
        }
        return next;
    }

private:
    bool backIsFree(Leg want) const { return want == Leg::Direct && m_BackFree; }

    SharedStream::DelayedOff m_Shared{SharedStream::kBackToSoloMs};
    SharedStream::RestartBudget m_Budget;
    /// An order to the feed was the last one given: the way back may go
    /// before the window's end, once.
    bool m_BackFree = false;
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

/**
 * Whether a request comes from the host's own network: from this LAN
 * (AuthManager::fromThisLan), or from a public address that is this network's
 * own (@p publicOnHostNetwork, NetClassify::sharesHostNetwork on the peer's
 * address). Both are worked out by the server from the request's peer
 * address, never from a header or anything the page says.
 */
inline bool onHostNetwork(bool fromThisLan, bool publicOnHostNetwork)
{
    return fromThisLan || publicOnHostNetwork;
}

/// A standby launch, as the launch handler read it.
struct StandbyAsk
{
    /// The multi-session gate let it through as a standby (GateAction::Standby).
    bool passedGate = false;
    /// onHostNetwork on this request.
    bool onHostNetwork = false;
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
 * on the host's own network (onHostNetwork), while @p switchWants says Feed.
 * Anything else is a direct standby. The feed running is the caller's last
 * check (SharedFeed::join).
 */
inline bool mayJoin(const StandbyAsk& ask, const LiveOwner& live, Leg switchWants)
{
    if (!ask.passedGate || !ask.onHostNetwork) return false;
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

/// How the owner of an app gets onto its shared feed.
enum class Way
{
    /// Beside its live stream, which goes once the feed shows.
    Seamless,
    /// Its own stream ends first: the host takes one session.
    Cut,
    /// Never: the host has no shared feed.
    None,
};

/**
 * The way for a host of @p provider (sharedfeedrules::providerOf): seamless on
 * the native host; on a GameStream host, seamless only where it is offered a
 * second session (@p dualOffered, DualSupport::offered), a cut otherwise; none
 * on any other host.
 */
inline Way wayFor(const QString& provider, bool dualOffered)
{
    if (provider == QLatin1String("native")) return Way::Seamless;
    if (provider == QLatin1String("gamestream")) return dualOffered ? Way::Seamless : Way::Cut;
    return Way::None;
}

/**
 * Whether the standby @p ask rides the shared feed on a host of @p provider:
 * mayJoin on the native host; on a GameStream host, only seamlessly (wayFor)
 * and only onto the feed of that very host and app (@p thisAppsHostFeed: the
 * feed is the GameStream host's of @p ask's host and app), with every check
 * of mayJoin. Never on any other host.
 */
inline bool mayRide(const QString& provider, bool thisAppsHostFeed, bool dualOffered,
                    const StandbyAsk& ask, const LiveOwner& live, Leg switchWants)
{
    if (provider == QLatin1String("native")) return mayJoin(ask, live, switchWants);
    if (wayFor(provider, dualOffered) != Way::Seamless || !thisAppsHostFeed) return false;
    return mayJoin(ask, live, switchWants);
}

/**
 * Whether the owner's page is told to switch, the seamless way, from the live
 * stream on its owner slot: always back from the feed (@p onFeed); toward the
 * feed only where its standby could ride it (mayJoin), that is, the live
 * stream has an authenticated device (@p hasSessionToken: a localhost stream
 * has none) and was started from the host's own network (@p onHostNetwork,
 * SessionPool::Slot::onHostNetwork). Anything else stays on its own encoder,
 * and is never told to start a standby that could not ride.
 */
inline bool mayOrderSeamless(bool onFeed, bool hasSessionToken, bool onHostNetwork)
{
    return onFeed || (hasSessionToken && onHostNetwork);
}

/// An owner's direct leg on the feed's host and app, as the server holds its
/// slot.
struct DirectLeg
{
    bool live = false;
    /// AuthManager::fromThisLan on the request that started it, kept in its
    /// slot (SessionPool::Slot::fromThisLan): false when not known.
    bool fromThisLan = false;
    /// A TV on plain HTTP, which never rides a feed.
    bool plainHttp = false;
};

/// Whether @p leg can ride the feed once cut: from this network, and not a TV
/// on plain HTTP.
inline bool ridesAfterCut(const DirectLeg& leg)
{
    return leg.live && leg.fromThisLan && !leg.plainHttp;
}

/**
 * Whether the feed of a host of way @p way waits for the owner's cut before it
 * opens its session there (SharedFeed, held): only where the owner's stream is
 * cut (Way::Cut), while a direct leg of the owner streams that host and app,
 * and only when every such leg can ride once cut (ridesAfterCut). @p ending:
 * the owner's direct streams there whose slot is already free and whose
 * worker still runs — on their way out, they hold the host's session until
 * gone, and the feed waits for them too. Anything else, the guests take their
 * way at once and the owner is never told to cut: a cut that could not ride
 * would lose its stream.
 */
inline bool holdsForCut(Way way, const QList<DirectLeg>& legs, int ending = 0)
{
    if (way != Way::Cut) return false;
    bool any = ending > 0;
    for (const DirectLeg& leg : legs) {
        if (!leg.live) continue;
        if (!ridesAfterCut(leg)) return false;
        any = true;
    }
    return any;
}

/// The order to the owner's page: which stream to watch, and whether its
/// stream ends first: the host takes one session, or, back to its own encoder,
/// the feed it watched was given up on and has no picture left to switch from.
struct FeedOrder
{
    bool feed = false;
    bool cut = false;
    bool operator==(const FeedOrder& o) const { return feed == o.feed && cut == o.cut; }
};

/// The order line to the owner's worker: the two booleans and nothing else.
inline QJsonObject order(bool feed, bool cut = false)
{
    return QJsonObject{{QStringLiteral("cmd"), QStringLiteral("feedMode")},
                       {QStringLiteral("feed"), feed},
                       {QStringLiteral("cut"), cut}};
}

/// The worker's reading of a line: the booleans of a feedMode order, cut
/// false when absent; nothing for any other line or any value that is not a
/// boolean.
inline std::optional<FeedOrder> orderOf(const QJsonObject& msg)
{
    if (msg.value(QStringLiteral("cmd")).toString() != QLatin1String("feedMode"))
        return std::nullopt;
    const QJsonValue feed = msg.value(QStringLiteral("feed"));
    if (!feed.isBool()) return std::nullopt;
    const QJsonValue cut = msg.value(QStringLiteral("cut"));
    if (!cut.isUndefined() && !cut.isBool()) return std::nullopt;
    return FeedOrder{feed.toBool(), cut.toBool(false)};
}

/// The owner's start after its stream ended beside a feed it may ride, as the
/// launch handler read it.
struct RelaunchAsk
{
    /// The multi-session gate let it through (Verdict::Allow) as a start of
    /// its own, never a standby.
    bool passedGate = false;
    /// AuthManager::fromThisLan on this request.
    bool fromThisLan = false;
    /// A TV on plain HTTP.
    bool plainHttp = false;
    /// Its slot, and who asks, from the request's authentication.
    int slot = -1;
    StreamOwner requester;
    /// The page's device id for that slot.
    QString device;
    QString hostUuid;
    int appId = 0;
    /// The authenticated device behind the request: a secret, compared in
    /// constant time, never logged.
    QString sessionToken;
};

/**
 * The tickets of the owner's direct legs that ended beside a GameStream feed
 * of their app, on a host of one session (Way::Cut): held or watched, the
 * feed holds the host's one session, and the owner's next start rides it
 * instead of asking the host for a session of its own.
 *
 * A ticket names who may use it — the same owner, from the same authenticated
 * device, by the page's id for either owner slot — and lasts kTicketMs from
 * that end. One per owner slot, host and app (a newer replaces it), used once:
 * marked used before the feed is joined, so two starts never both ride on it.
 * Every ticket goes when the share is reset or the owner stops. Its token is
 * never logged nor answered.
 */
class Relaunch
{
public:
    static constexpr qint64 kTicketMs = 12000;

    /// The owner's direct leg on @p slot ended at @p nowMs, beside the feed of
    /// @p hostUuid / @p appId. Nothing for a slot that is not an owner's, or
    /// with no host, device or authenticated device (localhost rides nothing).
    void left(int slot, const StreamOwner& owner, const QString& sessionToken,
              const QString& device, const QString& hostUuid, int appId, qint64 nowMs)
    {
        if (slot < 0 || slot >= kOwnerSlots || hostUuid.isEmpty() || device.isEmpty() ||
            sessionToken.isEmpty())
            return;
        forgetLapsed(nowMs);
        for (qsizetype i = 0; i < m_Tickets.size(); ++i)
            if (m_Tickets.at(i).slot == slot && m_Tickets.at(i).hostUuid == hostUuid &&
                m_Tickets.at(i).appId == appId) {
                m_Tickets.removeAt(i);
                break;
            }
        m_Tickets.append(
            {slot, owner, sessionToken, device, hostUuid, appId, nowMs + kTicketMs, false});
    }

    /**
     * Whether @p ask rides the feed on a ticket: passed the gate as a start of
     * its own, on this network, not a TV on plain HTTP, on an owner slot; the
     * same owner, the same authenticated device (constant time), the ticket's
     * device or its twin (pairedDevice), the same host and app; before the
     * ticket lapses and only once. The ticket is used before true is returned.
     */
    bool takes(const RelaunchAsk& ask, qint64 nowMs)
    {
        if (!ask.passedGate || !ask.fromThisLan || ask.plainHttp) return false;
        if (ask.slot < 0 || ask.slot >= kOwnerSlots) return false;
        if (ask.hostUuid.isEmpty() || ask.device.isEmpty()) return false;
        forgetLapsed(nowMs);
        for (Ticket& t : m_Tickets) {
            if (t.used || t.hostUuid != ask.hostUuid || t.appId != ask.appId) continue;
            if (!ask.requester.sameAs(t.owner)) continue;
            if (!sameSecret(ask.sessionToken, t.sessionToken)) continue;
            const bool sameDevice =
                t.device.compare(ask.device, Qt::CaseInsensitive) == 0 ||
                pairedDevice(t.device).compare(ask.device, Qt::CaseInsensitive) == 0;
            if (!sameDevice) continue;
            t.used = true;
            return true;
        }
        return false;
    }

    /// Every ticket goes: the share reset, or the owner stopped.
    void clear() { m_Tickets.clear(); }

    /// The tickets not used nor lapsed at @p nowMs.
    int usable(qint64 nowMs) const
    {
        int n = 0;
        for (const Ticket& t : m_Tickets)
            if (!t.used && nowMs < t.until) ++n;
        return n;
    }

private:
    struct Ticket
    {
        int slot = -1;
        StreamOwner owner;
        QString sessionToken;
        QString device;
        QString hostUuid;
        int appId = 0;
        qint64 until = 0;
        bool used = false;
    };

    void forgetLapsed(qint64 nowMs)
    {
        for (qsizetype i = m_Tickets.size() - 1; i >= 0; --i)
            if (nowMs >= m_Tickets.at(i).until) m_Tickets.removeAt(i);
    }

    QList<Ticket> m_Tickets;
};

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

/// Whether an owner's stream ending keeps its host to one session because the
/// GameStream feed of its app took its place: a direct leg (not @p rode) of an
/// owner slot, ended within kTakeOverWindowMs of that feed's session coming up
/// on the host (@p sinceFeedUpMs; < 0: none up). Only the feed's own session
/// and the owner's own end weigh here, never anything a guest does.
inline bool feedTookThePlace(bool rode, int slot, qint64 sinceFeedUpMs)
{
    return !rode && slot >= 0 && slot < kOwnerSlots && sinceFeedUpMs >= 0 &&
           sinceFeedUpMs < kTakeOverWindowMs;
}

} // namespace OwnerFeed
