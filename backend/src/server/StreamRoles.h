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
    bool owner = false;   ///< one of the stream's owners
    bool starter = false; ///< and the one who started it
    QString level;        ///< its own level on the stream
};

/// What a caller may do with a stream, worked out on each request from what
/// the server knows, never from what a page says.
struct StreamRights
{
    bool readPin = false;   ///< see the stream's PIN
    bool newPin = false;    ///< have it drawn again
    bool nameOwner = false; ///< make a device an owner, and take that back
    bool remove = false;    ///< remove a device
    bool lower = false;     ///< lower a device's level, or the next ones'
    bool giveLink = false;  ///< open a sharing link
    bool enterFree = false; ///< join without typing the PIN
    bool stopAll = false;   ///< stop the stream for everyone

    static StreamRights of(const StreamCaller& caller, const StreamStanding& standing);
};

/**
 * Who runs a stream that has a PIN of its own (StreamPins, issue #68): its
 * owners, and the devices on that stream that may become one.
 *
 * The one who starts the stream is its owner, and makes others so. Owners are
 * equals: each sees the PIN and draws it again, makes a device an owner or
 * takes that back, the one who started the stream included, ends a device's
 * stream, sets its level and opens links; nothing else. Being an owner gives no
 * input: a device keeps the level it has, and gives no more than it. One that
 * nobody named, and those it names, only lower a level.
 *
 * An owner that leaves (stopped: a Stop; left: a session that ended) is one no
 * more at once. One whose link dropped, whose stream crashed or whose page
 * closed (lost) stays one for StreamPins::kGraceMs, and comes back unchanged.
 * The other owners go on. With none left, the device that came in first is the
 * owner, among those whose stream is up, one that an owner took it back from
 * after all the others. A TV on plain HTTP and a seat of this PC never become
 * one this way, and a guest of a link is not known here. With nobody to be one
 * the stream has no owner, until such a device is up.
 *
 * An owner that stopped or was lost stays one, and keeps its place, for as long
 * as it is the only one known here (keepsPlace): only guests of links are left
 * on the stream then. Any device that comes in, a TV on plain HTTP and this PC
 * too, ends that, and so does the end of its session.
 *
 * The one who started the stream is known as such (starter) for as long as it
 * is on it, an owner or not: its own streams there go on. Off the stream, by a
 * Stop, a drop longer than the grace, the end of its session or another
 * owner's doing, it is one device among others, for good.
 *
 * Each time a device is an owner no more, the PIN is drawn again. What time
 * and departures change is told (onPassage), all in one pass. It is decided in
 * one place (settle), by the clock and not by how often sweep runs.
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
        /// It pressed Stop, and is an owner all the same: only guests of links
        /// are left (keepsPlace). No other device is ever in that state.
        Stopped,
    };

    enum class Answer
    {
        Done,
        NotAllowed, ///< the caller has no such right, or the stream is over
        NoSeat,     ///< no such device on that stream
        Ineligible, ///< not for that device
        AboveLimit, ///< a level above the one it may be given
        LastOwner,  ///< no other owner's stream is up: that one stays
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

    /// A device on a stream, as its owners see it. No token, no address.
    struct Device
    {
        Seat seat = 0;
        Kind kind = Kind::Session;
        State state = State::Coming;
        QString level;
        bool owner = false;
        /// It came in by starting the stream. So does a TV on plain HTTP, once
        /// another device owns the stream too.
        bool starter = false;
        bool awaited = false; ///< an owner once its stream is up (nameOwner)
        bool present = false; ///< its stream is up, or in the grace of a drop
    };

    /// What time or a departure changed on a stream.
    struct Passage
    {
        Stream stream = 0;
        QList<Seat> owners; ///< that are owners no more
        QList<Seat> off;    ///< that are off the stream
        Seat to = 0;        ///< the owner there is since, none being left
    };

    explicit StreamRoles(StreamPins& pins);

    /// Told of every passage, once all of it is written, in the same pass, and
    /// not of what a caller asked, which has its answer. Never runs the event
    /// loop.
    void onPassage(std::function<void(const Passage&)> told) { m_OnPassage = std::move(told); }

    // The devices of a stream.

    /// The start of @p who is up on @p stream. The first one is its owner,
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
    /// It pressed Stop, or gave its seat up. An owner may keep its place.
    void stopped(Stream stream, Seat seat);
    /// It is off the stream for good: its session ended, or its seat with no
    /// way back to it.
    void left(Stream stream, Seat seat);
    /// Whether @p who pressed Stop and has its place still: it comes in again
    /// (entered) with no PIN.
    bool mayComeBack(Stream stream, const StreamOwner& who);
    /// Whether @p who is a TV on plain HTTP that started @p stream, which
    /// another device owns, and dropped: it holds no seat, and joins as a new
    /// device once it is off (left).
    bool joinsAfresh(Stream stream, const StreamOwner& who);

    /// The owners whose grace is over are off, as is the one who started the
    /// stream, and the streams that ended are forgotten.
    void sweep();

    /// The devices of @p stream, in the order they came in.
    QList<Device> devices(Stream stream);
    std::optional<Device> device(Stream stream, Seat seat);
    /// Its owners, in the order they came in. Empty while it has none.
    QList<Seat> owners(Stream stream);
    /// Those of them that @p caller is: on this PC, its session and the PC
    /// itself may both be.
    QList<Seat> ownersOf(Stream stream, const StreamCaller& caller);
    /// The one who started it, 0 once that one is off the stream.
    Seat starter(Stream stream);

    // What a caller asks. Each checks its right first (rights).

    StreamRights rights(Stream stream, const StreamCaller& caller);
    /// Whether @p caller is one of the stream's devices, whatever it may do.
    bool isOn(Stream stream, const StreamCaller& caller);
    std::optional<QString> readPin(Stream stream, const StreamCaller& caller);
    bool newPin(Stream stream, const StreamCaller& caller);
    /// Makes a device an owner, or takes that back: the PIN is then drawn
    /// again. Another owner's stream has to be up for that, the caller's own
    /// included. A seat of this PC is one only as the starter.
    ///
    /// A device that dropped is an owner once its stream is up again, within
    /// the grace that began with the drop and while the one who named it is an
    /// owner. Until then it is none, in any right or count (Device::awaited),
    /// and taking that back draws no PIN.
    ///
    /// Named, the one who started the stream has the level it came in with from
    /// the moment it is an owner again. That is no level given (levelGiven),
    /// and may be above the one of the owner who named it. As the first left,
    /// which nobody named, it keeps the level it was given, and so does any
    /// other device either way.
    Answer nameOwner(Stream stream, const StreamCaller& caller, Seat seat, bool owner);
    /// Takes another device off the stream and draws the PIN again, in one
    /// pass; the caller then ends its stream. For an owner, as nameOwner takes
    /// it back. A TV on plain HTTP types no PIN: its session and its address
    /// are kept out while the stream lasts (sentAway).
    Answer remove(Stream stream, const StreamCaller& caller, Seat seat);
    /// Whether that TV on plain HTTP was removed from @p stream. To be asked
    /// before its seat is handed back.
    bool sentAway(Stream stream, const StreamOwner& who, const QString& address);

    // Levels (JoinedLevels). They stay with the stream when its owners change.
    // An owner gives no more than its own. One that nobody made so, being the
    // first left, only goes down, and so do those it makes owners.

    /// The level @p who joins @p stream at: within @p ceiling, the level
    /// chosen for the next ones, the lowest one of the owners there and of
    /// those that were the first left, and the last one given to @p who on
    /// this stream. One that has its place there keeps its own, but for one
    /// that joinsAfresh.
    QString entryLevel(Stream stream, const StreamOwner& who, const QString& ceiling);
    /// The highest level chooseLevel takes from @p caller.
    QString highestLevel(Stream stream, const StreamCaller& caller, const QString& ceiling);
    /// The level of the next devices.
    Answer chooseLevel(Stream stream, const StreamCaller& caller, const QString& level,
                       const QString& ceiling);
    /// Another device's level, the same way, @p limit being the highest it may
    /// be given. It keeps it when it leaves and joins again. The one who
    /// started the stream is given one while it is no owner, and has it until
    /// an owner makes it one again (nameOwner).
    Answer setLevel(Stream stream, const StreamCaller& caller, Seat seat, const QString& level,
                    const QString& limit);
    /// The last level setLevel gave @p who on @p stream, empty when none was:
    /// what each start of the one who started it goes by.
    QString levelGiven(Stream stream, const StreamOwner& who);
    /// The highest level setLevel takes from @p caller for @p seat.
    QString highestLevelOf(Stream stream, const StreamCaller& caller, Seat seat,
                           const QString& limit);

private:
    struct Member
    {
        Seat seat = 0;
        Entry entry;
        State state = State::Coming;
        qint64 lostMs = 0;
        bool owner = false;
        bool lowersOnly = false; ///< an owner nobody made so, or one it made
        bool takenBack = false;  ///< an owner took it back from it
        bool began = false;      ///< it came in by starting the stream: no seat
        /// The level it started the stream with, its own whenever an owner makes
        /// it one. Empty for a device that joined, a TV on plain HTTP, and one
        /// that came back to a seat.
        QString startLevel;
        /// The owner that named it while its link was down, 0 for none.
        Seat awaitedBy = 0;
        bool awaitedLowers = false; ///< lowersOnly, once it is an owner
    };

    struct Role
    {
        QList<Member> members; ///< in the order they came in
        Seat starter = 0;      ///< 0 once it is off the stream
        QString lowest;        ///< of the starter and of the owners nobody made so
        QString chosen;        ///< for the next devices, empty until chosen
        QList<Entry> levels;   ///< the last level given to a device: who, level
        QList<StreamOwner> away;
        QSet<QString> awayFrom; ///< address keys
    };

    /// The role of @p stream once it is settled, null when the stream is over.
    /// Every public call goes through it.
    Role* current(Stream stream);
    Role* live(Stream stream);
    /// The one place where time and departures change who the owners are.
    void settle(Stream stream);
    /// Whether its stream is up, or dropped for no longer than the grace.
    bool present(const Member& m) const;
    /// Forgets the owners to be whose grace is over, or whose namer is none.
    void lapse(Role& role) const;
    /// @p p says who went: the PIN, who the owner is with none left, the word.
    void passed(Stream stream, Passage p);
    /// The one place where a device becomes an owner.
    static void makeOwner(Member& m, bool lowersOnly);
    /// The same, by an owner's doing (nameOwner).
    static void named(Role& role, Member& m, bool lowersOnly);
    static Member* member(Role& role, Seat seat);
    static Member* member(Role& role, const StreamOwner& who);
    static bool hasOwner(const Role& role);
    static bool anotherOwnerUp(const Role& role, Seat but);
    /// The one whose grace was over first, nullptr with none.
    const Member* overdue(const Role& role) const;
    static void takeOff(Role& role, Seat seat);
    static Seat heir(const Role& role);
    static bool keepsPlace(const Role& role);
    static bool mayOwn(const Role& role, const Member& m);
    static bool joinsAfresh(const Role& role, const Member& m);
    static bool knownAs(const Entry& who);
    Seat add(Role& role, const Entry& who, State state);
    /// The owner @p caller acts as, nullptr when it is none: the starter
    /// before another, then the one that gives the most.
    static const Member* acting(const Role& role, const StreamCaller& caller);
    static StreamStanding standing(const Role& role, const StreamCaller& caller);
    static QString nextLevel(const Role& role, const QString& ceiling);
    static QString limitOf(const Role& role, const Member& by, const QString& ceiling);
    static QString limitOf(const Member& by, const Member& m, const QString& limit);

    StreamPins& m_Pins;
    QHash<Stream, Role> m_Roles;
    std::function<void(const Passage&)> m_OnPassage;
};
