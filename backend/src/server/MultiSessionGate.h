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

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QtGlobal>

#include <functional>
#include <utility>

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

/// Where a stream in reach stands, for the logs' counts.
enum class Reach
{
    OwnerSlot, ///< one of the owner's slots
    GuestSlot, ///< a guest's seat: a device that joined, or a guest of an invitation
    Pending,   ///< a start on its way, an owner's or a guest's
    InProcess, ///< the stream this process runs itself
};

/// A stream the request would reach: whose it is, what it streams, and the
/// slot it streams in. A guest's stream is the owner's whose stream it shows
/// (streamOwnerOf), so a guest's seat keeps the owner's stream in reach once
/// the owner has left it.
struct Stream
{
    StreamOwner owner;
    int appId = 0;
    /// -1 for one in no slot: a start not up yet, the stream this process runs itself.
    int slot = -1;
    Reach reach = Reach::OwnerSlot;
};

/// A stream that may be in reach of a request, as the caller found it on the
/// host: the stream, its device, and the screen it captures.
struct Candidate
{
    Stream stream;
    /// Its device (client_uniqueid), empty when it names none.
    QString device;
    /// The screen it captures (the caller's capture key), empty where the
    /// host runs one app at a time.
    QString screen;
};

/// A screen not worked out: it stands for every screen, so a stream on it is
/// in reach of a start on any of them.
inline constexpr char kAnyScreen[] = "*";

/// What a start's body asks, as the gate reads it: the second leg of a
/// quality switch (@p standby), a start again after a worker crash
/// (reconnect_of), the next transport (transport_index > 0), and otherwise a
/// Fresh start. Nothing else in the body counts here.
Action startAction(const QJsonObject& body, bool standby);

/// Whether the guests' streams count for @p action: for every request but a
/// Quit, which takes only the asking device off the stream (MultiSessionEnd).
bool guestsCount(Action action);

/// The streams a request reaches among @p candidates: none with the key off,
/// never a guest's for a Quit, and of the others those @p reaches keeps.
QList<Stream> collectInReach(bool keyOn, Action action, const QList<Candidate>& candidates,
                             const std::function<bool(const Candidate&)>& reaches);

/// Whether two streams of a host that runs apps side by side capture the same
/// screen: the same app, or the same screen by its key, kAnyScreen being every
/// screen. Two different apps with no key are two screens.
bool sameScreen(int appA, const QString& screenA, int appB, const QString& screenB);

/// The stream a device that joins a host is put on, among @p streams (that
/// host's, owners' and guests' seats): an owner's stream of the screen that
/// @p appId shows (@p screen, as the gate compares them: sameScreen; any
/// stream when @p appId is 0 or less), else a guest's seat on it, whose
/// stream stays its owner's once the owner has left it. Its index, -1 when
/// there is none.
int joinableStream(const QList<Candidate>& streams, int appId, const QString& screen = QString());

/// Whether a caller whose start found somebody else's stream can join it: the
/// join route holds a seat by the caller's session (its @p sessionToken, the
/// session cookie), so with none, this machine's included, there is no Join
/// to offer.
bool joinOffered(const QString& sessionToken);

/// The owner of the stream a guest's seat shows, the first known of: the
/// owner streaming that screen now, the owner who left it to its guests
/// (HeldStreams), the seat's own (the creator of an invitation, the owner of
/// the stream a device joined). Unknown when none is known: then the stream is
/// nobody's own, and every start there is told to join. A guest let in by one
/// device on a screen another's guests hold sees that other's stream, and is
/// counted as on it.
StreamOwner streamOwnerOf(const StreamOwner& ownerStreaming, const StreamOwner& held,
                          const StreamOwner& seat);

/// The streams owners left to their guests, by host and screen: whose they
/// were, for a guest whose seat starts after the owner left. In memory only.
class HeldStreams
{
public:
    static QString keyOf(const QString& host, const QString& screen);
    void note(const QString& host, const QString& screen, const StreamOwner& owner);
    /// Unknown when no note is kept for that screen.
    StreamOwner ownerOf(const QString& host, const QString& screen) const;
    void forget(const QString& host, const QString& screen);
    /// Keeps the notes of @p watched only (keyOf: a guest on that screen, or
    /// on its way there).
    void keepOnly(const QSet<QString>& watched);
    void clear() { m_Owners.clear(); }
    int size() const { return static_cast<int>(m_Owners.size()); }

private:
    QHash<QString, StreamOwner> m_Owners;
};

/// Whether a host list may say how many other devices stream a host
/// (`others_streaming`): only with the key on, never to a TV on plain HTTP
/// (@p lanHttp), and never to a device whose own stream there is the PC's
/// sign-in screen (@p signInOnly).
bool othersStreamingShown(bool keyOn, bool lanHttp, bool signInOnly);

/// Whether @p requester has a stream among @p inReach, or asks as the
/// administrator: its own owner's stream, or a guest's seat whose stream is
/// its own (streamOwnerOf), the stream it left to its guests. Unknown is
/// nobody's.
bool concernedBy(const StreamOwner& requester, bool administrator, const QList<Stream>& inReach);

/// How many streams of @p inReach are not @p requester's own: a guest's seat
/// always counts, even on the requester's stream; an owner's stream or the one
/// this process runs counts when it is somebody else's; a start under way
/// does not.
int othersStreaming(const StreamOwner& requester, const QList<Stream>& inReach);

/// The seats a stream PIN made (a device that joined), which end once the key
/// is off: they exist by it alone. A guest of an invitation goes by its own
/// rules. @p seats: each seat's slot and whether a stream PIN made it.
QList<int> seatsEndingWithoutKey(bool keyOn, const QList<std::pair<int, bool>>& seats);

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
/// The action's name and the verdict's, for logs.
const char* actionName(Action action);
const char* verdictName(Verdict verdict);

/// The gate's line for one decision, for the log: the host, the action, the
/// verdict and its reason, and how many streams of each kind were in reach.
/// Never a token, a name or an address. @p unwritten: the same decisions left
/// unwritten since its last line (GateLogThrottle).
QString logLine(const QString& host, Action action, const Decision& decision,
                const QList<Stream>& inReach, int unwritten);

/// One line per decision, but at most one a second for the same decision on a
/// host (the same action, verdict and reason): a loop of the same request
/// writes a line a second, and another decision is written at once.
class GateLogThrottle
{
public:
    /// Whether this decision's line is written now, at @p nowMs (a steady
    /// clock). When it is, @p unwritten is how many of the same went
    /// unwritten since its last line.
    bool admit(const QString& host, Action action, Verdict verdict, Why why, qint64 nowMs,
               int* unwritten);

private:
    struct Last
    {
        qint64 atMs = 0;
        bool written = false;
        int unwritten = 0;
    };
    QHash<QString, Last> m_Last;
};

} // namespace MultiSessionGate
