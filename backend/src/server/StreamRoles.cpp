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
#include "server/StreamRoles.h"

#include "server/JoinedLevels.h"

#include <QRandomGenerator>

#include <algorithm>

bool StreamCaller::is(const StreamOwner& who) const
{
    if (who.sameAs(StreamOwner::of(false, session))) return true;
    return thisPc && who.sameAs(StreamOwner::of(true, QString()));
}

StreamRights StreamRights::of(const StreamCaller& caller, const StreamStanding& standing)
{
    StreamRights r;
    // A TV on plain HTTP joins by its approved session, and runs nothing.
    if (caller.plainHttp) {
        r.enterFree = true;
        return r;
    }
    r.enterFree = caller.thisPc;
    r.stopAll = caller.thisPc;
    if (!standing.owner) return r;
    r.readPin = r.newPin = r.nameOwner = r.remove = r.lower = true;
    // With every input only, and in a booth for the one who started it alone.
    r.giveLink = standing.level == QLatin1String("full") && (standing.starter || !caller.booth);
    return r;
}

StreamRoles::StreamRoles(StreamPins& pins)
    : m_Pins(pins)
{}

StreamRoles::Role* StreamRoles::live(Stream stream)
{
    const auto it = m_Roles.find(stream);
    if (it == m_Roles.end()) return nullptr;
    if (m_Pins.generation(stream) == 0) {
        m_Roles.erase(it);
        return nullptr;
    }
    return &it.value();
}

StreamRoles::Role* StreamRoles::current(Stream stream)
{
    settle(stream);
    return live(stream);
}

StreamRoles::Member* StreamRoles::member(Role& role, Seat seat)
{
    if (seat == 0) return nullptr;
    for (Member& m : role.members)
        if (m.seat == seat) return &m;
    return nullptr;
}

StreamRoles::Member* StreamRoles::member(Role& role, const StreamOwner& who)
{
    for (Member& m : role.members)
        if (m.entry.who.sameAs(who)) return &m;
    return nullptr;
}

bool StreamRoles::knownAs(const Entry& who)
{
    if (!who.who.sameAs(who.who)) return false;
    return (who.kind == Kind::ThisPc) == (who.who.kind == StreamOwner::Kind::ThisMachine);
}

bool StreamRoles::hasOwner(const Role& role)
{
    return std::any_of(role.members.cbegin(), role.members.cend(),
                       [](const Member& m) { return m.owner; });
}

bool StreamRoles::anotherOwnerUp(const Role& role, Seat but)
{
    return std::any_of(role.members.cbegin(), role.members.cend(), [but](const Member& m) {
        return m.owner && m.seat != but && m.state == State::Up;
    });
}

bool StreamRoles::mayOwn(const Role& role, const Member& m)
{
    return m.entry.kind == Kind::Session ||
           (m.entry.kind == Kind::ThisPc && m.seat == role.starter);
}

StreamRoles::Seat StreamRoles::heir(const Role& role)
{
    Seat last = 0;
    for (const Member& m : role.members) {
        if (m.state != State::Up || m.entry.kind != Kind::Session) continue;
        if (!m.takenBack) return m.seat;
        if (last == 0) last = m.seat;
    }
    return last;
}

bool StreamRoles::keepsPlace(const Role& role)
{
    // Every device, TV on plain HTTP and seat of this PC is a member, up or
    // not. With an owner alone, whoever else is there is a guest of a link.
    return role.members.size() == 1 && role.members.first().owner;
}

const StreamRoles::Member* StreamRoles::overdue(const Role& role) const
{
    const Member* first = nullptr;
    qint64 since = 0;
    for (const Member& m : role.members) {
        // Another device that dropped keeps its place, by the seat it holds.
        // The one who started the stream holds none. A TV on plain HTTP has
        // the stream to itself until another device owns it.
        const bool timed =
            m.owner || (m.began && !(m.seat == role.starter && m.entry.kind == Kind::PlainHttp));
        if (!timed || (m.state != State::Stopped && m.state != State::Lost)) continue;
        const qint64 at = m.lostMs + (m.state == State::Lost ? StreamPins::kGraceMs : -1);
        if (m_Pins.nowMs() <= at || (first && since <= at)) continue;
        first = &m;
        since = at;
    }
    return first;
}

