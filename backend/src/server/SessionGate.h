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

#include <QString>

namespace SessionGate {

/// The API paths a request reaches without a MoonlightWeb session, whoever
/// sends it: the health probe, sign-in, and a guest's own routes under
/// /api/share/player/, which check the guest's mw_player cookie themselves.
/// Every other /api/ path, the sharing board's included, asks for a session
/// (HttpServer::processRequest; the host machine and /api/server/hostname
/// have exemptions of their own there).
inline bool openWithoutSession(const QString& path)
{
    return path == QLatin1String("/api/health") || path.startsWith(QLatin1String("/api/auth/")) ||
           path.startsWith(QLatin1String("/api/share/player/"));
}

} // namespace SessionGate
