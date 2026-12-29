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

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <memory>
#include <optional>
#include <utility>

class HttpServer;
class OwnerProof;

/**
 * Everything the share routes need from the stream lifecycle, which lives in
 * main.cpp. Passed in rather than reached for, so ShareRoutes stays a thin
 * HTTP layer over ShareManager.
 */
struct ShareRoutesDeps
{
    /// Start a player's stream on their slot. Answers with the same payload as
    /// POST /api/hosts/:id/start so the frontend reuses its pipeline verbatim.
    /// @p height is one of 720/1080/1440, or 0 for Auto: worked out there from
    /// the screen @p req describes, at the host's shape (GuestProfile);
    /// @p aspect is a "W:H" override of that shape (width is derived from it)
    /// — everything else (fps, codec, bitrate) is decided server-side. @p serverHost is the
    /// hostname the player reached us on, needed to build the signaling URL they must come back to.
    /// @p transportIndex is the rung of the transport chain to try, walked by the
    /// guest's browser exactly as the owner's walks theirs; @p req is the join
    /// request itself, for where the guest is and how they arrived.
    std::function<void(int slot, int height, QString aspect, ShareManager::Permissions perms,
                       QString serverHost, int transportIndex, const HttpRequest& req,
                       ResponseCallback respond)>
        startPlayerStream;

    /// Tear a player's worker down without touching Sunshine or other slots.
    /// @p notifyEnded sends the "the owner ended it" notice first — true when
    /// the owner pulled the plug, false when the player left on their own.
    std::function<void(int slot, bool notifyEnded)> stopPlayerStream;

    /// How the stream @p streamId of @p slot ended ("live", "crashed",
    /// "ended", "stopped", "dropped"), "unknown" for one that is not that
    /// slot's. "dropped" only to the device that started it (@p cookie, its
    /// player cookie): anyone else reads "unknown". Asked by a guest whose
    /// link went: a crash is started again, a live or dropped stream taken
    /// back (rejoin_of), anything else is not.
    std::function<QString(int slot, const QString& streamId, const QString& cookie)> streamState;

    /// Why the guest of @p slot with @p cookie may not take back its stream
    /// @p streamId after a cut (rejoin_of); empty when it may: only a stream
    /// of that slot, started by that device, still live or dropped within its
    /// grace (StreamEnds::rejoinRefusal).
    std::function<QString(int slot, const QString& streamId, const QString& cookie)> rejoinRefusal;

    /// Takes one rejoin for the device of @p cookie: false past
    /// RejoinLimit::kMaxRejoins in its window.
    std::function<bool(const QString& cookie)> takeRejoin;

    /// The stream @p streamId, taken back by its page, is stopped: nobody
    /// takes it back a second time.
    std::function<void(const QString& streamId)> retireStream;

    /// What joining @p slot would do right now: the display name of the app the
    /// invitation leads to, and whether the guest's arrival would *launch* it
    /// rather than join something already up. Answered per slot, because an
    /// invitation is bound to one host and what runs elsewhere is beside the
    /// point. An empty name means the app could not be resolved (host not polled
    /// yet); the join page then stays silent about it rather than guessing.
    std::function<std::pair<QString, bool>(int slot)> joinTarget;

    /// The host uuid + app id the owner is streaming *right now*, empty uuid when
    /// nothing is up. Read at activation time to bind the share to that host, so
    /// the link can never later be routed to a different machine. Asked for the
    /// session the request comes from (@p sessionToken), and the host its board
    /// was opened on (@p wantedHost, empty when it names none): the stream of
    /// that device on that host first, so two devices of one owner streaming two
    /// machines each invite to their own.
    std::function<std::pair<QString, int>(const QString& sessionToken, const QString& wantedHost)>
        currentOwnerContext;

    /// The pairing key a board request that hands out a guest's way in must
    /// prove it holds (OwnerProof): the session's own, off the tunnel. Empty when
    /// there is nothing to prove — through the tunnel, whose line proved it
    /// already, or for a session that never had a key.
    std::function<QByteArray(const HttpRequest& req)> ownerProofKey;

    /// This host's MW-BIND-v1 identity, as PairingCrypto::keyId gives it. Part
    /// of what a board proof signs.
    std::function<QString()> hostKeyId;

    /// Whether the owner has a stream of @p hostUuid up right now: what a
    /// guest's header counts them by (/api/share/player/presence). Not
    /// currentOwnerContext, which outlives the owner's Leave on purpose.
    std::function<bool(const QString& hostUuid)> ownerWatching;

    /// Whether @p hostUuid is a known, paired host and @p appId one of its apps.
    /// Checked when an invitation is opened cold — with no stream running, the
    /// host and app come from the board rather than from what is already up, so
    /// they are input and get treated as such.
    std::function<bool(const QString& hostUuid, int appId)> hostAppExists;

    /// The host machine's display name, shown on the "Join <machine>" button.
    std::function<QString()> machineName;

