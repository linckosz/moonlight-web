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

#include "server/MultiSessionPin.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QDateTime>

namespace {

/// The session's bucket, under a digest: the token itself is not kept here.
QString sessionBucket(const QString& sessionKey)
{
    return QStringLiteral("s:") +
           QString::fromLatin1(
               QCryptographicHash::hash(sessionKey.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString addressBucket(const QString& addressKey)
{
    return QStringLiteral("a:") + addressKey;
}

} // namespace

MultiSessionPin::MultiSessionPin()
    : m_Clock([]() { return QDateTime::currentSecsSinceEpoch(); })
{}

void MultiSessionPin::setClockForTesting(std::function<qint64()> nowSecs)
{
    m_Clock = std::move(nowSecs);
}

qint64 MultiSessionPin::now() const
{
    return m_Clock();
}

int MultiSessionPin::lockout(const QString& bucket) const
{
    const auto it = m_Buckets.constFind(bucket);
    if (it == m_Buckets.constEnd()) return 0;
    const qint64 left = it->lockoutUntil - now();
    return left > 0 ? static_cast<int>(left) : 0;
}

int MultiSessionPin::remaining(const QString& bucket) const
{
    const int failures = m_Buckets.value(bucket).failures;
    if (failures < kTier1) return kTier1 - failures;
    if (failures < kTier2) return kTier2 - failures;
    if (failures < kTier3) return kTier3 - failures;
    return 0;
}

void MultiSessionPin::fail(const QString& bucket)
{
    Bucket& b = m_Buckets[bucket];
    const qint64 t = now();
    b.failures++;
    b.lastFailure = t;
    if (b.failures >= kTier3)
        b.lockoutUntil = t + kLockoutLongSecs;
    else if (b.failures >= kTier2)
        b.lockoutUntil = t + kLockoutMediumSecs;
    else if (b.failures >= kTier1)
        b.lockoutUntil = t + kLockoutShortSecs;
}

int MultiSessionPin::globalLockout() const
{
    if (m_Recent.size() < kGlobalFailures) return 0;
    // Shut until the oldest wrong try in the window has left it.
    const qint64 left = m_Recent.first() + kGlobalWindowSecs - now();
    return left > 0 ? static_cast<int>(left) : 0;
}

void MultiSessionPin::purge()
{
    const qint64 t = now();
    for (auto it = m_Buckets.begin(); it != m_Buckets.end();) {
        if (it->lockoutUntil <= t && t - it->lastFailure > kBucketIdleSecs)
            it = m_Buckets.erase(it);
        else
            ++it;
    }
    while (!m_Recent.isEmpty() && t - m_Recent.first() >= kGlobalWindowSecs)
        m_Recent.removeFirst();
}

int MultiSessionPin::heldFor(const QString& sessionKey, const QString& addressKey)
{
    purge();
    return qMax(globalLockout(),
                qMax(lockout(sessionBucket(sessionKey)), lockout(addressBucket(addressKey))));
}

int MultiSessionPin::ladderHeldFor(const QString& sessionKey, const QString& addressKey)
{
    purge();
    return qMax(lockout(sessionBucket(sessionKey)), lockout(addressBucket(addressKey)));
}

MultiSessionPin::Outcome MultiSessionPin::countOnLadder(const QString& sessionKey,
                                                        const QString& addressKey)
{
    purge();
    const QString s = sessionBucket(sessionKey);
    const QString a = addressBucket(addressKey);
    fail(s);
    fail(a);
    Outcome out;
    out.remainingAttempts = qMin(remaining(s), remaining(a));
    out.lockoutSeconds = qMax(lockout(s), lockout(a));
    return out;
}

bool MultiSessionPin::samePin(const QString& a, const QString& b)
{
    // In a time that depends only on the longer input.
    const QByteArray ba = a.toUtf8();
    const QByteArray bb = b.toUtf8();
    const int n = qMax(ba.size(), bb.size());
    quint8 diff = ba.size() == bb.size() ? 0 : 1;
    for (int i = 0; i < n; ++i) {
        const quint8 ca = i < ba.size() ? static_cast<quint8>(ba[i]) : 0;
        const quint8 cb = i < bb.size() ? static_cast<quint8>(bb[i]) : 0;
        diff |= static_cast<quint8>(ca ^ cb);
    }
    return diff == 0 && !a.isEmpty();
}

MultiSessionPin::Outcome MultiSessionPin::check(const QString& expected, const QString& typed,
                                                const QString& sessionKey,
                                                const QString& addressKey)
{
    purge();
    Outcome out;
    if (expected.isEmpty()) {
        out.result = Result::NoPin;
        return out;
    }

    const QString s = sessionBucket(sessionKey);
    const QString a = addressBucket(addressKey);
    const int shut = qMax(globalLockout(), qMax(lockout(s), lockout(a)));
    if (shut > 0) {
        out.result = Result::RateLimited;
        out.lockoutSeconds = shut;
        return out;
    }

    // Four ASCII digits typed, or a wrong try: nothing else is ever compared,
    // so a PIN the file holds out of shape matches nothing at all.
    if (wellFormed(typed) && samePin(typed, expected)) {
        // No bucket is emptied: one device's success must not open its
        // neighbour's address, nor the window for everybody.
        out.result = Result::Ok;
        out.remainingAttempts = qMin(remaining(s), remaining(a));
        return out;
    }

    fail(s);
    fail(a);
    const bool openBefore = globalLockout() == 0;
    m_Recent.append(now());
    out.result = Result::Wrong;
    out.remainingAttempts = qMin(remaining(s), remaining(a));
    out.lockoutSeconds = qMax(globalLockout(), qMax(lockout(s), lockout(a)));
    out.shutForEveryone = openBefore && globalLockout() > 0;
    return out;
}

void MultiSessionPin::resetEveryone()
{
    m_Recent.clear();
}
