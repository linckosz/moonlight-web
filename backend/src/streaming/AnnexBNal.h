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

#include <cstddef>
#include <cstdint>
#include <vector>

// The NAL units of an H.264 Annex B access unit, handed to the RTP packetizer
// one by one (MediaTrackRelay, the webrtc-media transport).
//
// An encoder may put a 4-byte start code (00 00 00 01) before some NAL units
// and a 3-byte one (00 00 01) before others: x264 uses the short form for the
// slices after the first one of a picture. Each NAL unit has to travel in its
// own RTP payload (or its own FU-A fragments): one that also carries the next
// unit, start code included, cannot be decoded by the receiver.
//
// So the access unit is split here, at either form, and passed on with a
// 4-byte big-endian length in front of each unit (the packetizer's "Length"
// separator). Trailing zero bytes before a start code belong to no unit
// (Annex B's trailing_zero_8bits) and are dropped, as are empty units. Bytes
// before the first start code are not a NAL unit and are dropped too.
// Emulation prevention guarantees no start code inside a unit. Every read
// stays inside [data, data + size).
namespace AnnexBNal {

/// Appends the NAL units of `data[0..size)` to `out`, each with a 4-byte
/// big-endian length in front, and returns how many were written (0 when the
/// data holds no non-empty unit after a start code). `out` is cleared first.
inline size_t toLengthPrefixed(const uint8_t* data, size_t size, std::vector<std::byte>& out)
{
    out.clear();
    if (!data || size < 4) return 0;
    out.reserve(size + 16);

    size_t count = 0;
    auto putUnit = [&](size_t begin, size_t end) {
        while (end > begin && data[end - 1] == 0)
            --end;                // trailing_zero_8bits
        if (end <= begin) return; // empty unit
        const size_t length = end - begin;
        if (length > 0xFFFFFFFFu) return;
        out.push_back(static_cast<std::byte>((length >> 24) & 0xFF));
        out.push_back(static_cast<std::byte>((length >> 16) & 0xFF));
        out.push_back(static_cast<std::byte>((length >> 8) & 0xFF));
        out.push_back(static_cast<std::byte>(length & 0xFF));
        const auto* first = reinterpret_cast<const std::byte*>(data + begin);
        out.insert(out.end(), first, first + length);
        ++count;
    };

    static constexpr size_t kNone = static_cast<size_t>(-1);
    size_t unitStart = kNone;
    size_t i = 0;
    while (i + 2 < size) {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            // A 4-byte start code is a zero byte followed by a 3-byte one: that
            // zero is trimmed off the end of the unit before it.
            if (unitStart != kNone) putUnit(unitStart, i);
            unitStart = i + 3;
            i += 3;
        } else {
            ++i;
        }
    }
    if (unitStart != kNone) putUnit(unitStart, size);
    return count;
}

} // namespace AnnexBNal
