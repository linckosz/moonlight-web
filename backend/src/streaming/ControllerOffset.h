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

// Where an invited player's gamepad lands on the host (issue #68).
//
// Concurrent sessions each number their pads from 0, so a session that is not
// the owner's runs shifted by an offset of its own (1, 2, ... one per guest
// seat): without it every guest's pad would land on the host's controller 0
// and they would fight over one virtual pad.
//
// One pad per guest: a shifted session's pad 0 is its pad, any other it
// announces is refused, so two guests never share a number however many pads
// each plugs in. The wire goes up to sixteen pads (moonlight-common-c numbers
// them 0..15, the mask has sixteen bits), which Sunshine and Apollo honour;
// a game that reads XInput alone on Windows still sees the first four only.
// The owner's own session runs at offset 0 and keeps every pad it has.
//
// Pure, header-only: tested by tests/test_controller_offset.cpp.

namespace ControllerOffset {

/// How many pads the wire numbers.
constexpr int kMaxPads = 16;

/// Shift a client's @p controllerNumber, and its @p activeGamepadMask, into
/// the session's own place at @p offset. False when the pad has no place: a
/// guest's second pad, or an offset past the wire's last number. Nothing is
/// changed then.
inline bool apply(int offset, short& controllerNumber, short& activeGamepadMask)
{
    if (offset <= 0) return true;
    if (controllerNumber != 0 || offset >= kMaxPads) return false;
    controllerNumber = static_cast<short>(offset);
    // The mask says which pads exist: this session's one, at its own place.
    activeGamepadMask = static_cast<short>(static_cast<unsigned short>(1u << offset));
    return true;
}

/// The client's number of a pad the host names @p hostNumber, for a session
/// at @p offset: what rumble and the like answer to. -1 when it is not this
/// session's pad.
inline int clientNumber(int offset, int hostNumber)
{
    if (offset <= 0) return hostNumber;
    return hostNumber == offset ? 0 : -1;
}

} // namespace ControllerOffset
