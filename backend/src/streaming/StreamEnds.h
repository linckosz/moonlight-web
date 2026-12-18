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
#include <QList>
#include <QRandomGenerator>
#include <QCryptographicHash>
#include <QString>

#include <algorithm>
#include <functional>
#include <iterator>

// How each recent stream ended, kept for the page that lost it.
//
// A stream's WebRTC connection lives in its --stream-worker, so the page only
// ever learns that the link went, never why. And the why decides everything: a
// worker that crashed under a healthy stream is worth starting again at once,
// without sending the viewer back to the host page, while a stream the server
// stopped (Stop, a take-over, a revocation, the owner ending a share) or one
// that ended on its own (the app closed, the link died) ends as it always has.
// The page asks here, by the id /start gave it, before doing either.
//
// Bounded twice, in count and in age: nothing else ever removes an entry. A
// stream still running is never aged out, since its end is still to come.
class StreamEnds
{
public:
    enum class State
    {
        Unknown,
        /// Still streaming, as far as this server knows: the page's link went
        /// and the worker has not (a network cut, seen from the page first).
        Live,
        /// The worker died without saying its session was over, and nobody
        /// asked it to stop.
        Crashed,
        /// The worker ended its session itself: the app closed, the link died
        /// under it, the session was revoked.
        Ended,
        /// The server stopped it: Stop, a take-over, a guest's Leave, the
        /// owner ending a share.
        Stopped,
        /// The worker ended because the link to its page went (a network cut
        /// seen from the host). Its page may take it back within
        /// kDropGraceMs (rejoin_of); after that it reads as Ended.
        Dropped,
    };

    struct Entry
    {
        State state = State::Unknown;
        QString hostUuid;
        int slot = -1;
        QString clientUniqueId;
        /// The mw_session behind the stream, empty for a guest or localhost.
        QString sessionToken;
        /// When the state last changed, in ms.
        qint64 atMs = 0;
        /// A stream of the console's sign-in screen (RemoteDesktopReturnPolicy).
        bool signInScreen = false;
        /// A guest's device: a digest of the cookie that started it (deviceKey),
        /// empty for an owner's stream.
        QString device;
    };

    static constexpr int kCapacity = 32;
    static constexpr qint64 kMaxAgeMs = 2 * 60 * 1000;
    /// How long a Dropped stream waits for its page to take it back.
    static constexpr qint64 kDropGraceMs = 60 * 1000;

    /// A fresh id for a stream: 128 random bits, hex. It is the page's only
    /// handle on the stream's end, so it must not be guessable from another's.
    static QString newId()
    {
        quint32 words[4];
        QRandomGenerator::system()->fillRange(words);
        QString id;
        for (quint32 w : words)
            id += QStringLiteral("%1").arg(w, 8, 16, QLatin1Char('0'));
        return id;
    }

    /// How a worker that has just gone ended: crashed only when it said
    /// nothing about its session ending and nobody asked it to stop. A worker
    /// killed after a stop it did not finish in time did not crash.
    static State stateAfterExit(bool endedEvent, bool stopAsked)
    {
        return endedEvent || stopAsked ? State::Ended : State::Crashed;
    }

    /// What the log says of a worker's exit beyond its code and status. One
    /// this server killed itself (@p killedAfterStop), because it was still
    /// there well after a stop (a quit, a take-over, a revocation, a shared
    /// session ended), is said to be that, not a crash, though its status
    /// reads like one (SIGKILL: 9, CrashExit). Any other @p crashExit is a
    /// crash of the process, whatever its session had said. Nothing for a
    /// worker that exited by itself.
    static QString exitNote(bool killedAfterStop, bool crashExit)
    {
        if (killedAfterStop) return QStringLiteral("killed after quit timeout");
        return crashExit ? QStringLiteral("crashed") : QString();
    }

