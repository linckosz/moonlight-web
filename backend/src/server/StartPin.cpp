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

#include "server/StartPin.h"

#include "common/Logger.h"
#include "server/MultiSessionPin.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QRandomGenerator>
#include <QJsonValue>

#include <algorithm>

namespace {

HttpResponse noStore(const QJsonObject& obj, int status)
{
    HttpResponse resp = HttpResponse::json(obj, status);
    // Said about a PIN: nothing of it may be kept anywhere.
    resp.headers[QStringLiteral("Cache-Control")] = QStringLiteral("no-store");
    return resp;
}

} // namespace

bool StartPin::Key::sameAs(const Key& other) const
{
    return appId == other.appId && hostUuid == other.hostUuid && !hostUuid.isEmpty() &&
           owner.sameAs(other.owner);
}

StartPin::StartPin(MultiSessionPin& pins)
    : m_Pins(pins)
    , m_Clock([]() { return QDateTime::currentMSecsSinceEpoch(); })
{
    m_Salt.resize(32);
    QRandomGenerator::system()->generate(m_Salt.begin(), m_Salt.end());
}

QByteArray StartPin::mark(const QString& pin) const
{
    QCryptographicHash h(QCryptographicHash::Sha256);
    h.addData(m_Salt);
    h.addData(pin.toUtf8());
    return h.result();
}

void StartPin::newEpoch()
{
    ++m_Epoch;
}

bool StartPin::typedForLive(const StreamOwner& caller, const QString& hostUuid,
                            const QString& expected, const QList<Key>& live) const
{
    if (expected.isEmpty() || hostUuid.isEmpty() || caller.kind == StreamOwner::Kind::Unknown)
        return false;
    const QByteArray want = mark(expected);
    for (const Pass& p : m_Passes) {
        if (p.typedMark.isEmpty() || p.epoch != m_Epoch || p.typedMark != want) continue;
        if (p.key.hostUuid != hostUuid || !p.key.owner.sameAs(caller)) continue;
        if (runs(p.key, live)) return true;
    }
    return false;
}

void StartPin::setClockForTesting(std::function<qint64()> nowMs)
{
    m_Clock = std::move(nowMs);
}

qint64 StartPin::now() const
{
    return m_Clock();
}

QString StartPin::bucketKey(const StreamOwner& owner)
{
    switch (owner.kind) {
    case StreamOwner::Kind::Session: return QStringLiteral("session:") + owner.token;
    case StreamOwner::Kind::ThisMachine: return QStringLiteral("this-machine");
    case StreamOwner::Kind::Unknown: break;
    }
    return QStringLiteral("unknown");
}

bool StartPin::waivedFor(const HttpRequest& req, const StreamOwner& caller, bool ephemeral)
{
    // isLocal is what GET /api/admin/join-pin lets read outside a booth: a
    // caller waived here could read the PIN and type it.
    return !req.adminLocked && req.isLocal && !req.localChannel && !req.lanHttp &&
           caller.kind == StreamOwner::Kind::Session && !caller.token.isEmpty() && !ephemeral;
}

void StartPin::setEphemeralTest(std::function<bool(const QString& token)> test)
{
    m_IsEphemeral = std::move(test);
}

bool StartPin::waives(const HttpRequest& req, const StreamOwner& caller) const
{
    return waivedFor(req, caller, !m_IsEphemeral || m_IsEphemeral(caller.token));
}

bool StartPin::asksSameStream(const Ask& ask)
{
    if (ask.action != MultiSessionGate::Action::Fresh) return true;
    const QJsonValue same = ask.body.value(QStringLiteral("same_stream"));
    return same.isBool() && same.toBool();
}

StartPin::Ask StartPin::asNewStream(Ask ask)
{
    ask.action = MultiSessionGate::Action::Fresh;
    ask.body.remove(QStringLiteral("same_stream"));
    return ask;
}

HttpResponse StartPin::pinRequired()
{
    return noStore(QJsonObject{{QStringLiteral("error"), QStringLiteral("pin_required")}}, 401);
}

HttpResponse StartPin::pinInvalid(int remaining, int lockoutSeconds)
{
    return noStore(QJsonObject{{QStringLiteral("error"), QStringLiteral("pin_invalid")},
                               {QStringLiteral("remaining"), remaining},
                               {QStringLiteral("lockout_seconds"), lockoutSeconds}},
                   401);
}

HttpResponse StartPin::rateLimited(int seconds)
{
    return noStore(QJsonObject{{QStringLiteral("error"), QStringLiteral("rate_limited")},
                               {QStringLiteral("lockout_seconds"), seconds}},
                   429);
}

bool StartPin::runs(const Key& key, const QList<Key>& live)
{
    for (const Key& k : live)
        if (k.sameAs(key)) return true;
    return false;
}