void StreamRoles::takeOff(Role& role, Seat seat)
{
    role.members.removeIf([seat](const Member& gone) { return gone.seat == seat; });
    if (role.starter == seat) role.starter = 0;
}

bool StreamRoles::present(const Member& m) const
{
    return m.state == State::Up ||
           (m.state == State::Lost && m_Pins.nowMs() <= m.lostMs + StreamPins::kGraceMs);
}

void StreamRoles::lapse(Role& role) const
{
    for (Member& m : role.members) {
        if (m.awaitedBy == 0) continue;
        const Member* by = member(role, m.awaitedBy);
        if (by && by->owner && present(m) && mayOwn(role, m)) continue;
        m.awaitedBy = 0;
    }
}

void StreamRoles::settle(Stream stream)
{
    Role* r = live(stream);
    if (!r) return;
    Passage p;
    while (const Member* m = keepsPlace(*r) ? nullptr : overdue(*r)) {
        const Seat seat = m->seat;
        if (m->owner) p.owners.append(seat);
        p.off.append(seat);
        takeOff(*r, seat);
    }
    lapse(*r);
    if (p.off.isEmpty() && (hasOwner(*r) || heir(*r) == 0)) return;
    passed(stream, p);
}

void StreamRoles::makeOwner(Member& m, bool lowersOnly)
{
    m.owner = true;
    m.lowersOnly = lowersOnly;
    m.takenBack = false;
    m.awaitedBy = 0;
}

void StreamRoles::named(Role& role, Member& m, bool lowersOnly)
{
    makeOwner(m, lowersOnly);
    // The one who started the stream has all it came in with, and no level
    // given before holds for its next starts.
    if (m.startLevel.isEmpty()) return;
    m.entry.level = m.startLevel;
    const StreamOwner who = m.entry.who;
    role.levels.removeIf([&who](const Entry& given) { return given.who.sameAs(who); });
}

void StreamRoles::passed(Stream stream, Passage p)
{
    Role* r = live(stream);
    if (!r) return;
    p.stream = stream;
    if (!hasOwner(*r)) p.to = heir(*r);
    if (Member* next = member(*r, p.to)) {
        makeOwner(*next, true); // nobody named it: at the level it has
        r->lowest = JoinedLevels::both(r->lowest, next->entry.level);
        // A TV on plain HTTP started it: from here on it joins, as the others.
        const Member* first = member(*r, r->starter);
        if (first && first->entry.kind == Kind::PlainHttp) r->starter = 0;
    }
    if (!p.owners.isEmpty() || p.to != 0) m_Pins.redraw(stream);
    // Last: what it calls may come back here.
    if (m_OnPassage) m_OnPassage(p);
}

StreamRoles::Seat StreamRoles::add(Role& role, const Entry& who, State state)
{
    Member m;
    do {
        m.seat = QRandomGenerator::system()->generate64();
    } while (m.seat == 0 || member(role, m.seat));
    m.entry = who;
    m.state = state;
    role.members.append(m);
    return m.seat;
}

StreamRoles::Seat StreamRoles::started(Stream stream, const Entry& who)
{
    if (m_Pins.generation(stream) == 0 || !knownAs(who)) return 0;
    if (Role* r = current(stream)) {
        const Member* m = member(*r, who.who);
        if (!m || m->entry.kind != who.kind) return 0;
        const Seat seat = m->seat;
        return up(stream, seat) ? seat : 0;
    }
    Role r;
    r.starter = add(r, who, State::Up);
    r.lowest = who.level;
    r.members.first().owner = who.kind != Kind::PlainHttp;
    r.members.first().began = true;
    if (r.members.first().owner) r.members.first().startLevel = who.level;
    const Seat seat = r.starter;
    m_Roles.insert(stream, r);
    return seat;
}

