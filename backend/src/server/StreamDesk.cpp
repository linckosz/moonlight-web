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

#include "server/StreamDesk.h"

#include "server/MultiSessionGate.h"
#include "server/ShareManager.h"

#include <algorithm>
#include <utility>

bool askedOnThisPc(const HttpRequest& req)
{
    return req.isThisMachine && !req.localChannel && !req.viaTunnel && !req.lanHttp;
}

StreamDesk::StreamDesk(MultiSessionPin& ladder, ShareManager& share, Deps deps)
    : m_Share(share)
    , m_Deps(std::move(deps))
    , m_Pins(ladder)
    , m_Roles(m_Pins)
{
    m_Roles.onPassage([this](const StreamRoles::Passage& passage) { passed(passage); });
}

void StreamDesk::setClockForTesting(std::function<qint64()> nowMs)
{
    m_Pins.setClockForTesting(std::move(nowMs));
}

void StreamDesk::setDrawForTesting(std::function<QString()> draw)
{
    m_Pins.setDrawForTesting(std::move(draw));
}

// Where a stream is.

QString StreamDesk::keyOf(const Place& place)
{
    return MultiSessionGate::HeldStreams::keyOf(place.hostUuid, place.screen);
}

bool StreamDesk::same(const Place& a, const Place& b)
{
    if (a.hostUuid != b.hostUuid) return false;
    // No screen: the host runs one app at a time, and has one stream.
    if (a.screen.isEmpty() && b.screen.isEmpty()) return true;
    return MultiSessionGate::sameScreen(a.appId, a.screen, b.appId, b.screen);
}

StreamDesk::Number StreamDesk::at(const Place& place) const
{
    if (const auto exact = m_Pins.find(keyOf(place)); exact && m_Streams.contains(*exact))
        return *exact;
    for (auto it = m_Streams.cbegin(); it != m_Streams.cend(); ++it)
        if (same(it->place, place)) return it.key();
    return 0;
}

bool StreamDesk::watched(Number stream) const
{
    const QList<Live> live = m_Deps.live();
    for (const Live& l : live)
        if (l.stream == stream) return true;
    return false;
}

// What runs.

void StreamDesk::refresh()
{
    // Ending a seat changes a slot, which asks this again: once more then,
    // rather than from within.
    if (m_Looking) {
        m_LookAgain = true;
        return;
    }
    m_Looking = true;
    do {
        m_LookAgain = false;
        look();
    } while (m_LookAgain);
    m_Looking = false;
}

void StreamDesk::look()
{
    QSet<Number> running;
    QSet<StreamRoles::Seat> up;
    const QList<Live> live = m_Deps.live();
    for (const Live& l : live) {
        if (!m_Streams.contains(l.stream)) continue;
        running.insert(l.stream);
        for (const Member& m : std::as_const(m_Members)) {
            if (m.stream != l.stream) continue;
            if (l.guest ? m.slot == l.slot : m.slot < 0 && m.who.sameAs(l.owner)) up.insert(m.seat);
        }
    }

    // One that ran until this look is seen alive once more: its grace starts
    // where its last device went.
    QSet<QString> alive;
    QSet<Number> seen = running;
    seen.unite(m_Running);
    for (Number n : std::as_const(seen))
        if (const auto it = m_Streams.constFind(n); it != m_Streams.cend())
            alive.insert(keyOf(it->place));
    m_Running = running;
    const QList<Number> ended = m_Pins.sweep(alive);
    for (Number n : ended)
        over(n);

    const QList<Member> members = m_Members;
    // An owner that is back first: another device up at the same look would
    // find it gone.
    for (const Member& m : members)
        if (up.contains(m.seat) && m_Roles.owners(m.stream).contains(m.seat))
            m_Roles.up(m.stream, m.seat);
    for (const Member& m : members) {
        const auto device = m_Roles.device(m.stream, m.seat);
        if (!device) continue;
        const bool isUp = up.contains(m.seat);
        if (isUp && device->state != StreamRoles::State::Up)
            m_Roles.up(m.stream, m.seat);
        else if (!isUp && device->state == StreamRoles::State::Up)
            m_Roles.lost(m.stream, m.seat);
    }
    m_Roles.sweep();
    // Named while it was away, the one who started a stream has its own level.
    const QList<Number> streams = m_Streams.keys();
    for (Number n : streams)
        followStarter(n);
}

