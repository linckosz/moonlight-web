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

#include "AuthManager.h"
#include "AppSettings.h"
#include "LanHttp.h"
#include "RequestGuard.h"
#include "common/Logger.h"
#include "common/PairingCrypto.h"
#include "common/Types.h"

#include <QRandomGenerator>
#include <QMessageAuthenticationCode>
#include <QCryptographicHash>
#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPasswordDigestor>
#include <QStandardPaths>
#include <QStringList>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <iterator>
#include <utility>

AuthManager::AuthManager(AppSettings* settings, QObject* parent)
    : QObject(parent)
    , m_settings(settings)
    , m_currentPin(QStringLiteral("------"))
{
    // Load or generate persistent HMAC key
    if (settings) {
        m_hmacKey = settings->hmacKey();
        if (m_hmacKey.isEmpty()) {
            m_hmacKey = generateRandomKey();
            settings->setHmacKey(m_hmacKey);
        }
    } else {
        // Fallback: generate a random key each startup (pre-5b behaviour)
        m_hmacKey = generateRandomKey();
    }
    Logger::info("[AuthManager] HMAC key initialized, no PIN set");

    // How long a remembered device stays signed in (remember_me_days, issue #60),
    // read before the sessions on disk, which are kept or dropped by it.
    if (settings) {
        m_rememberMeDays = settings->rememberMeDays();
        m_rememberTtlSecs = static_cast<qint64>(m_rememberMeDays) * 24 * 3600;
        if (m_rememberMeDays != AppSettings::kRememberMeDaysDefault)
            Logger::info(QString("[AuthManager] Remembered devices stay signed in for %1 days "
                                 "without a visit (remember_me_days)")
                             .arg(m_rememberMeDays));
    }

    // Reload sessions from disk if AppSettings is available
    loadSessions();

    // Periodically purge sessions that have been inactive past the TTL.
    m_purgeTimer = new QTimer(this);
    m_purgeTimer->setInterval(60 * 60 * 1000); // hourly
    connect(m_purgeTimer, &QTimer::timeout, this, &AuthManager::purgeExpiredSessions);
    m_purgeTimer->start();

    // The end of the next TV let in for a short while (armShortTimer). A
    // QTimer runs on the steady clock: setting the wall clock back does not
    // put the end off.
    m_shortTimer = new QTimer(this);
    m_shortTimer->setSingleShot(true);
    m_shortTimer->setTimerType(Qt::PreciseTimer);
    connect(m_shortTimer, &QTimer::timeout, this, &AuthManager::endShortTvsDue);
    armShortTimer();
}

QString AuthManager::hashToken(const QString& token)
{
    QByteArray h = QCryptographicHash::hash(token.toUtf8(), QCryptographicHash::Sha256);
    return QString::fromLatin1(
        h.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

bool AuthManager::constantTimeEquals(const QString& a, const QString& b)
{
    // Compare over the UTF-8 bytes. The running time depends only on the longer
    // input, not on where (or whether) the first mismatch occurs. Inputs of
    // different lengths never match.
    const QByteArray ba = a.toUtf8();
    const QByteArray bb = b.toUtf8();
    const int n = qMax(ba.size(), bb.size());
    quint8 diff = ba.size() == bb.size() ? 0 : 1;
    for (int i = 0; i < n; ++i) {
        const quint8 ca = i < ba.size() ? static_cast<quint8>(ba[i]) : 0;
        const quint8 cb = i < bb.size() ? static_cast<quint8>(bb[i]) : 0;
        diff |= static_cast<quint8>(ca ^ cb);
    }
    return diff == 0;
}

QByteArray AuthManager::generateRandomKey()
{
    QByteArray key(32, '\0');
    for (int i = 0; i < 32; ++i)
        key[i] = static_cast<char>(QRandomGenerator::securelySeeded().bounded(256));
    return key;
}

QString AuthManager::generatePinInternal()
{
    // 6-digit PIN in range [100000, 999999]
    quint64 value = QRandomGenerator::securelySeeded().bounded(100000ULL, 1000000ULL);
    return QString::number(value);
}

QByteArray AuthManager::generateHmac(const QString& data) const
{
    return QMessageAuthenticationCode::hash(data.toUtf8(), m_hmacKey, QCryptographicHash::Sha256);
}

void AuthManager::saveSessions()
{
    if (!m_settings) return;

    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    QString path = dir + QStringLiteral("/sessions.json");

    QJsonArray arr;
    for (const auto& s : m_sessions) {
        // Sessions the visitor asked not to remember never touch the disk, so a
        // restart ends them too — that is half of what "do not remember me" buys.
        if (s.ephemeral) continue;
        arr.append(s.toJson());
    }

    QJsonObject root;
    root["sessions"] = arr;

    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
        file.close();
    } else {
        Logger::warning("[AuthManager] Failed to write sessions file: " + path);
    }
}

void AuthManager::loadSessions()
{
    if (!m_settings) return;

    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QString path = dir + QStringLiteral("/sessions.json");

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return; // No sessions file yet

    QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    file.close();

    if (!doc.isObject()) return;

    QJsonObject root = doc.object();
    QJsonArray arr = root["sessions"].toArray();

    int loaded = 0;
    int skipped = 0;
    m_sessions.clear();
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    // With the door closed — remote admin off, or no password ever set — there
    // is nothing a session could have come through, so a persisted admin flag is
    // stale (or hand-edited). Drop it on the way in.
    const bool keepAdminFlags = remoteAdminEnabled() && adminPasswordSet();

    for (const auto& val : arr) {
        QJsonObject obj = val.toObject();
        SessionInfo info;
        info.token = obj["token"].toString();
        info.ip = obj["ip"].toString();
        info.machineName = obj["machine_name"].toString();
        info.city = obj["city"].toString();
        info.country = obj["country"].toString();
        info.createdAt = static_cast<qint64>(obj["created_at"].toDouble());
        info.lastSeen = obj.contains("last_seen") ? static_cast<qint64>(obj["last_seen"].toDouble())
                                                  : info.createdAt;
        info.isHost = obj["is_host"].toBool(false);
        info.viaTunnel = obj["via_tunnel"].toBool(false);
        info.isAdmin = keepAdminFlags && obj["is_admin"].toBool(false);
        info.approvedBy = obj["approved_by"].toString();
        // What the file says it came from, if it says: a session kept before
        // the origin was recorded reads Unknown, and stays so (never guessed).
        info.origin = sessionOriginFromName(obj["origin"].toString());
        // A TV on plain HTTP: bound to an address it must still be able to
        // claim, and never anything more than a TV whatever the file says.
        info.lanHttp = obj["lan_http"].toBool(false);
        if (info.lanHttp) {
            info.boundIp = LanHttp::normalizePeer(obj["bound_ip"].toString());
            info.isHost = false;
            info.isAdmin = false;
            info.viaTunnel = false;
            info.origin = SessionOrigin::Tv;
            if (info.boundIp.isEmpty() || !LanHttp::isPrivateIpv4(info.boundIp)) {
                skipped++;
                continue;
            }
            // Let in for a short while: never past its end, never past 12 hours
            // from now whatever the file says, and gone if the clock went back
            // before the moment it was let in (only the wall clock survives a
            // restart; within one run, the steady one cuts it, armShortTimer).
            info.approverBound = obj["approver_bound"].toBool(false);
            if (info.approverBound) {
                info.endsAt = static_cast<qint64>(obj["ends_at"].toDouble());
                if (now < info.createdAt || info.endsAt <= now || info.approvedBy.isEmpty()) {
                    skipped++;
                    continue;
                }
                info.endsAt = std::min(info.endsAt, now + SHORT_TV_MAX_SECS);
            }
        } else if (info.origin == SessionOrigin::Tv) {
            info.origin = SessionOrigin::Unknown; // only a TV is one
        }

        // MW-BIND-v1 pairing key. A stored key that no longer parses is dropped
        // rather than kept: the session survives, and the browser simply
        // re-registers on its next visit.
        const QString storedKey = obj["pairing_key"].toString();
        if (!storedKey.isEmpty()) {
            const QByteArray spki = QByteArray::fromBase64(storedKey.toUtf8());
            if (PairingCrypto::isValidP256Spki(spki)) info.pairingKey = spki;
        }

        // Drop sessions that are already expired by inactivity, by the lifetime
        // in force now: shortening remember_me_days ends the older ones here.
        if (expired(info, now)) {
            skipped++;
            continue;
        }

        m_sessions[info.token] = info;
        loaded++;
    }

    // A TV let in for a short while goes with the session that let it in: one
    // not loaded (ended meanwhile) takes it along. Such a TV approves no one,
    // so one pass is enough.
    QStringList orphans;
    for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it) {
        if (it->approverBound && !m_sessions.contains(it->approvedBy)) orphans.append(it.key());
    }
    for (const QString& id : std::as_const(orphans)) {
        m_sessions.remove(id);
        loaded--;
        skipped++;
    }

    Logger::info(
        QString("[AuthManager] Loaded %1 sessions (%2 expired, dropped)").arg(loaded).arg(skipped));
    keepDevicesOfEndedApprovers();
    m_shortDeadlines.clear();
    for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it) {
        if (it->approverBound)
            m_shortDeadlines.insert(it.key(), QDeadlineTimer((it->endsAt - now) * 1000));
    }
    armShortTimer();
}