    static QString name(State s)
    {
        switch (s) {
        case State::Live: return QStringLiteral("live");
        case State::Crashed: return QStringLiteral("crashed");
        case State::Ended: return QStringLiteral("ended");
        case State::Stopped: return QStringLiteral("stopped");
        case State::Dropped: return QStringLiteral("dropped");
        case State::Unknown: break;
        }
        return QStringLiteral("unknown");
    }

    /// What the page is told of @p e. A stream of the sign-in screen whose
    /// worker went while its session is back on the PC's screen (@p
    /// sessionBackOnScreen, read when asked) was signed in through:
    /// "signed_in", and the page starts the same card again, which now
    /// streams the PC's screen. Read when asked rather than when the worker
    /// went: the session reaches the screen a moment after the sign-in
    /// screen's session ends, the worker with it.
    static QString nameFor(const Entry& e, bool sessionBackOnScreen)
    {
        if (e.signInScreen && sessionBackOnScreen &&
            (e.state == State::Ended || e.state == State::Crashed))
            return QStringLiteral("signed_in");
        return name(e.state);
    }

    /// Whether the page asking about @p e is the one that started it: the same
    /// host, not an invited player's slot (@p playerSlot), the same key. On a
    /// TV's plain HTTP path (@p keyRequired) a key at all, too: an empty one
    /// is a page of this machine's, never the TV's (issue #42).
    static bool askedByItsPage(const Entry& e, const QString& hostUuid, bool playerSlot,
                               const QString& token, bool keyRequired)
    {
        if (keyRequired && token.isEmpty()) return false;
        return e.hostUuid == hostUuid && !playerSlot && e.sessionToken == token;
    }

    /// What a guest's stream remembers of the device that started it: a
    /// digest of its player cookie, never the cookie itself. Empty for none.
    static QString deviceKey(const QString& cookie)
    {
        if (cookie.isEmpty()) return QString();
        return QString::fromLatin1(
            QCryptographicHash::hash(cookie.toUtf8(), QCryptographicHash::Sha256).toHex().left(32));
    }

    /// Whether the guest asking about @p e, on @p slot with @p cookie, is the
    /// device that started it.
    static bool askedByItsDevice(const Entry& e, int slot, const QString& cookie)
    {
        return e.slot == slot && !e.device.isEmpty() && e.device == deviceKey(cookie);
    }

    /// Why a page may not take back its stream @p lost after its link went
    /// (rejoin_of); empty when it may. Only a stream still live, or dropped
    /// within kDropGraceMs (find() reads a later one as Ended), and only by
    /// the page that started it (@p itsPage). Never a crashed one: that has
    /// reconnect_of.
    static QString rejoinRefusal(const Entry& lost, bool itsPage)
    {
        if (lost.state != State::Live && lost.state != State::Dropped)
            return QStringLiteral("that stream cannot be taken back (%1)").arg(name(lost.state));
        if (!itsPage) return QStringLiteral("that stream was not this page's");
        return QString();
    }

    /// Every stream of @p slot still waiting for its page after a cut is
    /// stopped: the guest left, was let go, or the share ended. Nothing is
    /// held for it any more.
    void stopDroppedOn(int slot, qint64 nowMs)
    {
        stopDroppedWhere([slot](const Entry& e) { return e.slot == slot; }, nowMs);
    }

    /// Every stream still waiting for its page after a cut that @p which
    /// picks is stopped: its page pressed Stop, say.
    void stopDroppedWhere(const std::function<bool(const Entry&)>& which, qint64 nowMs)
    {
        for (auto it = m_Entries.begin(); it != m_Entries.end(); ++it) {
            if (it->state != State::Dropped || !which(*it)) continue;
            it->state = State::Stopped;
            it->atMs = nowMs;
        }
    }