StreamRoles::Seat StreamRoles::entered(Stream stream, const Entry& who)
{
    Role* r = current(stream);
    if (!r || !knownAs(who)) return 0;
    if (Member* m = member(*r, who.who)) {
        if (m->entry.kind != who.kind) return 0;
        if (m->state == State::Stopped) {
            m->entry = who;
            m->startLevel.clear(); // in a seat from here on, as the others
            m->state = State::Lost;
            m->lostMs = m_Pins.nowMs();
        }
        return m->seat;
    }
    return add(*r, who, State::Coming);
}

bool StreamRoles::mayComeBack(Stream stream, const StreamOwner& who)
{
    Role* r = current(stream);
    const Member* m = r ? member(*r, who) : nullptr;
    return m && m->owner && m->state == State::Stopped;
}

bool StreamRoles::joinsAfresh(const Role& role, const Member& m)
{
    return m.began && !m.owner && m.seat != role.starter && m.state == State::Lost;
}

bool StreamRoles::joinsAfresh(Stream stream, const StreamOwner& who)
{
    Role* r = current(stream);
    const Member* m = r ? member(*r, who) : nullptr;
    return m && joinsAfresh(*r, *m);
}

StreamRoles::Seat StreamRoles::seatOf(Stream stream, const StreamOwner& who)
{
    Role* r = current(stream);
    const Member* m = r ? member(*r, who) : nullptr;
    return m ? m->seat : 0;
}

bool StreamRoles::up(Stream stream, Seat seat)
{
    Role* r = current(stream);
    Member* m = r ? member(*r, seat) : nullptr;
    if (!m) return false;
    m->state = State::Up;
    if (m->awaitedBy != 0) named(*r, *m, m->awaitedLowers);
    settle(stream); // a stream with no owner has one to be
    return true;
}

void StreamRoles::lost(Stream stream, Seat seat)
{
    Role* r = current(stream);
    Member* m = r ? member(*r, seat) : nullptr;
    if (!m || m->state == State::Stopped) return;
    if (m->state == State::Lost) return; // counted from the first time
    m->state = State::Lost;
    m->lostMs = m_Pins.nowMs();
}

void StreamRoles::stopped(Stream stream, Seat seat)
{
    Role* r = current(stream);
    Member* m = r ? member(*r, seat) : nullptr;
    if (!m) return;
    if (!m->owner) {
        left(stream, seat);
        return;
    }
    m->state = State::Stopped;
    m->lostMs = m_Pins.nowMs();
    settle(stream);
}

void StreamRoles::left(Stream stream, Seat seat)
{
    Role* r = current(stream);
    const Member* m = r ? member(*r, seat) : nullptr;
    if (!m) return;
    Passage p;
    if (m->owner) p.owners.append(seat);
    const bool told = m->owner || seat == r->starter;
    if (told) p.off.append(seat);
    takeOff(*r, seat);
    if (told) passed(stream, p); // draws the PIN again when it knew it
}

void StreamRoles::sweep()
{
    const QList<Stream> streams = m_Roles.keys();
    for (Stream s : streams)
        settle(s);
}

QList<StreamRoles::Device> StreamRoles::devices(Stream stream)
{
    QList<Device> out;
    const Role* r = current(stream);
    if (!r) return out;
    for (const Member& m : r->members)
        out.append({m.seat, m.entry.kind, m.state, m.entry.level, m.owner, m.began,
                    m.awaitedBy != 0, present(m)});
    return out;
}

std::optional<StreamRoles::Device> StreamRoles::device(Stream stream, Seat seat)
{
    for (const Device& d : devices(stream))
        if (d.seat == seat) return d;
    return std::nullopt;
}

QList<StreamRoles::Seat> StreamRoles::owners(Stream stream)
{
    QList<Seat> out;
    if (const Role* r = current(stream))
        for (const Member& m : r->members)
            if (m.owner) out.append(m.seat);
    return out;
}

QList<StreamRoles::Seat> StreamRoles::ownersOf(Stream stream, const StreamCaller& caller)
{
    QList<Seat> out;
    if (const Role* r = current(stream))
        for (const Member& m : r->members)
            if (m.owner && caller.is(m.entry.who)) out.append(m.seat);
    return out;
}

