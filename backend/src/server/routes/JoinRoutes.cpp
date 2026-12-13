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

#include "server/routes/JoinRoutes.h"

#include "common/Logger.h"
#include "server/MultiSessionPin.h"
#include "server/OwnerProof.h"
#include "server/QuitRefusal.h"
#include "server/RestRouter.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>

#include <optional>

namespace {

/// The proof's action. Its name is historical (the stream PIN of 0.5.0 signed
/// its joins under it), kept so that a proof a client already makes still
/// holds: it is a domain separator, never shown.
const QString kJoinAction = QStringLiteral("booth_join");

HttpResponse answer(const QJsonObject& obj, int status = 200)
{
    HttpResponse resp = HttpResponse::json(obj, status);
    // A seat or a link: nothing of it may be kept anywhere.
    resp.headers[QStringLiteral("Cache-Control")] = QStringLiteral("no-store");
    return resp;
}

HttpResponse refusal(const QString& error, int status)
{
    return answer(QJsonObject{{QStringLiteral("error"), error}}, status);
}

HttpResponse rateLimited(int seconds)
{
    return answer(QJsonObject{{QStringLiteral("error"), QStringLiteral("rate_limited")},
                              {QStringLiteral("lockout_seconds"), seconds}},
                  429);
}

/// The proof of a join on @p hostUuid: nullopt when it holds, the refusal to
/// answer with otherwise.
std::optional<HttpResponse> proofRefusal(OwnerProof& proofs, const JoinRoutesDeps& deps,
                                         const HttpRequest& req, const QString& token,
                                         const QString& hostUuid, const QJsonObject& body)
{
    const QByteArray key = deps.pairingKey ? deps.pairingKey(token) : QByteArray();
    const OwnerProof::Result r = proofs.checkBooth(
        token, key, deps.hostKeyId ? deps.hostKeyId() : QString(), kJoinAction, hostUuid,
        body.value(QStringLiteral("owner_proof")).toObject(), deps.nowMs ? deps.nowMs() : 0);
    switch (r) {
    case OwnerProof::Result::Ok: return std::nullopt;
    case OwnerProof::Result::NoKey: return refusal(QStringLiteral("pairing_key_required"), 403);
    case OwnerProof::Result::Missing: return refusal(QStringLiteral("owner_proof_required"), 403);
    case OwnerProof::Result::Refused:
        if (deps.reportAuthFailure) deps.reportAuthFailure(req.clientAddress);
        Logger::warning(QStringLiteral("[Join] A join refused: its key proof does not hold"));
        return refusal(QStringLiteral("owner_proof_refused"), 403);
    }
    return refusal(QStringLiteral("owner_proof_refused"), 403);
}

} // namespace

ShareManager::Permissions multiSessionPermissionsFor(const QString& level)
{
    ShareManager::Permissions p;
    if (level == QLatin1String("gamer")) {
        p.gamepad = true;
    } else if (level == QLatin1String("desktop")) {
        p.keyboardMouse = true;
    } else if (level == QLatin1String("full")) {
        p.gamepad = true;
        p.keyboardMouse = true;
    }
    return p;
}

QString multiSessionHolderOf(const QString& sessionToken)
{
    if (sessionToken.isEmpty()) return QString();
    // The label is the one 0.5.0 kept its seats under: a seat held across an
    // update is still its holder's.
    return QString::fromLatin1(
        QCryptographicHash::hash(QByteArrayLiteral("MW-booth-holder|") + sessionToken.toUtf8(),
                                 QCryptographicHash::Sha256)
            .toHex());
}

std::optional<HttpResponse> joinedLevelRefusal(ShareManager& share, const QString& sessionToken,
                                               const QString& hostUuid)
{
    // A seat below "full" shares nothing: no invitation, no link address.
    if (!share.holdsSeatBelowFull(hostUuid, multiSessionHolderOf(sessionToken)))
        return std::nullopt;
    return refusal(QStringLiteral("joined_level"), 403);
}

