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
#include <QSet>
#include <QString>

#include <functional>

/// The level the devices that join a stream get in booth mode (--noadmin), as
/// the one who started the stream chose it for the next ones: never above
/// multi_session_level, the administrator's ceiling, read again at each use.
/// One choice per host, kept for the stream it was made on: it is gone once
/// that stream ends or another owner's stream takes its place. In memory only.
/// The devices its owner sent away from that stream are kept the same way.
class JoinedLevels
{
public:
    /// "viewer", "gamer", "desktop" or "full".
    static bool isLevel(const QString& level)
    {
        return level == QLatin1String("viewer") || level == QLatin1String("gamer") ||
               level == QLatin1String("desktop") || level == QLatin1String("full");
    }

    /// Whether @p level gives nothing @p ceiling does not: its gamepad and its
    /// keyboard-and-mouse each within the ceiling's. A level that is not one of
    /// the four is within nothing; a ceiling that is not one is a viewer's.
    static bool within(const QString& level, const QString& ceiling)
    {
        if (!isLevel(level)) return false;
        const bool pad = level == QLatin1String("gamer") || level == QLatin1String("full");
        const bool keys = level == QLatin1String("desktop") || level == QLatin1String("full");
        const bool capPad = ceiling == QLatin1String("gamer") || ceiling == QLatin1String("full");
        const bool capKeys =
            ceiling == QLatin1String("desktop") || ceiling == QLatin1String("full");
        return (!pad || capPad) && (!keys || capKeys);
    }

    /// The level that gives what both @p a and @p b give, and nothing else.
    static QString both(const QString& a, const QString& b)
    {
        if (within(a, b)) return a;
        return within(b, a) ? b : QStringLiteral("viewer");
    }

    /// The level a device joining @p hostUuid's stream of @p owner gets: the
    /// owner's choice while it is within @p ceiling, the ceiling otherwise.
    QString levelFor(const QString& hostUuid, const StreamOwner& owner, const QString& ceiling)
    {
        const QString cap = isLevel(ceiling) ? ceiling : QStringLiteral("viewer");
        const QString chosen = chosenFor(hostUuid, owner);
        return !chosen.isEmpty() && within(chosen, cap) ? chosen : cap;
    }

    /// The owner's choice for @p hostUuid. False, and nothing kept, for a level
    /// that is not one of the four or an owner nobody can tell apart.
    bool choose(const QString& hostUuid, const StreamOwner& owner, const QString& level)
    {
        if (hostUuid.isEmpty() || !isLevel(level) || !owner.sameAs(owner)) return false;
        m_Chosen.insert(hostUuid, Choice{owner, level});
        return true;
    }

    /// What was chosen on @p hostUuid, if it was @p owner's; empty otherwise.
    /// Another owner's choice is dropped on the way: their stream is over.
    QString chosenFor(const QString& hostUuid, const StreamOwner& owner)
    {
        const auto it = m_Chosen.constFind(hostUuid);
        if (it == m_Chosen.constEnd()) return QString();
        if (!it->owner.sameAs(owner)) {
            m_Chosen.remove(hostUuid);
            return QString();
        }
        return it->level;
    }

    /// The owner of @p hostUuid's stream sent a device away: its holder, and
    /// the address it joined from, may not join that stream again while it
    /// lasts. False, and nothing kept, for an owner nobody can tell apart or
    /// nothing to keep.
    bool sendAway(const QString& hostUuid, const StreamOwner& owner, const QString& holder,
                  const QString& address)
    {
        if (hostUuid.isEmpty() || !owner.sameAs(owner)) return false;
        if (holder.isEmpty() && address.isEmpty()) return false;
        auto it = m_Away.find(hostUuid);
        if (it == m_Away.end() || !it->owner.sameAs(owner))
            it = m_Away.insert(hostUuid, Away{owner, {}, {}});
        if (!holder.isEmpty()) it->holders.insert(holder);
        if (!address.isEmpty()) it->addresses.insert(address);
        return true;
    }

    /// Whether @p holder, or @p address, was sent away from @p hostUuid's
    /// stream of @p owner. Another owner's list is dropped on the way: their
    /// stream is over.
    bool isSentAway(const QString& hostUuid, const StreamOwner& owner, const QString& holder,
                    const QString& address)
    {
        const auto it = m_Away.find(hostUuid);
        if (it == m_Away.end()) return false;
        if (!it->owner.sameAs(owner)) {
            m_Away.erase(it);
            return false;
        }
        return (!holder.isEmpty() && it->holders.contains(holder)) ||
               (!address.isEmpty() && it->addresses.contains(address));
    }

    /// The stream of @p hostUuid ended: its choice, and who was sent away
    /// from it, go with it.
    void forget(const QString& hostUuid)
    {
        m_Chosen.remove(hostUuid);
        m_Away.remove(hostUuid);
    }

    /// Drops every choice, and every list of who was sent away, whose stream
    /// @p stillUp no longer sees.
    void
    prune(const std::function<bool(const QString& hostUuid, const StreamOwner& owner)>& stillUp)
    {
        for (auto it = m_Chosen.begin(); it != m_Chosen.end();)
            it = stillUp(it.key(), it->owner) ? std::next(it) : m_Chosen.erase(it);
        for (auto it = m_Away.begin(); it != m_Away.end();)
            it = stillUp(it.key(), it->owner) ? std::next(it) : m_Away.erase(it);
    }

    bool isEmpty() const { return m_Chosen.isEmpty() && m_Away.isEmpty(); }

private:
    struct Choice
    {
        StreamOwner owner;
        QString level;
    };
    QHash<QString, Choice> m_Chosen;
    struct Away
    {
        StreamOwner owner;
        QSet<QString> holders;
        QSet<QString> addresses;
    };
    QHash<QString, Away> m_Away;
};