int AuthManager::keepDevicesOfEndedApprovers(const QSet<QString>& ending)
{
    // A device let in by a session that ran out of time stays: it is the
    // administrator's to revoke from now on, like a device paired with the PIN.
    // Only a revocation (destroySession) takes the devices along. A session in
    // @p ending is about to go and counts as gone already; one that goes
    // itself is not counted as kept. A TV let in for a short while is never
    // kept this way: it goes with its approver (approverBound), and the caller
    // ends it.
    int kept = 0;
    for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
        if (it->approvedBy.isEmpty() || it->approverBound) continue;
        if (m_sessions.contains(it->approvedBy) && !ending.contains(it->approvedBy)) continue;
        it->approvedBy.clear();
        if (!ending.contains(it.key())) kept++;
    }
    if (kept > 0)
        Logger::info(
            QString("[Auth] %1 device(s) kept after the session that let them in ended").arg(kept));
    return kept;
}

QString AuthManager::generatePin()
{
    m_currentPin = generatePinInternal();
    m_pinConsumed = false; // fresh PIN, never used
    Logger::info("[Auth] New PIN generated");
    emit pinChanged(m_currentPin);
    return m_currentPin;
}

void AuthManager::regeneratePin()
{
    destroyAllSessions();
    m_rateLimits.clear();
    generatePin();
    Logger::info("[Auth] PIN regenerated, all sessions invalidated");
}

void AuthManager::autoRegeneratePin()
{
    // Generate a new PIN immediately after a successful validation.
    // Does NOT invalidate existing sessions — they remain active.
    m_currentPin = generatePinInternal();
    m_pinConsumed = true; // mark as consumed — admin must generate fresh PIN
    Logger::info("[Auth] PIN auto-regenerated after successful validation");
    emit pinChanged(m_currentPin);
}

void AuthManager::clearPin()
{
    m_currentPin = QStringLiteral("------");
    m_pinConsumed = false;
    Logger::info("[Auth] PIN cleared");
    emit pinChanged(m_currentPin);
}

bool AuthManager::hasValidPin() const
{
    // A PIN let one device in: the next one is made at once but shown to
    // nobody, and opens nothing until the administrator asks for a PIN again.
    return !m_pinConsumed && m_currentPin != QStringLiteral("------") && !m_currentPin.isEmpty();
}

// ── Certificate Authentication ────────────────────────────────────────────────

QString AuthManager::generateCertificateToken()
{
    // Generate 64 random bytes → Base64 = 88 characters (no trailing =)
    QByteArray bytes(64, '\0');
    for (int i = 0; i < 64; ++i)
        bytes[i] = static_cast<char>(QRandomGenerator::securelySeeded().bounded(256));

    QString token = QString::fromLatin1(bytes.toBase64(QByteArray::OmitTrailingEquals));

    // Persist via AppSettings
    if (m_settings) m_settings->setCertificateToken(token);

    Logger::info("[Auth] Certificate token generated (64 bytes)");
    return token;
}

QString AuthManager::certificateToken() const
{
    if (!m_settings) return {};
    return m_settings->certificateToken();
}

bool AuthManager::validateCertificate(const QString& uploadedContent) const
{
    QString stored = certificateToken();
    if (stored.isEmpty()) return false;

    // Trim whitespace from both sides before comparing (constant-time).
    return constantTimeEquals(uploadedContent.trimmed(), stored);
}

bool AuthManager::certAuthEnabled() const
{
    return m_settings && m_settings->certAuthEnabled();
}

void AuthManager::setCertAuthEnabled(bool enabled)
{
    if (m_settings) m_settings->setCertAuthEnabled(enabled);
    Logger::info(
        QString("[Auth] Certificate authentication %1").arg(enabled ? "enabled" : "disabled"));
}

QString AuthManager::cleanClientAddress(const QString& ip)
{
    // Strip IPv4-mapped IPv6 prefix (e.g., "::ffff:192.168.1.5")
    if (ip.startsWith(QStringLiteral("::ffff:"))) {
        return ip.mid(7);
    }
    return ip;
}

QString AuthManager::isPrivateIP(const QString& ip)
{
    QString clean = cleanClientAddress(ip);
    QHostAddress addr(clean);
    if (addr.isLoopback()) return QStringLiteral("Local");

    // Manual RFC 1918 check — QHostAddress has no isPrivate() in Qt 6
    QStringList parts = clean.split('.');
    if (parts.size() == 4) {
        bool ok;
        int a = parts[0].toInt(&ok);
        if (!ok) return QStringLiteral("Remote");
        int b = parts[1].toInt(&ok);
        if (!ok) return QStringLiteral("Remote");
        if (a == 10) return QStringLiteral("Local");
        if (a == 172 && b >= 16 && b <= 31) return QStringLiteral("Local");
        if (a == 192 && b == 168) return QStringLiteral("Local");
    }
    return QStringLiteral("Remote");
}

bool AuthManager::isLanAddress(const QString& ip)
{
    const QHostAddress addr(cleanClientAddress(ip));
    if (addr.isNull()) return false;
    if (addr.isLoopback()) return true;
    // 169.254/16 and fe80::/10 — an address that no router forwards.
    if (addr.isLinkLocal()) return true;

    if (addr.protocol() == QAbstractSocket::IPv4Protocol) {
        const quint32 v4 = addr.toIPv4Address();
        if ((v4 & 0xFF000000) == 0x0A000000) return true; // 10.0.0.0/8
        if ((v4 & 0xFFF00000) == 0xAC100000) return true; // 172.16.0.0/12
        if ((v4 & 0xFFFF0000) == 0xC0A80000) return true; // 192.168.0.0/16
        return false;
    }
    if (addr.protocol() == QAbstractSocket::IPv6Protocol) {
        // Unique local addresses (fc00::/7): the IPv6 answer to RFC 1918, and
        // what a v6-only LAN hands out.
        const Q_IPV6ADDR raw = addr.toIPv6Address();
        if ((raw[0] & 0xFE) == 0xFC) return true;
    }
    return false;
}

bool AuthManager::canUnlockAdmin(const QString& ip, bool hostTrusted, bool viaTunnel, bool internet)
{
    if (!isLanAddress(ip)) {
        // Outside the LAN the password buys nothing unless the owner opened
        // that door, and then only on the rendezvous tunnel, from a peer ICE
        // gave an address to — a label ("peer-4f2a") parses as nothing.
        return internet && viaTunnel && !QHostAddress(cleanClientAddress(ip)).isNull();
    }

    // On the tunnel, that address is ICE's own conclusion and is the whole
    // proof — see the header for why the Host header cannot stand in for it
    // there, and why it does not have to.
    return viaTunnel || hostTrusted;
}

QString AuthManager::rateLimitKey(const QString& ip)
{
    QString clean = cleanClientAddress(ip);
    QHostAddress addr(clean);
    if (addr.protocol() == QAbstractSocket::IPv6Protocol) {
        // Collapse to the /64 prefix: keep the first 8 bytes, zero the rest.
        Q_IPV6ADDR raw = addr.toIPv6Address();
        for (int i = 8; i < 16; ++i)
            raw[i] = 0;
        return QHostAddress(raw).toString() + QStringLiteral("/64");
    }
    return clean;
}

QString AuthManager::attemptAddress(const QString& peer, const QMap<QString, QString>& headers)
{
    const QString clean = cleanClientAddress(peer);
    if (!QHostAddress(clean).isLoopback()) return clean;

    // One candidate as a proxy writes it: maybe quoted, maybe with a port, an
    // IPv6 address in brackets when it has one ("[2001:db8::1]:4711").
    const auto parse = [](QString v) -> QString {
        v = v.trimmed();
        if (v.startsWith(QLatin1Char('"')) && v.endsWith(QLatin1Char('"')) && v.size() >= 2)
            v = v.mid(1, v.size() - 2);
        if (v.startsWith(QLatin1Char('['))) {
            const int end = v.indexOf(QLatin1Char(']'));
            v = end > 0 ? v.mid(1, end - 1) : QString();
        } else if (v.count(QLatin1Char(':')) == 1) {
            v = v.left(v.indexOf(QLatin1Char(':'))); // IPv4 with a port
        }
        const QHostAddress addr(v);
        return addr.isNull() ? QString() : cleanClientAddress(addr.toString());
    };

    const QString cf = parse(headers.value(QStringLiteral("cf-connecting-ip")));
    if (!cf.isEmpty()) return cf;
    const QStringList xff = headers.value(QStringLiteral("x-forwarded-for"))
                                .split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (!xff.isEmpty()) {
        const QString last = parse(xff.last());
        if (!last.isEmpty()) return last;
    }
    const QStringList fwd =
        headers.value(QStringLiteral("forwarded")).split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (!fwd.isEmpty()) {
        for (const QString& pair : fwd.last().split(QLatin1Char(';'))) {
            const QString p = pair.trimmed();
            if (!p.startsWith(QStringLiteral("for="), Qt::CaseInsensitive)) continue;
            const QString addr = parse(p.mid(4));
            if (!addr.isEmpty()) return addr;
        }
    }
    return clean;
}

