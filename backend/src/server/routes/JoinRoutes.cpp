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
#include "server/JoinedLevels.h"
#include "server/MultiSessionGate.h"
#include "server/MultiSessionPin.h"
#include "server/OwnerProof.h"
#include "server/QuitRefusal.h"
#include "server/RequestGuard.h"
#include "server/RestRouter.h"
#include "server/StartPin.h"
#include "server/StreamDesk.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSysInfo>

#include <optional>

namespace {

/// The proof's action. Its name is historical (the stream PIN of 0.5.0 signed
/// its joins under it), kept so that a proof a client already makes still
/// holds: it is a domain separator, never shown.
const QString kJoinAction = QStringLiteral("booth_join");
/// The proof's action for the level of the devices that join a booth's stream.
const QString kLevelAction = QStringLiteral("joined_level");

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

/// The proof of @p action on @p hostUuid: nullopt when it holds, the refusal
/// to answer with otherwise. The challenge is spent either way.
std::optional<HttpResponse> proofRefusal(OwnerProof& proofs, const JoinRoutesDeps& deps,
                                         const HttpRequest& req, const QString& token,
                                         const QString& hostUuid, const QJsonObject& body,
                                         const QString& action = kJoinAction,
                                         const QString& seat = QString())
{
    const QByteArray key = deps.pairingKey ? deps.pairingKey(token) : QByteArray();
    const OwnerProof::Result r = proofs.checkBooth(
        token, key, deps.hostKeyId ? deps.hostKeyId() : QString(), action, hostUuid,
        body.value(QStringLiteral("owner_proof")).toObject(), deps.nowMs ? deps.nowMs() : 0, seat);
    switch (r) {
    case OwnerProof::Result::Ok: return std::nullopt;
    case OwnerProof::Result::NoKey: return refusal(QStringLiteral("pairing_key_required"), 403);
    case OwnerProof::Result::Missing: return refusal(QStringLiteral("owner_proof_required"), 403);
    case OwnerProof::Result::Refused:
        if (deps.reportAuthFailure) deps.reportAuthFailure(req.clientAddress);
        Logger::warning(action == kJoinAction
                            ? QStringLiteral("[Join] A join refused: its key proof does not hold")
                        : action == kLevelAction
                            ? QStringLiteral("[Join] A level change refused: its key proof does "
                                             "not hold")
                            : QStringLiteral("[Join] A send-away refused: its key proof does "
                                             "not hold"));
        return refusal(QStringLiteral("owner_proof_refused"), 403);
    }
    return refusal(QStringLiteral("owner_proof_refused"), 403);
}

/// Who the levels of a booth's stream belong to: the one who started it.
struct StreamOwnerCall
{
    QString hostUuid;
    QString token;
    StreamOwner caller;
    bool booth = false; ///< asked in a booth (HttpRequest::adminLocked)
};

/// Where a route of the levels answers.
enum class Where
{
    Anywhere,   ///< in a booth and outside one
    BoothOnly,  ///< in a booth only
    OutsideOnly ///< outside a booth only
};

/// The checks every route of the levels makes, in this order: a TV on plain
/// HTTP, quitting (a write only), the key, booth mode, the host, the session,
/// a stream on that host, and the caller its owner. Nothing is read from the
/// body before.
std::optional<HttpResponse> streamOwnerRefusal(const HttpRequest& req, const JoinRoutesDeps& deps,
                                               bool write, StreamOwnerCall& out,
                                               Where where = Where::Anywhere)
{
    // A TV on plain HTTP sets nothing of anybody's stream, and reads nothing.
    if (req.lanHttp) return refusal(QStringLiteral("plain_http"), 403);
    if (write && mw::quitting()) return mw::quittingRefusal();
    // Several devices on one stream is off, or not where this route is: no
    // such route.
    if (!req.multiSession) return refusal(QStringLiteral("not_found"), 404);
    if ((where == Where::BoothOnly && !req.adminLocked) ||
        (where == Where::OutsideOnly && req.adminLocked))
        return refusal(QStringLiteral("not_found"), 404);
    out.booth = req.adminLocked;
    out.hostUuid = req.pathParams.value(QStringLiteral("id"));
    if (out.hostUuid.isEmpty()) return refusal(QStringLiteral("host_required"), 400);
    out.token = deps.sessionToken ? deps.sessionToken(req) : QString();
    if (out.token.isEmpty()) return refusal(QStringLiteral("session_required"), 403);
    out.caller = StreamOwner::of(req.isThisMachine, out.token);
    // Outside a booth, only a stream started by a session: its key, the one
    // the proof is checked against, is then the key of the browser that
    // started it. Any request from this machine is "this machine".
    if (!req.adminLocked && out.caller.kind != StreamOwner::Kind::Session)
        return refusal(QStringLiteral("not_found"), 404);
    const JoinRoutesDeps::Stream stream =
        deps.ownerStream ? deps.ownerStream(out.hostUuid, -1) : JoinRoutesDeps::Stream{};
    if (!stream.live) return refusal(QStringLiteral("no_stream"), 409);
    // A device that joined is never the stream's owner: it sets no level, its
    // own included.
    if (!stream.owner.sameAs(out.caller)) return refusal(QStringLiteral("not_owner"), 403);
    return std::nullopt;
}

/// The joined seat @p slotText names on @p call's stream: -1 for anything
/// else, which every caller answers with the same 404.
int ownedSeat(ShareManager& share, const QString& slotText, const StreamOwnerCall& call)
{
    const int slot = RequestGuard::isSeatNumber(slotText) ? slotText.toInt() : -1;
    if (!ShareManager::isPlayerSlot(slot) || !share.isBooth(slot) ||
        share.hostForSlot(slot) != call.hostUuid || !share.seatOwner(slot).sameAs(call.caller))
        return -1;
    return slot;
}

/// The administrator's ceiling, one of the four levels.
QString ceilingOf(const JoinRoutesDeps& deps)
{
    const QString ceiling = deps.ceiling ? deps.ceiling() : QString();
    return JoinedLevels::isLevel(ceiling) ? ceiling : QStringLiteral("viewer");
}

/// What the owner of @p call's stream sees of it: the level the next device
/// gets, the ceiling, and the seats of the devices that joined it. Never a
/// link, a cookie, a holder or a PIN.
HttpResponse levelsAnswer(ShareManager& share, JoinedLevels& levels, const JoinRoutesDeps& deps,
                          const StreamOwnerCall& call)
{
    const QString ceiling = ceilingOf(deps);
    QJsonArray seats;
    for (const ShareManager::SlotStatus& row : share.status()) {
        if (!share.isBooth(row.slot) || share.hostForSlot(row.slot) != call.hostUuid) continue;
        if (!share.seatOwner(row.slot).sameAs(call.caller)) continue;
        seats.append(QJsonObject{{QStringLiteral("slot"), row.slot},
                                 {QStringLiteral("label"), row.name},
                                 {QStringLiteral("level"), row.permissions.accessLevel()},
                                 {QStringLiteral("entry_level"), share.entryLevel(row.slot)},
                                 {QStringLiteral("streaming"), row.streaming},
                                 {QStringLiteral("plain_http"), row.plainHttp}});
    }
    return answer(QJsonObject{
        {QStringLiteral("booth"), call.booth},
        {QStringLiteral("default_level"), levels.levelFor(call.hostUuid, call.caller, ceiling)},
        {QStringLiteral("ceiling"), ceiling},
        {QStringLiteral("seats"), seats}});
}

/// The level a write asks for: nullopt when it is one of the four within the
/// ceiling, the refusal otherwise.
std::optional<HttpResponse> levelRefusal(const QJsonObject& body, const JoinRoutesDeps& deps,
                                         QString& out)
{
    const QJsonValue v = body.value(QStringLiteral("level"));
    out = v.isString() ? v.toString() : QString();
    if (!JoinedLevels::isLevel(out)) return refusal(QStringLiteral("bad_level"), 400);
    if (!JoinedLevels::within(out, ceilingOf(deps)))
        return refusal(QStringLiteral("above_ceiling"), 400);
    return std::nullopt;
}

/// What a device that joined is answered: its seat, and that seat's cookie.
/// A TV on plain HTTP gets none, the server keeps it (JoinRoutesDeps::keepLanSeat).
HttpResponse seatAnswer(int slot, const QString& link, const QString& cookie, bool lanHttp)
{
    QJsonObject obj;
    obj[QStringLiteral("status")] = QStringLiteral("ok");
    obj[QStringLiteral("slot")] = slot;
    obj[QStringLiteral("url")] = QStringLiteral("/p/") + link;
    HttpResponse resp = answer(obj);
    if (lanHttp) return resp;
    // As a guest's link sets it (ShareRoutes), for as long as this browser
    // runs: the seat itself ends with the stream.
    resp.headers[QStringLiteral("Set-Cookie")] =
        QStringLiteral("%1=%2; HttpOnly; Secure; Path=/; SameSite=Strict")
            .arg(QLatin1String(ShareManager::kPlayerCookie), cookie);
    return resp;
}

/// Who holds the seat of this PC, joined with no session: one at a time. Not a
/// digest, so no session's holder is ever this one.
const QString kThisPcHolder = QStringLiteral("this-pc");

/// The join where each stream has a PIN of its own (StreamDesk). In this order,
/// and nothing further once one says no: the stream, the session, the caller's
/// tries, its proof, a TV that was removed, the seat it holds already, then the
/// PIN. The stream is worked out once: the PIN compared, the seat given and the
/// number kept with it are of the same one.
HttpResponse joinByItsOwnPin(const HttpRequest& req, ShareManager& share, MultiSessionPin& pins,
                             OwnerProof& proofs, const JoinRoutesDeps& deps,
                             const QString& hostUuid, const QJsonObject& body)
{
    StreamDesk& desk = *deps.desk;
    // Who runs what, before the stream is looked for.
    desk.refresh();
    const int appId = body.value(QStringLiteral("app_id")).toInt(-1);
    const JoinRoutesDeps::Stream stream =
        deps.ownerStream ? deps.ownerStream(hostUuid, appId) : JoinRoutesDeps::Stream{};
    if (!stream.supported) return refusal(QStringLiteral("multi_session_unsupported"), 409);
    // Up, but not yet for long enough to have a number, or started by nobody
    // known: nothing to join.
    if (!stream.live || !desk.runs(stream.number)) return refusal(QStringLiteral("no_stream"), 409);

    const bool lanHttp = req.lanHttp;
    if (lanHttp && (!deps.lanHttpToken || !deps.keepLanSeat))
        return refusal(QStringLiteral("not_found"), 404);
    const QString token = lanHttp             ? deps.lanHttpToken(req)
                          : deps.sessionToken ? deps.sessionToken(req)
                                              : QString();
    const bool thisPc = askedOnThisPc(req);
    if (token.isEmpty() && !thisPc) return refusal(QStringLiteral("session_required"), 403);
    const StreamOwner caller = StreamOwner::of(req.isThisMachine, token);
    if (desk.owner(stream.number).sameAs(caller)) return refusal(QStringLiteral("own_stream"), 409);

    const QString address = deps.addressKey ? deps.addressKey(req) : req.clientAddress;
    const QString bucket = StartPin::bucketKey(caller);
    const bool asked = !lanHttp && !thisPc && (!deps.pinAsked || deps.pinAsked());
    if (asked)
        if (const int held = pins.ladderHeldFor(bucket, address); held > 0)
            return rateLimited(held);

    // This PC joins as itself when its browser proves no key; with a proof, as
    // the session that made it, which has to hold as anywhere else.
    const bool bySession =
        !thisPc || (!token.isEmpty() && deps.pairingKey && !deps.pairingKey(token).isEmpty() &&
                    body.contains(QStringLiteral("owner_proof")));
    if (bySession && !lanHttp)
        if (auto refused = proofRefusal(proofs, deps, req, token, hostUuid, body)) return *refused;

    StreamDesk::Entry who;
    who.who = bySession ? StreamOwner::of(false, token) : StreamOwner::of(true, QString());
    who.kind = lanHttp     ? StreamRoles::Kind::PlainHttp
               : bySession ? StreamRoles::Kind::Session
                           : StreamRoles::Kind::ThisPc;
    who.address = address;
    const QString holder = bySession ? multiSessionHolderOf(token) : kThisPcHolder;

    // It types no PIN, so it is kept out by name, before its seat is looked for.
    if (lanHttp && desk.roles().sentAway(stream.number, who.who, address)) {
        Logger::info(QStringLiteral("[Join] A join refused: sent away"));
        return refusal(QStringLiteral("sent_away"), 403);
    }

    QString link;
    QString cookie;
    int slot = desk.slotOf(stream.number, who.who);
    if (slot >= 0) {
        // The seat it holds on this stream: the same one again, and the PIN stays.
        if (!share.reissueBound(slot, link, cookie))
            return refusal(QStringLiteral("room_full"), 503);
        if (lanHttp && !deps.keepLanSeat(token, slot, cookie)) {
            share.deactivate(slot, ShareManager::EndReason::GuestLeft);
            return refusal(QStringLiteral("room_full"), 503);
        }
        Logger::info(QStringLiteral("[Join] Slot %1 handed back to its holder on host %2")
                         .arg(slot)
                         .arg(hostUuid));
        return seatAnswer(slot, link, cookie, lanHttp);
    }

    // In a booth never above the ceiling; the level goes with the stream.
    who.level = desk.roles().entryLevel(stream.number, who.who,
                                        req.adminLocked ? ceilingOf(deps) : QStringLiteral("full"));
    const auto open = [&]() -> int {
        // One seat a host for each device: the one it had on another stream
        // there goes.
        if (const int other = share.boothSeatOf(hostUuid, holder); other >= 0) {
            if (deps.endSeat)
                deps.endSeat(other);
            else
                share.deactivate(other, ShareManager::EndReason::GuestLeft);
        }
        const int seat = share.freeSlot();
        if (seat < 0) return -1;
        QString label = !bySession         ? QSysInfo::machineHostName()
                        : deps.machineName ? deps.machineName(token)
                                           : QString();
        if (label.trimmed().isEmpty()) label = QStringLiteral("Guest %1").arg(seat - 1);
        if (!share.activateBound(seat, hostUuid, stream.appId,
                                 multiSessionPermissionsFor(who.level), label,
                                 req.headers.value(QStringLiteral("user-agent")), link, cookie))
            return -1;
        share.markHolder(seat, holder);
        share.markEntry(seat, who.level, address);
        if (lanHttp) share.markPlainHttp(seat);
        share.setSeatOwner(seat, desk.owner(stream.number));
        if (lanHttp && !deps.keepLanSeat(token, seat, cookie)) {
            share.deactivate(seat, ShareManager::EndReason::GuestLeft);
            return -1;
        }
        return seat;
    };
    StreamPins::Ask ask;
    ask.typed = body.value(QStringLiteral("pin")).toString();
    ask.sessionKey = bucket;
    ask.addressKey = address;
    ask.asked = asked;
    const StreamPins::Outcome outcome = desk.enter(stream.number, who, ask, open);
    switch (outcome.result) {
    case StreamPins::Result::Entered: break;
    case StreamPins::Result::RateLimited: return rateLimited(outcome.lockoutSeconds);
    case StreamPins::Result::Changed: return refusal(QStringLiteral("pin_changed"), 401);
    case StreamPins::Result::NoStream: return refusal(QStringLiteral("no_stream"), 409);
    case StreamPins::Result::NoSeat: return refusal(QStringLiteral("room_full"), 503);
    case StreamPins::Result::Wrong:
        if (outcome.redrawn)
            Logger::info(QStringLiteral("[Join] Too many wrong tries: the stream's PIN is drawn "
                                        "again"));
        return answer(QJsonObject{{QStringLiteral("error"), QStringLiteral("pin_invalid")},
                                  {QStringLiteral("remaining"), outcome.remainingAttempts},
                                  {QStringLiteral("lockout_seconds"), outcome.lockoutSeconds}},
                      401);
    }
    slot = desk.slotOf(stream.number, who.who);
    if (slot < 0) return refusal(QStringLiteral("room_full"), 503);
    Logger::info(QStringLiteral("[Join] Slot %1 joined the stream on host %2 (%3%4)")
                     .arg(slot)
                     .arg(hostUuid, who.level,
                          lanHttp      ? QStringLiteral(", plain HTTP")
                          : !bySession ? QStringLiteral(", this PC")
                                       : QString()));
    return seatAnswer(slot, link, cookie, lanHttp);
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
                                               const QString& hostUuid, bool booth)
{
    const QString holder = multiSessionHolderOf(sessionToken);
    // In a booth, everything is set before anyone comes: a device that joined
    // shares nothing, at any level.
    if (booth) {
        if (!share.holdsJoinedSeat(hostUuid, holder)) return std::nullopt;
        return refusal(QStringLiteral("joined_booth"), 403);
    }
    // Elsewhere a seat below "full" shares nothing: no invitation, no link address.
    if (!share.holdsSeatBelowFull(hostUuid, holder)) return std::nullopt;
    return refusal(QStringLiteral("joined_level"), 403);
}

void registerJoinRoutes(RestRouter& router, ShareManager& share, MultiSessionPin& pins,
                        OwnerProof& proofs, JoinedLevels& levels, JoinRoutesDeps deps)
{
    // In this order, and nothing further once one says no: the key, the
    // stream, the session, the caller's buckets, its proof, then the PIN. A
    // refusal before the PIN never touches the PIN's count.
    router.post(QStringLiteral("/api/hosts/:id/join"), [&share, &pins, &proofs, &levels,
                                                        deps](const HttpRequest& req) {
        // Quitting: no stream starts, nothing is touched (QuitRefusal.h).
        if (mw::quitting()) return mw::quittingRefusal();
        // Several devices on one stream is off: no such route.
        if (!req.multiSession) return refusal(QStringLiteral("not_found"), 404);
        const QString hostUuid = req.pathParams.value(QStringLiteral("id"));
        if (hostUuid.isEmpty()) return refusal(QStringLiteral("host_required"), 400);
        const QJsonObject body = QJsonDocument::fromJson(req.body).object();
        if (deps.desk) return joinByItsOwnPin(req, share, pins, proofs, deps, hostUuid, body);
        const int appId = body.value(QStringLiteral("app_id")).toInt(-1);
        const JoinRoutesDeps::Stream stream =
            deps.ownerStream ? deps.ownerStream(hostUuid, appId) : JoinRoutesDeps::Stream{};
        // A host that gives each device its own session has no stream of
        // somebody else's to join: said plainly.
        if (!stream.supported) return refusal(QStringLiteral("multi_session_unsupported"), 409);
        if (!stream.live) return refusal(QStringLiteral("no_stream"), 409);

        // A TV on plain HTTP holds its seat by its own session, and the
        // server keeps the seat's cookie for it: without either, no seat.
        const bool lanHttp = req.lanHttp;
        if (lanHttp && (!deps.lanHttpToken || !deps.keepLanSeat))
            return refusal(QStringLiteral("not_found"), 404);
        const QString token = lanHttp             ? deps.lanHttpToken(req)
                              : deps.sessionToken ? deps.sessionToken(req)
                                                  : QString();
        // A seat is held by a session: this machine without one, or a
        // caller with none, has nothing to hold it by. The gate's answer
        // offers a Join by the same test (MultiSessionGate::joinOffered).
        if (!MultiSessionGate::joinOffered(token))
            return refusal(QStringLiteral("session_required"), 403);
        const StreamOwner caller = StreamOwner::of(req.isThisMachine, token);
        if (stream.owner.sameAs(caller)) return refusal(QStringLiteral("own_stream"), 409);

        const QString address = deps.addressKey ? deps.addressKey(req) : req.clientAddress;
        // Sent away from this stream by its owner: not again while it lasts,
        // by the same session or from the same address. Before the PIN and
        // before a seat is handed back.
        const QString holder = multiSessionHolderOf(token);
        if (levels.isSentAway(hostUuid, stream.owner, holder, address)) {
            Logger::info(QStringLiteral("[Join] A join refused: sent away"));
            return refusal(QStringLiteral("sent_away"), 403);
        }
        // Counted under the same key as a start's tries (StartPin::bucketKey):
        // one count for both.
        const QString bucket = StartPin::bucketKey(caller);
        if (const int held = pins.heldFor(bucket, address); held > 0) return rateLimited(held);
        // Its key proves a browser; a TV's session, valid at its address on
        // the list, stands for it, and the PIN is not asked of it.
        if (!lanHttp) {
            if (auto refused = proofRefusal(proofs, deps, req, token, hostUuid, body))
                return *refused;
        }

        // This server's administrator types no PIN, after every check above.
        const bool ephemeral = !deps.isEphemeral || deps.isEphemeral(token);
        const bool waived = StartPin::waivedFor(req, caller, ephemeral);
        const QString pin = deps.pin && !lanHttp && !waived ? deps.pin() : QString();
        if (!pin.isEmpty()) {
            const MultiSessionPin::Outcome outcome =
                pins.check(pin, body.value(QStringLiteral("pin")).toString(), bucket, address);
            if (outcome.result == MultiSessionPin::Result::RateLimited)
                return rateLimited(outcome.lockoutSeconds);
            if (outcome.shutForEveryone)
                Logger::warning(QStringLiteral("[JoinPin] too many wrong tries: starts held %1 s")
                                    .arg(outcome.lockoutSeconds));
            if (outcome.result != MultiSessionPin::Result::Ok) {
                return answer(
                    QJsonObject{{QStringLiteral("error"), QStringLiteral("pin_invalid")},
                                {QStringLiteral("remaining"), outcome.remainingAttempts},
                                {QStringLiteral("lockout_seconds"), outcome.lockoutSeconds}},
                    401);
            }
        }

        // One seat per session on a stream: the same one again, never a second.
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
            // Every input, as the one who started the stream; in a booth, the
            // level its owner chose for the next ones, never above the ceiling.
            const QString level = req.adminLocked
                                      ? levels.levelFor(hostUuid, stream.owner, ceilingOf(deps))
                                      : QStringLiteral("full");
            QString label = deps.machineName ? deps.machineName(token) : QString();
            if (label.trimmed().isEmpty()) label = QStringLiteral("Guest %1").arg(slot - 1);
            const QString agent = req.headers.value(QStringLiteral("user-agent"));
            if (!share.activateBound(slot, hostUuid, stream.appId,
                                     multiSessionPermissionsFor(level), label, agent, link, cookie))
                return refusal(QStringLiteral("room_full"), 503);
            share.markHolder(slot, holder);
            share.markEntry(slot, level, address);
            if (lanHttp) share.markPlainHttp(slot);
            Logger::info(
                QStringLiteral("[Join] Slot %1 joined the stream on host %2 (%3%4)")
                    .arg(slot)
                    .arg(hostUuid, level, lanHttp ? QStringLiteral(", plain HTTP") : QString()));
        }
        // Whose stream the seat is on, for the multi-session gate.
        share.setSeatOwner(slot, stream.owner);

        // The seat's cookie stays with the server, for this TV's own requests;
        // kept nowhere, the seat goes at once.
        if (lanHttp && !deps.keepLanSeat(token, slot, cookie)) {
            share.deactivate(slot, ShareManager::EndReason::GuestLeft);
            return refusal(QStringLiteral("room_full"), 503);
        }
        return seatAnswer(slot, link, cookie, lanHttp);
    });

