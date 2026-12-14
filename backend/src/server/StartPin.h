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
#include "server/MultiSessionGate.h"
#include "server/StreamOwner.h"

#include <QJsonObject>
#include <QList>
#include <QString>

#include <functional>
#include <optional>

class MultiSessionPin;

/**
 * The stream join PIN on POST /api/hosts/:id/start (issue #68): a new stream
 * asks for it; a fallback, a standby or a restart of the same stream shortly
 * after does not.
 *
 * A start the PIN let through leaves a pass for who asked, on that host, for
 * that app. The page names the action itself (MultiSessionGate::Action), so a
 * fallback, a standby or a reconnect goes without the PIN only on such a pass:
 * the same asker, the same host, the same app, while one of its streams runs
 * there and up to kGraceMs after (sweep). A new stream (Fresh) asks for the
 * PIN whether or not there is a pass, unless the page starts the same stream
 * again on its own and says so ("same_stream": true): that start goes on a
 * pass like a fallback, here only; the gate still sees a Fresh start.
 *
 * The tries are MultiSessionPin's, the very ones of the join route: one count
 * for both. A pass looks at no bucket, so the lock-out after too many wrong
 * tries never reaches a stream that runs.
 *
 * Passes live in memory only, never written, never logged. The only log line
 * is the one the join route writes too, when the tries shut every start.
 * Pure but for that line, with a clock it can be handed: the behaviour is
 * covered by tests/test_start_pin.cpp.
 */
class StartPin
{
public:
    /// How long a pass outlives the last stream of its key.
    static constexpr qint64 kGraceMs = 120 * 1000;
    /// The most passes kept; past it, the one seen alive longest ago goes.
    static constexpr int kMaxPasses = 64;

    /// What a pass is for: who asked, on which host, for which app.
    struct Key
    {
        StreamOwner owner;
        QString hostUuid;
        int appId = 0;

        /// Unknown is nobody's equal (StreamOwner::sameAs).
        bool sameAs(const Key& other) const;
    };

    /// One start, as startHost sees it after the gate.
    struct Ask
    {
        MultiSessionGate::Action action = MultiSessionGate::Action::Fresh;
        Key key;
        /// Asked over plain HTTP by a TV (HttpRequest::lanHttp): never asked.
        bool lanHttp = false;
        /// The PIN in force (AppSettings::multiSessionPin): empty asks nothing.
        QString expected;
        /// The request's body: its "pin", when it has one.
        QJsonObject body;
        /// AuthManager::rateLimitKey of the caller's address.
        QString addressKey;
    };

    /// Where a request stands with the PIN when startHost takes it.
    enum class Checked
    {
        No,     ///< not asked yet: startHost asks
        Passed, ///< asked already, nothing typed was needed (or startHost asked)
        Typed,  ///< asked already, the right PIN typed: startHost leaves the pass
    };

    explicit StartPin(MultiSessionPin& pins);

    /// nullopt when the start goes on; otherwise the answer to give it
    /// (401 pin_required, 401 pin_invalid, 429 rate_limited; no-store).
    /// @p live: the keys of the streams that run now. @p typedRight, when
    /// given, is set to whether the right PIN was typed (a pass left).
    std::optional<HttpResponse> check(const Ask& ask, const QList<Key>& live,
                                      bool* typedRight = nullptr);

    /// The PIN typed now, with no pass looked at and none left: what the
    /// sharing board's requests ask before they hand out a way into a stream.
    /// nullopt when @p expected is empty or @p body's "pin" is the right one;
    /// otherwise the same answers as check. Its tries count in the same
    /// buckets as a start's and a join's (bucketKey of @p owner).
    std::optional<HttpResponse> askTyped(const StreamOwner& owner, const QString& expected,
                                         const QJsonObject& body, const QString& addressKey);

    /// The right PIN was typed for this start before it reached startHost
    /// (check, Checked::Typed): the pass goes to the app it streams.
    void grant(const Key& key);

    /// The periodic pass over the table: a key that runs is seen alive now;
    /// a pass not seen alive for more than kGraceMs goes.
    void sweep(const QList<Key>& live);
    /// Every pass whose key does not run now goes (a new PIN, or the PIN
    /// turned on again): the ones of running streams stay.
    void dropNotLive(const QList<Key>& live);
    /// The passes of the askers @p whose matches go (a session that ended).
    void forget(const std::function<bool(const StreamOwner&)>& whose);
    /// Every pass goes (every session ended at once).
    void forgetAll();

    int size() const;

    /// The key MultiSessionPin counts an asker's tries under, here and on the
    /// join route alike. Three spaces that never meet: a session's is
    /// "session:" and its token, this machine's and an unknown asker's are
    /// fixed words without that prefix, which no token can give.
    static QString bucketKey(const StreamOwner& owner);

    /// Whether @p ask is the same stream again, which a pass lets through:
    /// any action but Fresh, or a Fresh start whose body says
    /// "same_stream": true (a JSON true, nothing else).
    static bool asksSameStream(const Ask& ask);

    /// @p ask as a new stream, whatever its body says: a Fresh start with no
    /// "same_stream". Bringing this PC's session back from Remote Desktop is
    /// asked this way.
    static Ask asNewStream(Ask ask);

    /// The answers a start is refused with (no-store).
    static HttpResponse pinRequired();
    static HttpResponse pinInvalid(int remaining, int lockoutSeconds);
    static HttpResponse rateLimited(int seconds);

    /// For tests: the clock (ms).
    void setClockForTesting(std::function<qint64()> nowMs);

private:
    struct Pass
    {
        Key key;
        qint64 lastLiveMs = 0;
    };

    qint64 now() const;
    static bool runs(const Key& key, const QList<Key>& live);
    bool holdsPass(const Key& key, const QList<Key>& live);
    void bound();

    MultiSessionPin& m_Pins;
    QList<Pass> m_Passes;
    std::function<qint64()> m_Clock;
};