qint64 AuthManager::rateNow() const
{
    return m_rateClock ? m_rateClock() : QDateTime::currentSecsSinceEpoch();
}

bool AuthManager::fromThisLan(const HttpRequest& req)
{
    if (req.viaTunnel) return isLanAddress(req.clientAddress);
    if (!req.hostTrusted) return false;
    if (!isLanAddress(attemptAddress(req.clientAddress, req.headers))) return false;
    const bool loopback = QHostAddress(cleanClientAddress(req.clientAddress)).isLoopback();
    return !loopback || RequestGuard::isLocalHostName(req.headers.value(QStringLiteral("host")));
}

bool AuthManager::mayKnowMachineName(const HttpRequest& req, bool signedIn)
{
    return signedIn || req.isHostMachine || fromThisLan(req);
}

void AuthManager::cleanupExpired()
{
    // One failure forgiven per 10 minutes without a new one, by the clock: how
    // often this runs, and for whom, changes nothing.
    const qint64 now = rateNow();
    QMutableHashIterator<QString, RateLimitEntry> it(m_rateLimits);
    while (it.hasNext()) {
        it.next();
        RateLimitEntry& e = it.value();

        // If currently locked out, skip
        if (e.lockoutUntilEpoch > now) continue;

        const qint64 steps = (now - e.decayFromEpoch) / RATE_DECAY_SECS;
        if (steps > 0) {
            e.failures = static_cast<int>(qMax<qint64>(0, e.failures - steps));
            e.decayFromEpoch += steps * RATE_DECAY_SECS;
        }

        // Remove entries with no failures
        if (e.failures <= 0) it.remove();
    }
}

int AuthManager::bucketLockout(const QString& bucket) const
{
    auto it = m_rateLimits.find(bucket);
    if (it == m_rateLimits.end()) return 0;
    const qint64 now = rateNow();
    if (it->lockoutUntilEpoch > now) return static_cast<int>(it->lockoutUntilEpoch - now);
    return 0;
}

int AuthManager::bucketRemainingAttempts(const QString& bucket) const
{
    auto it = m_rateLimits.find(bucket);
    if (it == m_rateLimits.end()) return 3;

    const RateLimitEntry& e = it.value();
    if (e.failures < 3)
        return 3 - e.failures;
    else if (e.failures < 5)
        return 5 - e.failures;
    else if (e.failures < 10)
        return 10 - e.failures;
    return 0;
}

AuthManager::ValidateResult AuthManager::recordAttempt(const QString& bucket, bool matched,
                                                       const QString& ip, const QString& what)
{
    auto& entry = m_rateLimits[bucket]; // Creates entry if not exists
    const qint64 now = rateNow();

    if (matched) {
        // Success: reset all counters
        entry.failures = 0;
        entry.lockoutUntilEpoch = 0;
        Logger::info(QString("[Auth] %1 validated successfully for %2").arg(what, ip));
        return {Valid, 3, 0};
    }

    entry.failures++;
    entry.decayFromEpoch = now;

    // Apply lockout based on failure count
    if (entry.failures >= 10) {
        entry.lockoutUntilEpoch = now + (LOCKOUT_LONG_MS / 1000);
        Logger::warning(QString("[Auth] %1 failed %2 10+ times -- lockout 10min").arg(ip, what));
    } else if (entry.failures >= 5) {
        entry.lockoutUntilEpoch = now + (LOCKOUT_MEDIUM_MS / 1000);
        Logger::warning(QString("[Auth] %1 failed %2 5+ times -- lockout 2min").arg(ip, what));
    } else if (entry.failures >= 3) {
        entry.lockoutUntilEpoch = now + (LOCKOUT_SHORT_MS / 1000);
        Logger::warning(QString("[Auth] %1 failed %2 3+ times -- lockout 30s").arg(ip, what));
    }

    Logger::info(
        QString("[Auth] Invalid %1 from %2 (failure #%3)").arg(what, ip).arg(entry.failures));

    return {InvalidPin, bucketRemainingAttempts(bucket), bucketLockout(bucket)};
}

AuthManager::ValidateResult AuthManager::validatePin(const QString& ip, const QString& pin)
{
    cleanupExpired();

    const QString bucket = rateLimitKey(ip);
    if (const int locked = bucketLockout(bucket); locked > 0) {
        Logger::info(QString("[Auth] Rate limited for %1: %2s remaining").arg(ip).arg(locked));
        return {RateLimited, 0, locked};
    }

    // Compare PIN (constant-time). Reject when no valid PIN has been generated,
    // otherwise a client submitting the "--------" sentinel would authenticate.
    const bool matched = hasValidPin() && constantTimeEquals(pin, m_currentPin);
    return recordAttempt(bucket, matched, ip, QStringLiteral("PIN"));
}

AuthManager::ValidateResult AuthManager::beginPinProof(const QString& ip)
{
    cleanupExpired();

    const QString bucket = rateLimitKey(ip);
    if (const int locked = bucketLockout(bucket); locked > 0) {
        Logger::info(QString("[Auth] Rate limited for %1: %2s remaining").arg(ip).arg(locked));
        return {RateLimited, 0, locked};
    }

    // Counted now, as a PIN that has not matched yet: a run never finished stays
    // a failure, and what its first round could reveal costs what a guess costs.
    const ValidateResult counted =
        recordAttempt(bucket, false, ip, QStringLiteral("PIN until proved"));
    return {Valid, counted.remainingAttempts, counted.lockoutSeconds};
}

AuthManager::ValidateResult AuthManager::finishPinProof(const QString& ip,
                                                        const QString& pinAtStart, bool confirmed)
{
    const QString bucket = rateLimitKey(ip);
    // The same sentinel rule as a typed PIN, and the PIN of the run must still be
    // the one shown: a run begun before the PIN was spent proves nothing now.
    const bool matched = confirmed && hasValidPin() && constantTimeEquals(pinAtStart, m_currentPin);
    if (matched) return recordAttempt(bucket, true, ip, QStringLiteral("PIN proof"));
    // Counted when the run began: not a second time.
    return {InvalidPin, bucketRemainingAttempts(bucket), bucketLockout(bucket)};
}

// ── Remote admin password ─────────────────────────────────────────────────────

QString AuthManager::encodePassword(const QString& password)
{
    QByteArray salt(PBKDF2_SALT_BYTES, '\0');
    for (int i = 0; i < salt.size(); ++i)
        salt[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));

    const QByteArray key = QPasswordDigestor::deriveKeyPbkdf2(
        QCryptographicHash::Sha256, password.toUtf8(), salt, PBKDF2_ITERATIONS, PBKDF2_KEY_BYTES);

    return QStringLiteral("pbkdf2-sha256$%1$%2$%3")
        .arg(PBKDF2_ITERATIONS)
        .arg(QString::fromLatin1(salt.toBase64()), QString::fromLatin1(key.toBase64()));
}

bool AuthManager::passwordMatches(const QString& digest, const QString& password)
{
    // "pbkdf2-sha256$<iterations>$<b64 salt>$<b64 key>"
    const QStringList parts = digest.split(QLatin1Char('$'));
    if (parts.size() != 4 || parts[0] != QLatin1String("pbkdf2-sha256")) return false;

    bool ok = false;
    const int iterations = parts[1].toInt(&ok);
    if (!ok || iterations <= 0) return false;

    const QByteArray salt = QByteArray::fromBase64(parts[2].toLatin1());
    const QByteArray expected = QByteArray::fromBase64(parts[3].toLatin1());
    if (salt.isEmpty() || expected.isEmpty()) return false;

    const QByteArray actual = QPasswordDigestor::deriveKeyPbkdf2(
        QCryptographicHash::Sha256, password.toUtf8(), salt, iterations, expected.size());

    // Compare the Base64 forms so the shared constant-time helper applies.
    return constantTimeEquals(QString::fromLatin1(actual.toBase64()), parts[3]);
}

bool AuthManager::remoteAdminEnabled() const
{
    return m_settings && m_settings->remoteAdminEnabled();
}

bool AuthManager::adminPasswordSet() const
{
    return m_settings && !m_settings->adminPasswordDigest().isEmpty();
}

bool AuthManager::setAdminPassword(const QString& password)
{
    if (!m_settings) return false;
    if (password.size() < MIN_ADMIN_PASSWORD_LEN) return false;

    m_settings->setAdminPasswordDigest(encodePassword(password));
    // A password change is also a revocation: machines that unlocked with the
    // old one must present the new one.
    demoteAdminSessions();
    Logger::info("[Auth] Remote admin password set");
    return true;
}