// The one who starts a stream.

std::optional<StreamDesk::Entry>
StreamDesk::starterOf(const HttpRequest& req, const StreamOwner& who, const QString& addressKey)
{
    Entry e;
    e.who = who;
    e.level = QStringLiteral("full");
    e.address = addressKey;
    switch (who.kind) {
    case StreamOwner::Kind::Session:
        e.kind = req.lanHttp ? StreamRoles::Kind::PlainHttp : StreamRoles::Kind::Session;
        return e;
    case StreamOwner::Kind::ThisMachine:
        if (!askedOnThisPc(req)) return std::nullopt;
        e.kind = StreamRoles::Kind::ThisPc;
        return e;
    case StreamOwner::Kind::Unknown: break;
    }
    return std::nullopt;
}

StreamOwner StreamDesk::owner(Number stream)
{
    if (!m_Streams.contains(stream) || m_Roles.starter(stream) == 0) return {};
    // Looked up once more: the roles may just have ended it.
    return m_Streams.value(stream).starter;
}

StreamDesk::Start StreamDesk::starting(const Place& place, const std::optional<Entry>& who)
{
    refresh();
    const Number n = at(place);
    if (n == 0) return {true, 0};
    if (who && owner(n).sameAs(who->who)) return {true, n};
    const QList<Live> live = m_Deps.live();
    for (const Live& l : live) {
        if (l.stream != n) continue;
        // Its own other leg is not somebody else.
        if (!l.guest && who && l.owner.sameAs(who->who)) continue;
        return {false, 0};
    }
    // Nobody is on it: this start takes its place, with a stream of its own.
    end(n);
    return {true, 0};
}

StreamDesk::Number StreamDesk::started(const Place& place, const std::optional<Entry>& who)
{
    refresh();
    if (const Number n = at(place)) return who && owner(n).sameAs(who->who) ? n : 0;
    if (!who) return 0;
    const Number n = m_Pins.born(keyOf(place));
    const StreamRoles::Seat seat = m_Roles.started(n, *who);
    if (seat == 0) {
        m_Pins.end(keyOf(place));
        return 0;
    }
    m_Streams.insert(n, {place, who->who});
    m_Members.append({n, seat, -1, QString(), who->who});
    m_Running.insert(n);
    return n;
}

// The devices that join.

int StreamDesk::slotOf(Number stream, const StreamOwner& who)
{
    refresh();
    // A copy, here and below: looking a seat up may end one, and change these.
    const QList<Member> members = m_Members;
    for (const Member& m : members)
        if (m.stream == stream && m.slot >= 0 && m.who.sameAs(who) &&
            m_Share.opening(m.slot) == m.opening)
            return m.slot;
    return -1;
}

bool StreamDesk::hasPlace(Number stream, const StreamOwner& who)
{
    return slotOf(stream, who) >= 0 || (runs(stream) && m_Roles.mayComeBack(stream, who));
}

StreamPins::Outcome StreamDesk::enter(Number stream, const Entry& who, const StreamPins::Ask& ask,
                                      const std::function<int()>& open)
{
    // The owners first: one that goes has the PIN drawn again, and the one
    // compared below is the PIN of this moment.
    refresh();
    const bool back = m_Roles.mayComeBack(stream, who.who);
    StreamPins::Ask how = ask;
    if (back) how.asked = false;
    const StreamPins::Outcome outcome = m_Pins.enter(stream, how, [&]() {
        const bool afresh = m_Roles.joinsAfresh(stream, who.who);
        // On the stream already, with no seat: nothing to open for it.
        if (!back && !afresh && m_Roles.seatOf(stream, who.who) != 0) return false;
        const int slot = open();
        if (slot < 0) return false;
        if (afresh) {
            const StreamRoles::Seat was = m_Roles.seatOf(stream, who.who);
            drop({stream, was, -1, QString(), who.who});
            m_Roles.left(stream, was);
        }
        const StreamRoles::Seat seat = m_Roles.entered(stream, who);
        if (seat == 0) {
            m_Deps.endSeat(slot);
            return false;
        }
        const Member in{stream, seat, slot, m_Share.opening(slot), who.who};
        drop(in); // the place it kept, without a seat
        m_Members.append(in);
        return true;
    });
    // An owner that kept its place with guests of links only is off.
    if (outcome.result == StreamPins::Result::Entered) refresh();
    return outcome;
}

