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

#include <functional>

class RestRouter;

/// What the stream join PIN's routes take from the server around them, as
/// functions: the tests stand in for the server.
struct JoinPinRoutesDeps
{
    /// Whether the PIN exists: multi_session_enabled and multi_session_pin
    /// (AppSettings). Not, and every route answers 404.
    std::function<bool()> shown;
    /// Its switch (multi_session_pin_enabled), and setting it.
    std::function<bool()> enabled;
    std::function<void(bool)> setEnabled;
    /// The stored code, drawn first when none in shape is stored; empty when
    /// it could not be stored.
    std::function<QString()> code;
    /// A new code, stored; empty when it could not be stored.
    std::function<QString()> regenerate;
    /// Opens the bucket for everybody again (MultiSessionPin::resetEveryone).
    std::function<void()> resetEveryone;
    /// Each stream has a PIN of its own (multi_session_pin_mode "stream"):
    /// the switch alone is here, and @p code is never asked for.
    bool perStream = false;
};

/// The stream join PIN on the admin page and the command line (issue #68):
///   GET  /api/admin/join-pin             {enabled, pin}: pin only when on
///   POST /api/admin/join-pin             {enabled: bool} → the same answer
///   POST /api/admin/join-pin/regenerate  a new code → the same answer
/// The administrator of this machine only (HttpRequest::isLocal, which a
/// write gets only with the admin key). Under --noadmin the GET is answered
/// on the local channel alone (the command line), and every write is
/// refused: 403 admin_locked. Every answer is no-store. The log says what was
/// done and from where, never the code.
///
/// Where each stream has a PIN of its own (JoinPinRoutesDeps::perStream), the
/// GET and the switch answer {enabled, per_stream: true}, with no code, and
/// regenerate answers 409 {error:"per_stream"}: whoever runs a stream reads
/// and renews its PIN (JoinRoutes).
void registerJoinPinRoutes(RestRouter& router, JoinPinRoutesDeps deps);