    /// The stream @p id started streaming, on @p slot of @p hostUuid.
    /// @p signInScreen: of the console's sign-in screen (nameFor).
    void begin(const QString& id, const QString& hostUuid, int slot, const QString& clientUniqueId,
               const QString& sessionToken, qint64 nowMs, bool signInScreen = false,
               const QString& device = QString())
    {
        if (id.isEmpty()) return;
        Entry entry;
        entry.state = State::Live;
        entry.hostUuid = hostUuid;
        entry.slot = slot;
        entry.clientUniqueId = clientUniqueId;
        entry.sessionToken = sessionToken;
        entry.atMs = nowMs;
        entry.signInScreen = signInScreen;
        entry.device = device;
        m_Entries.insert(id, entry);
        prune(nowMs);
    }

    /// The stream @p id is over, as @p state says. The first word stands: a
    /// stream the server stopped does not become a crash because its worker
    /// was then killed, and an unknown id (a launch that never streamed) is
    /// not recorded at all.
    void end(const QString& id, State state, qint64 nowMs)
    {
        if (onEnd && !id.isEmpty()) onEnd(id);
        auto it = m_Entries.find(id);
        if (it == m_Entries.end()) return;
        // A dropped stream the server then stops (Stop, a take-over, a
        // revocation, a Leave, its page taking it back) is stopped: nothing
        // is held for it any more.
        const bool stopsDrop = it->state == State::Dropped && state == State::Stopped;
        if (it->state != State::Live && !stopsDrop) return;
        it->state = state;
        it->atMs = nowMs;
        prune(nowMs);
    }

    /// What is known of @p id: Unknown once it has aged out, or was never
    /// recorded.
    Entry find(const QString& id, qint64 nowMs) const
    {
        const auto it = m_Entries.constFind(id);
        if (it == m_Entries.constEnd() || expired(*it, nowMs)) return Entry{};
        Entry e = *it;
        // Its page did not come back in time: nothing is held for it any more.
        if (e.state == State::Dropped && nowMs - e.atMs > kDropGraceMs) e.state = State::Ended;
        return e;
    }

    int size() const { return m_Entries.size(); }

    /// Told of every end, however the stream went, and before the first word
    /// is kept: what was good for that stream alone goes with it (LaunchGate).
    std::function<void(const QString& id)> onEnd;

private:
    static bool expired(const Entry& e, qint64 nowMs)
    {
        return e.state != State::Live && nowMs - e.atMs > kMaxAgeMs;
    }

    void prune(qint64 nowMs)
    {
        for (auto it = m_Entries.begin(); it != m_Entries.end();)
            it = expired(*it, nowMs) ? m_Entries.erase(it) : std::next(it);
        // Over capacity: the oldest end goes first, a running stream last.
        while (m_Entries.size() > kCapacity) {
            m_Entries.erase(std::min_element(m_Entries.begin(), m_Entries.end(),
                                             [](const Entry& a, const Entry& b) {
                                                 const bool aEnded = a.state != State::Live;
                                                 const bool bEnded = b.state != State::Live;
                                                 if (aEnded != bEnded) return aEnded;
                                                 return a.atMs < b.atMs;
                                             }));
        }
    }

    QHash<QString, Entry> m_Entries;
};

// How often one device may take its stream back after a cut (rejoin_of): two
// times in five minutes, whatever its page asks. A link that keeps going is
// not worth more restarts than that; the page ends the stream instead.
class RejoinLimit
{
public:
    static constexpr int kMaxRejoins = 2;
    static constexpr qint64 kWindowMs = 5 * 60 * 1000;

    /// Takes one rejoin for @p device at @p nowMs, false when it has had its
    /// two in the window already (nothing is taken then).
    bool take(const QString& device, qint64 nowMs)
    {
        for (auto it = m_Times.begin(); it != m_Times.end();) {
            auto& times = it.value();
            times.erase(std::remove_if(times.begin(), times.end(),
                                       [nowMs](qint64 t) { return nowMs - t > kWindowMs; }),
                        times.end());
            it = times.isEmpty() ? m_Times.erase(it) : std::next(it);
        }
        QList<qint64>& mine = m_Times[device];
        if (mine.size() >= kMaxRejoins) return false;
        mine.append(nowMs);
        return true;
    }

private:
    QHash<QString, QList<qint64>> m_Times;
};
