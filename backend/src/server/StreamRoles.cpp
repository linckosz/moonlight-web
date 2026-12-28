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
    r.readPin = r.newPin = standing.holder || standing.delegate;
    if (!standing.holder) return r;
    r.delegate = r.remove = r.lower = true;
    // One that joined opens links with every input only, and never in a booth.
    r.giveLink = standing.starter || (!caller.booth && standing.level == QLatin1String("full"));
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

StreamRoles::Seat StreamRoles::heir(const Role& role)
{
    Seat first = 0;
    for (const Member& m : role.members) {
        if (m.state != State::Up || !mayReceive(m.entry.kind)) continue;
        if (m.delegate) return m.seat;
        if (first == 0) first = m.seat;
    }
    return first;
}

bool StreamRoles::keepsPlace(const Role& role)
{
    // Every device, TV on plain HTTP and seat of this PC is a member, up or
    // not. With the holder alone, whoever else is there is a guest of a link.
    return role.members.size() == 1 && role.members.first().seat == role.holder;
}

void StreamRoles::settle(Stream stream)
{
    Role* r = live(stream);
    if (!r) return;
    const Seat from = r->holder;
    if (const Member* m = member(*r, from)) {
        const bool over =
            m->state == State::Stopped ||
            (m->state == State::Lost && m_Pins.nowMs() - m->lostMs > StreamPins::kGraceMs);
        if (!over || keepsPlace(*r)) return;
        r->members.removeIf([from](const Member& gone) { return gone.seat == from; });
    }
    const Seat to = heir(*r);
    if (from == 0 && to == 0) return; // vacant, and nobody to receive it
    r->holder = to;
    if (Member* next = member(*r, to)) {
        next->delegate = false; // the holder sees the PIN by the role
        r->holderLevel = JoinedLevels::both(r->holderLevel, next->entry.level);
    }
    r->passages++;
    m_Pins.redraw(stream);
    // Last: what it calls may come back here.
    if (m_OnPassage) m_OnPassage({stream, from, to});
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
    r.holderLevel = who.level;
    if (who.kind != Kind::PlainHttp) r.holder = r.starter;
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
    return m && m->seat == r->holder && m->state == State::Stopped;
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
    settle(stream); // a vacant role has somebody to go to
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
    if (seat != r->holder) {
        left(stream, seat);
        return;
    }
    m->state = State::Stopped;
    settle(stream);
}

void StreamRoles::left(Stream stream, Seat seat)
{
    Role* r = current(stream);
    const Member* m = r ? member(*r, seat) : nullptr;
    if (!m) return;
    const bool knewThePin = m->delegate;
    r->members.removeIf([seat](const Member& gone) { return gone.seat == seat; });
    if (r->holder == seat)
        settle(stream); // draws the PIN again
    else if (knewThePin)
        m_Pins.redraw(stream);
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
        out.append({m.seat, m.entry.kind, m.state, m.entry.level, m.seat == r->holder, m.delegate});
    return out;
}

std::optional<StreamRoles::Device> StreamRoles::device(Stream stream, Seat seat)
{
    for (const Device& d : devices(stream))
        if (d.seat == seat) return d;
    return std::nullopt;
}

StreamRoles::Seat StreamRoles::holder(Stream stream)
{
    const Role* r = current(stream);
    return r ? r->holder : 0;
}

quint64 StreamRoles::passages(Stream stream)
{
    const Role* r = current(stream);
    return r ? r->passages : 0;
}

