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

#include "server/StreamOwner.h"

#include <QList>
#include <QString>

/**
 * Whether a request may go on where somebody else is already streaming the
 * host, with several devices on one stream (multi_session_enabled, issue #68).
 *
 * Nobody's stream is ever ended, replaced or taken over by somebody else's
 * request: a start where someone else streams is told to join instead, and
 * a second leg, a start again after a crash, a Stop or a stop-session that
 * would reach someone else's stream are refused, nothing touched.
 *
 * Pure: the caller says who asks, what for, and whose streams the request
 * would reach on that host; this says yes, join, or no. Nothing here starts,
 * ends or looks anything up.
 *
 * In this order, the first that applies decides:
 *  - the key off: as without it;
 *  - nobody's stream in reach, or only the caller's own: as without it;
 *  - a stop-session from the administrator (this machine, or an admin
 *    unlock; never a TV on plain HTTP nor the tunnel): as without it — a stuck
 *    stream has a way out without a restart. Never a start: the administrator
 *    joins like anyone; nor a Stop, which is the administrator's device
 *    leaving like anyone's;
 *  - a start (fresh, or the same start on the next transport): join instead;
 *  - a second leg or a start again after a crash: no;
 *  - a Stop or stop-session: no.
 */
namespace MultiSessionGate {

/// What the request does to the host's streams.
enum class Action
{
    Fresh,       ///< a start that is nobody's second leg: the same app or another
    Fallback,    ///< the same start again on the next transport (transport_index > 0)
    Standby,     ///< the second leg of a quality switch (standby + session_slot)
    Reconnect,   ///< a start again after a worker crash (reconnect_of)
    StopSession, ///< POST stop-session: every stream of the host
    Quit,        ///< POST quit: the streams it names
};

enum class Verdict
{
    Allow,  ///< go ahead, as without the key
    Join,   ///< someone else streams there: join that stream instead
    Refuse, ///< someone else's stream, and this request may not reach it
};

/// Why, for the tests and the logs (never anybody's token).
enum class Why
{
    KeyOff,
    NothingInReach,
    SameOwner,
    Administrator,
    InUse,
    OwnerOnly,
    ReconnectRefused,
};

/// A stream the request would reach: whose it is, what it streams, and the
/// slot it streams in.
struct Stream
{
    StreamOwner owner;
    int appId = 0;
    /// -1 for one in no slot: a start not up yet, the stream this process runs itself.
    int slot = -1;
};

struct Input
{
    /// multi_session_enabled (HttpRequest::multiSession).
    bool keyOn = false;
    /// Who asks (StreamOwner::of(req.isThisMachine, token)).
    StreamOwner requester;
    Action action = Action::Fresh;
    /// The streams the request would end, replace or share on that host,
    /// one entry per slot (a standby leg is its stream again).
    QList<Stream> inReach;
    /// The administrator's way out (SeatClaims::adminEscape): ends every
    /// stream with stop-session, never starts one nor reaches another's with
    /// a Stop.
    bool administrator = false;
};

struct Decision
{
    Verdict verdict = Verdict::Refuse;
    Why why = Why::OwnerOnly;
    /// Join: the app of the first stream of someone else's in reach, the one
    /// the page offers to join.
    int appId = 0;
    /// The index in Input::inReach of that stream, -1 when none.
    int firstOther = -1;

    bool allowed() const { return verdict == Verdict::Allow; }
    /// The error on the wire, empty when allowed.
    QString code() const;
    /// The status it goes with, 200 when allowed.
    int status() const;
};

/// Whether a quit reaches the stream a page of @p slotUniqueId started. A quit
/// that ends the host's app for everyone (@p endsTheApp: a host-wide cancel)
/// reaches every stream there, whatever the page names; any other reaches the
/// streams of the browser it names, an empty id on either side read as that
/// browser's (as the quit itself picks them).
bool quitReaches(bool endsTheApp, const QString& quitUniqueId, const QString& slotUniqueId);

Decision decide(const Input& in);

/// The verdict's name, for logs.
const char* whyName(Why why);

} // namespace MultiSessionGate