    // The level of the devices that join a booth's stream, for the one who
    // started it. A read: no proof, nothing secret in it.
    router.get(QStringLiteral("/api/hosts/:id/joined"),
               [&share, &levels, deps](const HttpRequest& req) {
                   StreamOwnerCall call;
                   if (auto refused = streamOwnerRefusal(req, deps, false, call)) return *refused;
                   return levelsAnswer(share, levels, deps, call);
               });

    // The level the next devices that join get. Written last, once every check
    // has held.
    router.post(QStringLiteral("/api/hosts/:id/joined/level"),
                [&share, &proofs, &levels, deps](const HttpRequest& req) {
                    StreamOwnerCall call;
                    if (auto refused = streamOwnerRefusal(req, deps, true, call, Where::BoothOnly))
                        return *refused;
                    const QJsonObject body = QJsonDocument::fromJson(req.body).object();
                    if (auto refused = proofRefusal(proofs, deps, req, call.token, call.hostUuid,
                                                    body, kLevelAction))
                        return *refused;
                    QString level;
                    if (auto refused = levelRefusal(body, deps, level)) return *refused;
                    if (!levels.choose(call.hostUuid, call.caller, level))
                        return refusal(QStringLiteral("not_owner"), 403);
                    Logger::info(QStringLiteral("[Join] Devices joining the stream on host %1 "
                                                "now get %2")
                                     .arg(call.hostUuid, level));
                    return levelsAnswer(share, levels, deps, call);
                });

