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
#include "server/StreamPins.h"
#include "server/StreamRoles.h"

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>

#include <functional>
#include <optional>

class MultiSessionPin;
class ShareManager;

/**
 * The streams that have a PIN of their own (issue #68), tied to what runs in
 * the server: its slots, where the streams are, and its seats, which the
 * devices that joined hold.
 *
 * StreamPins has the PINs and StreamRoles who runs each stream; both know
 * streams and devices by numbers only. This gives a stream its number once the
 * one who starts it is up, keeps that number on every slot and every seat of
 * the stream, and tells the roles which devices are up, which lost their link
 * and which left. It looks at the slots themselves (refresh) rather than being
 * told of each end, so no way out is forgotten.
 *
 * Once the one who started a stream is off it, the stream is nobody's for the
 * multi-session gate: a start there is told to join, that one's too. Until
 * then its own streams go on, an owner or not.
 *
 * When a device is an owner no more, the links it was given the address and
 * the PIN of, and nobody has opened yet, end in the same pass; when it is off
 * the stream, so does its seat.
 *
 * One that pressed Stop with only guests of links left keeps its place
 * (StreamRoles::keepsPlace): the stream is its own still for the gate when it
 * started it, and it joins with no PIN when it had joined.
 *
 * A link leads to one stream, by its number, and ends with it: its guest never
 * comes in on another stream of that screen, nor starts one.
 *
 * In memory only, never logged. Not thread-safe: the server's main thread owns
 * it. Covered by tests/test_stream_desk.cpp.
 */
class StreamDesk
{
public:
    using Number = StreamPins::Number;
    using Entry = StreamRoles::Entry;

    /// Where a stream is.
    struct Place
    {
        QString hostUuid;
        /// The screen it captures (SessionPool::Slot::screenKey), empty where
        /// the host runs one app at a time.
        QString screen;
        int appId = 0;
    };

    /// A slot with a stream running in it.
    struct Live
    {
        int slot = -1;
        /// A guest's seat: a device that joined, or a guest of a link.
        bool guest = false;
        /// The number it keeps (SessionPool::Slot::streamNumber).
        Number stream = 0;
        /// Who started it, for a slot that is not a guest's.
        StreamOwner owner;
    };

    struct Deps
    {
        std::function<QList<Live>()> live;
        /// The screen @p appId captures on @p hostUuid, as Place has it.
        std::function<QString(const QString& hostUuid, int appId)> screenOf;
        /// Ends joined seat @p slot at once: its stream first, then the seat,
        /// then a TV's kept cookie for it. Never runs the event loop.
        std::function<void(int slot)> endSeat;
        /// The same for a device that is sent away, whose page is told so.
        /// Unset: @p endSeat.
        std::function<void(int slot)> endSentAway;
        /// Ends every stream the one who started @p stream has on it, in the
        /// slots that are not a guest's, and tells its page that another owner
        /// did. The host's app stays. Never runs the event loop.
        std::function<void(Number stream)> endStarter;
        /// Every stream the one who started @p stream has on it, in the slots
        /// that are not a guest's, takes what @p level allows, at once. Empty:
        /// all that such a stream starts with, HID devices included.
        std::function<void(Number stream, const QString& level)> levelStarter;
        /// @p stream is nobody's for the multi-session gate from here on: what
        /// the slots and the notes say of its owner goes.
        std::function<void(Number stream, const Place& place)> disowned;
    };

    StreamDesk(MultiSessionPin& ladder, ShareManager& share, Deps deps);

    /// Looks at the slots: who is up, who lost its link, which streams ended.
    /// Asked before anything is decided, and each time a slot changes.
    void refresh();

    // The one who starts a stream.

    /// Who starts a stream with @p req, as its slot keeps it (@p who), asking
    /// from @p addressKey: nullopt when nobody can tell, and that stream has no
    /// number, so nobody joins it.
    static std::optional<Entry> starterOf(const HttpRequest& req, const StreamOwner& who,
                                          const QString& addressKey);

    struct Start
    {
        bool allowed = false;
        /// The stream it goes on with, 0 for a new one.
        Number stream = 0;
    };
    /// A start the gate let through takes its slot, in the same pass. It goes
    /// on with its own stream, or takes the place of one nobody is on; refused
    /// when that stream is somebody else's by then.
    Start starting(const Place& place, const std::optional<Entry>& who);
    /// That start is up: the number of its stream, drawn with its PIN when it
    /// is a new one. 0 without a known starter.
    Number started(const Place& place, const std::optional<Entry>& who);

