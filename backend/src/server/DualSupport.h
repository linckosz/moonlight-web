/*
 * MoonlightWeb - browser-based Sunshine/GameStream client.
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

#include <QDateTime>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <utility>

// Whether a host is offered a second session of its app: the standby that the
// seamless quality switch opens beside the live stream (issue #36).
//
// On some Sunshine hosts a standby is answered as streaming and then never
// carries a picture, and the failed attempt can leave the app there unable to
// stream until it is quit. The server watches each standby itself: one that
// was answered as streaming and shows no picture within kFirstFrameWaitMs,
// while the live stream beside it is still running, keeps its host to one
// session. Nothing else does: the page's own report is a hint, counted only.
//
// Kept on disk (dual-support.json beside server.json) for kKeptForMs, and only
// while the host reports the same Sunshine version: after that, or after an
// update, the host is offered a standby again and watched again. A host that
// refuses a standby outright costs the user nothing (the live stream is
// untouched), so a refusal is kept in memory only, for kRefusalForMs.
//
// Pure: no event loop, the clock is injected, so every rule is tested here.
class DualSupport
{
public:
    /// How long a standby answered as streaming has to show its first picture.
    static constexpr qint64 kFirstFrameWaitMs = 10 * 1000;
    /// How long a host stays kept to one session.
    static constexpr qint64 kKeptForMs = 24LL * 60 * 60 * 1000;
    /// How long a refused standby keeps its host from being asked again.
    static constexpr qint64 kRefusalForMs = 10 * 60 * 1000;
    static constexpr int kMaxHosts = 64;
    static constexpr qint64 kMaxFileBytes = 64 * 1024;
    static constexpr int kFileVersion = 2;

    using Clock = std::function<qint64()>;

    /// What reading the file found, for one line at start.
    enum class Loaded
    {
        Nothing,  ///< no file, or no path
        Read,     ///< a version 2 file
        Replaced, ///< malformed, oversized, another version: started empty
    };

    /// What the server saw when a standby's wait ran out.
    struct Watch
    {
        bool firstFrame = false;       ///< the standby's worker reported its first picture
        bool standbyStreaming = false; ///< the standby still runs, no stop asked
        bool liveStreaming = false;    ///< the live stream beside it still runs, no stop asked
        bool quitting = false;         ///< this server is on its way out
    };

    /// The only way a host comes to be kept to one session: a standby that
    /// is still streaming, beside a live stream that is still streaming, with
    /// no picture by the end of its wait, on a server that is not quitting.
    static bool keepsToOne(const Watch& w)
    {
        return !w.firstFrame && w.standbyStreaming && w.liveStreaming && !w.quitting;
    }

    explicit DualSupport(QString path = QString(), Clock now = Clock())
        : m_Path(std::move(path))
        , m_Now(now ? std::move(now) : Clock([] { return QDateTime::currentMSecsSinceEpoch(); }))
    {
        load();
    }

    Loaded loaded() const { return m_Loaded; }

    /// Whether @p hostUuid, now reporting @p appVersion, is offered a standby.
    bool offered(const QString& hostUuid, const QString& appVersion)
    {
        return !keptToOne(hostUuid, appVersion) && !refusedLately(hostUuid);
    }

    /// Whether @p hostUuid is kept to one session. An entry past kKeptForMs,
    /// or recorded under another version, lapses here and is dropped.
    bool keptToOne(const QString& hostUuid, const QString& appVersion)
    {
        const auto it = m_Kept.constFind(hostUuid);
        if (it == m_Kept.constEnd()) return false;
        const qint64 age = m_Now() - it->at;
        // A time ahead of the clock (an edited file, a clock set back) counts
        // as lapsed: an entry never outlasts its day.
        if (age >= 0 && age < kKeptForMs && it->appVersion == appVersion) return true;
        m_Kept.remove(hostUuid);
        save();
        ++m_Lapsed;
        return false;
    }

    /// Keep @p hostUuid to one session from now. Returns true when it was not
    /// kept yet. The oldest entry goes when the list is full.
    bool keep(const QString& hostUuid, const QString& appVersion)
    {
        if (hostUuid.isEmpty()) return false;
        const bool fresh = !m_Kept.contains(hostUuid);
        if (fresh && m_Kept.size() >= kMaxHosts) dropOldest();
        m_Kept.insert(hostUuid, Entry{m_Now(), appVersion});
        save();
        return fresh;
    }

    /// The host refused a standby, or its live stream ended right after one.
    void refused(const QString& hostUuid)
    {
        if (!hostUuid.isEmpty()) m_Refused.insert(hostUuid, m_Now());
    }

    /// A standby was answered as streaming: any refusal is forgotten.
    void accepted(const QString& hostUuid) { m_Refused.remove(hostUuid); }

    bool refusedLately(const QString& hostUuid)
    {
        const auto it = m_Refused.constFind(hostUuid);
        if (it == m_Refused.constEnd()) return false;
        if (m_Now() - *it < kRefusalForMs) return true;
        m_Refused.remove(hostUuid);
        return false;
    }

    /// The page reported a standby without a picture. Counted, nothing else.
    int notePageReport() { return ++m_PageReports; }

    int size() const { return m_Kept.size(); }
    /// Entries that lapsed (time or version) since start.
    int lapsed() const { return m_Lapsed; }
    /// Entries dropped because the list was full, since start.
    int dropped() const { return m_Dropped; }

private:
    struct Entry
    {
        qint64 at = 0;
        QString appVersion;
    };

    void dropOldest()
    {
        auto oldest = m_Kept.begin();
        for (auto it = m_Kept.begin(); it != m_Kept.end(); ++it)
            if (it->at < oldest->at) oldest = it;
        if (oldest != m_Kept.end()) {
            m_Kept.erase(oldest);
            ++m_Dropped;
        }
    }

    void load()
    {
        if (m_Path.isEmpty()) return;
        QFile f(m_Path);
        if (!f.exists() || !f.open(QIODevice::ReadOnly)) return; // none yet
        if (f.size() > kMaxFileBytes) {
            replaceWithEmpty();
            return;
        }
        QJsonParseError error{};
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &error);
        f.close();
        const QJsonObject root = doc.object();
        if (error.error != QJsonParseError::NoError || !doc.isObject() ||
            root.value(QStringLiteral("version")).toInt() != kFileVersion ||
            !root.value(QStringLiteral("hosts")).isArray()) {
            // A file of the first format (host uuids, no time, no version)
            // lands here too: nothing in it is kept, every host is watched
            // again.
            replaceWithEmpty();
            return;
        }
        for (const QJsonValue& v : root.value(QStringLiteral("hosts")).toArray()) {
            const QJsonObject o = v.toObject();
            const QString uuid = o.value(QStringLiteral("uuid")).toString();
            const qint64 at = static_cast<qint64>(o.value(QStringLiteral("at")).toDouble(0));
            if (uuid.isEmpty() || at <= 0 || at > m_Now() || m_Kept.contains(uuid)) continue;
            if (m_Kept.size() >= kMaxHosts) break;
            m_Kept.insert(uuid, Entry{at, o.value(QStringLiteral("app")).toString()});
        }
        m_Loaded = Loaded::Read;
    }

    void replaceWithEmpty()
    {
        m_Kept.clear();
        m_Loaded = Loaded::Replaced;
        save();
    }

    void save() const
    {
        if (m_Path.isEmpty()) return;
        QJsonArray hosts;
        for (auto it = m_Kept.constBegin(); it != m_Kept.constEnd(); ++it)
            hosts.append(QJsonObject{{QStringLiteral("uuid"), it.key()},
                                     {QStringLiteral("at"), static_cast<double>(it->at)},
                                     {QStringLiteral("app"), it->appVersion}});
        QFile f(m_Path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            f.write(QJsonDocument(QJsonObject{{QStringLiteral("version"), kFileVersion},
                                              {QStringLiteral("hosts"), hosts}})
                        .toJson(QJsonDocument::Indented));
    }

    QString m_Path;
    Clock m_Now;
    QHash<QString, Entry> m_Kept;
    QHash<QString, qint64> m_Refused;
    Loaded m_Loaded = Loaded::Nothing;
    int m_PageReports = 0;
    int m_Lapsed = 0;
    int m_Dropped = 0;
};