    /// The whole address a guest opens for @p token, or an empty string when
    /// this machine has no way of being reached from off its own network — the
    /// caller then falls back to its LAN IPv4. Never loopback: the guest is on
    /// another PC.
    ///
    /// A whole URL rather than an origin, because the form it takes is not one.
    /// The path is spent on this machine's rendezvous identifier, which the
    /// introduction server has to see to route the call at all, and the
    /// invitation rides in the fragment, which a browser never sends to the
    /// server it fetched the page from. Composing it here from an origin would
    /// put the token in that server's request line.
    std::function<QString(const QString& token)> playerLink;

    /// Whether this machine is reachable from outside RIGHT NOW.
    ///
    /// Deliberately not part of the decision above: an invitation is made to be
    /// opened later, so a link stays valid — and stays the same characters —
    /// through a line that comes and goes. This only lets the board say so,
    /// rather than letting the owner hand out an address believing it answers.
    std::function<bool()> remoteReachable;

    /// True when this machine currently reports anonymous session statistics.
    /// A guest's own session is one of the things counted, so the join page
    /// says so — they cannot change the answer, but they get to know it.
    std::function<bool()> statsReporting;

    /// How the guests of @p hostUuid get their picture. On a native host with
    /// the shared feed switched on they all watch one encode of it, so its
    /// height is Auto (ShareManager::feedHeight), not the guest's pick.
    /// Every other host — a native one without the feed included (issue #67):
    /// neither, each guest picks and gets a stream of their own.
    struct GuestPicture
    {
        bool ownerHeight = false;
        bool shared = false;
    };
    std::function<GuestPicture(const QString& hostUuid)> guestPicture;

    // ── Several devices on one stream (issue #68) ───────────────────────────

    /// The store of the board's and the join's proof challenges, one for both:
    /// a challenge drawn at /api/share/owner-proof is checked by the join route
    /// (JoinRoutes) too. A store of its own when none is given.
    std::shared_ptr<OwnerProof> proofs;

    /// The stream PIN, asked of every board request that hands out a way into
    /// a stream or widens one (activate, credentials, permissions, ttl):
    /// nullopt when none is in force or the body's "pin" is the right one,
    /// the refusal otherwise (StartPin::askTyped). Asked after the board's
    /// other refusals and before anything is minted, read or changed.
    std::function<std::optional<HttpResponse>(const HttpRequest& req, const QJsonObject& body)>
        streamPinRefusal;
    /// Whether that PIN is in force now, for the board to ask it first.
    std::function<bool()> streamPinInForce;
    /// Whether the caller (its session, nothing the page says) typed that PIN
    /// to start the stream of this host that runs now, under the PIN in force
    /// (StartPin::typedForLive): then none of the requests above asks it, and
    /// the status says it is not required. /api/share/pin-check always asks.
    std::function<bool(const HttpRequest& req, const QString& hostUuid)> streamPinTypedForLive;
    /// Asked first by a guest's PIN at /api/share/player/pin: a stream PIN
    /// that came into force or changed since the last look revokes the
    /// invitations no device has come in by, before this one is redeemed.
    std::function<void()> beforeGuestPin;

    /// What linkRight answers.
    struct LinkRight
    {
        /// The answer to give when the caller may not.
        std::optional<HttpResponse> refused;
        /// A new link: the host and the app it leads to, whose stream its
        /// guest is on, and that stream's number (tieLink).
        QString hostUuid;
        int appId = -1;
        StreamOwner owner;
        quint64 stream = 0;
    };
    /// Set where each stream has a PIN of its own (multi_session_pin_mode
    /// "stream"): links are for whoever runs the stream, and no PIN is asked.
    /// Whether the caller of @p req, its proof checked by the route, may open a
    /// link on @p hostUuid onto the stream @p appId shows; with @p slot (not
    /// -1), hand out or widen the link of that row; with no host, set a row for
    /// any stream it runs.
    std::function<LinkRight(const HttpRequest& req, const QString& hostUuid, int appId, int slot)>
        linkRight;
    /// Set with it: the link the caller of @p req just opened on row @p slot
    /// leads to @p stream, and to no other. False when it is not to have it.
    std::function<bool(const HttpRequest& req, int slot, quint64 stream)> tieLink;
    /// Set with it: the caller of @p req, its proof checked by the route, is
    /// about to be given the address and the PIN of the link of row @p slot.
    /// False when it is not to have them.
    std::function<bool(const HttpRequest& req, int slot)> linkGiven;
    /// Set with it: whether the caller of @p req may end the link of row
    /// @p slot, its session taken into account only once @p proven. nullopt
    /// when nobody runs the stream it leads to: the row then ends as any.
    std::function<std::optional<bool>(const HttpRequest& req, int slot, bool proven)> mayEndLink;
    /// Set likewise: the page of joined seat @p slot closed or comes back, its
    /// stream ended (StreamDesk). True when the seat waits for it, false when
    /// it goes (PlayerSeat::leave).
    std::function<bool(int slot)> seatWaits;
};

/// Register the share API. A no-op when ShareManager::kSessionSharingEnabled is
/// false, which is exactly what makes the feature vanish (unknown route → 404).
void registerShareRoutes(HttpServer& server, ShareManager& share, const ShareRoutesDeps& deps);
