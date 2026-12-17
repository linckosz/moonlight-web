/*
 * MoonlightWeb — browser-based Sunshine/GameStream client.
 * Copyright (C) 2026 Bruno Martin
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

#include <string>

// Why a Windows host's screen could not be captured at the start, in words its
// owner can act on.
//
// Desktop Duplication answers E_ACCESSDENIED (0x80070005) when the screen
// shows the secure desktop — the lock screen, a UAC prompt, Ctrl+Alt+Del, the
// sign-in screen — and the capture cannot read it: a worker below SYSTEM never
// can. That was the first cause of failed starts on Windows in v0.5.0, said to
// the owner as "could not start Desktop Duplication (0x80070005)". The session
// now says what is on the screen and what to do, with the capture's own words
// in brackets.
//
// As for a Mac's display away (platform/macos/DisplayAway.h), the sentence is
// for the host's owner: the server takes kCode off the head of the error into
// the answer's "code" (backend/src/streaming/DisplayAwayAnswer.h), and a guest
// of a shared stream gets a neutral sentence instead. Nothing here touches
// the lock or the secure desktop: it only words a refusal.
//
// Pure strings, no platform: tested on every OS.

namespace mw::native::platform::screenlock {

/// The stable tag at the head of the error: for the server (the guest's
/// answer) and, later, the page's translations. DisplayAwayAnswer.h spells it
/// again; the backend tests hold the two equal.
inline constexpr const char* kCode = "win_screen_locked";

/// The error a session that could not start reports when Desktop Duplication
/// refused for a reason that may pass (the secure desktop): kCode, the owner's
/// reason, the capture's own words in brackets. @p system: the worker runs as
/// SYSTEM, the one that can follow the secure desktop.
inline std::string startError(bool system, const std::string& captureError)
{
    std::string out = std::string(kCode) + ": ";
    out += "the host's screen is locked or shows a protected window (a UAC prompt, the "
           "sign-in screen)";
    out += system ? " that could not be captured — start the stream again in a moment"
                  : ", which Moonlight Web streams only when it runs with its service — "
                    "unlock the host, or install Moonlight Web with its service, then start "
                    "the stream again";
    if (!captureError.empty()) out += " (" + captureError + ")";
    return out;
}

} // namespace mw::native::platform::screenlock
