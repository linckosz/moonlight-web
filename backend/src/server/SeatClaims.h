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

#include "common/Types.h"
#include "server/StreamOwner.h"

#include <QHash>
#include <QString>

#include <functional>
#include <optional>

/// Where each device has a seat of its own (MultiSeat: runningAppPerDevice),
/// which device a seat belongs to, as the server saw it rather than as a page
/// says it.
///
/// A seat is keyed by the browser's client_uniqueid. The first signed-in
/// device to list the apps of a seat, or to start on it, is the one it is
/// recorded for; from then on only that device lists, starts, reads or quits
/// on it. Quitting another device's seat is the administrator's, from this
/// machine or an admin unlock — never a TV on plain HTTP nor the tunnel.
///
/// In memory only: a restart forgets every record while the seats' apps keep
/// running. A device then gets its seat back by listing or starting on it, as
/// it always could; a Stop or a Quit of a seat nobody is recorded for stays
/// the administrator's.
///
/// Bounded: kMaxEntries in all, kMaxPerOwner for one owner. A record goes
/// when the seat is released, or when its session expires; a revoked or
/// signed-out device's seats stay recorded for nobody until released.
class SeatClaims
{
public:
    static constexpr int kMaxEntries = 256;
    static constexpr int kMaxPerOwner = 8;

    /// What the request does with the seat it names.
    enum class Use
    {
        Apps,       ///< GET apps: claims the seat (MultiSeat allocates it there)
        Start,      ///< POST start: claims the seat, then streams on it
        RunningApp, ///< GET running-app: reads what the seat runs
        Quit,       ///< POST quit, POST stop-session: ends the seat's app
    };

    enum class Outcome
    {
        Allow,
        BadFormat, ///< not an id a browser or the TV app makes
        NotYours,  ///< recorded for another device, or for nobody and not the administrator
        NoOwner,   ///< a caller nobody can name cannot hold a seat
        Full,      ///< the bounds are reached
    };

    /// The id a browser (BackendClient.clientUniqueId) and the TV app make:
    /// 16 hexadecimal characters. Anything shorter could be guessed.
    static bool wellFormed(const QString& raw);

    /// The administrator's way out: this machine, or an admin unlock — never
    /// a TV on plain HTTP, never the tunnel.
    static bool adminEscape(const HttpRequest& req);

    /// Decides, and for Apps and Start records the seat for @p who when
    /// nobody holds it yet. @p uid is the sanitized id.
    Outcome admit(const QString& hostUuid, const QString& uid, const QString& raw,
                  const StreamOwner& who, Use use, bool adminEscape);

    /// The seat went back to the pool.
    void release(const QString& hostUuid, const QString& uid);

    /// What becomes of a gone session's seats.
    enum class Gone
    {
        Expired, ///< dropped: the device gets them back as after a restart
        Ended,   ///< kept for nobody: quitting them is the administrator's
    };

    /// Sessions are gone: the seats recorded for an owner @p gone says yes to
    /// are dropped when they expired, and kept for nobody when they were
    /// revoked or logged out. Nobody starts or lists on a seat kept for
    /// nobody, and quitting it is the administrator's, until it is released.
    void forget(const std::function<bool(const StreamOwner&)>& gone, Gone how);

    bool recorded(const QString& hostUuid, const QString& uid) const;
    int size() const { return m_Owners.size(); }

    /// The refusal for @p outcome, nothing when allowed.
    static std::optional<HttpResponse> refusal(Outcome outcome);

    static const char* outcomeName(Outcome outcome);

private:
    static QString keyOf(const QString& hostUuid, const QString& uid);
    int heldBy(const StreamOwner& who) const;

    QHash<QString, StreamOwner> m_Owners;
};