    // The devices that join.

    /// Whether @p stream runs, or waits for a device that lost its link.
    bool runs(Number stream) const { return m_Streams.contains(stream); }
    /// Whose stream it is for the multi-session gate: the one who started it,
    /// until it is off it (StreamRoles::starter). Unknown from there on.
    StreamOwner owner(Number stream);
    /// The seat @p who holds on @p stream, -1 without one.
    int slotOf(Number stream, const StreamOwner& who);
    /// Whether @p who joins @p stream with no PIN: the seat it holds there, or
    /// the place it kept, is handed back to it.
    bool hasPlace(Number stream, const StreamOwner& who);
    /// @p who comes in (StreamPins::enter). @p open opens its seat and gives
    /// its slot, -1 when none is left; it never runs the event loop. One that
    /// kept its place (StreamRoles::mayComeBack) types nothing, whatever @p ask
    /// says.
    StreamPins::Outcome enter(Number stream, const Entry& who, const StreamPins::Ask& ask,
                              const std::function<int()>& open);
    /// The stream guest seat @p slot is on: the one its device joined, or the
    /// one its link leads to. 0 without one: its guest starts nothing.
    Number streamOf(int slot);
    /// The same as its start takes the slot: nullopt when the seat is not the
    /// one that start was asked for (@p opening, ShareManager::opening), its
    /// stream is over, or @p place is not where that stream is.
    std::optional<Number> seatStream(int slot, const QString& opening, const Place& place);

    // What a page is told of a stream, and names it by.

    /// The number of a stream or of a device, as a page has it: a string, for
    /// it is wider than a JSON number.
    static QString written(quint64 number);
    /// The same, read back: 0 for anything written() does not write.
    static quint64 numbered(const QString& text);
    /// The stream a page names, 0 unless it runs on @p hostUuid.
    Number named(const QString& text, const QString& hostUuid);
    /// The stream of @p hostUuid @p caller is told of: the one @p appId shows
    /// when one is named (>0), else the one it does the most on. 0 without one.
    Number streamFor(const StreamCaller& caller, const QString& hostUuid, int appId);
    /// A device on a stream.
    struct Seated
    {
        /// Its seat, -1 for the one who started the stream, which holds none.
        int slot = -1;
        StreamRoles::Device device;
        StreamOwner who;
    };
    /// Those of @p stream, in the order they came in: the ones that hold a
    /// seat, and the one who started it.
    QList<Seated> seats(Number stream);
    /// StreamPins::generation of @p stream.
    quint64 generation(Number stream) const { return m_Pins.generation(stream); }

    // The devices that go.

    /// Seat @p slot changed (ShareManager::slotChanged): its device left when
    /// the seat it held is over.
    void seatChanged(int slot);
    /// Whether seat @p slot waits for its device, whose page closed: it holds the
    /// seat until the server frees one nobody streams on.
    bool waitsFor(int slot);
    /// @p who pressed Stop on @p hostUuid, its streams there ended already.
    void leave(const StreamOwner& who, const QString& hostUuid);
    /// The sessions @p gone picks ended: their seats do, and their roles move.
    void sessionsEnded(const std::function<bool(const StreamOwner&)>& gone);
    /// Every stream of @p hostUuid is being ended, its seats by the caller.
    void hostEnded(const QString& hostUuid);
    /// @p caller removes a device (StreamRoles::remove): its streams and its
    /// seat end in the same pass, and with them the links nobody has opened,
    /// or for an owner those it was given.
    StreamRoles::Answer remove(Number stream, const StreamCaller& caller, StreamRoles::Seat seat);

    // What an owner decides of another device.

    /// StreamRoles::nameOwner. One that is an owner no more loses the links it
    /// was given and nobody has opened. The streams of the one who started
    /// @p stream have all their rights again once it is one by this.
    StreamRoles::Answer nameOwner(Number stream, const StreamCaller& caller, StreamRoles::Seat seat,
                                  bool owner);
    /// StreamRoles::setLevel. An owner below "full" opens no link, and loses
    /// those it was given the same way. The streams of the one who started
    /// @p stream follow in the same pass; a seat's are the caller's to set.
    StreamRoles::Answer setLevel(Number stream, const StreamCaller& caller, StreamRoles::Seat seat,
                                 const QString& level, const QString& limit);
    /// Has the streams of the one who started @p stream follow the level it was
    /// given there, if it ever was: for one whose slot has just got its number.
    void holdStarter(Number stream);
    /// Whether somebody else than @p who is an owner of a stream of
    /// @p hostUuid, up or on its way back: @p who then closes no app there.
    bool ownedByAnother(const StreamOwner& who, const QString& hostUuid);

