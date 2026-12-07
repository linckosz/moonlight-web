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

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QtGlobal>

/**
 * The idle timeout (session_idle_timeout_minutes, issue #68), and the seats of
 * devices that joined a stream and went without leaving.
 *
 * Pure: the caller says what streams and seats there are, with the times it
 * took itself on its own steady clock (InputActivity::monotonicMs), never a
 * time a worker or a page sent; this says what ends.
 */
namespace IdleSweep {

/// session_idle_timeout_minutes as it applies: under --noadmin only, and 0
/// (never) otherwise, whatever the file says.
inline int effectiveMinutes(bool adminLocked, int fileMinutes)
{
    return adminLocked && fileMinutes > 0 ? fileMinutes : 0;
}

/// What a stream ends with.
struct Group
{
    /// The host where everyone on it shares its app; where each device runs
    /// its own, the device's own seat ("host"+NL+"uid"), or the host's
    /// guests ("host"+NL+"*") for a guest of an invitation or a device that
    /// joined, NL being a line feed: no uniqueid has one, nor a "*".
    QString key;
    /// A guest where each device runs its own app: which seat it watches is
    /// not known here, so its use keeps every seat of the host, and it goes
    /// only when nobody on the host used anything. Never a seat's app quit
    /// under its uid, which is its own and not the seat's.
    bool guests = false;
};

/// The group of a stream on @p hostUuid: @p perDevice, each device runs its
/// own app there; @p ownerSlot, a device's own stream rather than a guest's;
/// @p uid, the device's uniqueid.
inline Group groupOf(const QString& hostUuid, bool perDevice, bool ownerSlot, const QString& uid)
{
    if (!perDevice) return {hostUuid, false};
    if (!ownerSlot) return {hostUuid + QStringLiteral("\n*"), true};
    return {hostUuid + QLatin1Char('\n') + uid, false};
}

/// The host a group is on.
inline QString hostOf(const QString& groupKey)
{
    return groupKey.section(QLatin1Char('\n'), 0, 0);
}

/// A stream up on a host.
struct Stream
{
    /// What it ends with (groupOf).
    Group group;
    /// When somebody last used it, as the server heard it; 0 if nobody has.
    qint64 lastInputMs = 0;
    /// When the server started it.
    qint64 startedMs = 0;
};

/// The groups nobody used for @p minutes: counted from the latest use of any
/// stream of the group, or from its start where nobody used it; a seat's
/// group counts its host's guests too, and the host's guests count every
/// stream of their host. Never a group with a start under way (@p pending),
/// and never anything when @p minutes is 0. In the order the streams name
/// them.
inline QStringList expiredGroups(const QList<Stream>& live, qint64 nowMs, int minutes,
                                 const QSet<QString>& pending)
{
    QStringList out;
    if (minutes <= 0) return out;
    const qint64 limitMs = qint64(minutes) * 60 * 1000;
    QStringList order;
    QHash<QString, bool> isGuests;
    for (const Stream& s : live)
        if (!isGuests.contains(s.group.key)) {
            order.append(s.group.key);
            isGuests.insert(s.group.key, s.group.guests);
        }
    for (const QString& key : order) {
        if (pending.contains(key)) continue;
        const QString host = hostOf(key);
        qint64 latest = 0;
        for (const Stream& s : live) {
            const bool counts = s.group.key == key || (hostOf(s.group.key) == host &&
                                                       (s.group.guests || isGuests.value(key)));
            if (counts) latest = qMax(latest, qMax(s.lastInputMs, s.startedMs));
        }
        if (nowMs - latest >= limitMs) out.append(key);
    }
    return out;
}

/// The minutes a sweep goes by: under --noadmin, effectiveMinutes; otherwise,
/// with several devices on one stream (@p keyOn), the file's, for the streams
/// their owner left to their guests only (sweptGroups); else 0, never.
inline int sweptMinutes(bool adminLocked, bool keyOn, int fileMinutes)
{
    if (adminLocked) return effectiveMinutes(true, fileMinutes);
    return keyOn && fileMinutes > 0 ? fileMinutes : 0;
}

/// The groups a sweep ends (expiredGroups, at sweptMinutes): under --noadmin,
/// every group nobody used; otherwise only those of @p heldGroups, a host's
/// streams with no owner's stream left on it, held by guests alone. An
/// owner's own stream outside a kiosk is never swept.
inline QStringList sweptGroups(bool adminLocked, bool keyOn, int fileMinutes,
                               const QList<Stream>& live, const QSet<QString>& heldGroups,
                               qint64 nowMs, const QSet<QString>& pending)
{
    const int minutes = sweptMinutes(adminLocked, keyOn, fileMinutes);
    const QStringList expired = expiredGroups(live, nowMs, minutes, pending);
    if (adminLocked) return expired;
    QStringList out;
    for (const QString& key : expired)
        if (heldGroups.contains(key)) out.append(key);
    return out;
}

/// How long a seat of a device that joined may stay with no stream before it
/// is freed: the same two minutes as a start under way (kJoinStartingSecs).
inline constexpr qint64 kEmptySeatMs = 120 * 1000;

/// A seat of a device that joined a stream, as a sweep finds it.
struct Seat
{
    int slot = -1;
    /// Its stream runs: a worker in its slot.
    bool live = false;
    /// A start is under way for it.
    bool startPending = false;
    /// When it last joined (ShareManager::joinedAt): only to tell a new join
    /// from the same one.
    qint64 joinedAtSecs = 0;
};

/// The seats of devices that went without leaving: empty for kEmptySeatMs,
/// counted from the first sweep that found them empty. A stream on the seat,
/// a start under way for it, or a new join counts again from zero.
class EmptySeats
{
public:
    /// The seats to free now, from every joined seat there is (a seat not in
    /// @p seats is forgotten).
    QList<int> abandoned(const QList<Seat>& seats, qint64 nowMs)
    {
        QList<int> out;
        QHash<int, Since> kept;
        for (const Seat& seat : seats) {
            if (seat.live || seat.startPending) continue;
            Since since = m_Since.value(seat.slot, Since{nowMs, seat.joinedAtSecs});
            if (since.joinedAtSecs != seat.joinedAtSecs) since = Since{nowMs, seat.joinedAtSecs};
            if (nowMs - since.emptyMs >= kEmptySeatMs)
                out.append(seat.slot);
            else
                kept.insert(seat.slot, since);
        }
        m_Since = kept;
        return out;
    }

private:
    struct Since
    {
        qint64 emptyMs = 0;
        qint64 joinedAtSecs = 0;
    };
    QHash<int, Since> m_Since;
};

} // namespace IdleSweep