    // One seat's level, while its device plays: its worker hears it at once
    // (ShareManager::setPermissions). Only a seat of this owner's stream on
    // this host; any other answers the same 404, whatever it is.
    router.post(QStringLiteral("/api/hosts/:id/joined/:slot/level"), [&share, &proofs, &levels,
                                                                      deps](
                                                                         const HttpRequest& req) {
        StreamOwnerCall call;
        if (auto refused = streamOwnerRefusal(req, deps, true, call)) return *refused;
        const QJsonObject body = QJsonDocument::fromJson(req.body).object();
        if (auto refused =
                proofRefusal(proofs, deps, req, call.token, call.hostUuid, body, kLevelAction))
            return *refused;
        QString level;
        if (auto refused = levelRefusal(body, deps, level)) return *refused;
        const int slot = ownedSeat(share, req.pathParams.value(QStringLiteral("slot")), call);
        if (slot < 0) return refusal(QStringLiteral("not_found"), 404);
        // Outside a booth a seat's level only comes down: never above the one
        // it joined at.
        if (!call.booth && !JoinedLevels::within(level, share.entryLevel(slot)))
            return refusal(QStringLiteral("above_join_level"), 400);
        if (!share.setPermissions(slot, multiSessionPermissionsFor(level)))
            return refusal(QStringLiteral("not_found"), 404);
        Logger::info(
            QStringLiteral("[Join] Slot %1 on host %2 now %3").arg(slot).arg(call.hostUuid, level));
        return levelsAnswer(share, levels, deps, call);
    });