void registerJoinRoutes(RestRouter& router, ShareManager& share, MultiSessionPin& pins,
                        OwnerProof& proofs, JoinRoutesDeps deps)
{
    // In this order, and nothing further once one says no: the key, the
    // stream, the session, the caller's buckets, its proof, then the PIN. A
    // refusal before the PIN never touches the PIN's count.
    router.post(QStringLiteral("/api/hosts/:id/join"), [&share, &pins, &proofs,
                                                        deps](const HttpRequest& req) {
        // Quitting: no stream starts, nothing is touched (QuitRefusal.h).
        if (mw::quitting()) return mw::quittingRefusal();
        // Several devices on one stream is off: no such route.
        if (!req.multiSession) return refusal(QStringLiteral("not_found"), 404);
        const QString hostUuid = req.pathParams.value(QStringLiteral("id"));
        if (hostUuid.isEmpty()) return refusal(QStringLiteral("host_required"), 400);
        const QJsonObject body = QJsonDocument::fromJson(req.body).object();
        const int appId = body.value(QStringLiteral("app_id")).toInt(-1);
        const JoinRoutesDeps::Stream stream =
            deps.ownerStream ? deps.ownerStream(hostUuid, appId) : JoinRoutesDeps::Stream{};
        // A host that gives each device its own session has no stream of
        // somebody else's to join: said plainly.
        if (!stream.supported) return refusal(QStringLiteral("multi_session_unsupported"), 409);
        if (!stream.live) return refusal(QStringLiteral("no_stream"), 409);

        const QString token = deps.sessionToken ? deps.sessionToken(req) : QString();
        // A seat is held by a session: this machine without one, or a
        // caller with none, has nothing to hold it by.
        if (token.isEmpty()) return refusal(QStringLiteral("session_required"), 403);
        const StreamOwner caller = StreamOwner::of(req.isThisMachine, token);
        if (stream.owner.sameAs(caller)) return refusal(QStringLiteral("own_stream"), 409);

        const QString address = deps.addressKey ? deps.addressKey(req) : req.clientAddress;
        if (const int held = pins.heldFor(token, address); held > 0) return rateLimited(held);
        if (auto refused = proofRefusal(proofs, deps, req, token, hostUuid, body)) return *refused;

        const QString pin = deps.pin ? deps.pin() : QString();
        if (!pin.isEmpty()) {
            const MultiSessionPin::Outcome outcome =
                pins.check(pin, body.value(QStringLiteral("pin")).toString(), token, address);
            if (outcome.result == MultiSessionPin::Result::RateLimited)
                return rateLimited(outcome.lockoutSeconds);
            if (outcome.result != MultiSessionPin::Result::Ok) {
                return answer(
                    QJsonObject{{QStringLiteral("error"), QStringLiteral("pin_invalid")},
                                {QStringLiteral("remaining"), outcome.remainingAttempts},
                                {QStringLiteral("lockout_seconds"), outcome.lockoutSeconds}},
                    401);
            }
        }

        // One seat per session on a stream: the same one again, never a second.
        const QString holder = multiSessionHolderOf(token);
        QString link;
        QString cookie;
        int slot = share.boothSeatOf(hostUuid, holder);
        if (slot >= 0) {
            if (!share.reissueBound(slot, link, cookie))
                return refusal(QStringLiteral("room_full"), 503);
            Logger::info(QStringLiteral("[Join] Slot %1 handed back to its holder on host %2")
                             .arg(slot)
                             .arg(hostUuid));
        } else {
            slot = share.freeSlot();
            if (slot < 0) return refusal(QStringLiteral("room_full"), 503);
            const QString level = deps.level ? deps.level() : QStringLiteral("viewer");
            QString label = deps.machineName ? deps.machineName(token) : QString();
            if (label.trimmed().isEmpty()) label = QStringLiteral("Guest %1").arg(slot - 1);
            const QString agent = req.headers.value(QStringLiteral("user-agent"));
            if (!share.activateBound(slot, hostUuid, stream.appId,
                                     multiSessionPermissionsFor(level), label, agent, link, cookie))
                return refusal(QStringLiteral("room_full"), 503);
            share.markHolder(slot, holder);
            Logger::info(QStringLiteral("[Join] Slot %1 joined the stream on host %2 (%3)")
                             .arg(slot)
                             .arg(hostUuid, level));
        }
        // Whose stream the seat is on, for the multi-session gate.
        share.setSeatOwner(slot, stream.owner);

        QJsonObject obj;
        obj[QStringLiteral("status")] = QStringLiteral("ok");
        obj[QStringLiteral("slot")] = slot;
        obj[QStringLiteral("url")] = QStringLiteral("/p/") + link;
        HttpResponse resp = answer(obj);
        // As a guest's link sets it (ShareRoutes), for as long as this browser
        // runs: the seat itself ends with the stream.
        resp.headers[QStringLiteral("Set-Cookie")] =
            QStringLiteral("%1=%2; HttpOnly; Secure; Path=/; SameSite=Strict")
                .arg(QLatin1String(ShareManager::kPlayerCookie), cookie);
        return resp;
    });
}
