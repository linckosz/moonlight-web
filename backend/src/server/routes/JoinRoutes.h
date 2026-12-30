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
#include "server/ShareManager.h"
#include "server/StreamOwner.h"

#include <QByteArray>
#include <QString>

#include <functional>
#include <optional>

class JoinedLevels;
class MultiSessionPin;
class OwnerProof;
class RestRouter;
class StreamDesk;

/// What the join route takes from the server around it, as functions: the
/// tests stand in for the server.
struct JoinRoutesDeps
{
    /// The raw session cookie a request carries (HttpServer::sessionTokenFromRequest).
    std::function<QString(const HttpRequest&)> sessionToken;
    /// The pairing key bound to a session, empty when it has none. Read for
    /// every request, through the tunnel too: a join's proof is always asked.
    std::function<QByteArray(const QString& token)> pairingKey;
    /// The name a session's machine goes by (AuthManager::sessionMachineName).
    std::function<QString(const QString& token)> machineName;
    /// This host's MW-BIND-v1 identity, part of what a proof signs.
    std::function<QString()> hostKeyId;
    /// The address bucket a request counts in: AuthManager::rateLimitKey on
    /// the address the server trusts for it (AuthManager::attemptAddress), so
    /// a request carried in by a local proxy or the tunnel counts as its real
    /// caller, never as 127.0.0.1 for everybody.
    std::function<QString(const HttpRequest&)> addressKey;
    /// A failed proof, for ConnectionGuard. A wrong PIN is never reported.
    std::function<void(const QString& clientAddress)> reportAuthFailure;
    /// The stream someone is watching on a host, as the join needs it.
    struct Stream
    {
        bool live = false;     ///< an owner stream of that host is up
        bool supported = true; ///< false on a host that gives each device its own session
        int appId = -1;
        StreamOwner owner; ///< who started it
        /// Its number where each stream has a PIN of its own (StreamDesk).
        quint64 number = 0;
    };
    /// The owner stream of @p hostUuid, on @p appId when one is named (>0).
    std::function<Stream(const QString& hostUuid, int appId)> ownerStream;
    /// The stream join PIN: empty while none is asked (AppSettings::multiSessionPin).
    std::function<QString()> pin;
    /// Whether a token is an ephemeral session (AuthManager::isEphemeralSession)
    /// or no live session: never waived the PIN (StartPin::waivedFor). Unset:
    /// every token is.
    std::function<bool(const QString& token)> isEphemeral;
    /// multi_session_level (AppSettings::multiSessionLevel): in booth mode the
    /// most a device that joins gets, read again at each use. Outside booth
    /// mode a device that joins has every input, whatever it says.
    std::function<QString()> ceiling;
    /// Milliseconds since the epoch, for the proofs' challenges.
    std::function<qint64()> nowMs;
    /// The token of a TV on plain HTTP (HttpRequest::lanHttp) whose session
    /// holds at the address it asks from, empty otherwise: what its seat is
    /// held by. It has no pairing key to prove, and is not asked the PIN.
    std::function<QString(const HttpRequest&)> lanHttpToken;
    /// Keeps the player cookie of seat @p slot for the TV of @p token
    /// (LanSeats), which is never given it. false: not kept, no seat.
    std::function<bool(const QString& token, int slot, const QString& cookie)> keepLanSeat;
    /// Ends joined seat @p slot at once: its stream first, then the seat,
    /// then a TV's kept cookie for it. Without it, the seat alone is ended.
    std::function<void(int slot)> endSeat;
    /// Set where each stream has a PIN of its own (multi_session_pin_mode
    /// "stream"): the join then goes by it, and @p pin, @p isEphemeral and the
    /// levels are not asked.
    StreamDesk* desk = nullptr;
    /// With @p desk, whether a device types the PIN to join. Unset: it does.
    std::function<bool()> pinAsked;
};

/// The permissions a level names ("viewer", "gamer", "desktop", "full");
/// anything else is a viewer's.
ShareManager::Permissions multiSessionPermissionsFor(const QString& level);
/// The opaque digest a joined seat's holder goes by: never the session's token.
QString multiSessionHolderOf(const QString& sessionToken);