    // Outside a booth, the owner of a stream sends a device that joined it
    // away: its seat ends at once, and neither its session nor its address
    // joins that stream again while it lasts. Only a seat of this owner's
    // stream on this host; any other answers the same 404.
    router.post(
        QStringLiteral("/api/hosts/:id/joined/:slot/send-away"),
        [&share, &proofs, &levels, deps](const HttpRequest& req) {
            StreamOwnerCall call;
            if (auto refused = streamOwnerRefusal(req, deps, true, call, Where::OutsideOnly))
                return *refused;
            const QJsonObject body = QJsonDocument::fromJson(req.body).object();
            const QString slotText = req.pathParams.value(QStringLiteral("slot"));
            // The proof is signed for this seat: one made for another
            // seat never holds here.
            if (auto refused =
                    proofRefusal(proofs, deps, req, call.token, call.hostUuid, body,
                                 QString::fromLatin1(OwnerProof::kSendAwayAction), slotText))
                return *refused;
            const int slot = ownedSeat(share, slotText, call);
            if (slot < 0) return refusal(QStringLiteral("not_found"), 404);
            // Kept first: nothing can join again between the steps.
            if (!levels.sendAway(call.hostUuid, call.caller, share.holderOf(slot),
                                 share.entryAddress(slot)))
                return refusal(QStringLiteral("not_found"), 404);
            if (deps.endSeat) {
                deps.endSeat(slot);
            } else {
                share.deactivate(slot, ShareManager::EndReason::OwnerToggle);
            }
            Logger::info(
                QStringLiteral("[Join] Slot %1 on host %2 sent away").arg(slot).arg(call.hostUuid));
            return levelsAnswer(share, levels, deps, call);
        });
}
