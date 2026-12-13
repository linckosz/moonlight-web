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

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QtGlobal>

#include <cmath>
#include <optional>

/// How many devices are on a shared feed's pipe, as its worker counts them and
/// as the server hears it: the feed stops when no device has been on its pipe
/// for kEmptyStopMs. Pure, so that every rule is checked on its own.
///
/// The count can only stop a feed: a feed the server's own rules would stop
/// (SharedFeed::watched) stops whatever it says.
namespace feedcount {

/// The worker tells the server at most once in this time, and only a change.
constexpr int kReportGapMs = 250;
/// The most devices a feed can have on its pipe: one per stream slot the
/// server reserves (main.cpp checks it against its own count).
constexpr int kMaxCount = 9;
/// How long a feed runs with no device on its pipe.
constexpr int kEmptyStopMs = 10000;

/// The worker's side: the devices on its pipe, and the count the server has
/// still to hear. Nothing once the feed is finishing.
class Tally
{
public:
    void joined()
    {
        if (!m_Stopped) ++m_Count;
    }
    void left()
    {
        if (!m_Stopped && m_Count > 0) --m_Count;
    }
    /// The feed is finishing: nothing more is said.
    void stop() { m_Stopped = true; }
    bool stopped() const { return m_Stopped; }
    int count() const { return m_Count; }
    /// The count to send, once per change; none after stop().
    std::optional<int> due()
    {
        if (m_Stopped || m_Count == m_Sent) return std::nullopt;
        m_Sent = m_Count;
        return m_Count;
    }

private:
    int m_Count = 0;
    /// The server knows of nobody until told: a feed with no one on its pipe
    /// has nothing to say.
    int m_Sent = 0;
    bool m_Stopped = false;
};

/// The worker's line, exactly: {"event":"feedSubscribers","count":<integer>}.
inline QJsonObject reportLine(int count)
{
    return QJsonObject{{QStringLiteral("event"), QStringLiteral("feedSubscribers")},
                       {QStringLiteral("count"), count}};
}

/// The count in a worker's @p event, held to [0, kMaxCount]; nothing for any
/// line that is not exactly reportLine's (another key, another event, a count
/// that is not an integer).
inline std::optional<int> readReport(const QJsonObject& event)
{
    if (event.size() != 2) return std::nullopt;
    if (event.value(QStringLiteral("event")) != QJsonValue(QStringLiteral("feedSubscribers")))
        return std::nullopt;
    const QJsonValue count = event.value(QStringLiteral("count"));
    if (!count.isDouble()) return std::nullopt;
    const double n = count.toDouble();
    if (!std::isfinite(n) || n != std::floor(n)) return std::nullopt;
    if (n <= 0) return 0;
    if (n >= kMaxCount) return kMaxCount;
    return static_cast<int>(n);
}

/// What a count does to the feed's empty timer.
enum class Act
{
    Nothing,
    ArmStop, ///< started if it is not running: a count never puts a stop off
    CancelStop,
};

/// The server's side, for one feed: the count its running worker said last.
class Watch
{
public:
    /// A worker was launched: nothing heard from it yet.
    void launched() { m_Count = kUnknown; }
    /// A count from worker @p from while @p feedWorker is the feed's own: any
    /// other worker's (a feed rebuilt or retired, one already gone) is not
    /// heard.
    Act report(const void* from, const void* feedWorker, int count)
    {
        if (!from || from != feedWorker) return Act::Nothing;
        m_Count = qBound(0, count, kMaxCount);
        return m_Count == 0 ? Act::ArmStop : Act::CancelStop;
    }
    /// The feed is up: its stop is armed unless a device is already on it.
    Act up() const { return m_Count > 0 ? Act::Nothing : Act::ArmStop; }
    /// Whether a feed that died is launched again: @p watched by the server's
    /// own rules, and not with no device on its pipe when it died.
    bool relaunch(bool watched) const { return watched && m_Count != 0; }
    int count() const { return m_Count; }

    static constexpr int kUnknown = -1;

private:
    int m_Count = kUnknown;
};

} // namespace feedcount