void AuthManager::clearAdminPassword()
{
    if (!m_settings) return;
    m_settings->setAdminPasswordDigest(QString());
    demoteAdminSessions();
    Logger::info("[Auth] Remote admin password removed");
}

void AuthManager::setRemoteAdminEnabled(bool enabled)
{
    if (!m_settings) return;
    m_settings->setRemoteAdminEnabled(enabled);
    // The door is gone; nobody keeps the access it used to grant.
    if (!enabled) demoteAdminSessions();
    Logger::info(QString("[Auth] Remote administration %1").arg(enabled ? "enabled" : "disabled"));
}

bool AuthManager::remoteAdminInternet() const
{
    return m_settings && m_settings->remoteAdminInternet();
}

void AuthManager::setRemoteAdminInternet(bool enabled)
{
    if (!m_settings) return;
    m_settings->setRemoteAdminInternet(enabled);
    // Which sessions the internet unlocked is not recorded, and one unlocked
    // on the LAN is honoured wherever it goes next: closing the internet side
    // takes back every unlock, like a password change does.
    if (!enabled) demoteAdminSessions();
    Logger::info(QString("[Auth] Remote administration from the internet %1")
                     .arg(enabled ? "enabled" : "disabled"));
}

namespace {
// One bucket for every attempt from outside the LAN. On the internet an
// address costs nothing to change, so the per-address counter alone would let
// a caller with many of them guess on; this one does not care where the next
// attempt comes from. It never touches the LAN's attempts.
const QString kInternetAdminBucket = QStringLiteral("admin|internet");
} // namespace

AuthManager::ValidateResult AuthManager::validateAdminPassword(const QString& ip,
                                                               const QString& password)
{
    cleanupExpired();

    // Own counter, so failed unlock attempts never lock a user out of PIN login.
    const QString bucket = QStringLiteral("admin|") + rateLimitKey(ip);
    const bool internet = !isLanAddress(ip);
    int locked = bucketLockout(bucket);
    if (internet) locked = qMax(locked, bucketLockout(kInternetAdminBucket));
    if (locked > 0) {
        Logger::info(
            QString("[Auth] Admin unlock rate limited for %1: %2s remaining").arg(ip).arg(locked));
        return {RateLimited, 0, locked};
    }

    // Remote admin off, or no password ever set → nothing can match, but the
    // attempt is still counted: probing for it is exactly what an attacker would
    // do first, and the rate limit is what makes that expensive.
    bool matched = false;
    if (remoteAdminEnabled()) {
        const QString digest = m_settings->adminPasswordDigest();
        matched = !digest.isEmpty() && passwordMatches(digest, password);
    }
    ValidateResult result = recordAttempt(bucket, matched, ip, QStringLiteral("admin password"));
    if (internet) {
        // The stricter of the two counters is the caller's answer.
        const ValidateResult shared = recordAttempt(kInternetAdminBucket, matched, ip,
                                                    QStringLiteral("admin password (internet)"));
        result.remainingAttempts = qMin(result.remainingAttempts, shared.remainingAttempts);
        result.lockoutSeconds = qMax(result.lockoutSeconds, shared.lockoutSeconds);
    }
    return result;
}

QString AuthManager::createSession(SessionOrigin origin, const QString& ip,
                                   const QString& machineName, bool isHost, bool ephemeral,
                                   bool viaTunnel)
{
    // Clean IPv4-mapped IPv6 addresses before storing
    QString cleanIp = cleanClientAddress(ip);
    const QString token = newToken(cleanIp);

    // Persist only the hash of the token (opaque id). The raw token lives solely
    // in the client cookie, so a leaked sessions.json cannot be replayed.
    const QString id = hashToken(token);

    SessionInfo info;
    info.token = id;
    info.ip = cleanIp;
    info.machineName = machineName.isEmpty() ? QStringLiteral("Unknown") : machineName;
    info.createdAt = QDateTime::currentSecsSinceEpoch();
    info.lastSeen = info.createdAt;
    info.isHost = isHost;
    info.ephemeral = ephemeral;
    info.viaTunnel = viaTunnel;
    // Never a TV's: those are made by createLanHttpSession alone.
    info.origin = origin == SessionOrigin::Tv ? SessionOrigin::Unknown : origin;

    m_sessions[id] = info;
    if (!ephemeral) saveSessions();
    emit sessionCreated(ip, machineName);
    emit sessionsChanged();
    Logger::info(QString("[Auth] %1 session created for %2 (machine='%3', total: %4)")
                     .arg(ephemeral ? QStringLiteral("Temporary") : QStringLiteral("Persistent"))
                     .arg(ip, machineName)
                     .arg(m_sessions.size()));
    return token; // raw token for the cookie
}

QString AuthManager::newToken(const QString& cleanIp)
{
    // Generate unique token: HMAC(ip | counter | timestamp | UUID)
    qint64 now = QDateTime::currentMSecsSinceEpoch();
    quint64 counter = static_cast<quint64>(QRandomGenerator::securelySeeded().bounded(1000000ULL));
    QString uuid = QUuid::createUuid().toString(QUuid::Id128);
    QString data = QString("%1|%2|%3|%4").arg(cleanIp).arg(counter).arg(now).arg(uuid);
    QByteArray hmac = generateHmac(data);
    return QString::fromLatin1(hmac.toBase64(QByteArray::OmitTrailingEquals));
}

bool AuthManager::validateSession(const QString& token) const
{
    if (token.isEmpty()) return false;
    auto it = m_sessions.find(hashToken(token));
    if (it == m_sessions.end()) return false;
    // A TV's token is never an HTTPS session: whoever read it off the network
    // must not be able to send it as mw_session and be the owner.
    if (it->lanHttp) return false;
    // Sliding expiration: reject (but do not mutate, this is const) sessions
    // inactive past the TTL — the periodic purge removes them.
    return !expired(*it, QDateTime::currentSecsSinceEpoch());
}

QString AuthManager::createLanHttpSession(const QString& peer, const QString& machineName,
                                          const QString& approverId)
{
    const QString bound = LanHttp::normalizePeer(peer);
    if (bound.isEmpty() || !LanHttp::isPrivateIpv4(bound)) return {};
    QList<EndedSession> replaced;
    const QString token = insertLanHttpSession(bound, machineName, approverId, 0, replaced);
    // The address and the dates; never the name (the tray says who) nor the
    // token.
    const QString due =
        QDateTime::fromSecsSinceEpoch(QDateTime::currentSecsSinceEpoch() + m_rememberTtlSecs)
            .toString(QStringLiteral("yyyy-MM-dd"));
    Logger::info(QString("[LanHttp] %1 approved for plain HTTP: %2 days sliding, re-approval due "
                         "by %3")
                     .arg(bound)
                     .arg(LAN_HTTP_SESSION_TTL_SECS / (24 * 3600))
                     .arg(due));
    return token;
}

QString AuthManager::createShortLanHttpSession(const QString& peer, const QString& machineName,
                                               const QString& approverId)
{
    // Turned off between the device's answer and the TV's poll: no such TV,
    // not even until its next request (S6).
    if (!shortApprovalAllowed()) return {};
    const QString bound = LanHttp::normalizePeer(peer);
    if (bound.isEmpty() || !LanHttp::isPrivateIpv4(bound)) return {};
    const auto approver = m_sessions.constFind(approverId);
    if (approver == m_sessions.cend() || approver->lanHttp) return {};
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 endsAt = shortApprovalEndsAt(approverId);
    if (endsAt <= now) return {}; // nothing left to give: no session, no cookie (R8)
    const QString approverIp = approver->ip;
    const QString approverName = approver->machineName;

    QList<EndedSession> replaced;
    const QString token = insertLanHttpSession(bound, machineName, approverId, endsAt, replaced);

    // What the tray tells the owner (S7, Q3: for information): the TV's
    // address, the device's name, the end. The log keeps addresses only.
    m_shortNotices.append({++m_shortNoticeSeq, now, bound, approverName, endsAt});
    while (m_shortNotices.size() > MAX_SHORT_NOTICES)
        m_shortNotices.removeFirst();
    Logger::info(QString("[LanHttp] %1 let in for %2 h by a paired device at %3, until %4")
                     .arg(bound)
                     .arg(QString::number((endsAt - now) / 3600.0, 'f', 1))
                     .arg(approverIp)
                     .arg(QDateTime::fromSecsSinceEpoch(endsAt).toString(QStringLiteral("HH:mm"))));
    return token;
}