/// What the sharing board's writes answer a session that joined the stream on
/// @p hostUuid: in booth mode (@p booth), whatever its level,
/// 403 {error:"joined_booth"}; otherwise below the "full" level,
/// 403 {error:"joined_level"}. On any host's seat when @p hostUuid is empty (a
/// row bound to no host yet). nullopt otherwise, a session without a joined
/// seat included. Read from @p share on every request.
std::optional<HttpResponse> joinedLevelRefusal(ShareManager& share, const QString& sessionToken,
                                               const QString& hostUuid, bool booth);

/// POST /api/hosts/:id/join — {app_id?, pin?, owner_proof} (issue #68): a
/// device already signed in joins the stream someone else is watching on that
/// host. Only while multi_session_enabled is on (HttpRequest::multiSession), to
/// a signed-in session that proves its pairing key for that action on that
/// host, and with the stream join PIN while it is on. The PIN only ever travels
/// in the POST body, never in a URL, a log or an answer. Its seat has every
/// input, or in booth mode the level of @p levels.
/// A TV on plain HTTP (HttpRequest::lanHttp) joins by its session alone, with
/// neither a proof nor the PIN: the answer names its seat and sets no cookie,
/// the server keeps the seat's for it (JoinRoutesDeps::keepLanSeat).
///
/// Where each stream has a PIN of its own (JoinRoutesDeps::desk), that PIN is
/// asked, and drawn again once the device is in. A device that holds a seat on
/// that very stream is handed it back without typing anything, and this PC
/// joins without the PIN, with a seat of its own when its browser proves no
/// key. 401 {error:"pin_changed"} for the PIN before the current one.
///
/// A session sent away from that stream, or a request from the address it
/// joined from, is answered 403 {error:"sent_away"} while the stream lasts.
///
/// For the one who started the stream on that host, never for a TV on plain
/// HTTP (403 {error:"plain_http"}); outside booth mode, only when a signed-in
/// session started it:
///   GET  /api/hosts/:id/joined              → {booth, default_level, ceiling, seats}
///   POST /api/hosts/:id/joined/level        {level, owner_proof}: the next ones,
///                                           booth mode only
///   POST /api/hosts/:id/joined/:slot/level  {level, owner_proof}: one seat, live
///   POST /api/hosts/:id/joined/:slot/send-away  {owner_proof}: outside booth
///                                           mode only, the seat ends at once
/// A level is never above multi_session_level, and outside booth mode never
/// above the seat's entry_level. The proof is made for the action
/// "joined_level" on that host, or "joined_send_away" on that host and seat.
///
/// Where each stream has a PIN of its own (JoinRoutesDeps::desk), these routes
/// are for that stream's owners (StreamRoles), in a booth and outside one, but
/// for the level of the next ones, a booth's only:
///   GET  /api/hosts/:id/joined?app_id=      -> {booth, per_stream, rights}, to
///                                           any device on the stream; for an
///                                           owner {stream, generation,
///                                           pin_asked, ceiling, default_level,
///                                           seats} as well, never the PIN
///   POST /api/hosts/:id/stream-pin          {action: "read" | "new", stream,
///                                           owner_proof} -> {pin, generation}
///   POST /api/hosts/:id/stream-owner        {owner, stream, seat, owner_proof}:
///                                           makes a device an owner, or takes
///                                           that back, never from the last one
///   POST /api/hosts/:id/stream-stop         {stream, seat, owner_proof}: ends
///                                           a device's streams there, the
///                                           starter's too, and never the app
///   POST /api/hosts/:id/joined/:slot/send-away  the same, by its seat
///   POST /api/hosts/:id/stream-level        {level, stream, seat, owner_proof}:
///                                           a device's level, the starter's
///                                           too while it is no owner
///   POST /api/hosts/:id/joined/:slot/level  the same, by its seat
///   POST /api/hosts/:id/joined/level        {level, stream, owner_proof}
/// "stream" and "seat" are the numbers the list gave, as strings: the proof
/// signs them (OwnerProof::StreamAct), and a seat somebody else has since
/// answers 404. This PC sends no proof for the stream it started itself.
/// Without a PIN for each stream, stream-pin, stream-owner, stream-stop and
/// stream-level answer 404.
void registerJoinRoutes(RestRouter& router, ShareManager& share, MultiSessionPin& pins,
                        OwnerProof& proofs, JoinedLevels& levels, JoinRoutesDeps deps);
