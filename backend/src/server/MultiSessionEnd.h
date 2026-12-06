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

#include <QList>
#include <QSet>
#include <QString>
#include <QtGlobal>

/**
 * How a stream ends with several devices on it (multi_session_enabled, issue
 * #68): a Stop is the device leaving, and the host's app ends with the last
 * one out, never under anybody still watching.
 *
 * Pure: the caller says what is still streaming the host once this device's
 * own streams are gone; this says what the Stop does to the app.
 */
namespace MultiSessionEnd {

struct Input
{
    /// multi_session_enabled (HttpRequest::multiSession).
    bool keyOn = false;
    /// Each device runs its own app on a seat of its own (MultiSeat): its
    /// Stop already ends nothing of anyone else's.
    bool appPerDevice = false;
    /// Someone else still streams the host once this device's streams end:
    /// another device, one that joined, a guest of the owner's invitation.
    bool othersStay = false;
};

/// Whether a Stop only takes the device off the stream: no cancel to the
/// host, its "Quit the app when the stream stops" left for the last one out,
/// whoever asks, the administrator included (the administrator ends every
/// stream on purpose, with stop-session). Otherwise, the Stop as without the
/// key.
inline bool leavesOnly(const Input& in)
{
    return in.keyOn && !in.appPerDevice && in.othersStay;
}

/// A stream still on the host once a leaving device's own are gone.
struct OtherStream
{
    /// One of the owner's slots, where a device may hold two legs (its
    /// stream and its standby); otherwise a guest's seat, one device each.
    bool ownerSlot = false;
    /// The device of an owner's slot (its client_uniqueid); empty when it
    /// names none, which counts as a device of its own.
    QString device;
};

/// How many devices still stream the host after a Stop that only left
/// (leavesOnly), for the leaving device's page to say: each guest's seat, and
/// the owner's slots by device, so two legs of one device count once.
inline int othersOnStream(const QList<OtherStream>& others)
{
    QSet<QString> devices;
    int count = 0;
    for (const OtherStream& other : others) {
        if (other.ownerSlot && !other.device.isEmpty()) {
            if (devices.contains(other.device)) continue;
            devices.insert(other.device);
        }
        ++count;
    }
    return count;
}

/// Who leaves the host's app.
enum class Leaver
{
    Owner, ///< a device that started the stream, by its Stop
    Guest, ///< a device that joined it, or a guest of an invitation, by its Leave
};

/// Whether the last one out closes the host's app: never while anybody else
/// streams it; where the host keeps no app for a later resume (issue #24), as
/// ever; otherwise only by the owner's "Quit the app when the stream stops"
/// (@p quitApp). A device that joined never closes the app, whatever it asked:
/// it stays open until it is idle, or until someone quits it.
inline bool closesApp(Leaver who, bool othersStay, bool quitApp, bool appOutlivesStream)
{
    if (othersStay) return false;
    if (!appOutlivesStream) return true;
    return who == Leaver::Owner && quitApp;
}

/// A device that joined the host's stream, as a stop-session finds it.
struct JoinedSeat
{
    /// Its stream runs: a worker in its slot.
    bool live = false;
    /// When it last joined (ShareManager::joinedAt), unix seconds.
    qint64 joinedAtSecs = 0;
};

/// How long a joined device's start counts as under way without a stream yet:
/// the gate's window for a start not up yet (two minutes). A seat older than
/// that with no stream is a device gone without leaving, and keeps nobody
/// from ending the host's streams.
inline constexpr qint64 kJoinStartingSecs = 120;

/// Whether a stop-session, which ends every stream of the host, is refused:
/// a device that joined streams it, or is starting to, and the caller is not
/// the administrator (SeatClaims::adminEscape). A guest of the owner's
/// invitation is not one: it goes with the owner's stream, as ever.
inline bool stopSessionRefused(bool keyOn, bool administrator, const QList<JoinedSeat>& joined,
                               qint64 nowSecs)
{
    if (!keyOn || administrator) return false;
    for (const JoinedSeat& seat : joined) {
        if (seat.live) return true;
        // A clock set back since the join counts for nothing, never for longer.
        if (seat.joinedAtSecs > 0 && nowSecs >= seat.joinedAtSecs &&
            nowSecs - seat.joinedAtSecs < kJoinStartingSecs)
            return true;
    }
    return false;
}

} // namespace MultiSessionEnd