    // Links.

    struct Link
    {
        enum class Answer
        {
            Yes,
            NoStream, ///< no stream there to open one onto
            NotYours, ///< a stream, but not the caller's to share
        };
        Answer answer = Answer::NoStream;
        /// Yes: the stream the link leads to, where it is, and whose it is.
        Number stream = 0;
        Place place;
        StreamOwner owner;
    };
    /// Whether @p caller may open a link on @p hostUuid, onto the stream
    /// @p appId shows, else onto one of its own there. On any host with no
    /// @p hostUuid.
    Link newLink(const StreamCaller& caller, const QString& hostUuid, int appId);
    /// The link @p caller just opened on seat @p slot leads to @p stream. Told
    /// before the answer that gives its address and its PIN. False when
    /// @p caller is not to be given them (linkGiven).
    bool tieLink(int slot, Number stream, const StreamCaller& caller);
    /// @p caller is about to be given the address and the PIN of that link:
    /// kept, for when it is an owner no more. False when it is none already.
    /// A link that leads to no stream has nothing to keep.
    bool linkGiven(int slot, const StreamCaller& caller);
    /// newLink for the link of seat @p slot: its stream, no other.
    Link linkOf(const StreamCaller& caller, int slot);
    /// Whether @p caller may end the link of seat @p slot, which takes its
    /// guest off the stream: whoever runs that stream, and this PC. nullopt
    /// when nobody runs it, or it leads to none: not for the role to say.
    std::optional<bool> mayEndLink(const StreamCaller& caller, int slot);
    /// Ends every link that leads to no stream, on the hosts @p shared says
    /// have one to share: those an earlier run left.
    void dropStrayLinks(const std::function<bool(const QString& hostUuid)>& shared);

    /// Whether a device types the PIN to join. Asked again after it was not,
    /// every stream's PIN is drawn again.
    void setPinAsked(bool asked);

    StreamRoles& roles() { return m_Roles; }

    /// For tests: a steady clock (ms), and the draw.
    void setClockForTesting(std::function<qint64()> nowMs);
    void setDrawForTesting(std::function<QString()> draw);

private:
    struct Member
    {
        Number stream = 0;
        StreamRoles::Seat seat = 0;
        /// Its seat's slot and that seat's opening; -1 for one that holds none:
        /// the one who started the stream, or a holder that keeps its place.
        int slot = -1;
        QString opening;
        StreamOwner who;
    };
    struct Known
    {
        Place place;
        StreamOwner starter;
        /// The level its starter's streams were last told of (levelStarter):
        /// none until one is given, empty once it has its own back.
        std::optional<QString> held{};
    };
    /// Where a link leads, for as long as its opening is the row's.
    struct Tie
    {
        Number stream = 0;
        QString opening;
        /// The owners that were given its address and its PIN.
        QSet<StreamRoles::Seat> given;
    };

    void look();
    static bool same(const Place& a, const Place& b);
    static QString keyOf(const Place& place);
    Number at(const Place& place) const;
    bool watched(Number stream) const;
    std::optional<Member> holding(int slot) const;
    void drop(const Member& m);
    void gone(const Member& m, bool mayComeBack);
    void passed(const StreamRoles::Passage& passage);
    void disown(Number stream);
    /// holdStarter, when that level is not the one its streams were told.
    void followStarter(Number stream);
    void end(Number stream);
    void over(Number stream);
    Number linkStream(int slot);
    void dropLinks(Number stream, bool openedToo);
    /// The links nobody has opened that owner @p seat was given.
    void dropLinksGiven(Number stream, StreamRoles::Seat seat);
    Link linkOnto(const StreamCaller& caller, const QList<Number>& streams);

    ShareManager& m_Share;
    Deps m_Deps;
    StreamPins m_Pins;
    StreamRoles m_Roles;
    QHash<Number, Known> m_Streams;
    QList<Member> m_Members;
    QHash<int, Tie> m_Links; ///< by the link's slot
    QSet<Number> m_Running;  ///< seen running at the last look
    bool m_Looking = false;
    bool m_LookAgain = false;
    bool m_PinAsked = true;
};

/// Whether @p req was asked on this PC, by a browser of its own: from this
/// machine, and neither over the local channel, nor through the tunnel, nor on
/// plain HTTP. What entering and stopping without a PIN go by.
bool askedOnThisPc(const HttpRequest& req);