QString AuthManager::insertLanHttpSession(const QString& bound, const QString& machineName,
                                          const QString& approverId, qint64 endsAt,
                                          QList<EndedSession>& replaced)
{
    // One short approval per device and per address (G): a newer one, or an
    // approval by the administrator at that address, replaces it.
    QStringList older;
    for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it) {
        if (!it->approverBound) continue;
        if (it->boundIp == bound || (endsAt > 0 && it->approvedBy == approverId))
            older.append(it.key());
    }
    for (const QString& id : std::as_const(older)) {
        const qsizetype first = replaced.size();
        const bool sameAddress = m_sessions.value(id).boundIp == bound;
        takeSession(id, replaced);
        // The TV at this address, let in again: not the TVs taken along.
        for (qsizetype i = first; i < replaced.size(); ++i)
            if (replaced[i].id == id) replaced[i].sameTvAgain = sameAddress;
    }

    const QString token = newToken(bound);
    const QString id = hashToken(token);
    SessionInfo info;
    info.token = id;
    info.ip = bound;
    info.boundIp = bound;
    info.lanHttp = true;
    info.origin = SessionOrigin::Tv;
    info.machineName = machineName.isEmpty() ? QStringLiteral("Unknown") : machineName;
    info.createdAt = QDateTime::currentSecsSinceEpoch();
    info.lastSeen = info.createdAt;
    info.approvedBy = approverId;
    if (endsAt > 0) {
        info.approverBound = true;
        info.endsAt = endsAt;
        m_shortDeadlines.insert(id, QDeadlineTimer((endsAt - info.createdAt) * 1000));
    }
    m_sessions[id] = info;

    // On disk, the old ones gone and the new one in, before either is told.
    saveSessions();
    announceEnded(replaced, EndReason::Replaced);
    armShortTimer();
    emit sessionCreated(bound, info.machineName);
    emit sessionsChanged();
    return token;
}

bool AuthManager::validateLanHttpSession(const QString& token, const QString& peer) const
{
    return !lanHttpSessionId(token, peer).isEmpty();
}

QString AuthManager::lanHttpSessionId(const QString& token, const QString& peer) const
{
    if (token.isEmpty()) return {};
    const QString bound = LanHttp::normalizePeer(peer);
    if (bound.isEmpty()) return {};
    const QString id = hashToken(token);
    return liveLanHttpAddress(id) == bound ? id : QString();
}

QString AuthManager::liveLanHttpAddress(const QString& id) const
{
    if (id.isEmpty()) return {};
    auto it = m_sessions.constFind(id);
    if (it == m_sessions.cend() || !it->lanHttp) return {};
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (expired(*it, now)) return {};
    // Let in for a short while: over at its end by either clock, and gone
    // with its approver, whatever has not yet taken it out of the map (S5).
    if (it->approverBound && (shortTimeUp(id, now) || !m_sessions.contains(it->approvedBy)))
        return {};
    return it->boundIp;
}

QString AuthManager::lanHttpBoundIp(const QString& token) const
{
    if (token.isEmpty()) return {};
    auto it = m_sessions.constFind(hashToken(token));
    if (it == m_sessions.cend() || !it->lanHttp) return {};
    return it->boundIp;
}

void AuthManager::touchLanHttpSession(const QString& token, const QString& peer)
{
    const QString id = lanHttpSessionId(token, peer);
    if (id.isEmpty()) return;
    auto it = m_sessions.find(id);
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 prev = it->lastSeen;
    it->lastSeen = now;
    if (now - prev >= 3600) saveSessions();
}

qint64 AuthManager::lanHttpCookieMaxAge(const QString& token) const
{
    if (token.isEmpty()) return 0;
    auto it = m_sessions.constFind(hashToken(token));
    if (it == m_sessions.cend() || !it->lanHttp) return 0;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    // Never negative (R8); a TV let in for a short while, until its end only.
    if (it->approverBound) return std::max<qint64>(0, it->endsAt - now);
    const qint64 untilApprovalEnds = it->createdAt + m_rememberTtlSecs - now;
    return std::max<qint64>(0, std::min(LAN_HTTP_SESSION_TTL_SECS, untilApprovalEnds));
}

// ── A TV let in for a short while (issue #42, TVNONADM) ─────────────────────

namespace {

/// The ways a person of the house signs in, the only ones that may let a TV
/// in for a short while (security review, 20/11): this machine's PIN, typed
/// or proven, and a phone's QR code approved by the house. A list of what is
/// allowed, so that a way added later is not, until it is named here.
constexpr SessionOrigin kShortApproverOrigins[] = {SessionOrigin::Pin, SessionOrigin::PinProof,
                                                   SessionOrigin::Qr};

} // namespace

bool AuthManager::shortApprovalAllowed() const
{
    return m_settings && m_settings->lanHttpShortApproval();
}

int AuthManager::shortApprovalHours() const
{
    const int hours =
        m_settings ? m_settings->lanHttpShortHours() : AppSettings::kLanHttpShortHoursDefault;
    return std::clamp(hours, 1, SHORT_TV_MAX_HOURS);
}

AuthManager::ShortApproval AuthManager::shortApprovalState(const QString& token) const
{
    if (!shortApprovalAllowed() || !validateSession(token)) return ShortApproval::Refused;
    const QString id = hashToken(token);
    const SessionInfo& s = *m_sessions.constFind(id);
    if (s.ephemeral || s.isHost || s.isAdmin || s.lanHttp || s.pairingKey.isEmpty())
        return ShortApproval::Refused;
    const auto held = m_shortApproverFailures.constFind(id);
    if (held != m_shortApproverFailures.cend() && held->heldUntil > rateNow())
        return ShortApproval::Refused;
    if (std::find(std::begin(kShortApproverOrigins), std::end(kShortApproverOrigins), s.origin) !=
        std::end(kShortApproverOrigins))
        return ShortApproval::Allowed;
    // Every condition but its origin holds, and its origin is not known: a
    // device paired before v0.5.0, which did not keep how a session was made.
    // Only that exact case is told to pair again (TVNAO1 A); a known origin
    // outside the list (a certificate, the home screen, the host key) is not.
    return s.origin == SessionOrigin::Unknown ? ShortApproval::ReappairNeeded
                                              : ShortApproval::Refused;
}

QString AuthManager::shortApprovalRefusal(const QString& token) const
{
    if (!validateSession(token)) return {};
    if (shortApprovalState(token) != ShortApproval::Refused) return {};
    if (!shortApprovalAllowed()) return QStringLiteral("setting_off");
    const QString id = hashToken(token);
    const SessionInfo& s = *m_sessions.constFind(id);
    if (s.ephemeral) return QStringLiteral("temporary");
    if (s.pairingKey.isEmpty()) return QStringLiteral("no_key");
    const auto held = m_shortApproverFailures.constFind(id);
    if (held != m_shortApproverFailures.cend() && held->heldUntil > rateNow())
        return QStringLiteral("held");
    // A host's or an administrator's session takes the administrator's way,
    // and any other origin outside the list cannot let a TV in.
    return QStringLiteral("origin");
}

bool AuthManager::mayLetInShortly(const QString& token) const
{
    return shortApprovalState(token) == ShortApproval::Allowed;
}

qint64 AuthManager::shortApprovalEndsAt(const QString& approverId) const
{
    const auto it = m_sessions.constFind(approverId);
    if (it == m_sessions.cend()) return 0;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (expired(*it, now)) return 0;
    // Never past the approver's own end: its sliding bound from its last visit.
    const qint64 last = it->lastSeen > 0 ? it->lastSeen : it->createdAt;
    const qint64 approverEnds = last + ttlFor(*it);
    return std::min(now + qint64(shortApprovalHours()) * 3600, approverEnds);
}

bool AuthManager::countShortApproverWrongCode(const QString& approverId)
{
    if (approverId.isEmpty()) return false;
    const qint64 now = rateNow();
    ShortApproverFailures& f = m_shortApproverFailures[approverId];
    if (now - f.windowFrom > SHORT_APPROVER_WINDOW_SECS) {
        f.wrong = 0;
        f.windowFrom = now;
    }
    if (++f.wrong < SHORT_APPROVER_MAX_WRONG) return false;
    f.heldUntil = now + SHORT_APPROVER_BLOCK_SECS;
    f.wrong = 0;
    f.windowFrom = now;
    const auto s = m_sessions.constFind(approverId);
    Logger::warning(QString("[LanHttp] a paired device at %1 typed %2 wrong codes: it may let no "
                            "TV in for %3 min")
                        .arg(s == m_sessions.cend() ? QStringLiteral("?") : s->ip)
                        .arg(SHORT_APPROVER_MAX_WRONG)
                        .arg(SHORT_APPROVER_BLOCK_SECS / 60));
    return true;
}

int AuthManager::codeLockSeconds(const QString& device)
{
    const qint64 now = rateNow();
    auto left = [now](const CodeWindow& w, int most) -> qint64 {
        if (w.failures < most) return 0;
        const qint64 end = w.from + CODE_WINDOW_SECS;
        return end > now ? end - now : 0;
    };
    qint64 seconds = left(m_codeHost, CODE_FAILURES_PER_HOUR);
    const auto it = m_codeDevices.constFind(device);
    if (!device.isEmpty() && it != m_codeDevices.cend())
        seconds = qMax(seconds, left(*it, CODE_FAILURES_PER_DEVICE_HOUR));
    return static_cast<int>(seconds);
}