std::optional<StreamDesk::Number> StreamDesk::seatStream(int slot, const QString& opening,
                                                         const Place& place)
{
    refresh();
    if (opening.isEmpty() || m_Share.opening(slot) != opening) return std::nullopt;
    const Number n = streamOf(slot);
    const auto it = m_Streams.constFind(n);
    if (it == m_Streams.cend() || !same(it->place, place)) return std::nullopt;
    return n;
}

StreamDesk::Number StreamDesk::streamOf(int slot)
{
    refresh();
    if (!m_Share.isBooth(slot)) return linkStream(slot);
    const std::optional<Member> m = holding(slot);
    return m && m_Share.opening(slot) == m->opening ? m->stream : 0;
}

std::optional<StreamDesk::Member> StreamDesk::holding(int slot) const
{
    for (const Member& m : m_Members)
        if (m.slot == slot && slot >= 0) return m;
    return std::nullopt;
}

// What a page is told of a stream, and names it by.

QString StreamDesk::written(quint64 number)
{
    return QString::number(number);
}

quint64 StreamDesk::numbered(const QString& text)
{
    bool ok = false;
    const quint64 number = text.toULongLong(&ok);
    // One way to write each: no sign, no space, no zero before it.
    return ok && written(number) == text ? number : 0;
}

StreamDesk::Number StreamDesk::named(const QString& text, const QString& hostUuid)
{
    refresh();
    const Number n = numbered(text);
    const auto it = m_Streams.constFind(n);
    return n != 0 && it != m_Streams.cend() && it->place.hostUuid == hostUuid ? n : 0;
}

StreamDesk::Number StreamDesk::streamFor(const StreamCaller& caller, const QString& hostUuid,
                                         int appId)
{
    refresh();
    if (appId > 0) return at({hostUuid, m_Deps.screenOf(hostUuid, appId), appId});
    Number best = 0;
    int most = -1;
    const QList<Number> streams = m_Streams.keys();
    for (Number n : streams) {
        if (m_Streams.value(n).place.hostUuid != hostUuid) continue;
        const StreamRights may = m_Roles.rights(n, caller);
        const int much = may.remove ? 3 : may.readPin ? 2 : m_Roles.isOn(n, caller) ? 1 : 0;
        if (much < most || (much == most && n > best)) continue;
        most = much;
        best = n;
    }
    return best;
}

QList<StreamDesk::Seated> StreamDesk::seats(Number stream)
{
    refresh();
    const QList<StreamRoles::Device> devices = m_Roles.devices(stream);
    const QList<Member> members = m_Members;
    QList<Seated> out;
    for (const StreamRoles::Device& d : devices)
        for (const Member& m : members)
            if (m.stream == stream && m.seat == d.seat &&
                (m.slot < 0 ? d.starter : m_Share.opening(m.slot) == m.opening))
                out.append({m.slot, d, m.who});
    return out;
}

// The devices that go.

void StreamDesk::drop(const Member& m)
{
    m_Members.removeIf([&m](const Member& o) { return o.stream == m.stream && o.seat == m.seat; });
}

void StreamDesk::gone(const Member& m, bool mayComeBack)
{
    drop(m);
    if (!m_Streams.contains(m.stream)) return;
    if (mayComeBack)
        m_Roles.stopped(m.stream, m.seat);
    else
        m_Roles.left(m.stream, m.seat);
    const QList<StreamRoles::Device> devices = m_Roles.devices(m.stream);
    const bool nobody =
        std::all_of(devices.cbegin(), devices.cend(), [](const StreamRoles::Device& d) {
            return d.state == StreamRoles::State::Stopped;
        });
    if (nobody && !watched(m.stream)) {
        end(m.stream);
        return;
    }
    if (m_Roles.device(m.stream, m.seat)) {
        // Only guests of links are left: its place is kept, without a seat.
        m_Members.append({m.stream, m.seat, -1, QString(), m.who});
    }
}

