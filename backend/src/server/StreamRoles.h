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
#include "server/StreamPins.h"

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>

#include <functional>
#include <optional>
#include <utility>

/// Who asks something of a stream, as its request was checked.
struct StreamCaller
{
    /// Its session's token: proven by its pairing key, or, for a TV on plain
    /// HTTP, held at the address it asks from. Empty without one. A secret:
    /// never logged.
    QString session;
    /// Asked on this PC: HttpRequest::isThisMachine, and neither the local
    /// channel, nor the tunnel, nor plain HTTP.
    bool thisPc = false;
    /// A TV on plain HTTP (HttpRequest::lanHttp).
    bool plainHttp = false;
    /// Asked in a booth (HttpRequest::adminLocked).
    bool booth = false;

    /// Whether @p who is this caller: by its session, or as this PC.
    bool is(const StreamOwner& who) const;
};

/// Where a caller stands on a stream.
struct StreamStanding
{
    bool holder = false;   ///< holds the stream's role
    bool starter = false;  ///< and is the one who started it
    bool delegate = false; ///< the holder lets it see the PIN
    QString level;         ///< its own level on the stream
};

/// What a caller may do with a stream, worked out on each request from what
/// the server knows, never from what a page says.
struct StreamRights
{
    bool readPin = false;   ///< see the stream's PIN
    bool newPin = false;    ///< have it drawn again
    bool delegate = false;  ///< let a device see the PIN, and take that back
    bool remove = false;    ///< remove a device
    bool lower = false;     ///< lower a device's level, or the next ones'
    bool giveLink = false;  ///< open a sharing link
    bool enterFree = false; ///< join without typing the PIN
    bool stopAll = false;   ///< stop the stream for everyone

    static StreamRights of(const StreamCaller& caller, const StreamStanding& standing);
};

/**
 * Who runs a stream that has a PIN of its own (StreamPins, issue #68): the
 * role, and the devices on that stream that may receive it.
 *
 * The one who starts the stream holds the role. It sees the PIN and draws it
 * again, lets other devices see it, removes a device, lowers its level and
 * opens links; nothing else. The role gives no input: a device that receives
 * it keeps the level it joined at.
 *
 * A holder that leaves (stopped: a Stop; left: a session that ended) hands the
 * role on at once. One whose link dropped, whose stream crashed or whose page
 * closed (lost) keeps it for StreamPins::kGraceMs, and comes back to it
 * unchanged. Then the role goes to the delegate that came in first, or else to
 * the device that came in first, among those whose stream is up. A TV on plain
 * HTTP and a seat of this PC never receive it, and a guest of a link is not
 * known here. With nobody to receive it the role is vacant, until such a device
 * is up.
 *
 * A holder that stopped or was lost keeps the role, and its place, for as long
 * as it is the only one known here (keepsPlace): only guests of links are left
 * on the stream then. Any device that comes in, a TV on plain HTTP and this PC
 * too, ends that, and so does the end of its session.
 *
 * Each time the role moves, the PIN is drawn again, the device that held it is
 * off the stream, and the passage is told (onPassage), all in one pass.
 * It is decided in one place (settle), by the clock and not by how often sweep
 * runs.
 *
 * A stream is known by its StreamPins number, so nothing here outlives it, and
 * a device by a number drawn when it came in: what was asked of one device
 * never reaches the next one in the same seat.
 *
 * In memory only, never logged. Not thread-safe: the server's main thread owns
 * it. Pure: covered by tests/test_stream_roles.cpp.
 */
class StreamRoles
{
public:
    using Stream = StreamPins::Number;
    /// A device's own number on a stream, never 0.
    using Seat = quint64;

    enum class Kind
    {
        Session,   ///< a browser, by its session and its pairing key
        PlainHttp, ///< a TV on plain HTTP, by its session
        ThisPc,    ///< this PC, by no session
    };

    enum class State
    {
        Coming, ///< let in, its stream not up yet
        Up,     ///< its stream runs
        Lost,   ///< its stream went without it leaving
        /// It pressed Stop, and holds the role all the same: only guests of
        /// links are left (keepsPlace). No other device is ever in that state.
        Stopped,
    };

    enum class Answer
    {
        Done,
        NotAllowed, ///< the caller has no such right, or the stream is over
        NoSeat,     ///< no such device on that stream
        Ineligible, ///< not for that device
        AboveLimit, ///< a level above the one it may be given
    };

    /// A device that comes in.
    struct Entry
    {
        StreamOwner who;
        Kind kind = Kind::Session;
        /// The level it joins at.
        QString level;
        /// The address key it asks from.
        QString address;
    };

    /// A device on a stream, as its holder sees it. No token, no address.
    struct Device
    {
        Seat seat = 0;
        Kind kind = Kind::Session;
        State state = State::Coming;
        QString level;
        bool holder = false;
        bool delegate = false;
    };

    /// The role moved. @p from and @p to are 0 for nobody.
    struct Passage
    {
        Stream stream = 0;
        Seat from = 0;
        Seat to = 0;
    };

    explicit StreamRoles(StreamPins& pins);

    /// Told of every passage, once all of it is written, in the same pass.
    /// Never runs the event loop.
    void onPassage(std::function<void(const Passage&)> told) { m_OnPassage = std::move(told); }

    // The devices of a stream.