void AuthManager::countCodeFailure(const QString& device)
{
    const qint64 now = rateNow();
    auto count = [now](CodeWindow& w) {
        if (w.failures == 0 || now - w.from >= CODE_WINDOW_SECS) {
            w.from = now;
            w.failures = 0;
        }
        ++w.failures;
    };
    count(m_codeHost);
    if (m_codeHost.failures == CODE_FAILURES_PER_HOUR)
        Logger::warning(QString("[Pair] %1 wrong pairing codes within the hour: no code is taken "
                                "for the rest of it")
                            .arg(CODE_FAILURES_PER_HOUR));
    if (device.isEmpty()) return;
    // The requester chooses its key: as many keys as it likes, so the map is
    // bounded. The windows over go first, then the oldest still running.
    if (!m_codeDevices.contains(device) && m_codeDevices.size() >= CODE_DEVICE_BUCKETS_MAX) {
        for (auto it = m_codeDevices.begin(); it != m_codeDevices.end();)
            it = now - it->from >= CODE_WINDOW_SECS ? m_codeDevices.erase(it) : std::next(it);
        while (m_codeDevices.size() >= CODE_DEVICE_BUCKETS_MAX) {
            auto oldest = m_codeDevices.begin();
            for (auto it = m_codeDevices.begin(); it != m_codeDevices.end(); ++it)
                if (it->from < oldest->from) oldest = it;
            m_codeDevices.erase(oldest);
        }
    }
    count(m_codeDevices[device]);
}

int AuthManager::endShortLanHttpSessions()
{
    QStringList shortTvs;
    for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it) {
        if (it->approverBound) shortTvs.append(it.key());
    }
    if (shortTvs.isEmpty()) return 0;
    QList<EndedSession> ended;
    for (const QString& id : std::as_const(shortTvs))
        takeSession(id, ended);
    saveSessions();
    announceEnded(ended, EndReason::SettingOff);
    emit sessionsChanged();
    return int(ended.size());
}

bool AuthManager::shortTimeUp(const QString& id, qint64 now) const
{
    const auto it = m_sessions.constFind(id);
    if (it == m_sessions.cend() || !it->approverBound) return false;
    if (it->endsAt <= 0 || now >= it->endsAt) return true;
    const auto deadline = m_shortDeadlines.constFind(id);
    return deadline == m_shortDeadlines.cend() || deadline->hasExpired();
}

void AuthManager::armShortTimer()
{
    if (!m_shortTimer) return; // during construction, before the timer exists
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    qint64 nextMs = -1;
    for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it) {
        if (!it->approverBound) continue;
        // The nearer of the two clocks' ends.
        qint64 ms = std::max<qint64>(0, (it->endsAt - now) * 1000);
        const auto deadline = m_shortDeadlines.constFind(it.key());
        if (deadline != m_shortDeadlines.cend())
            ms = std::min<qint64>(ms, std::max<qint64>(0, deadline->remainingTime()));
        if (nextMs < 0 || ms < nextMs) nextMs = ms;
    }
    if (nextMs < 0) {
        m_shortTimer->stop();
        return;
    }
    // At most 12 hours away; a little after, so that the end has been reached.
    m_shortTimer->start(int(std::min<qint64>(nextMs + 50, SHORT_TV_MAX_SECS * 1000 + 50)));
}

void AuthManager::endShortTvsDue()
{
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QStringList due;
    for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it) {
        if (shortTimeUp(it.key(), now)) due.append(it.key());
    }
    if (due.isEmpty()) {
        armShortTimer();
        return;
    }
    QList<EndedSession> ended;
    for (const QString& id : std::as_const(due))
        takeSession(id, ended);
    saveSessions();
    announceEnded(ended, EndReason::Expired); // arms the timer for the next one
    emit sessionsChanged();
}

bool AuthManager::isEphemeralSession(const QString& token) const
{
    if (!validateSession(token)) return false;
    auto it = m_sessions.find(hashToken(token));
    return it != m_sessions.end() && it->ephemeral;
}

bool AuthManager::isLastingSession(const QString& token) const
{
    if (!validateSession(token)) return false;
    auto it = m_sessions.find(hashToken(token));
    return it != m_sessions.end() && !it->ephemeral;
}

qint64 AuthManager::cookieMaxAgeFor(const QString& token) const
{
    if (!token.isEmpty()) {
        auto it = m_sessions.find(hashToken(token));
        if (it != m_sessions.end()) return ttlFor(*it);
    }
    return m_rememberTtlSecs;
}

bool AuthManager::logoutSession(const QString& token)
{
    if (token.isEmpty()) return false;
    const QString id = hashToken(token);
    if (!m_sessions.contains(id)) return false;
    // Leaving is not a revocation: a device this session let in stays, the
    // administrator's to revoke from now on, as when its time runs out. Not a
    // TV it let in for a short while (approverBound): that one goes with it.
    int kept = 0;
    for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
        if (it->approvedBy != id || it->approverBound) continue;
        it->approvedBy.clear();
        kept++;
    }
    if (kept > 0)
        Logger::info(
            QString("[Auth] %1 device(s) kept after the session that let them in logged out")
                .arg(kept));
    destroySession(id);
    return true;
}

bool AuthManager::isHostSession(const QString& token) const
{
    if (!validateSession(token)) return false;
    auto it = m_sessions.find(hashToken(token));
    return it != m_sessions.end() && it->isHost;
}

bool AuthManager::isTunnelHostSession(const QString& token) const
{
    if (!validateSession(token)) return false;
    auto it = m_sessions.find(hashToken(token));
    return it != m_sessions.end() && it->isHost && it->viaTunnel;
}

bool AuthManager::isAdminSession(const QString& token) const
{
    if (!validateSession(token)) return false;
    auto it = m_sessions.find(hashToken(token));
    return it != m_sessions.end() && it->isAdmin;
}

QString AuthManager::sessionMachineName(const QString& token) const
{
    if (!validateSession(token)) return QString();
    auto it = m_sessions.find(hashToken(token));
    return it != m_sessions.end() ? it->machineName : QString();
}

QString AuthManager::lanHttpMachineName(const QString& token) const
{
    const QString id = token.isEmpty() ? QString() : hashToken(token);
    if (liveLanHttpAddress(id).isEmpty()) return QString();
    return m_sessions.value(id).machineName;
}

bool AuthManager::promoteSessionToAdmin(const QString& token)
{
    if (!validateSession(token)) return false;
    auto it = m_sessions.find(hashToken(token));
    if (it == m_sessions.end()) return false;
    if (it->isAdmin) return true;

    it->isAdmin = true;
    saveSessions();
    emit sessionsChanged();
    Logger::info(
        QString("[Auth] Admin access unlocked for %1 (machine='%2')").arg(it->ip, it->machineName));
    return true;
}

int AuthManager::demoteAdminSessions()
{
    int cleared = 0;
    for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
        if (!it->isAdmin) continue;
        it->isAdmin = false;
        cleared++;
    }
    if (cleared > 0) {
        saveSessions();
        emit sessionsChanged();
        Logger::info(QString("[Auth] Admin access revoked for %1 session(s)").arg(cleared));
    }
    return cleared;
}

void AuthManager::touchSession(const QString& token)
{
    if (token.isEmpty()) return;
    auto it = m_sessions.find(hashToken(token));
    if (it == m_sessions.end() || it->lanHttp) return;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 prev = it->lastSeen;
    it->lastSeen = now;
    // Throttle disk writes: only persist when the clock advanced by >1h. A
    // temporary session has nothing on disk to refresh.
    if (!it->ephemeral && now - prev >= 3600) saveSessions();
}

bool AuthManager::bindSessionKey(const QString& token, const QByteArray& spkiDer)
{
    return bindKey(token, spkiDer, QString());
}

bool AuthManager::bindKey(const QString& token, const QByteArray& spkiDer, const QString& note)
{
    if (token.isEmpty()) return false;
    if (!PairingCrypto::isValidP256Spki(spkiDer)) {
        Logger::warning(QStringLiteral("[AuthManager] Rejected an unparseable pairing key"));
        return false;
    }

    auto it = m_sessions.find(hashToken(token));
    // A TV on plain HTTP holds no key: it has no crypto.subtle to make one.
    if (it == m_sessions.end() || it->lanHttp) return false;

    if (!it->pairingKey.isEmpty()) {
        // Same key again: a browser re-registering after a reconnect. Fine.
        if (it->pairingKey == spkiDer) return true;
        // A different key on a session that already has one. The legitimate
        // browser cannot do this — its key is non-extractable and stable — so
        // this is either a stolen cookie trying to pair itself, or a bug. Refuse
        // and say so: silently overwriting would hand the session away.
        Logger::warning(QStringLiteral(
            "[AuthManager] Refused to replace the pairing key of a session — a session keeps "
            "the key it was bound to; revoke it if the device really changed"));
        return false;
    }

    it->pairingKey = spkiDer;
    if (!it->ephemeral) saveSessions();
    Logger::info(QStringLiteral("[AuthManager] Bound pairing key %1 to a session%2")
                     .arg(PairingCrypto::keyId(spkiDer).left(12), note));
    // The same browser, paired again: what its earlier sessions let in for a
    // short while goes now. The pairing itself stands whatever comes of it.
    const QString boundId = it.key(); // a copy: the map changes below
    endTvsOfEarlierSessions(boundId, spkiDer);
    return true;
}