StreamStanding StreamRoles::standing(const Role& role, const StreamCaller& caller)
{
    StreamStanding s;
    for (const Member& m : role.members) {
        if (!caller.is(m.entry.who)) continue;
        if (m.seat == role.holder) {
            s.holder = true;
            s.starter = m.seat == role.starter;
            s.level = m.entry.level;
        }
        if (m.delegate) s.delegate = true;
    }
    return s;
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

StreamRoles::Answer StreamRoles::allowPin(Stream stream, const StreamCaller& caller, Seat seat,
                                          bool allowed)
{
    if (!rights(stream, caller).delegate) return Answer::NotAllowed;
    Role* r = live(stream);
    Member* m = r ? member(*r, seat) : nullptr;
    if (!m) return Answer::NoSeat;
    if (seat == r->holder || !mayReceive(m->entry.kind)) return Answer::Ineligible;
    if (m->delegate == allowed) return Answer::Done;
    if (allowed && m->state != State::Up) return Answer::Ineligible;
    m->delegate = allowed;
    if (!allowed) m_Pins.redraw(stream);
    return Answer::Done;
}

StreamRoles::Answer StreamRoles::remove(Stream stream, const StreamCaller& caller, Seat seat)
{
    if (!rights(stream, caller).remove) return Answer::NotAllowed;
    Role* r = live(stream);
    const Member* m = r ? member(*r, seat) : nullptr;
    if (!m) return Answer::NoSeat;
    if (seat == r->holder) return Answer::Ineligible;
    if (m->entry.kind == Kind::PlainHttp) {
        r->away.append(m->entry.who);
        if (!m->entry.address.isEmpty()) r->awayFrom.insert(m->entry.address);
    }
    r->members.removeIf([seat](const Member& gone) { return gone.seat == seat; });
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
    const QString level = JoinedLevels::both(ceiling, role.holderLevel);
    return role.chosen.isEmpty() ? level : JoinedLevels::both(level, role.chosen);
}

QString StreamRoles::limitOf(const Role& role, const QString& ceiling)
{
    return role.holder == role.starter ? ceiling : nextLevel(role, ceiling);
}

QString StreamRoles::limitOf(const Role& role, const Member& m, const QString& limit)
{
    // Whoever holds the role after the one who started the stream only lowers.
    return role.holder == role.starter ? limit : JoinedLevels::both(limit, m.entry.level);
}

QString StreamRoles::highestLevelOf(Stream stream, Seat seat, const QString& limit)
{
    Role* r = current(stream);
    const Member* m = r ? member(*r, seat) : nullptr;
    return m ? limitOf(*r, *m, limit) : QStringLiteral("viewer");
}

QString StreamRoles::highestLevel(Stream stream, const QString& ceiling)
{
    const Role* r = current(stream);
    return r ? limitOf(*r, ceiling) : QStringLiteral("viewer");
}

QString StreamRoles::entryLevel(Stream stream, const StreamOwner& who, const QString& ceiling)
{
    Role* r = current(stream);
    if (!r) return QStringLiteral("viewer");
    if (const Member* m = member(*r, who)) return JoinedLevels::both(ceiling, m->entry.level);
    QString level = nextLevel(*r, ceiling);
    for (const Entry& given : r->levels)
        if (given.who.sameAs(who)) level = JoinedLevels::both(level, given.level);
    return level;
}

StreamRoles::Answer StreamRoles::chooseLevel(Stream stream, const StreamCaller& caller,
                                             const QString& level, const QString& ceiling)
{
    if (!rights(stream, caller).lower) return Answer::NotAllowed;
    Role* r = live(stream);
    if (!r) return Answer::NotAllowed;
    if (!JoinedLevels::within(level, limitOf(*r, ceiling))) return Answer::AboveLimit;
    r->chosen = level;
    return Answer::Done;
}

StreamRoles::Answer StreamRoles::setLevel(Stream stream, const StreamCaller& caller, Seat seat,
                                          const QString& level, const QString& limit)
{
    if (!rights(stream, caller).lower) return Answer::NotAllowed;
    Role* r = live(stream);
    Member* m = r ? member(*r, seat) : nullptr;
    if (!m) return Answer::NoSeat;
    if (seat == r->holder) return Answer::Ineligible;
    if (!JoinedLevels::within(level, limitOf(*r, *m, limit))) return Answer::AboveLimit;
    m->entry.level = level;
    const StreamOwner who = m->entry.who;
    r->levels.removeIf([&who](const Entry& given) { return given.who.sameAs(who); });
    r->levels.append({who, m->entry.kind, level, QString()});
    return Answer::Done;
}
