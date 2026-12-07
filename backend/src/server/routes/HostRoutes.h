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

#include <QJsonObject>

#include <functional>
#include <optional>

class HttpServer;
class ComputerManager;

/// Where each device has a seat of its own, whether the request may list the
/// apps of the seat it names (@p rawUid, as sent): nothing when it may, the
/// refusal otherwise (SeatClaims, main.cpp).
using AppsSeatRefusal = std::function<std::optional<HttpResponse>(
    const HttpRequest& req, const QString& hostUuid, const QString& rawUid)>;

/// What the host list says of the streams on a host for this request, beside
/// the host's own fields: how many other devices stream it and whether this
/// request may end them (others_streaming, stop_offered), or nothing
/// (main.cpp, hostStreamsSeen). Read only: it decides and writes nothing.
using HostStreamsSeen = std::function<QJsonObject(const HttpRequest& req, const QString& hostUuid)>;

/// Register host discovery / pairing / app-list / box-art routes.
void registerHostRoutes(HttpServer& server, ComputerManager& computerManager,
                        AppsSeatRefusal appsSeatRefusal = {}, HostStreamsSeen hostStreamsSeen = {});