int AuthManager::endTvsOfEarlierSessions(const QString& id, const QByteArray& key)
{
    if (id.isEmpty() || key.isEmpty()) return 0;
    QSet<QString> earlier;
    for (auto s = m_sessions.cbegin(); s != m_sessions.cend(); ++s)
        if (s.key() != id && !s->lanHttp && s->pairingKey == key) earlier.insert(s.key());
    if (earlier.isEmpty()) return 0;
    QStringList tvs;
    for (auto s = m_sessions.cbegin(); s != m_sessions.cend(); ++s)
        if (s->lanHttp && s->approverBound && earlier.contains(s->approvedBy)) tvs.append(s.key());
    if (tvs.isEmpty()) return 0;
    // As a newer approval replaces one: out of the map and off the disk
    // first, then told, which ends their streams and seats.
    QList<EndedSession> ended;
    for (const QString& tv : std::as_const(tvs))
        takeSession(tv, ended);
    saveSessions();
    announceEnded(ended, EndReason::Replaced);
    armShortTimer();
    emit sessionsChanged();
    Logger::info(QStringLiteral("[LanHttp] %1 TV(s) ended: the device that let them in "
                                "was paired again")
                     .arg(tvs.size()));
    return int(tvs.size());
}

AuthManager::LineKeyAdoption
AuthManager::adoptLineKey(const QString& token, const QByteArray& lineKey,
                          const std::function<bool()>& plausibleAddress)
{
    if (m_hostSessionRepairBefore <= 0 || !validateSession(token))
        return LineKeyAdoption::NotConcerned;
    const auto it = m_sessions.constFind(hashToken(token));
    if (it == m_sessions.constEnd() || !it->isHost || !it->viaTunnel || !it->pairingKey.isEmpty() ||
        it->createdAt >= m_hostSessionRepairBefore)
        return LineKeyAdoption::NotConcerned;
    if (!PairingCrypto::isValidP256Spki(lineKey)) return LineKeyAdoption::NotConcerned;

    if (!plausibleAddress || !plausibleAddress()) {
        // Once per session and per run: every request of that page comes here.
        if (!m_lineKeyDeferredSaid.contains(it->token)) {
            m_lineKeyDeferredSaid.insert(it->token);
            Logger::info(QStringLiteral("[AuthManager] A session of before the update keeps no "
                                        "pairing key: its request does not come from an address "
                                        "that can be this machine"));
        }
        return LineKeyAdoption::Deferred;
    }
    return bindKey(token, lineKey, QStringLiteral(" (session of before the update)"))
               ? LineKeyAdoption::Bound
               : LineKeyAdoption::NotConcerned;
}

QByteArray AuthManager::sessionPairingKey(const QString& token) const
{
    if (token.isEmpty()) return {};
    auto it = m_sessions.constFind(hashToken(token));
    if (it == m_sessions.constEnd()) return {};
    return it->pairingKey;
}

void AuthManager::setSessionGeo(const QString& token, const QString& city, const QString& country)
{
    auto it = m_sessions.find(hashToken(token));
    if (it == m_sessions.end()) return;

    it->city = city;
    it->country = country;
    saveSessions();
    Logger::info(QString("[Auth] Geo data stored for a session: %1, %2").arg(city, country));
}

bool AuthManager::updateSessionAddress(const QString& token, const QString& ip)
{
    auto it = m_sessions.find(hashToken(token));
    // A TV's address is what it is bound to: it does not move with the token.
    if (it == m_sessions.end() || it->lanHttp) return false;

    // Any authenticated reconnection counts as activity (sliding expiration).
    it->lastSeen = QDateTime::currentSecsSinceEpoch();

    QString cleanIp = cleanClientAddress(ip);
    if (cleanIp.isEmpty() || it->ip == cleanIp) return false;

    Logger::info(QString("[Auth] Session IP changed: %1 -> %2").arg(it->ip, cleanIp));
    it->ip = cleanIp;
    // Drop stale geolocation; the caller re-runs the lookup for the new IP.
    it->city.clear();
    it->country.clear();
    saveSessions();
    emit sessionsChanged();
    return true;
}

void AuthManager::setSessionStreaming(const QString& token, bool streaming)
{
    if (token.isEmpty()) return; // localhost streams have no session row to flag

    const QString id = hashToken(token);
    bool changed = false;

    // Enforce a single active stream: clear any other session's flag.
    if (streaming) {
        for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
            if (it.key() != id && it->streaming) {
                it->streaming = false;
                changed = true;
            }
        }
    }

    auto it = m_sessions.find(id);
    if (it != m_sessions.end() && it->streaming != streaming) {
        it->streaming = streaming;
        changed = true;
    }

    if (changed) {
        saveSessions();
        emit sessionsChanged();
    }
}

QString AuthManager::homeScreenKey(const QString& token, qint64 nowSecs)
{
    if (!validateSession(token) || isEphemeralSession(token)) return {};
    const qint64 now = nowSecs > 0 ? nowSecs : QDateTime::currentSecsSinceEpoch();
    const QString id = hashToken(token);

    auto it = m_homeScreenKeys.find(id);
    if (it != m_homeScreenKeys.end() && now - it->issuedAt < HOME_SCREEN_KEY_TTL_SECS / 2)
        return it->key;

    const QByteArray random = generateRandomKey();
    HomeScreenKey fresh;
    fresh.key = QLatin1String(HOME_SCREEN_KEY_PREFIX) +
                QString::fromLatin1(random.toBase64(QByteArray::Base64UrlEncoding |
                                                    QByteArray::OmitTrailingEquals));
    fresh.issuedAt = now;
    m_homeScreenKeys.insert(id, fresh);
    return fresh.key;
}

void AuthManager::setHomeScreenInstances(const QString& token, const QJsonArray& instances)
{
    if (!validateSession(token)) return;
    m_homeScreenInstances.insert(hashToken(token), instances);
}

std::optional<AuthManager::HomeScreenHandoff> AuthManager::redeemHomeScreenKey(const QString& key,
                                                                               qint64 nowSecs)
{
    if (!key.startsWith(QLatin1String(HOME_SCREEN_KEY_PREFIX))) return std::nullopt;
    const qint64 now = nowSecs > 0 ? nowSecs : QDateTime::currentSecsSinceEpoch();

    // Every entry compared, the match or not, so the time taken says nothing
    // about which prefix of a key was right.
    QString sessionId;
    for (auto it = m_homeScreenKeys.cbegin(); it != m_homeScreenKeys.cend(); ++it) {
        if (constantTimeEquals(it->key, key)) sessionId = it.key();
    }
    if (sessionId.isEmpty()) return std::nullopt;

    // Spent whatever happens next: a key that failed a check below is not one
    // to leave lying around for a second try.
    const HomeScreenKey found = m_homeScreenKeys.take(sessionId);
    if (now - found.issuedAt > HOME_SCREEN_KEY_TTL_SECS) return std::nullopt;

    auto session = m_sessions.constFind(sessionId);
    if (session == m_sessions.cend() || session->lanHttp) return std::nullopt;
    if (expired(*session, QDateTime::currentSecsSinceEpoch())) return std::nullopt;

    return HomeScreenHandoff{session->machineName, m_homeScreenInstances.value(sessionId)};
}

void AuthManager::destroySession(const QString& token)
{
    m_homeScreenKeys.remove(token);
    m_homeScreenInstances.remove(token);
    if (!m_sessions.contains(token)) {
        Logger::warning("[Auth] destroySession: no such session");
        return;
    }
    // On disk before anyone hears of it: a server that dies while the streams
    // are being stopped must not bring the session back at its next start.
    QList<EndedSession> ended;
    takeSession(token, ended);
    saveSessions();
    announceEnded(ended, EndReason::Revoked);
    emit sessionsChanged();
}

void AuthManager::takeSession(const QString& id, QList<EndedSession>& out)
{
    if (!m_sessions.contains(id)) return;
    m_homeScreenKeys.remove(id);
    m_homeScreenInstances.remove(id);
    const bool timeUp = shortTimeUp(id, QDateTime::currentSecsSinceEpoch());
    m_shortDeadlines.remove(id);
    m_shortApproverFailures.remove(id);
    out.append({id, m_sessions.take(id), timeUp});

    // The sessions this one let in go with it (a device it approved by the
    // QR code it showed, PhonePairing.h), and theirs in turn. Each is out of
    // the map before its own are looked for, so this ends.
    QStringList approved;
    for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it) {
        if (it->approvedBy == id) approved.append(it.key());
    }
    for (const QString& next : std::as_const(approved))
        takeSession(next, out);
}