bool StartPin::holdsPass(const Key& key, const QList<Key>& live)
{
    const qint64 t = now();
    const bool running = runs(key, live);
    for (Pass& p : m_Passes) {
        if (!p.key.sameAs(key)) continue;
        if (running) {
            p.lastLiveMs = t;
            return true;
        }
        return t - p.lastLiveMs <= kGraceMs;
    }
    return false;
}

void StartPin::grant(const Key& key, const QString& expected)
{
    // Unknown is nobody's equal: a pass for it would never be found.
    if (key.owner.kind == StreamOwner::Kind::Unknown || key.hostUuid.isEmpty()) return;
    const qint64 t = now();
    for (Pass& p : m_Passes) {
        if (p.key.sameAs(key)) {
            p.lastLiveMs = t;
            if (!expected.isEmpty()) {
                p.typedMark = mark(expected);
                p.epoch = m_Epoch;
            }
            return;
        }
    }
    Pass pass{key, t};
    if (!expected.isEmpty()) {
        pass.typedMark = mark(expected);
        pass.epoch = m_Epoch;
    }
    m_Passes.append(pass);
    bound();
}

void StartPin::bound()
{
    const qint64 t = now();
    m_Passes.erase(std::remove_if(m_Passes.begin(), m_Passes.end(),
                                  [t](const Pass& p) { return t - p.lastLiveMs > kGraceMs; }),
                   m_Passes.end());
    while (m_Passes.size() > kMaxPasses) {
        int oldest = 0;
        for (int i = 1; i < m_Passes.size(); ++i)
            if (m_Passes.at(i).lastLiveMs < m_Passes.at(oldest).lastLiveMs) oldest = i;
        m_Passes.removeAt(oldest);
    }
}

std::optional<HttpResponse> StartPin::check(const Ask& ask, const QList<Key>& live,
                                            bool* typedRight)
{
    if (typedRight) *typedRight = false;
    // No PIN in force, or a TV on plain HTTP (approved by the owner): nothing
    // asked, no pass left.
    if (ask.expected.isEmpty() || ask.lanHttp) return std::nullopt;

    // The same stream again, shortly after: a pass is enough, and no bucket
    // is looked at. A new stream asks whatever passes there are.
    if (asksSameStream(ask) && holdsPass(ask.key, live)) return std::nullopt;

    // The administrator types nothing, but a lock-out holds it as anyone.
    // Nothing is counted and no pass is left.
    if (ask.waived) {
        if (const int held = m_Pins.heldFor(bucketKey(ask.key.owner), ask.addressKey); held > 0)
            return rateLimited(held);
        return std::nullopt;
    }

    if (auto refused = askTyped(ask.key.owner, ask.expected, ask.body, ask.addressKey))
        return refused;

    grant(ask.key, ask.expected);
    if (typedRight) *typedRight = true;
    return std::nullopt;
}

std::optional<HttpResponse> StartPin::askTyped(const StreamOwner& owner, const QString& expected,
                                               const QJsonObject& body, const QString& addressKey)
{
    if (expected.isEmpty()) return std::nullopt;

    const QString session = bucketKey(owner);
    if (const int held = m_Pins.heldFor(session, addressKey); held > 0) return rateLimited(held);

    // Nothing typed yet: the page is told to ask. Nothing was tried.
    if (!body.contains(QStringLiteral("pin"))) return pinRequired();

    // A PIN is a JSON string; anything else is a wrong try.
    const QJsonValue typed = body.value(QStringLiteral("pin"));
    const MultiSessionPin::Outcome outcome = m_Pins.check(
        expected, typed.isString() ? typed.toString() : QString(), session, addressKey);
    if (outcome.shutForEveryone)
        Logger::warning(QStringLiteral("[JoinPin] too many wrong tries: starts held %1 s")
                            .arg(outcome.lockoutSeconds));
    if (outcome.result == MultiSessionPin::Result::RateLimited)
        return rateLimited(outcome.lockoutSeconds);
    if (outcome.result != MultiSessionPin::Result::Ok)
        return pinInvalid(outcome.remainingAttempts, outcome.lockoutSeconds);
    return std::nullopt;
}

void StartPin::sweep(const QList<Key>& live)
{
    const qint64 t = now();
    for (Pass& p : m_Passes)
        if (runs(p.key, live)) p.lastLiveMs = t;
    bound();
}

void StartPin::dropNotLive(const QList<Key>& live)
{
    m_Passes.erase(std::remove_if(m_Passes.begin(), m_Passes.end(),
                                  [&live](const Pass& p) { return !runs(p.key, live); }),
                   m_Passes.end());
}

void StartPin::forget(const std::function<bool(const StreamOwner&)>& whose)
{
    m_Passes.erase(std::remove_if(m_Passes.begin(), m_Passes.end(),
                                  [&whose](const Pass& p) { return whose(p.key.owner); }),
                   m_Passes.end());
}

void StartPin::forgetAll()
{
    m_Passes.clear();
}

int StartPin::size() const
{
    return m_Passes.size();
}
