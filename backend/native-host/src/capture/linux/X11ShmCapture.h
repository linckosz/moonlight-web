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

#include "IScreenCapture.h"
#include "X11Damage.h"
#include "XFixesCursor.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// The picture of an X11 desktop, read from the X server itself (experimental).
//
// ── For the machine KMS cannot read ─────────────────────────────────────────
//
// KmsCapture reads the scanout, and needs a DRM card to read it from. A
// virtual machine whose display has no DRM driver (Hyper-V's hyperv_fb, a
// framebuffer under Xorg's fbdev driver) has none, and one where the host has
// no capability to read the scanout has a card it cannot use; on an X11
// desktop the portal is no answer either. The X server, though, holds the
// whole desktop in its root window, and MIT-SHM hands it over by shared
// memory: the route of every X11 screen-sharing program.
//
// Taken ONLY there: never over KMS (which sees the display's own vblank and
// costs no copy), never over the portal. What it gives goes through the CPU
// pair (CpuConvert into OpenH264) or, where a GPU converts shared memory, the
// Vulkan conversion: the frames are mapped pixels, as the portal's shared
// memory is.
//
// ── What it trusts ──────────────────────────────────────────────────────────
//
//  - Only a local X server (X11DisplayName.h): DISPLAY ":N" or "unix:N", never
//    a server reached over a network.
//  - Only the process's own credentials: the X library reads DISPLAY and
//    XAUTHORITY from the environment the host was started in, and nothing here
//    reads, copies, names or looks for a cookie. A server that refuses the
//    connection refuses the route.
//  - Never as root: a root process reading a user's desktop is the service's
//    case, not this one's, and refusing it here does not depend on how the
//    host happens to be started.
//  - The shared memory segment is private (IPC_PRIVATE, 0600) and marked for
//    removal as soon as the server has attached it: it goes with the last of
//    the two to let it go, even if the host is killed.
//
// ── Change and pointer ──────────────────────────────────────────────────────
//
// X11Damage says when the X server drew on the display's rectangle: nothing
// drawn, nothing read. The image does not hold the pointer (X keeps it on its
// own plane or sprite); XFixesCursor reads it beside, as for gamescope, and the
// session draws it or hands it to the client, as for KMS.

namespace mw::native::capture {

class X11ShmCapture final : public IScreenCapture
{
public:
    /// The @p outputIndex -th connected output of the X server's RandR list
    /// (X11Layout::read), the order the probe offered it in.
    explicit X11ShmCapture(unsigned outputIndex);
    ~X11ShmCapture() override;

    X11ShmCapture(const X11ShmCapture&) = delete;
    X11ShmCapture& operator=(const X11ShmCapture&) = delete;

    bool start(std::string& error) override;
    AcquireStatus acquire(int timeoutMs, KmsFrame& frame) override;
    void release() override {}
    void stop() override;

    int width() const override { return m_Width; }
    int height() const override { return m_Height; }
    int refreshMilliHz() const override { return m_RefreshMilliHz; }
    uint32_t fourcc() const override { return m_Fourcc; }
    /// None: the frames are memory, read by whichever GPU converts, or the CPU.
    std::string renderNodePath() const override { return {}; }
    DesktopRect desktopRect() const override { return m_Rect; }
    const CursorState& cursor() const override { return m_Cursor; }

    /// Whether the X server attached the shared memory; false: every frame
    /// is a full XGetImage over the socket, slower and the same pixels.
    bool sharedMemory() const { return m_ShmAttached; }

    /// Why the route cannot run here, or empty when it can. Asked by the probe
    /// before it offers an X11 display, and by start() first.
    static std::string refusal();

    /// What `refusal` decides on, without the process around it: for tests.
    static std::string refusalFor(unsigned effectiveUid, const char* display,
                                  const char* waylandDisplay, const char* sessionType);

    /// Whether an image the server returned can be read as the frame: the
    /// display's size, 24 or 32 bits deep in 32-bit pixels, and rows that fit
    /// the bytes there are. For tests too.
    static bool imageFits(int imageWidth, int imageHeight, int depth, int bitsPerPixel,
                          int bytesPerLine, size_t bytes, int width, int height);

    /// The DRM fourcc of 32-bit pixels with these masks, least significant
    /// byte first (byteOrder 0, X's LSBFirst); 0 for any other layout.
    static uint32_t fourccFor(unsigned long redMask, unsigned long greenMask,
                              unsigned long blueMask, int byteOrder);

private:
    struct Lib;

    bool grab(std::string& error);
    void destroyImage();

    unsigned m_OutputIndex = 0;
    const Lib* m_Lib = nullptr;
    void* m_Display = nullptr;
    unsigned long m_Root = 0;
    std::atomic<bool> m_Dead{false};

    DesktopRect m_Rect;
    int m_Width = 0;
    int m_Height = 0;
    int m_RefreshMilliHz = 60000;
    uint32_t m_Fourcc = 0;
    int m_Depth = 0;
    std::string m_DisplayName;
    int64_t m_LastGrabUs = 0;

    /// The shared memory image, when the server attached it.
    void* m_ShmImage = nullptr;
    struct ShmSegment
    {
        unsigned long shmseg = 0;
        int shmid = -1;
        char* shmaddr = nullptr;
        int readOnly = 0;
    } m_Segment;
    bool m_ShmAttached = false;

    /// The frame's pixels when there is no shared memory: XGetImage's copied.
    std::vector<uint8_t> m_Copy;
    const uint8_t* m_Pixels = nullptr;
    size_t m_PixelBytes = 0;
    int m_Pitch = 0;

    std::shared_ptr<X11Damage> m_Damage;
    bool m_FirstDone = false;

    XFixesCursor m_PointerReader;
    std::mutex m_CursorMutex;
    CursorState m_PendingCursor;
    std::atomic<bool> m_CursorFresh{false};
    CursorState m_Cursor;

    uint64_t m_Frames = 0;
    uint64_t m_Errors = 0;
};

} // namespace mw::native::capture