void StreamDesk::seatChanged(int slot)
{
    if (const auto it = m_Links.constFind(slot); it != m_Links.cend()) {
        const QString tied = it->opening;
        if (m_Share.opening(slot) != tied) m_Links.remove(slot);
    }
    const std::optional<Member> m = holding(slot);
    if (!m || m_Share.opening(slot) == m->opening) return;
    gone(*m, true);
}

bool StreamDesk::waitsFor(int slot)
{
    refresh();
    const std::optional<Member> m = holding(slot);
    return m && m_Share.opening(slot) == m->opening && m_Roles.device(m->stream, m->seat);
}

void StreamDesk::leave(const StreamOwner& who, const QString& hostUuid)
{
    refresh();
    const QList<Live> live = m_Deps.live();
    const QList<Member> members = m_Members;
    for (const Member& m : members) {
        if (m.slot >= 0 || !m.who.sameAs(who)) continue;
        const auto it = m_Streams.constFind(m.stream);
        if (it == m_Streams.cend() || it->place.hostUuid != hostUuid) continue;
        bool there = false;
        for (const Live& l : live)
            there = there || (l.stream == m.stream && !l.guest && l.owner.sameAs(who));
        if (!there) gone(m, true);
    }
}

void StreamDesk::sessionsEnded(const std::function<bool(const StreamOwner&)>& ended)
{
    const QList<Member> members = m_Members;
    for (const Member& m : members) {
        if (!ended(m.who)) continue;
        drop(m);
        if (m.slot >= 0 && m_Share.opening(m.slot) == m.opening) m_Deps.endSeat(m.slot);
        gone(m, false);
    }
}

void StreamDesk::hostEnded(const QString& hostUuid)
{
    const QList<Number> streams = m_Streams.keys();
    for (Number n : streams) {
        const Place place = m_Streams.value(n).place;
        if (place.hostUuid != hostUuid) continue;
        m_Pins.end(keyOf(place));
        m_Streams.remove(n);
        m_Running.remove(n);
        m_Members.removeIf([n](const Member& m) { return m.stream == n; });
        m_Links.removeIf([n](const auto& link) { return link.value().stream == n; });
    }
}

StreamRoles::Answer StreamDesk::remove(Number stream, const StreamCaller& caller,
                                       StreamRoles::Seat seat)
{
    refresh();
    const std::optional<StreamRoles::Device> device = m_Roles.device(stream, seat);
    // Off the stream first: what comes next finds the device gone already.
    const StreamRoles::Answer answer = m_Roles.remove(stream, caller, seat);
    if (answer != StreamRoles::Answer::Done || !device) return answer;
    QList<Member> went;
    for (const Member& m : std::as_const(m_Members))
        if (m.stream == stream && m.seat == seat) went.append(m);
    for (const Member& m : std::as_const(went))
        drop(m);
    if (device->owner)
        dropLinksGiven(stream, seat);
    else
        dropLinks(stream, false);
    // Nobody's before its streams end: none of its starts goes on from here.
    if (device->starter) {
        disown(stream);
        if (m_Deps.endStarter) m_Deps.endStarter(stream);
    }
    for (const Member& m : std::as_const(went))
        if (m.slot >= 0) (m_Deps.endSentAway ? m_Deps.endSentAway : m_Deps.endSeat)(m.slot);
    return answer;
}

StreamRoles::Answer StreamDesk::nameOwner(Number stream, const StreamCaller& caller,
                                          StreamRoles::Seat seat, bool owner)
{
    refresh();
    const StreamRoles::Answer answer = m_Roles.nameOwner(stream, caller, seat, owner);
    if (answer != StreamRoles::Answer::Done) return answer;
    if (!owner) dropLinksGiven(stream, seat);
    followStarter(stream);
    return answer;
}

