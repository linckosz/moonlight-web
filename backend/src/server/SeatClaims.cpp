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

#include "server/SeatClaims.h"

#include <QJsonObject>
#include <QMutableHashIterator>

bool SeatClaims::wellFormed(const QString& raw)
{
    if (raw.size() != 16) return false;
    for (const QChar& c : raw) {
        const QChar u = c.toUpper();
        if (!u.isDigit() && !(u >= QLatin1Char('A') && u <= QLatin1Char('F'))) return false;
    }
    return true;
}

bool SeatClaims::adminEscape(const HttpRequest& req)
{
    return req.isLocal && !req.lanHttp && !req.viaTunnel && !req.adminLocked;
}

QString SeatClaims::keyOf(const QString& hostUuid, const QString& uid)
{
    return hostUuid + QLatin1Char('|') + uid;
}

int SeatClaims::heldBy(const StreamOwner& who) const
{
    int n = 0;
    for (auto it = m_Owners.cbegin(); it != m_Owners.cend(); ++it)
        if (it.value().sameAs(who)) ++n;
    return n;
}

SeatClaims::Outcome SeatClaims::admit(const QString& hostUuid, const QString& uid,
                                      const QString& raw, const StreamOwner& who, Use use,
                                      bool adminEscape)
{
    const bool claims = use == Use::Apps || use == Use::Start;
    if (claims && !wellFormed(raw)) return Outcome::BadFormat;
    if (uid.isEmpty()) return adminEscape && !claims ? Outcome::Allow : Outcome::NotYours;

    const QString key = keyOf(hostUuid, uid);
    const auto it = m_Owners.constFind(key);
    if (it != m_Owners.cend()) {
        if (it.value().sameAs(who)) return Outcome::Allow;
        // Another device's seat: only ended or read by the administrator,
        // never started or listed on (that would be streaming on it).
        return !claims && adminEscape ? Outcome::Allow : Outcome::NotYours;
    }

    // Nobody recorded for it: a new device, or one back after a restart.
    if (!claims) return adminEscape ? Outcome::Allow : Outcome::NotYours;
    if (who.kind == StreamOwner::Kind::Unknown) return Outcome::NoOwner;
    if (m_Owners.size() >= kMaxEntries || heldBy(who) >= kMaxPerOwner) return Outcome::Full;
    m_Owners.insert(key, who);
    return Outcome::Allow;
}

void SeatClaims::release(const QString& hostUuid, const QString& uid)
{
    m_Owners.remove(keyOf(hostUuid, uid));
}

void SeatClaims::forget(const std::function<bool(const StreamOwner&)>& gone, Gone how)
{
    if (!gone) return;
    QMutableHashIterator<QString, StreamOwner> it(m_Owners);
    while (it.hasNext()) {
        it.next();
        if (!gone(it.value())) continue;
        if (how == Gone::Expired)
            it.remove();
        else
            it.setValue(StreamOwner{});
    }
}

bool SeatClaims::recorded(const QString& hostUuid, const QString& uid) const
{
    return m_Owners.contains(keyOf(hostUuid, uid));
}

std::optional<HttpResponse> SeatClaims::refusal(Outcome outcome)
{
    switch (outcome) {
    case Outcome::Allow: return std::nullopt;
    case Outcome::BadFormat:
        return HttpResponse::json(
            QJsonObject{{"error", QStringLiteral("client_uniqueid must be 16 hexadecimal "
                                                 "characters")},
                        {"code", QStringLiteral("bad_device_id")},
                        {"status", 400}},
            400);
    case Outcome::NotYours:
    case Outcome::NoOwner:
        return HttpResponse::json(
            QJsonObject{{"error", QStringLiteral("This seat belongs to another device")},
                        {"code", QStringLiteral("not_your_seat")},
                        {"status", 403}},
            403);
    case Outcome::Full:
        return HttpResponse::json(
            QJsonObject{{"error", QStringLiteral("Too many seats are held right now")},
                        {"code", QStringLiteral("too_many_seats")},
                        {"status", 503}},
            503);
    }
    return std::nullopt;
}

const char* SeatClaims::outcomeName(Outcome outcome)
{
    switch (outcome) {
    case Outcome::Allow: return "allow";
    case Outcome::BadFormat: return "bad-format";
    case Outcome::NotYours: return "not-yours";
    case Outcome::NoOwner: return "no-owner";
    case Outcome::Full: return "full";
    }
    return "unknown";
}
