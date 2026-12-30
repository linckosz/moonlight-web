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

/// What a proof checked to is answered: nullopt when it holds, the refusal
/// otherwise. @p what was asked, for the log of one that does not hold.
std::optional<HttpResponse> proofAnswer(OwnerProof::Result result, const JoinRoutesDeps& deps,
                                        const HttpRequest& req, const QString& what)
{
    switch (result) {
    case OwnerProof::Result::Ok: return std::nullopt;
    case OwnerProof::Result::NoKey: return refusal(QStringLiteral("pairing_key_required"), 403);
    case OwnerProof::Result::Missing: return refusal(QStringLiteral("owner_proof_required"), 403);
    case OwnerProof::Result::Refused: break;
    }
    if (deps.reportAuthFailure) deps.reportAuthFailure(req.clientAddress);
    Logger::warning(QStringLiteral("[Join] %1 refused: its key proof does not hold").arg(what));
    return refusal(QStringLiteral("owner_proof_refused"), 403);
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
    return proofAnswer(r, deps, req,
                       action == kJoinAction    ? QStringLiteral("A join")
                       : action == kLevelAction ? QStringLiteral("A level change")
                                                : QStringLiteral("A send-away"));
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

/// Whether @p req comes as the session of @p token: from anywhere but this PC,
/// and from this PC when its browser signs with a key it has. It comes as this
/// PC otherwise, and nothing is then taken from its cookie.
bool asItsSession(const HttpRequest& req, const JoinRoutesDeps& deps, const QString& token,
                  const QJsonObject& body)
{
    if (!askedOnThisPc(req)) return true;
    return !token.isEmpty() && deps.pairingKey && !deps.pairingKey(token).isEmpty() &&
           body.contains(QStringLiteral("owner_proof"));
}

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
    const bool bySession = asItsSession(req, deps, token, body);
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

// Running a stream that has a PIN of its own. What a caller may do is worked
// out by StreamRoles on each request, from the session its proof holds for.

/// What such a route was asked, by whom, and about which device.
struct RoleCall
{
    QString hostUuid;
    StreamDesk::Number stream = 0;
    StreamCaller caller;
    /// The device the path names, 0 and -1 on a route about none.
    StreamRoles::Seat seat = 0;
    int slot = -1;
};

/// The checks these routes make first: a TV on plain HTTP, quitting (a write
/// only), the key, the host.
std::optional<HttpResponse> roleDoor(const HttpRequest& req, bool write, RoleCall& out)
{
    if (req.lanHttp) return refusal(QStringLiteral("plain_http"), 403);
    if (write && mw::quitting()) return mw::quittingRefusal();
    if (!req.multiSession) return refusal(QStringLiteral("not_found"), 404);
    out.hostUuid = req.pathParams.value(QStringLiteral("id"));
    if (out.hostUuid.isEmpty()) return refusal(QStringLiteral("host_required"), 400);
    out.caller.thisPc = askedOnThisPc(req);
    out.caller.booth = req.adminLocked;
    return std::nullopt;
}

/// The checks of one that changes something, or reads the PIN, after roleDoor:
/// a session or this PC, the stream the page names, the proof of @p action with
/// its @p value on that very stream, and with @p onDevice the device: one of
/// that stream, signed for by its number, and the one in the seat the path
/// names when it names one.
std::optional<HttpResponse> roleRefusal(const HttpRequest& req, OwnerProof& proofs,
                                        const JoinRoutesDeps& deps, const QJsonObject& body,
                                        const char* action, const QString& value, bool onDevice,
                                        RoleCall& out)
{
    StreamDesk& desk = *deps.desk;
    const QString token = deps.sessionToken ? deps.sessionToken(req) : QString();
    if (token.isEmpty() && !out.caller.thisPc)
        return refusal(QStringLiteral("session_required"), 403);

    OwnerProof::StreamAct act;
    act.action = QString::fromLatin1(action);
    act.value = value;
    act.hostUuid = out.hostUuid;
    act.stream = body.value(QStringLiteral("stream")).toString();
    if (onDevice) {
        act.seat = body.value(QStringLiteral("seat")).toString();
        if (StreamDesk::numbered(act.seat) == 0) return refusal(QStringLiteral("not_found"), 404);
    }
    out.stream = desk.named(act.stream, out.hostUuid);
    if (out.stream == 0) return refusal(QStringLiteral("no_stream"), 409);

    if (asItsSession(req, deps, token, body)) {
        const OwnerProof::Result r = proofs.checkStream(
            token, deps.pairingKey ? deps.pairingKey(token) : QByteArray(),
            deps.hostKeyId ? deps.hostKeyId() : QString(), act,
            body.value(QStringLiteral("owner_proof")).toObject(), deps.nowMs ? deps.nowMs() : 0);
        if (auto refused =
                proofAnswer(r, deps, req, QStringLiteral("A stream's '%1'").arg(act.action)))
            return refused;
        out.caller.session = token;
    }
    if (!onDevice) return std::nullopt;

    const bool bySeat = req.pathParams.contains(QStringLiteral("slot"));
    const QString slotText = req.pathParams.value(QStringLiteral("slot"));
    if (bySeat && !RequestGuard::isSeatNumber(slotText))
        return refusal(QStringLiteral("not_found"), 404);
    const StreamRoles::Seat seat = StreamDesk::numbered(act.seat);
    for (const StreamDesk::Seated& s : desk.seats(out.stream)) {
        if (s.device.seat != seat || (bySeat && s.slot != slotText.toInt())) continue;
        out.seat = seat;
        out.slot = s.slot;
    }
    if (out.seat == 0) return refusal(QStringLiteral("not_found"), 404);
    return std::nullopt;
}

/// What the roles said, as an answer: nullopt when it is done.
std::optional<HttpResponse> roleSaid(StreamRoles::Answer said)
{
    switch (said) {
    case StreamRoles::Answer::Done: return std::nullopt;
    case StreamRoles::Answer::NotAllowed: return refusal(QStringLiteral("not_owner"), 403);
    case StreamRoles::Answer::NoSeat: return refusal(QStringLiteral("not_found"), 404);
    case StreamRoles::Answer::Ineligible: return refusal(QStringLiteral("not_eligible"), 409);
    case StreamRoles::Answer::AboveLimit: return refusal(QStringLiteral("above_join_level"), 400);
    case StreamRoles::Answer::LastOwner: return refusal(QStringLiteral("last_owner"), 409);
    }
    return refusal(QStringLiteral("not_owner"), 403);
}

/// The highest level an owner may give the device of seat @p slot, but for
/// what the roles say: the ceiling, and outside a booth the level it joined at.
/// The one who started the stream (-1) has the ceiling: it came in with every
/// input.
QString seatCeiling(ShareManager& share, const JoinRoutesDeps& deps, const RoleCall& call, int slot)
{
    const QString ceiling = ceilingOf(deps);
    if (call.caller.booth || slot < 0) return ceiling;
    return JoinedLevels::both(ceiling, share.entryLevel(slot));
}

/// What @p call's caller is told of the stream: what it may do there; and, for
/// an owner, the stream's number, the PIN's generation, never the PIN, and the
/// other devices on it, the one that started it included.
HttpResponse roleAnswer(ShareManager& share, const JoinRoutesDeps& deps, const RoleCall& call)
{
    StreamDesk& desk = *deps.desk;
    StreamRoles& roles = desk.roles();
    // First: a PIN asked again after it was not is drawn again.
    const bool asked = !deps.pinAsked || deps.pinAsked();
    const StreamRights may = roles.rights(call.stream, call.caller);
    QJsonObject out{
        {QStringLiteral("booth"), call.caller.booth},
        {QStringLiteral("per_stream"), true},
        {QStringLiteral("rights"), QJsonObject{{QStringLiteral("read_pin"), may.readPin},
                                               {QStringLiteral("new_pin"), may.newPin},
                                               {QStringLiteral("name_owner"), may.nameOwner},
                                               {QStringLiteral("remove"), may.remove},
                                               {QStringLiteral("lower"), may.lower},
                                               {QStringLiteral("give_link"), may.giveLink}}}};
    if (!may.remove) return answer(out);
    out[QStringLiteral("stream")] = StreamDesk::written(call.stream);
    out[QStringLiteral("generation")] = static_cast<qint64>(desk.generation(call.stream));
    out[QStringLiteral("pin_asked")] = asked;

    const QString ceiling = ceilingOf(deps);
    out[QStringLiteral("ceiling")] = roles.highestLevel(call.stream, call.caller, ceiling);
    out[QStringLiteral("default_level")] = roles.entryLevel(call.stream, StreamOwner{}, ceiling);
    const QList<ShareManager::SlotStatus> rows = share.status();
    QJsonArray seats;
    for (const StreamDesk::Seated& s : desk.seats(call.stream)) {
        if (call.caller.is(s.who)) continue;
        const bool thisPc = s.device.kind == StreamRoles::Kind::ThisPc;
        const bool plainHttp = s.device.kind == StreamRoles::Kind::PlainHttp;
        QJsonObject seat{{QStringLiteral("slot"), s.slot},
                         {QStringLiteral("seat"), StreamDesk::written(s.device.seat)},
                         {QStringLiteral("plain_http"), plainHttp},
                         {QStringLiteral("this_pc"), thisPc},
                         {QStringLiteral("starter"), s.device.starter},
                         {QStringLiteral("owner"), s.device.owner},
                         {QStringLiteral("owner_awaited"), s.device.awaited},
                         {QStringLiteral("present"), s.device.present},
                         {QStringLiteral("may_own"), !plainHttp && (!thisPc || s.device.starter)}};
        if (s.slot < 0) {
            // The one who started the stream: a level to set while it is no
            // owner.
            seat[QStringLiteral("label")] =
                thisPc || !deps.machineName ? QString() : deps.machineName(s.who.token);
            seat[QStringLiteral("level")] = s.device.level;
            if (!s.device.owner)
                seat[QStringLiteral("highest_level")] = roles.highestLevelOf(
                    call.stream, call.caller, s.device.seat, seatCeiling(share, deps, call, -1));
            seat[QStringLiteral("streaming")] = s.device.state == StreamRoles::State::Up;
            seats.append(seat);
            continue;
        }
        for (const ShareManager::SlotStatus& row : rows) {
            if (row.slot != s.slot) continue;
            seat[QStringLiteral("label")] = row.name;
            seat[QStringLiteral("level")] = row.permissions.accessLevel();
            seat[QStringLiteral("entry_level")] = share.entryLevel(s.slot);
            seat[QStringLiteral("highest_level")] = roles.highestLevelOf(
                call.stream, call.caller, s.device.seat, seatCeiling(share, deps, call, s.slot));
            seat[QStringLiteral("streaming")] = row.streaming;
            seats.append(seat);
        }
    }
    out[QStringLiteral("seats")] = seats;
    return answer(out);
}

/// GET /api/hosts/:id/joined. A read with nothing secret in it: no proof, and
/// so a session is taken from a request of this PC only when it is a live one.
HttpResponse roleOf(const HttpRequest& req, ShareManager& share, const JoinRoutesDeps& deps)
{
    RoleCall call;
    if (auto refused = roleDoor(req, false, call)) return *refused;
    const QString token = deps.sessionToken ? deps.sessionToken(req) : QString();
    if (token.isEmpty() && !call.caller.thisPc)
        return refusal(QStringLiteral("session_required"), 403);
    if (!req.isThisMachine || (deps.pairingKey && !deps.pairingKey(token).isEmpty()))
        call.caller.session = token;
    StreamDesk& desk = *deps.desk;
    call.stream = desk.streamFor(call.caller, call.hostUuid,
                                 req.queryParams.value(QStringLiteral("app_id")).toInt());
    if (call.stream == 0) return refusal(QStringLiteral("no_stream"), 409);
    // Not one of its devices: told nothing of it.
    if (!desk.roles().isOn(call.stream, call.caller))
        return refusal(QStringLiteral("not_owner"), 403);
    return roleAnswer(share, deps, call);
}

/// A device, for the log: its seat, or the one who started the stream.
QString inSeat(int slot)
{
    return slot >= 0 ? QStringLiteral("slot %1").arg(slot) : QStringLiteral("its starter");
}

/// Who asked, for the log.
QString askedBy(StreamDesk& desk, const RoleCall& call)
{
    return inSeat(desk.slotOf(call.stream, StreamOwner::of(false, call.caller.session)));
}

/// POST /api/hosts/:id/stream-pin.
HttpResponse streamPinOf(const HttpRequest& req, OwnerProof& proofs, const JoinRoutesDeps& deps)
{
    RoleCall call;
    if (auto refused = roleDoor(req, true, call)) return *refused;
    const QJsonObject body = QJsonDocument::fromJson(req.body).object();
    const QString action = body.value(QStringLiteral("action")).toString();
    const bool drawn = action == QLatin1String("new");
    if (!drawn && action != QLatin1String("read"))
        return refusal(QStringLiteral("bad_action"), 400);
    if (auto refused =
            roleRefusal(req, proofs, deps, body, drawn ? OwnerProof::kNewPin : OwnerProof::kReadPin,
                        QString(), false, call))
        return *refused;
    StreamDesk& desk = *deps.desk;
    if (deps.pinAsked) deps.pinAsked();
    if (drawn && !desk.roles().newPin(call.stream, call.caller))
        return refusal(QStringLiteral("not_owner"), 403);
    const std::optional<QString> pin = desk.roles().readPin(call.stream, call.caller);
    if (!pin) return refusal(QStringLiteral("not_owner"), 403);
    Logger::info(QStringLiteral("[Join] The PIN of a stream on host %1 %2 by %3")
                     .arg(call.hostUuid,
                          drawn ? QStringLiteral("drawn again") : QStringLiteral("read"),
                          askedBy(desk, call)));
    return answer(QJsonObject{
        {QStringLiteral("pin"), *pin},
        {QStringLiteral("generation"), static_cast<qint64>(desk.generation(call.stream))}});
}

/// POST /api/hosts/:id/stream-owner.
HttpResponse streamOwnerOf(const HttpRequest& req, ShareManager& share, OwnerProof& proofs,
                           const JoinRoutesDeps& deps)
{
    RoleCall call;
    if (auto refused = roleDoor(req, true, call)) return *refused;
    const QJsonObject body = QJsonDocument::fromJson(req.body).object();
    const QJsonValue owner = body.value(QStringLiteral("owner"));
    if (!owner.isBool()) return refusal(QStringLiteral("bad_request"), 400);
    const bool on = owner.toBool();
    if (auto refused = roleRefusal(req, proofs, deps, body,
                                   on ? OwnerProof::kNameOwner : OwnerProof::kUnnameOwner,
                                   QString(), true, call))
        return *refused;
    if (auto refused = roleSaid(deps.desk->nameOwner(call.stream, call.caller, call.seat, on)))
        return *refused;
    const auto device = deps.desk->roles().device(call.stream, call.seat);
    Logger::info(QStringLiteral("[Join] On host %1, %2 %3 the stream")
                     .arg(call.hostUuid, inSeat(call.slot),
                          !on                         ? QStringLiteral("does not own")
                          : device && device->awaited ? QStringLiteral("once back owns")
                                                      : QStringLiteral("owns")));
    return roleAnswer(share, deps, call);
}

/// POST /api/hosts/:id/joined/:slot/send-away, and POST
/// /api/hosts/:id/stream-stop, which names any device of the stream: its
/// streams, its seat and its links go in the pass its right does
/// (StreamDesk::remove).
HttpResponse removeDevice(const HttpRequest& req, ShareManager& share, OwnerProof& proofs,
                          const JoinRoutesDeps& deps)
{
    RoleCall call;
    if (auto refused = roleDoor(req, true, call)) return *refused;
    const QJsonObject body = QJsonDocument::fromJson(req.body).object();
    if (auto refused =
            roleRefusal(req, proofs, deps, body, OwnerProof::kRemove, QString(), true, call))
        return *refused;
    if (auto refused = roleSaid(deps.desk->remove(call.stream, call.caller, call.seat)))
        return *refused;
    Logger::info(
        QStringLiteral("[Join] On host %1, %2 sent away").arg(call.hostUuid, inSeat(call.slot)));
    return roleAnswer(share, deps, call);
}

/// POST /api/hosts/:id/joined/level, for the devices to come, in a booth only:
/// elsewhere they have every input the stream's owners give.
HttpResponse nextLevelOf(const HttpRequest& req, ShareManager& share, OwnerProof& proofs,
                         const JoinRoutesDeps& deps)
{
    RoleCall call;
    if (auto refused = roleDoor(req, true, call)) return *refused;
    if (!req.adminLocked) return refusal(QStringLiteral("not_found"), 404);
    const QJsonObject body = QJsonDocument::fromJson(req.body).object();
    QString level;
    if (auto refused = levelRefusal(body, deps, level)) return *refused;
    if (auto refused = roleRefusal(req, proofs, deps, body, OwnerProof::kLevel, level, false, call))
        return *refused;
    const StreamRoles::Answer said =
        deps.desk->roles().chooseLevel(call.stream, call.caller, level, ceilingOf(deps));
    if (said == StreamRoles::Answer::AboveLimit)
        return refusal(QStringLiteral("above_ceiling"), 400);
    if (auto refused = roleSaid(said)) return *refused;
    Logger::info(QStringLiteral("[Join] Devices joining the stream on host %1 get %2")
                     .arg(call.hostUuid, level));
    return roleAnswer(share, deps, call);
}

/// POST /api/hosts/:id/joined/:slot/level, and POST /api/hosts/:id/stream-level,
/// which names any device of the stream: the roles first, which keep it for when
/// the device comes back, then the seat, whose worker hears it at once. The
/// workers of the one who started the stream hear it from StreamDesk::setLevel.
HttpResponse seatLevelOf(const HttpRequest& req, ShareManager& share, OwnerProof& proofs,
                         const JoinRoutesDeps& deps)
{
    RoleCall call;
    if (auto refused = roleDoor(req, true, call)) return *refused;
    const QJsonObject body = QJsonDocument::fromJson(req.body).object();
    QString level;
    if (auto refused = levelRefusal(body, deps, level)) return *refused;
    if (auto refused = roleRefusal(req, proofs, deps, body, OwnerProof::kLevel, level, true, call))
        return *refused;
    if (auto refused = roleSaid(deps.desk->setLevel(call.stream, call.caller, call.seat, level,
                                                    seatCeiling(share, deps, call, call.slot))))
        return *refused;
    if (call.slot >= 0 && !share.setPermissions(call.slot, multiSessionPermissionsFor(level)))
        return refusal(QStringLiteral("not_found"), 404);
    Logger::info(QStringLiteral("[Join] On host %1, %2 gets %3")
                     .arg(call.hostUuid, inSeat(call.slot), level));
    return roleAnswer(share, deps, call);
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
                   if (deps.desk) return roleOf(req, share, deps);
                   StreamOwnerCall call;
                   if (auto refused = streamOwnerRefusal(req, deps, false, call)) return *refused;
                   return levelsAnswer(share, levels, deps, call);
               });

    // The level the next devices that join get. Written last, once every check
    // has held.
    router.post(QStringLiteral("/api/hosts/:id/joined/level"),
                [&share, &proofs, &levels, deps](const HttpRequest& req) {
                    if (deps.desk) return nextLevelOf(req, share, proofs, deps);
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
        if (deps.desk) return seatLevelOf(req, share, proofs, deps);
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
            if (deps.desk) return removeDevice(req, share, proofs, deps);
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

    // The PIN of a stream, and its owners: where each stream has its own.
    router.post(QStringLiteral("/api/hosts/:id/stream-pin"),
                [&proofs, deps](const HttpRequest& req) {
                    if (!deps.desk) return refusal(QStringLiteral("not_found"), 404);
                    return streamPinOf(req, proofs, deps);
                });
    router.post(QStringLiteral("/api/hosts/:id/stream-owner"),
                [&share, &proofs, deps](const HttpRequest& req) {
                    if (!deps.desk) return refusal(QStringLiteral("not_found"), 404);
                    return streamOwnerOf(req, share, proofs, deps);
                });
    router.post(QStringLiteral("/api/hosts/:id/stream-stop"),
                [&share, &proofs, deps](const HttpRequest& req) {
                    if (!deps.desk) return refusal(QStringLiteral("not_found"), 404);
                    return removeDevice(req, share, proofs, deps);
                });
    router.post(QStringLiteral("/api/hosts/:id/stream-level"),
                [&share, &proofs, deps](const HttpRequest& req) {
                    if (!deps.desk) return refusal(QStringLiteral("not_found"), 404);
                    return seatLevelOf(req, share, proofs, deps);
                });
}