    /// The start of @p who is up on @p stream. The first one holds the role,
    /// unless it is a TV on plain HTTP; a device already on the stream is up
    /// again. 0 for anybody else: that one has to join.
    Seat started(Stream stream, const Entry& who);
    /// A device was let in (from StreamPins::enter), its stream not up yet:
    /// its number, the one it has when it is on the stream already. 0, and
    /// nothing kept, when the stream is over, nobody can tell who it is, or it
    /// is there as another kind of device. One that comes back to its place
    /// (mayComeBack) has the grace to be up again.
    Seat entered(Stream stream, const Entry& who);
    /// The number of @p who's place on @p stream, 0 without one: held, it is
    /// handed back with no PIN.
    Seat seatOf(Stream stream, const StreamOwner& who);
    /// Its stream runs, again or for the first time. False when it is not on
    /// @p stream: it has to join.
    bool up(Stream stream, Seat seat);
    /// Its link dropped, its stream crashed or its page closed.
    void lost(Stream stream, Seat seat);
    /// It pressed Stop, or gave its seat up. The holder may keep its place.
    void stopped(Stream stream, Seat seat);
    /// It is off the stream for good: its session ended, or its seat with no
    /// way back to it.
    void left(Stream stream, Seat seat);
    /// Whether @p who pressed Stop and has its place still: it comes in again
    /// (entered) with no PIN.
    bool mayComeBack(Stream stream, const StreamOwner& who);

    /// The holders whose grace is over hand the role on, and the streams that
    /// ended are forgotten.
    void sweep();

    /// The devices of @p stream, in the order they came in.
    QList<Device> devices(Stream stream);
    std::optional<Device> device(Stream stream, Seat seat);
    /// The one that holds the role, 0 while it is vacant.
    Seat holder(Stream stream);
    /// How many times the role moved: a start that was under way before a
    /// passage writes nothing after it.
    quint64 passages(Stream stream);

    // What a caller asks. Each checks its right first (rights).

    StreamRights rights(Stream stream, const StreamCaller& caller);
    /// Whether @p caller is one of the stream's devices, whatever it may do.
    bool isOn(Stream stream, const StreamCaller& caller);
    std::optional<QString> readPin(Stream stream, const StreamCaller& caller);
    bool newPin(Stream stream, const StreamCaller& caller);
    /// Lets a device whose stream is up see the PIN, or takes that back: the
    /// PIN is then drawn again.
    Answer allowPin(Stream stream, const StreamCaller& caller, Seat seat, bool allowed);
    /// Takes a device off the stream and draws the PIN again, in one pass; the
    /// caller then ends its stream. A TV on plain HTTP types no PIN: its
    /// session and its address are kept out while the stream lasts (sentAway).
    Answer remove(Stream stream, const StreamCaller& caller, Seat seat);
    /// Whether that TV on plain HTTP was removed from @p stream. To be asked
    /// before its seat is handed back.
    bool sentAway(Stream stream, const StreamOwner& who, const QString& address);

    // Levels (JoinedLevels). They stay with the stream when its role moves.

    /// The level @p who joins @p stream at: within @p ceiling, the level
    /// chosen for the next ones, the lowest level of those that held the role,
    /// and the last one given to @p who on this stream. One that has its place
    /// there keeps its own.
    QString entryLevel(Stream stream, const StreamOwner& who, const QString& ceiling);
    /// The highest level chooseLevel takes, for whoever holds the role.
    QString highestLevel(Stream stream, const QString& ceiling);
    /// The level of the next devices. The one who started the stream chooses
    /// any within @p ceiling; whoever holds the role after it only goes down.
    Answer chooseLevel(Stream stream, const StreamCaller& caller, const QString& level,
                       const QString& ceiling);
    /// One device's level, the same way, @p limit being the highest it may be
    /// given. It keeps it when it leaves and joins again.
    Answer setLevel(Stream stream, const StreamCaller& caller, Seat seat, const QString& level,
                    const QString& limit);
    /// The highest level setLevel takes for @p seat, for whoever holds the role.
    QString highestLevelOf(Stream stream, Seat seat, const QString& limit);

private:
    struct Member
    {
        Seat seat = 0;
        Entry entry;
        State state = State::Coming;
        qint64 lostMs = 0;
        bool delegate = false;
    };

    struct Role
    {
        QList<Member> members; ///< in the order they came in
        Seat holder = 0;
        Seat starter = 0;
        quint64 passages = 0;
        QString holderLevel; ///< the lowest of those that held the role
        QString chosen;      ///< for the next devices, empty until chosen
        QList<Entry> levels; ///< the last level given to a device: who, level
        QList<StreamOwner> away;
        QSet<QString> awayFrom; ///< address keys
    };

    /// The role of @p stream once it is settled, null when the stream is over.
    /// Every public call goes through it.
    Role* current(Stream stream);
    Role* live(Stream stream);
    /// The one place where the role moves.
    void settle(Stream stream);
    static Member* member(Role& role, Seat seat);
    static Member* member(Role& role, const StreamOwner& who);
    static Seat heir(const Role& role);
    static bool keepsPlace(const Role& role);
    static bool mayReceive(Kind kind) { return kind == Kind::Session; }
    static bool knownAs(const Entry& who);
    Seat add(Role& role, const Entry& who, State state);
    static StreamStanding standing(const Role& role, const StreamCaller& caller);
    static QString nextLevel(const Role& role, const QString& ceiling);
    static QString limitOf(const Role& role, const QString& ceiling);
    static QString limitOf(const Role& role, const Member& m, const QString& limit);

    StreamPins& m_Pins;
    QHash<Stream, Role> m_Roles;
    std::function<void(const Passage&)> m_OnPassage;
};
