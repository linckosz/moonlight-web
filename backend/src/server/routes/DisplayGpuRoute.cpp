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

#include "server/routes/DisplayGpuRoute.h"

#include "common/Logger.h"
#include "server/AppSettings.h"
#include "server/RestRouter.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <cmath>
#include <limits>
#include <utility>

void registerDisplayGpuRoute(RestRouter& router, AppSettings& appSettings, DisplayGpuDeps deps)
{
    // Under the host's own path, so a booth (--noadmin) refuses it like every
    // host route it does not play on.
    router.post("/api/hosts/:id/display-gpu", [&appSettings,
                                               deps = std::move(deps)](const HttpRequest& req) {
        if (!req.isLocal)
            return HttpResponse::error(
                403, "Only the host's administrator chooses the GPU that encodes a display");
        if (req.pathParams.value("id") != deps.hostUuid)
            return HttpResponse::error(404, "Only this PC's own host has display cards");
        if (!deps.offered())
            return HttpResponse::error(400, "The GPU that encodes a display is chosen on Windows");
        const QJsonDocument doc = QJsonDocument::fromJson(req.body);
        const QJsonObject body = doc.object();
        const QJsonValue appIdValue = body.value("appId");
        const QJsonValue gpu = body.value("gpu");
        const double appIdNumber = appIdValue.toDouble(-1);
        if (!doc.isObject() || !appIdValue.isDouble() || appIdNumber < 1 ||
            appIdNumber > std::numeric_limits<int>::max() || appIdNumber != std::floor(appIdNumber))
            return HttpResponse::error(400, "appId must name a display's card");
        if (!gpu.isNull() && !AppSettings::isEncodeGpuRef(gpu))
            return HttpResponse::error(400, "gpu must be {name, number} or null");
        const int appId = static_cast<int>(appIdNumber);
        const std::optional<DisplayGpuDeps::Card> card = deps.cardFor(appId);
        if (!card || card->key.isEmpty())
            return HttpResponse::error(404, "No such display on this PC now");
        if (!gpu.isNull() && !card->options.contains(gpu))
            return HttpResponse::error(409, "That GPU cannot encode this display");
        appSettings.setDisplayEncodeGpu(card->key, gpu.toObject());
        const QJsonObject stored = appSettings.displayEncodeGpu(card->key);
        // The GPU alone: a display's key is its monitor's device path.
        Logger::info(QStringLiteral("[HostApp] a display encoded by %1 from its next start")
                         .arg(stored.isEmpty()
                                  ? QStringLiteral("Auto")
                                  : QStringLiteral("%1 #%2").arg(
                                        stored.value("name").toString(),
                                        QString::number(stored.value("number").toInt()))));
        return HttpResponse::json(QJsonObject{
            {"appId", appId},
            {"gpu", stored.isEmpty() ? QJsonValue() : QJsonValue(stored)},
        });
    });
}

void addEncodeGpu(QJsonObject& cfg, const AppSettings& appSettings, const QString& displayKey,
                  bool offered)
{
    cfg.remove("encodeGpuName");
    cfg.remove("encodeGpuNumber");
    if (!offered) return;
    const QJsonObject chosen = appSettings.displayEncodeGpu(displayKey);
    if (chosen.isEmpty()) return;
    cfg["encodeGpuName"] = chosen.value("name").toString();
    cfg["encodeGpuNumber"] = chosen.value("number").toInt();
}
