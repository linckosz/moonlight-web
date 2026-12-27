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
#include <QString>

#include <functional>

/**
 * The tries at the stream join PIN (issue #68): the four digits typed to start
 * or join a stream, on top of being signed in, while the owner of the server
 * has it on (AppSettings::multiSessionPin).
 *
 * The PIN is the settings file's and never changes here: what this keeps is
 * who tried it, and how often. Each try is held to three buckets, all of
 * which must be open:
 *  - one for the session asking and one for the address it asks from, on the
 *    ladder the PIN login and the share PIN use (3 → 30 s, 5 → 2 min,
 *    10 → 10 min);
 *  - one for everybody: kGlobalFailures wrong tries within kGlobalWindowSecs,
 *    from whoever, shut every try until the oldest of them is that old. A PIN
 *    that does not move is not guessed at by many sessions or many addresses
 *    either.
 * A right PIN empties no bucket: they only age out, kBucketIdleSecs after
 * their last failure.
 *
 * Compared in constant time. Nothing here writes a log: callers name the
 * machine and the action, never the PIN.
 *
 * Pure Qt Core, no clock it cannot be handed, so the whole behaviour is
 * covered by tests/test_multi_session_pin.cpp.
 */
class MultiSessionPin
{
public:
    static constexpr int kGlobalFailures = 10;
    static constexpr int kGlobalWindowSecs = 600;
    static constexpr int kDigits = 4;

    /// Four ASCII digits, nothing else ("0427"): the only shape a PIN has,
    /// stored or typed.
    static bool wellFormed(const QString& pin)
    {
        if (pin.size() != kDigits) return false;
        for (const QChar& c : pin)
            if (c < QLatin1Char('0') || c > QLatin1Char('9')) return false;
        return true;
    }

    enum class Result
    {
        Ok,
        Wrong,       ///< not the PIN
        RateLimited, ///< a bucket is shut; not tried
        NoPin,       ///< none is set: nothing to type
    };

    struct Outcome
    {
        Result result = Result::Wrong; // fail closed
        /// Tries left before the next lockout of the stricter bucket.
        int remainingAttempts = 0;
        /// Seconds until the stricter bucket opens again, 0 when open.
        int lockoutSeconds = 0;
        /// This wrong try is the one that shut every try for everybody: the
        /// caller says so once in the log.
        bool shutForEveryone = false;
    };

    MultiSessionPin();

    /// Seconds until every bucket of the caller is open, 0 when they are:
    /// asked before anything else is checked, so a caller held back is told so
    /// without its proof or its PIN being looked at.
    int heldFor(const QString& sessionKey, const QString& addressKey);

    /// Try @p typed against @p expected (the settings' PIN), on behalf of
    /// @p sessionKey from @p addressKey (AuthManager::rateLimitKey: an IPv6
    /// address counts by its /64). @p typed is compared only when it is four
    /// ASCII digits (wellFormed): anything else, spaces included, is a Wrong
    /// try. A Wrong try counts in all three buckets; a RateLimited one counts
    /// nowhere, since it was never tried.
    Outcome check(const QString& expected, const QString& typed, const QString& sessionKey,
                  const QString& addressKey);

    /// The ladder alone, without the bucket for everybody: what the tries at
    /// the PIN of one stream are held to (StreamPins), counted with the ones
    /// above. Seconds until the caller's two buckets are open.
    int ladderHeldFor(const QString& sessionKey, const QString& addressKey);
    /// A wrong try there: counted in the caller's two buckets, and no other.
    Outcome countOnLadder(const QString& sessionKey, const QString& addressKey);

    /// Whether two PINs are the same, in a time that says nothing of where
    /// they differ. An empty one is nobody's equal.
    static bool samePin(const QString& a, const QString& b);

    /// Opens the bucket for everybody again, and only it: the owner drew a new
    /// PIN, so the wrong tries at the old one say nothing any more. A
    /// session's or an address's own bucket keeps its count.
    void resetEveryone();

    /// For tests: the clock (unix seconds).
    void setClockForTesting(std::function<qint64()> nowSecs);

private:
    struct Bucket
    {
        int failures = 0;
        qint64 lastFailure = 0;
        qint64 lockoutUntil = 0;
    };

    qint64 now() const;
    int lockout(const QString& bucket) const;
    int remaining(const QString& bucket) const;
    void fail(const QString& bucket);
    int globalLockout() const;
    void purge();

    QHash<QString, Bucket> m_Buckets;
    /// When each wrong try within the global window was made, oldest first.
    QList<qint64> m_Recent;
    std::function<qint64()> m_Clock;

    static constexpr int kTier1 = 3;
    static constexpr int kTier2 = 5;
    static constexpr int kTier3 = 10;
    static constexpr int kLockoutShortSecs = 30;
    static constexpr int kLockoutMediumSecs = 120;
    static constexpr int kLockoutLongSecs = 600;
    /// A bucket nobody has failed in for this long is forgotten.
    static constexpr int kBucketIdleSecs = 3600;
};
