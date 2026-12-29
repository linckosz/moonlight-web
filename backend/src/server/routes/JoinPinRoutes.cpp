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

#include "server/routes/JoinPinRoutes.h"

#include "common/Logger.h"
#include "common/Types.h"
#include "server/RestRouter.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <optional>

namespace {

HttpResponse answer(const QJsonObject& obj, int status = 200)
{
    HttpResponse resp = HttpResponse::json(obj, status);
    // A PIN: nothing of it may be kept anywhere.
    resp.headers[QStringLiteral("Cache-Control")] = QStringLiteral("no-store");
    return resp;
}

HttpResponse refusal(const QString& error, int status)
{
    return answer(QJsonObject{{QStringLiteral("error"), error}}, status);
}

/// The refusal for @p req, or nothing when it may go on. A read: the
/// administrator of this machine, or under --noadmin the local channel only.
/// A write: the administrator, never under --noadmin.
std::optional<HttpResponse> refusalFor(const HttpRequest& req, bool write)
{
    if (req.adminLocked) {
        if (write || !req.localChannel) return refusal(QStringLiteral("admin_locked"), 403);
        return std::nullopt;
    }
    if (!req.isLocal) return refusal(QStringLiteral("forbidden"), 403);
    return std::nullopt;
}

QString from(const HttpRequest& req)
{
    return req.localChannel ? QStringLiteral("command line") : QStringLiteral("admin page");
}

/// {enabled, pin}, the code only while the switch is on; 500 when the code
/// could not be stored. {enabled, per_stream} where each stream has its own.
HttpResponse state(const JoinPinRoutesDeps& deps)
{
    const bool on = deps.enabled();
    QJsonObject obj{{QStringLiteral("enabled"), on}};
    if (deps.perStream) {
        obj[QStringLiteral("per_stream")] = true;
        return answer(obj);
    }
    if (on) {
        const QString code = deps.code();
        if (code.isEmpty()) return refusal(QStringLiteral("not_saved"), 500);
        obj[QStringLiteral("pin")] = code;
    }
    return answer(obj);
}

} // namespace

void registerJoinPinRoutes(RestRouter& router, JoinPinRoutesDeps deps)
{
    router.get(QStringLiteral("/api/admin/join-pin"), [deps](const HttpRequest& req) {
        if (auto refused = refusalFor(req, false)) return *refused;
        if (!deps.shown()) return refusal(QStringLiteral("not_found"), 404);
        return state(deps);
    });

    router.post(QStringLiteral("/api/admin/join-pin"), [deps](const HttpRequest& req) {
        if (auto refused = refusalFor(req, true)) return *refused;
        if (!deps.shown()) return refusal(QStringLiteral("not_found"), 404);
        const QJsonValue v =
            QJsonDocument::fromJson(req.body).object().value(QStringLiteral("enabled"));
        if (!v.isBool()) return refusal(QStringLiteral("enabled_required"), 400);
        const bool on = v.toBool();
        if (on != deps.enabled()) {
            deps.setEnabled(on);
            if (deps.enabled() != on) return refusal(QStringLiteral("not_saved"), 500);
            Logger::info(QStringLiteral("[JoinPin] %1 (%2)")
                             .arg(on ? QStringLiteral("on") : QStringLiteral("off"), from(req)));
        }
        return state(deps);
    });

    router.post(QStringLiteral("/api/admin/join-pin/regenerate"), [deps](const HttpRequest& req) {
        if (auto refused = refusalFor(req, true)) return *refused;
        if (!deps.shown()) return refusal(QStringLiteral("not_found"), 404);
        if (deps.perStream) return refusal(QStringLiteral("per_stream"), 409);
        if (deps.regenerate().isEmpty()) return refusal(QStringLiteral("not_saved"), 500);
        // The wrong tries were at the old code: everybody may try again. A
        // session's or an address's own count stays.
        deps.resetEveryone();
        Logger::info(QStringLiteral("[JoinPin] regenerated (%1)").arg(from(req)));
        return state(deps);
    });
}