StreamRoles::Seat StreamRoles::starter(Stream stream)
{
    const Role* r = current(stream);
    return r ? r->starter : 0;
}

const StreamRoles::Member* StreamRoles::acting(const Role& role, const StreamCaller& caller)
{
    const Member* best = nullptr;
    int most = -1;
    for (const Member& m : role.members) {
        if (!m.owner || !caller.is(m.entry.who)) continue;
        const int much = (m.seat == role.starter ? 4 : 0) +
                         (m.entry.level == QLatin1String("full") ? 2 : 0) + (m.lowersOnly ? 0 : 1);
        if (much <= most) continue;
        most = much;
        best = &m;
    }
    return best;
}

StreamStanding StreamRoles::standing(const Role& role, const StreamCaller& caller)
{
    const Member* m = acting(role, caller);
    if (!m) return {};
    return {true, m->seat == role.starter, m->entry.level};
}

StreamRights StreamRoles::rights(Stream stream, const StreamCaller& caller)
{
    const Role* r = current(stream);
    return StreamRights::of(caller, r ? standing(*r, caller) : StreamStanding{});
}

bool StreamRoles::isOn(Stream stream, const StreamCaller& caller)
{
    const Role* r = current(stream);
    return r && std::any_of(r->members.cbegin(), r->members.cend(),
                            [&caller](const Member& m) { return caller.is(m.entry.who); });
}

std::optional<QString> StreamRoles::readPin(Stream stream, const StreamCaller& caller)
{
    if (!rights(stream, caller).readPin) return std::nullopt;
    return m_Pins.pin(stream);
}

bool StreamRoles::newPin(Stream stream, const StreamCaller& caller)
{
    return rights(stream, caller).newPin && m_Pins.redraw(stream);
}

StreamRoles::Answer StreamRoles::nameOwner(Stream stream, const StreamCaller& caller, Seat seat,
                                           bool owner)
{
    if (!rights(stream, caller).nameOwner) return Answer::NotAllowed;
    Role* r = live(stream);
    const Member* by = r ? acting(*r, caller) : nullptr;
    if (!by) return Answer::NotAllowed;
    const bool lowersOnly = by->lowersOnly;
    const Seat namer = by->seat;
    Member* m = member(*r, seat);
    if (!m) return Answer::NoSeat;
    if (m->owner == owner) {
        m->awaitedBy = 0;
        return Answer::Done;
    }
    if (owner) {
        if (!present(*m) || !mayOwn(*r, *m)) return Answer::Ineligible;
        if (m->state != State::Up) {
            m->awaitedBy = namer;
            m->awaitedLowers = lowersOnly;
            return Answer::Done;
        }
        named(*r, *m, lowersOnly);
        return Answer::Done;
    }
    if (!anotherOwnerUp(*r, seat)) return Answer::LastOwner;
    m->owner = false;
    m->takenBack = true;
    m_Pins.redraw(stream);
    return Answer::Done;
}

StreamRoles::Answer StreamRoles::remove(Stream stream, const StreamCaller& caller, Seat seat)
{
    if (!rights(stream, caller).remove) return Answer::NotAllowed;
    Role* r = live(stream);
    const Member* m = r ? member(*r, seat) : nullptr;
    if (!m) return Answer::NoSeat;
    if (caller.is(m->entry.who)) return Answer::Ineligible; // it has its own Stop
    if (m->owner && !anotherOwnerUp(*r, seat)) return Answer::LastOwner;
    if (m->entry.kind == Kind::PlainHttp) {
        r->away.append(m->entry.who);
        if (!m->entry.address.isEmpty()) r->awayFrom.insert(m->entry.address);
    }
    takeOff(*r, seat);
    m_Pins.redraw(stream);
    return Answer::Done;
}

bool StreamRoles::sentAway(Stream stream, const StreamOwner& who, const QString& address)
{
    const Role* r = current(stream);
    if (!r) return false;
    if (!address.isEmpty() && r->awayFrom.contains(address)) return true;
    return std::any_of(r->away.cbegin(), r->away.cend(),
                       [&who](const StreamOwner& gone) { return gone.sameAs(who); });
}