StreamRoles::Answer StreamDesk::setLevel(Number stream, const StreamCaller& caller,
                                         StreamRoles::Seat seat, const QString& level,
                                         const QString& limit)
{
    refresh();
    const StreamRoles::Answer answer = m_Roles.setLevel(stream, caller, seat, level, limit);
    if (answer != StreamRoles::Answer::Done) return answer;
    if (level != QLatin1String("full")) dropLinksGiven(stream, seat);
    // The one who started the stream holds no seat for it to go to.
    if (const auto device = m_Roles.device(stream, seat); device && device->starter)
        holdStarter(stream);
    return answer;
}

void StreamDesk::holdStarter(Number stream)
{
    const StreamOwner who = m_Streams.value(stream).starter;
    const QString level = m_Roles.levelGiven(stream, who);
    // Found after: the roles settle, which may come here.
    const auto it = m_Streams.find(stream);
    if (it == m_Streams.end() || !m_Deps.levelStarter) return;
    if (level.isEmpty() && !it->held) return; // never given one
    it->held = level;
    m_Deps.levelStarter(stream, level);
}

void StreamDesk::followStarter(Number stream)
{
    const Known known = m_Streams.value(stream);
    if (known.held && m_Roles.levelGiven(stream, known.starter) != *known.held) holdStarter(stream);
}

bool StreamDesk::ownedByAnother(const StreamOwner& who, const QString& hostUuid)
{
    refresh();
    for (const Member& m : QList<Member>(m_Members)) {
        if (m_Streams.value(m.stream).place.hostUuid != hostUuid || m.who.sameAs(who)) continue;
        const std::optional<StreamRoles::Device> d = m_Roles.device(m.stream, m.seat);
        if (d && d->owner) return true;
    }
    return false;
}

void StreamDesk::passed(const StreamRoles::Passage& passage)
{
    const Number n = passage.stream;
    if (!m_Streams.contains(n)) return;
    // First, so that no start from here on goes by who had the stream.
    if (m_Roles.starter(n) == 0) disown(n);
    for (StreamRoles::Seat seat : passage.owners)
        dropLinksGiven(n, seat);
    for (const Member& m : QList<Member>(m_Members)) {
        if (m.stream != n || !passage.off.contains(m.seat)) continue;
        drop(m);
        if (m.slot >= 0) m_Deps.endSeat(m.slot);
    }
}

void StreamDesk::disown(Number stream)
{
    const auto it = m_Streams.constFind(stream);
    if (it == m_Streams.cend()) return;
    const Place place = it->place;
    m_Deps.disowned(stream, place);
    for (int slot = ShareManager::kFirstSlot; slot <= ShareManager::kLastSlot; ++slot) {
        const std::optional<Member> m = holding(slot);
        if ((m ? m->stream : linkStream(slot)) == stream) m_Share.setSeatOwner(slot, StreamOwner{});
    }
}

void StreamDesk::end(Number stream)
{
    const auto it = m_Streams.constFind(stream);
    if (it == m_Streams.cend()) return;
    m_Pins.end(keyOf(it->place));
    over(stream);
}

void StreamDesk::over(Number stream)
{
    // Its links first, opened or not: each is found by the stream it leads to.
    dropLinks(stream, true);
    m_Streams.remove(stream);
    m_Running.remove(stream);
    for (const Member& m : QList<Member>(m_Members)) {
        if (m.stream != stream) continue;
        drop(m);
        if (m.slot >= 0 && m_Share.opening(m.slot) == m.opening) m_Deps.endSeat(m.slot);
    }
}

// Links.

StreamDesk::Number StreamDesk::linkStream(int slot)
{
    const QString opening = m_Share.opening(slot);
    const Tie tie = m_Links.value(slot);
    if (opening.isEmpty() || tie.opening != opening || !m_Streams.contains(tie.stream)) return 0;
    return tie.stream;
}

