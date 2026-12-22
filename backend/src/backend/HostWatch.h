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

#include <QHash>
#include <QString>

#include <functional>
#include <utility>

/// Hosts about to change state because they were asked to: suspended, or sent a
/// Wake-on-LAN packet. While one is watched the server polls often (kPollMs),
/// and a host going down is offline at its first poll without an answer, not
/// after the few that a network blip is given.
class HostWatch
{
public:
    static constexpr int kPollMs = 2000;
    /// A PC takes a few seconds to go to sleep, and more to start from off.
    static constexpr qint64 kDownMs = 60 * 1000;
    static constexpr qint64 kUpMs = 90 * 1000;

    using Clock = std::function<qint64()>; ///< milliseconds, monotonic

    explicit HostWatch(Clock clock)
        : m_Clock(std::move(clock))
    {}

    void expectDown(const QString& uuid) { m_Watched[uuid] = {false, m_Clock() + kDownMs}; }
    void expectUp(const QString& uuid) { m_Watched[uuid] = {true, m_Clock() + kUpMs}; }

    /// The host is seen online or not: what was expected has come.
    void seen(const QString& uuid, bool online)
    {
        const auto it = m_Watched.constFind(uuid);
        if (it != m_Watched.constEnd() && it->up == online) m_Watched.erase(it);
    }

    /// How many polls in a row without an answer make @p uuid offline.
    int failuresToOffline(const QString& uuid, int usual) const
    {
        const auto it = m_Watched.constFind(uuid);
        return it != m_Watched.constEnd() && !it->up && it->until > m_Clock() ? 1 : usual;
    }

    /// Whether any host is still watched; those whose time is over are dropped.
    bool active()
    {
        const qint64 now = m_Clock();
        for (auto it = m_Watched.begin(); it != m_Watched.end();)
            it = it->until > now ? std::next(it) : m_Watched.erase(it);
        return !m_Watched.isEmpty();
    }

private:
    struct Watched
    {
        bool up = false;
        qint64 until = 0;
    };

    Clock m_Clock;
    QHash<QString, Watched> m_Watched;
};