QString StreamRoles::nextLevel(const Role& role, const QString& ceiling)
{
    QString level = JoinedLevels::both(ceiling, role.lowest);
    for (const Member& m : role.members)
        if (m.owner) level = JoinedLevels::both(level, m.entry.level);
    return role.chosen.isEmpty() ? level : JoinedLevels::both(level, role.chosen);
}

QString StreamRoles::limitOf(const Role& role, const Member& by, const QString& ceiling)
{
    if (by.lowersOnly) return nextLevel(role, ceiling);
    Role any = role;
    any.chosen.clear();
    return nextLevel(any, ceiling);
}

QString StreamRoles::limitOf(const Member& by, const Member& m, const QString& limit)
{
    const QString most = JoinedLevels::both(limit, by.entry.level);
    return by.lowersOnly ? JoinedLevels::both(most, m.entry.level) : most;
}

QString StreamRoles::highestLevelOf(Stream stream, const StreamCaller& caller, Seat seat,
                                    const QString& limit)
{
    Role* r = current(stream);
    const Member* by = r ? acting(*r, caller) : nullptr;
    const Member* m = r ? member(*r, seat) : nullptr;
    return by && m ? limitOf(*by, *m, limit) : QStringLiteral("viewer");
}

QString StreamRoles::highestLevel(Stream stream, const StreamCaller& caller, const QString& ceiling)
{
    const Role* r = current(stream);
    const Member* by = r ? acting(*r, caller) : nullptr;
    return by ? limitOf(*r, *by, ceiling) : QStringLiteral("viewer");
}

QString StreamRoles::entryLevel(Stream stream, const StreamOwner& who, const QString& ceiling)
{
    Role* r = current(stream);
    if (!r) return QStringLiteral("viewer");
    if (const Member* m = member(*r, who); m && !joinsAfresh(*r, *m))
        return JoinedLevels::both(ceiling, m->entry.level);
    QString level = nextLevel(*r, ceiling);
    for (const Entry& given : r->levels)
        if (given.who.sameAs(who)) level = JoinedLevels::both(level, given.level);
    return level;
}

QString StreamRoles::levelGiven(Stream stream, const StreamOwner& who)
{
    if (const Role* r = current(stream))
        for (const Entry& given : r->levels)
            if (given.who.sameAs(who)) return given.level;
    return QString();
}

StreamRoles::Answer StreamRoles::chooseLevel(Stream stream, const StreamCaller& caller,
                                             const QString& level, const QString& ceiling)
{
    if (!rights(stream, caller).lower) return Answer::NotAllowed;
    Role* r = live(stream);
    const Member* by = r ? acting(*r, caller) : nullptr;
    if (!by) return Answer::NotAllowed;
    if (!JoinedLevels::within(level, limitOf(*r, *by, ceiling))) return Answer::AboveLimit;
    r->chosen = level;
    return Answer::Done;
}

StreamRoles::Answer StreamRoles::setLevel(Stream stream, const StreamCaller& caller, Seat seat,
                                          const QString& level, const QString& limit)
{
    if (!rights(stream, caller).lower) return Answer::NotAllowed;
    Role* r = live(stream);
    const Member* by = r ? acting(*r, caller) : nullptr;
    if (!by) return Answer::NotAllowed;
    Member* m = member(*r, seat);
    if (!m) return Answer::NoSeat;
    // Nobody gives itself a level, and the one who started the stream is given
    // one while it is no owner.
    if ((m->began && m->owner) || caller.is(m->entry.who)) return Answer::Ineligible;
    if (!JoinedLevels::within(level, limitOf(*by, *m, limit))) return Answer::AboveLimit;
    m->entry.level = level;
    const StreamOwner who = m->entry.who;
    r->levels.removeIf([&who](const Entry& given) { return given.who.sameAs(who); });
    r->levels.append({who, m->entry.kind, level, QString()});
    return Answer::Done;
}
