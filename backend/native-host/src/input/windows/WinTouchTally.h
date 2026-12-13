/*
 * MoonlightWeb — native capture & encoding engine.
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

// What became of the page's touch in the Windows sink (issue #70), in counts
// only: free of Windows, so the sink's header and the tests reach it.

#include <atomic>
#include <cstdint>
#include <initializer_list>
#include <string>

namespace mw::native::input {

/// What became of the page's touch in the sink, in counts only, for the
/// let-go line: the events received, the frames built from them, the gate's
/// refusals that have no counter of their own, the page's frames Windows
/// accepted and the contacts that came down in them, whether each such
/// contact was on the captured display, and whether the gate found a window
/// under the finger or fell back to the foreground one.
struct WinTouchTally
{
    std::atomic<uint64_t> events{0};
    std::atomic<uint64_t> frames{0};
    std::atomic<uint64_t> gateDesktop{0};
    std::atomic<uint64_t> gateId{0};
    std::atomic<uint64_t> accepted{0};
    std::atomic<uint64_t> downs{0};
    std::atomic<uint64_t> onDisplay{0};
    std::atomic<uint64_t> offDisplay{0};
    std::atomic<uint64_t> windowFound{0};
    std::atomic<uint64_t> windowNone{0};

    static void add(std::atomic<uint64_t>& counter, uint64_t n = 1)
    {
        counter.fetch_add(n, std::memory_order_relaxed);
    }

    void reset()
    {
        for (std::atomic<uint64_t>* c : {&events, &frames, &gateDesktop, &gateId, &accepted, &downs,
                                         &onDisplay, &offDisplay, &windowFound, &windowNone})
            c->store(0, std::memory_order_relaxed);
    }

    /// For the let-go line: integers and fixed words, nothing else.
    std::string note() const
    {
        const auto n = [](const std::atomic<uint64_t>& c) {
            return std::to_string(c.load(std::memory_order_relaxed));
        };
        return "; touch events received " + n(events) + "; frames built " + n(frames) +
               "; gate refusals off the user's desktop " + n(gateDesktop) +
               "; gate refusals for an unknown contact " + n(gateId) +
               "; page frames accepted by Windows " + n(accepted) + "; contacts down " + n(downs) +
               "; down on the captured display " + n(onDisplay) +
               "; down off the captured display " + n(offDisplay) + "; window under the finger " +
               n(windowFound) + "; no window under the finger " + n(windowNone);
    }
};

} // namespace mw::native::input