bool StreamDesk::tieLink(int slot, Number stream, const StreamCaller& caller)
{
    const QString opening = m_Share.opening(slot);
    // A host that gives each device its own session: no stream to lead to.
    if (stream == 0) return true;
    if (opening.isEmpty() || m_Share.isBooth(slot) || !m_Streams.contains(stream)) return false;
    m_Links.insert(slot, {stream, opening, {}});
    return linkGiven(slot, caller);
}

bool StreamDesk::linkGiven(int slot, const StreamCaller& caller)
{
    const Number n = linkStream(slot);
    if (n == 0) return true;
    const QList<StreamRoles::Seat> owners = m_Roles.ownersOf(n, caller);
    // Asking who they are may have ended that link.
    const auto it = m_Links.find(slot);
    if (owners.isEmpty() || it == m_Links.end() || linkStream(slot) != n) return false;
    for (StreamRoles::Seat seat : owners)
        it->given.insert(seat);
    return true;
}

void StreamDesk::dropLinksGiven(Number stream, StreamRoles::Seat seat)
{
    for (int slot = ShareManager::kFirstSlot; slot <= ShareManager::kLastSlot; ++slot) {
        if (linkStream(slot) != stream || !m_Links.value(slot).given.contains(seat)) continue;
        if (m_Share.isUnopenedLink(slot))
            m_Share.deactivate(slot, ShareManager::EndReason::OwnerToggle);
    }
}

void StreamDesk::dropLinks(Number stream, bool openedToo)
{
    for (int slot = ShareManager::kFirstSlot; slot <= ShareManager::kLastSlot; ++slot) {
        if (stream == 0 || linkStream(slot) != stream) continue;
        if (openedToo || m_Share.isUnopenedLink(slot))
            m_Share.deactivate(slot, openedToo ? ShareManager::EndReason::StreamEnded
                                               : ShareManager::EndReason::OwnerToggle);
    }
}

void StreamDesk::dropStrayLinks(const std::function<bool(const QString& hostUuid)>& shared)
{
    for (int slot = ShareManager::kFirstSlot; slot <= ShareManager::kLastSlot; ++slot) {
        const QString hostUuid = m_Share.hostForSlot(slot);
        if (hostUuid.isEmpty() || m_Share.isBooth(slot) || linkStream(slot) != 0) continue;
        if (shared(hostUuid)) m_Share.deactivate(slot, ShareManager::EndReason::StreamEnded);
    }
}

std::optional<bool> StreamDesk::mayEndLink(const StreamCaller& caller, int slot)
{
    refresh();
    const Number n = linkStream(slot);
    if (n == 0 || m_Roles.owners(n).isEmpty()) return std::nullopt;
    if (caller.thisPc) return true;
    return m_Roles.rights(n, caller).remove;
}

StreamDesk::Link StreamDesk::linkOnto(const StreamCaller& caller, const QList<Number>& streams)
{
    Link link;
    for (Number n : streams) {
        link.answer = Link::Answer::NotYours;
        if (!m_Roles.rights(n, caller).giveLink) continue;
        // Asked last: the rights settle the role, and may move it.
        link.owner = owner(n);
        link.stream = n;
        link.place = m_Streams.value(n).place;
        link.answer = Link::Answer::Yes;
        break;
    }
    return link;
}

StreamDesk::Link StreamDesk::newLink(const StreamCaller& caller, const QString& hostUuid, int appId)
{
    refresh();
    QList<Number> streams;
    if (!hostUuid.isEmpty())
        if (const Number n = at({hostUuid, m_Deps.screenOf(hostUuid, appId), appId}))
            streams.append(n);
    for (auto it = m_Streams.cbegin(); it != m_Streams.cend(); ++it)
        if ((hostUuid.isEmpty() || it->place.hostUuid == hostUuid) && !streams.contains(it.key()))
            streams.append(it.key());
    return linkOnto(caller, streams);
}

StreamDesk::Link StreamDesk::linkOf(const StreamCaller& caller, int slot)
{
    const Number n = streamOf(slot);
    return linkOnto(caller, n != 0 ? QList<Number>{n} : QList<Number>());
}

void StreamDesk::setPinAsked(bool asked)
{
    if (asked && !m_PinAsked) m_Pins.redrawAll();
    m_PinAsked = asked;
}