void AuthManager::announceEnded(const QList<EndedSession>& ended, EndReason reason)
{
    // What a listener does here (end streams, close a socket, even destroy
    // another session) finds these out of the map and out of the file already:
    // nothing it does can make one of them be announced twice.
    const bool expiry = reason == EndReason::Expired;
    const QString how = expiry ? QStringLiteral("expired") : QStringLiteral("revoked");
    for (const EndedSession& e : ended) {
        emit sessionDestroyed(e.id);
        emit sessionEnded(e.id, expiry || e.sameTvAgain ? SessionEnd::Expired : SessionEnd::Ended);
        Logger::info(QString("[Auth] Session destroyed for %1 (machine='%2', remaining: %3)")
                         .arg(e.info.ip, e.info.machineName)
                         .arg(m_sessions.size()));
        if (e.info.streaming)
            Logger::info(QString("[Auth] %1 session was streaming — requesting stream teardown")
                             .arg(expiry ? QStringLiteral("Expired") : QStringLiteral("Revoked")));
        // A TV let in for a short while says why it went: its time, its
        // approver's end (it came along with it), the administrator's setting,
        // a newer approval, or a revocation of its own. Its address only,
        // never a name (S7).
        if (e.info.approverBound) {
            QString why = QStringLiteral("revoked");
            if (reason == EndReason::Replaced)
                why = QStringLiteral("replaced");
            else if (reason == EndReason::SettingOff)
                why = QStringLiteral("setting off");
            else if (e.timeUp)
                why = QStringLiteral("time");
            else if (!m_sessions.contains(e.info.approvedBy))
                why = QStringLiteral("approver ended");
            Logger::info(
                QString("[LanHttp] %1 short approval ended (%2)%3")
                    .arg(e.info.boundIp, why,
                         e.info.streaming ? QStringLiteral("; its stream was cut") : QString()));
        }
        if (e.info.lanHttp)
            Logger::info(
                QString("[LanHttp] Session for %1 %2%3")
                    .arg(e.info.boundIp, how,
                         e.info.streaming ? QStringLiteral("; its stream was cut") : QString()));
        // Whatever the flag says: it follows one stream only, and this
        // session's other streams end too.
        emit streamingSessionRevoked(e.id);
    }
    // The next short approval's end, among those left (R6).
    armShortTimer();
}

bool AuthManager::renameSession(const QString& token, const QString& machineName)
{
    // The id exposed to the admin UI is already the token hash (the map key).
    auto it = m_sessions.find(token);
    if (it == m_sessions.end()) {
        Logger::warning("[Auth] renameSession: no such session");
        return false;
    }

    it->machineName = machineName;
    saveSessions();
    emit sessionsChanged();
    Logger::info(QString("[Auth] Session renamed to '%1' for %2").arg(machineName, it->ip));
    return true;
}

void AuthManager::destroyAllSessions()
{
    int count = m_sessions.size();
    QStringList tvs;
    for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it) {
        if (it->lanHttp) tvs.append(it.key());
    }
    m_sessions.clear();
    m_shortDeadlines.clear();
    m_shortApproverFailures.clear();
    saveSessions();
    armShortTimer();
    if (count > 0) {
        // The TVs' sockets close (HttpServer), as for each one revoked.
        for (const QString& id : std::as_const(tvs))
            emit sessionDestroyed(id);
        emit sessionsChanged();
        Logger::info(QString("[Auth] All %1 sessions destroyed").arg(count));
        // Every stream ends, whichever one the streaming flag follows.
        emit streamingSessionRevoked(QString());
    }
}

void AuthManager::purgeExpiredSessions()
{
    // The administrator's setting written off by hand in server.json: the
    // TVs let in for a short while go here at the latest (S6).
    if (!shortApprovalAllowed()) endShortLanHttpSessions();

    const qint64 now = QDateTime::currentSecsSinceEpoch();

    // Two ways to run out of time, and only one ends a stream. A fixed bound
    // (endedOnFixedBound) is reached however the session is used: its row goes
    // the way a revocation's does (takeSession, then announceEnded), and its
    // streams end with it.
    // A sliding bound is only an absence of visits, and nothing a running
    // stream does counts as one (only /api/auth/status and
    // /api/lan-http/status move lastSeen): ending the stream there would cut
    // a long one in use, a temporary session's nine-hour game for one. Its row
    // goes as it always has, without a signal, and its stream runs on to its
    // own end. Making a stream keep its session alive is a decision of its own
    // (security review, 20/11, O3).
    QStringList fixed;
    QStringList sliding;
    QSet<QString> ending;
    for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it) {
        if (!expired(*it, now)) continue;
        (endedOnFixedBound(*it, now) ? fixed : sliding).append(it.key());
        ending.insert(it.key());
    }
    if (ending.isEmpty()) return;
    // A TV let in for a short while ends with the session that let it in,
    // however that one ends: on a sliding bound too, its stream with it.
    for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it) {
        if (it->approverBound && !ending.contains(it.key()) && ending.contains(it->approvedBy)) {
            fixed.append(it.key());
            ending.insert(it.key());
        }
    }

    // First the devices these let in, which stay (keepDevicesOfEndedApprovers):
    // were takeSession to find them still pointing at their approver, it would
    // take them along as a revocation does.
    keepDevicesOfEndedApprovers(ending);
    for (const QString& id : std::as_const(sliding))
        m_sessions.remove(id);
    QList<EndedSession> ended;
    for (const QString& id : std::as_const(fixed))
        takeSession(id, ended);

    // On disk before a stream is stopped, as for a revocation (destroySession).
    saveSessions();
    announceEnded(ended, EndReason::Expired);
    // The rows dropped on their sliding bound are not announced and their
    // streams run on; only what ended is said, for a device's seat (main.cpp).
    for (const QString& id : std::as_const(sliding))
        emit sessionEnded(id, SessionEnd::Expired);
    emit sessionsChanged();
    // Numbers only: which device it was is in the sessions list, not here.
    Logger::info(QString("[Auth] Purged %1 expired session(s), %2 on a fixed bound and their "
                         "streams ended")
                     .arg(ending.size())
                     .arg(fixed.size()));
}

QList<SessionInfo> AuthManager::sessions() const
{
    // Deterministic order, newest first. QHash iteration order is arbitrary and
    // — worse — changes on every rehash, so an unsorted list made the admin
    // table reshuffle between two polls: rows moved under the pointer and a
    // click landed on another device's Revoke button. Sorting here rather than
    // in the UI keeps every consumer (and the tests) on the same order.
    QList<SessionInfo> list = m_sessions.values();
    std::sort(list.begin(), list.end(), [](const SessionInfo& a, const SessionInfo& b) {
        if (a.createdAt != b.createdAt) return a.createdAt > b.createdAt;
        return a.token < b.token; // stable tie-break for same-second creations
    });
    return list;
}

SessionInfo AuthManager::sessionForToken(const QString& token) const
{
    if (token.isEmpty()) return {};
    auto it = m_sessions.constFind(hashToken(token));
    return it == m_sessions.constEnd() ? SessionInfo() : *it;
}

QString AuthManager::sessionIdForToken(const QString& token) const
{
    if (token.isEmpty()) return {};
    const QString id = hashToken(token);
    return m_sessions.contains(id) ? id : QString();
}

bool AuthManager::isTokenOf(const QString& token, const QString& sessionId)
{
    return !token.isEmpty() && !sessionId.isEmpty() && hashToken(token) == sessionId;
}

bool AuthManager::setSessionApprover(const QString& token, const QString& approverId)
{
    if (token.isEmpty()) return false;
    auto it = m_sessions.find(hashToken(token));
    if (it == m_sessions.end()) return false;
    it->approvedBy = approverId;
    if (!it->ephemeral) saveSessions();
    return true;
}

bool AuthManager::hasLiveSession(const QString& id) const
{
    auto it = m_sessions.constFind(id);
    if (it == m_sessions.constEnd()) return false;
    return !expired(*it, QDateTime::currentSecsSinceEpoch());
}

int AuthManager::remainingAttempts(const QString& ip) const
{
    return bucketRemainingAttempts(rateLimitKey(ip));
}

int AuthManager::lockoutSeconds(const QString& ip) const
{
    return bucketLockout(rateLimitKey(ip));
}

bool AuthManager::isRateLimited(const QString& ip) const
{
    return lockoutSeconds(ip) > 0;
}

int AuthManager::failedAttemptCount(const QString& ip) const
{
    auto it = m_rateLimits.find(rateLimitKey(ip));
    if (it == m_rateLimits.end()) return 0;
    return it.value().failures;
}

AuthManager::ValidateResult AuthManager::countPairingFailure(const QString& ip)
{
    cleanupExpired();
    return recordAttempt(rateLimitKey(ip), false, ip, QStringLiteral("device pairing"));
}
