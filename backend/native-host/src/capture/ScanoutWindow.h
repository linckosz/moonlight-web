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

#include <cstdint>

namespace mw::native::capture {

/// Where a display's picture sits in the buffer its primary plane scans out.
///
/// ── Why a display may read only part of its buffer ──────────────────────────
///
/// A Wayland compositor gives every output a buffer of its own, and a lone
/// screen under X11 scans out the root window, which is its size: buffer and
/// picture are one. An X11 desktop spread over several screens is the case that
/// is not: the root window spans all of them, and each screen's plane reads its
/// window of that one buffer, from where the screen sits on the desktop. A
/// 1920×1080 screen beside a 2560×1440 one scans out a 4480×1440 buffer from
/// (0,0); its neighbour reads the same buffer from (1920,0). Taken whole, it was
/// read as a mode change at every frame, and no screen of such a desktop was
/// ever captured (UM790Pro, 30/09/2026).
///
/// The plane says which window: SRC_X/Y/W/H. A window at the display's own size
/// is always taken. A plane that SCALES its source (SRC smaller or larger than
/// the mode) is taken only when the caller can scale it back and the plane
/// still covers the whole display (CRTC_X/Y at 0, CRTC_W/H the mode's size
/// within kScaledEdgeSlack): a wlroots
/// compositor (sway 1.12) puts a fullscreen game's own buffer straight on the
/// primary plane at a fractional scale — a 2304×1296 buffer on a 3840×2160
/// panel. Refused, that was a lost display at every flip and a restart loop
/// that froze the game (issue #81). Anything else is refused as before: the
/// mode change it most likely is.
///
/// Pure, like the other geometry the capture decides on, so every platform's
/// test run exercises it.
struct ScanoutWindow
{
    /// The buffer can be captured for this display.
    bool usable = false;
    /// The picture is a window of a bigger buffer, at (x, y).
    bool windowed = false;
    int x = 0;
    int y = 0;
    /// The plane scales the window onto the display: the window is
    /// width × height of the buffer, not the mode's size.
    bool scaled = false;
    int width = 0;
    int height = 0;
};

/// Where a scaling plane puts its picture on the display (CRTC_X/Y/W/H), and
/// whether the caller can scale it back. All 0 = no scaling accepted.
struct ScanoutTarget
{
    bool acceptScaled = false;
    int64_t x = 0;
    int64_t y = 0;
    int64_t width = 0;
    int64_t height = 0;
};

/// The pixels a scaling plane may leave uncovered at the right or bottom edge
/// and still count as covering the whole display: a fractional scale's
/// rounding (sway shows 1706 × 1.5 on 2559 columns of a 2560 mode).
inline constexpr int kScaledEdgeSlack = 2;

/// @param bufferWidth/Height the framebuffer's size (GETFB2)
/// @param modeWidth/Height   the display's mode
/// @param srcX..srcH         the primary plane's SRC rectangle, in whole pixels
///                           (the property is 16.16 fixed point: shifted by the
///                           caller); all 0 where the driver has no such
///                           properties, and then only a buffer of the mode's
///                           size is usable.
/// @param target             where the plane shows it, for a scaling plane
inline ScanoutWindow scanoutWindow(int bufferWidth, int bufferHeight, int modeWidth, int modeHeight,
                                   int64_t srcX, int64_t srcY, int64_t srcW, int64_t srcH,
                                   const ScanoutTarget& target = {})
{
    ScanoutWindow window;
    if (bufferWidth <= 0 || bufferHeight <= 0 || modeWidth <= 0 || modeHeight <= 0) return window;
    if (bufferWidth == modeWidth && bufferHeight == modeHeight && srcX == 0 && srcY == 0) {
        window.usable = true;
        return window;
    }
    if (srcX < 0 || srcY < 0 || srcW <= 0 || srcH <= 0 || srcX + srcW > bufferWidth ||
        srcY + srcH > bufferHeight)
        return window;
    if (srcW != modeWidth || srcH != modeHeight) {
        // Scaled: only onto the whole display — the plane's target at the
        // mode's size is also what says the mode did not change under us.
        // A fractional scale rounds the target down: sway at 1.5 shows a
        // 1706-wide window on 2559 of 2560 columns. A border that thin is
        // still the whole display, not another mode.
        const auto covers = [](int64_t shown, int mode) {
            return shown <= mode && shown >= mode - kScaledEdgeSlack;
        };
        if (!target.acceptScaled || target.x != 0 || target.y != 0 ||
            !covers(target.width, modeWidth) || !covers(target.height, modeHeight))
            return window;
        window.scaled = true;
        window.width = static_cast<int>(srcW);
        window.height = static_cast<int>(srcH);
    }
    window.usable = true;
    window.windowed = true;
    window.x = static_cast<int>(srcX);
    window.y = static_cast<int>(srcY);
    return window;
}

/// How many times a buffer that left the primary plane before it could be
/// read is looked up again on the plane, within the same vblank.
inline constexpr int kLeftPlaneRereads = 3;

/// A capture that reads the plane's current buffer through another process
/// races the compositor: an app shown directly on the plane (issue #81) flips
/// right after the vblank, and the buffer may be gone before it is read. A
/// vblank where every buffer left the plane keeps the last picture; buffers
/// that keep leaving it for kLostAfterUs are a lost display.
struct LeftPlaneStreak
{
    static constexpr int64_t kLostAfterUs = 500000;
    int64_t sinceUs = -1;

    /// A vblank whose buffers all left the plane: true while still tolerated.
    bool missed(int64_t nowUs)
    {
        if (sinceUs < 0) sinceUs = nowUs;
        return nowUs - sinceUs < kLostAfterUs;
    }
    /// A buffer was read: the streak ends.
    void read() { sinceUs = -1; }
};

} // namespace mw::native::capture
