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

#include "X11ShmCapture.h"

#include "X11DisplayName.h"
#include "../../core/Log.h"
#include "../../input/linux/X11Layout.h"
#include "../../platform/linux/X11Errors.h"
#include "../../platform/linux/XlibLock.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <drm_fourcc.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <thread>
#include <type_traits>
#include <unistd.h>

namespace mw::native::capture {
namespace {

// The sonames, not the -dev symlinks (X11Pointer.cpp says why).
constexpr const char* kX11 = "libX11.so.6";
constexpr const char* kXext = "libXext.so.6";

constexpr int kZPixmap = 2;
constexpr unsigned long kAllPlanes = ~0UL;

using XDisplay = void;
using XID = unsigned long;

/// Xlib's XImage (X11/Xlib.h), spelled out so no X header is needed: the same
/// members in the same order. Only read, and destroyed through its own
/// function, as XDestroyImage does.
struct XImage
{
    int width;
    int height;
    int xoffset;
    int format;
    char* data;
    int byteOrder;
    int bitmapUnit;
    int bitmapBitOrder;
    int bitmapPad;
    int depth;
    int bytesPerLine;
    int bitsPerPixel;
    unsigned long redMask;
    unsigned long greenMask;
    unsigned long blueMask;
    char* obdata;
    struct Funcs
    {
        void* createImage;
        int (*destroyImage)(XImage*);
        void* getPixel;
        void* putPixel;
        void* subImage;
        void* addPixel;
    } f;
};

int64_t nowUs()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

/// libX11 and libXext, loaded once and kept: the calls this route makes.
struct X11ShmCapture::Lib
{
    using ExitHandler = void (*)(XDisplay*, void*);

    XDisplay* (*openDisplay)(const char*) = nullptr;
    int (*closeDisplay)(XDisplay*) = nullptr;
    XID (*defaultRootWindow)(XDisplay*) = nullptr;
    int (*defaultScreen)(XDisplay*) = nullptr;
    void* (*defaultVisual)(XDisplay*, int) = nullptr;
    int (*defaultDepth)(XDisplay*, int) = nullptr;
    int (*sync)(XDisplay*, int) = nullptr;
    void (*setIOErrorExitHandler)(XDisplay*, ExitHandler, void*) = nullptr;
    XImage* (*getImage)(XDisplay*, XID, int, int, unsigned, unsigned, unsigned long, int) = nullptr;

    int (*shmQueryExtension)(XDisplay*) = nullptr;
    XImage* (*shmCreateImage)(XDisplay*, void*, unsigned, int, char*, void*, unsigned,
                              unsigned) = nullptr;
    int (*shmAttach)(XDisplay*, void*) = nullptr;
    int (*shmDetach)(XDisplay*, void*) = nullptr;
    int (*shmGetImage)(XDisplay*, XID, XImage*, int, int, unsigned long) = nullptr;

    /// Null when a library or a call is missing; XSetIOErrorExitHandler is
    /// libX11 1.7's, and without it a server that goes away would take the
    /// process with it: no route rather than that.
    static const Lib* get()
    {
        static const Lib* lib = []() -> const Lib* {
            void* x11 = ::dlopen(kX11, RTLD_NOW | RTLD_LOCAL);
            void* xext = x11 ? ::dlopen(kXext, RTLD_NOW | RTLD_LOCAL) : nullptr;
            if (!x11 || !xext) {
                if (x11) ::dlclose(x11);
                return nullptr;
            }
            auto* l = new Lib;
            const auto load = [](void* so, auto& fn, const char* name) {
                fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(::dlsym(so, name));
                return fn != nullptr;
            };
            const bool ok =
                load(x11, l->openDisplay, "XOpenDisplay") &&
                load(x11, l->closeDisplay, "XCloseDisplay") &&
                load(x11, l->defaultRootWindow, "XDefaultRootWindow") &&
                load(x11, l->defaultScreen, "XDefaultScreen") &&
                load(x11, l->defaultVisual, "XDefaultVisual") &&
                load(x11, l->defaultDepth, "XDefaultDepth") && load(x11, l->sync, "XSync") &&
                load(x11, l->setIOErrorExitHandler, "XSetIOErrorExitHandler") &&
                load(x11, l->getImage, "XGetImage") &&
                load(xext, l->shmQueryExtension, "XShmQueryExtension") &&
                load(xext, l->shmCreateImage, "XShmCreateImage") &&
                load(xext, l->shmAttach, "XShmAttach") && load(xext, l->shmDetach, "XShmDetach") &&
                load(xext, l->shmGetImage, "XShmGetImage");
            if (!ok) {
                delete l;
                ::dlclose(xext);
                ::dlclose(x11);
                return nullptr;
            }
            return l;
        }();
        return lib;
    }
};

X11ShmCapture::X11ShmCapture(unsigned outputIndex)
    : m_OutputIndex(outputIndex)
{}

X11ShmCapture::~X11ShmCapture()
{
    stop();
}

std::string X11ShmCapture::refusalFor(unsigned effectiveUid, const char* display,
                                      const char* waylandDisplay, const char* sessionType)
{
    if (effectiveUid == 0)
        return "the host runs as root, and the X11 capture reads a desktop only as its own user";
    if (!display || *display == '\0') return "no DISPLAY";
    if (!isLocalX11Display(display)) return "DISPLAY names an X server that is not local";
    if ((waylandDisplay && *waylandDisplay != '\0') ||
        (sessionType && std::string(sessionType) == "wayland"))
        return "a Wayland session (its DISPLAY is Xwayland's)";
    return {};
}

std::string X11ShmCapture::refusal()
{
    return refusalFor(static_cast<unsigned>(::geteuid()), std::getenv("DISPLAY"),
                      std::getenv("WAYLAND_DISPLAY"), std::getenv("XDG_SESSION_TYPE"));
}

bool X11ShmCapture::imageFits(int imageWidth, int imageHeight, int depth, int bitsPerPixel,
                              int bytesPerLine, size_t bytes, int width, int height)
{
    if (width <= 0 || height <= 0 || imageWidth != width || imageHeight != height) return false;
    if ((depth != 24 && depth != 32) || bitsPerPixel != 32) return false;
    if (bytesPerLine < width * 4) return false;
    return static_cast<size_t>(bytesPerLine) * static_cast<size_t>(height) <= bytes;
}

uint32_t X11ShmCapture::fourccFor(unsigned long redMask, unsigned long greenMask,
                                  unsigned long blueMask, int byteOrder)
{
    if (byteOrder != 0 || greenMask != 0xff00) return 0;
    if (redMask == 0xff0000 && blueMask == 0xff) return DRM_FORMAT_XRGB8888;
    if (redMask == 0xff && blueMask == 0xff0000) return DRM_FORMAT_XBGR8888;
    return 0;
}

bool X11ShmCapture::start(std::string& error)
{
    stop();
    if (const std::string why = refusal(); !why.empty()) {
        error = "X11 capture: " + why;
        return false;
    }
    m_DisplayName = std::getenv("DISPLAY");

    // The display's rectangle of the root, as the probe listed it. Read
    // before the lock below: X11Layout takes it itself.
    std::vector<input::X11Output> outputs;
    int rootWidth = 0;
    int rootHeight = 0;
    std::string used;
    std::string why;
    if (!input::X11Layout::read(outputs, rootWidth, rootHeight, used, why)) {
        error = "X11 capture: " + why;
        return false;
    }
    if (m_OutputIndex >= outputs.size()) {
        error = "X11 capture: the X server lists no output " + std::to_string(m_OutputIndex);
        return false;
    }
    const input::X11Output& out = outputs[m_OutputIndex];
    m_Rect.left = std::max(0, out.x);
    m_Rect.top = std::max(0, out.y);
    m_Rect.right = std::min(rootWidth, out.x + out.width);
    m_Rect.bottom = std::min(rootHeight, out.y + out.height);
    m_Width = m_Rect.width();
    m_Height = m_Rect.height();
    if (m_Width <= 0 || m_Height <= 0) {
        error = "X11 capture: the output lies outside the X screen";
        return false;
    }

    m_Lib = Lib::get();
    if (!m_Lib) {
        error = std::string("X11 capture: ") + kX11 +
                " (1.7 or later, for "
                "XSetIOErrorExitHandler) and " +
                kXext + " are needed";
        return false;
    }

    // X errors counted, not fatal, before any connection (X11Errors.h).
    platform::installX11ErrorHandler();
    {
        std::lock_guard<std::mutex> xlib(platform::xlibMutex());
        m_Display = m_Lib->openDisplay(m_DisplayName.c_str());
        if (!m_Display) {
            error = "X11 capture: the X server refused the connection";
            return false;
        }
        m_Dead.store(false);
        m_Lib->setIOErrorExitHandler(
            m_Display,
            [](XDisplay*, void* dead) { static_cast<std::atomic<bool>*>(dead)->store(true); },
            &m_Dead);
        m_Root = m_Lib->defaultRootWindow(m_Display);
        const int screen = m_Lib->defaultScreen(m_Display);
        m_Depth = m_Lib->defaultDepth(m_Display, screen);

        const uint64_t errorsBefore = platform::X11ErrorTable::count(m_Display);
        m_ShmAttached = false;
        if (m_Lib->shmQueryExtension(m_Display)) {
            auto* image = m_Lib->shmCreateImage(m_Display, m_Lib->defaultVisual(m_Display, screen),
                                                static_cast<unsigned>(m_Depth), kZPixmap, nullptr,
                                                &m_Segment, static_cast<unsigned>(m_Width),
                                                static_cast<unsigned>(m_Height));
            if (image) {
                m_ShmImage = image;
                const size_t bytes =
                    static_cast<size_t>(std::max(image->bytesPerLine, 0)) * m_Height;
                m_Fourcc =
                    fourccFor(image->redMask, image->greenMask, image->blueMask, image->byteOrder);
                if (m_Fourcc != 0 &&
                    imageFits(image->width, image->height, image->depth, image->bitsPerPixel,
                              image->bytesPerLine, bytes, m_Width, m_Height)) {
                    // Private to this user, and removed once the server holds
                    // it too: the order matters, a segment marked for removal
                    // before the server attached it cannot be attached.
                    m_Segment.shmid = ::shmget(IPC_PRIVATE, bytes, IPC_CREAT | 0600);
                    if (m_Segment.shmid >= 0) {
                        void* addr = ::shmat(m_Segment.shmid, nullptr, 0);
                        if (addr != reinterpret_cast<void*>(-1)) {
                            m_Segment.shmaddr = static_cast<char*>(addr);
                            m_Segment.readOnly = 0;
                            image->data = m_Segment.shmaddr;
                            const int attached = m_Lib->shmAttach(m_Display, &m_Segment);
                            m_Lib->sync(m_Display, 0);
                            m_ShmAttached =
                                attached != 0 &&
                                platform::X11ErrorTable::count(m_Display) == errorsBefore &&
                                !m_Dead.load();
                            // Asked for, then refused: the server lets it go
                            // now rather than when the connection closes.
                            if (attached != 0 && !m_ShmAttached && !m_Dead.load()) {
                                m_Lib->shmDetach(m_Display, &m_Segment);
                                m_Lib->sync(m_Display, 0);
                            }
                            m_Pitch = image->bytesPerLine;
                            m_PixelBytes = bytes;
                        }
                        ::shmctl(m_Segment.shmid, IPC_RMID, nullptr);
                    }
                }
                // Not attached — a server under another user, or one with no
                // access to this machine's shared memory: the socket instead.
                if (!m_ShmAttached) destroyImage();
            }
        }
    }
    if (m_Dead.load()) {
        error = "X11 capture: the X server went away";
        stop();
        return false;
    }

    // The first grab says whether the socket route reads this screen at all,
    // and what its pixels are when there was no shared memory to tell.
    if (!grab(error)) {
        stop();
        return false;
    }

    m_Damage = std::make_shared<X11Damage>();
    if (!m_Damage->watch(m_Rect.left, m_Rect.top, m_Rect.right, m_Rect.bottom, why)) {
        log::info("[native] X11 capture: no X damage to wait on (" + why +
                  ") — the screen is read at the display's rate");
        m_Damage.reset();
    }
    m_FirstDone = false;

    m_PointerReader.readDesktop();
    const bool pointer = m_PointerReader.start(
        m_DisplayName,
        [this](const CursorState& state) {
            std::lock_guard<std::mutex> lock(m_CursorMutex);
            m_PendingCursor = state;
            m_CursorFresh.store(true);
        },
        why);
    if (!pointer)
        log::info("[native] X11 capture: no pointer to draw for the viewer (" + why + ")");

    log::info("[native] X11 capture (experimental) of " + x11DisplayForLog(m_DisplayName) + ": " +
              std::to_string(m_Width) + "x" + std::to_string(m_Height) + ", depth " +
              std::to_string(m_Depth) + ", shared memory " + (m_ShmAttached ? "yes" : "no"));
    return true;
}

bool X11ShmCapture::grab(std::string& error)
{
    std::lock_guard<std::mutex> xlib(platform::xlibMutex());
    if (m_Dead.load()) {
        error = "X11 capture: the X server went away";
        return false;
    }
    const uint64_t errorsBefore = platform::X11ErrorTable::count(m_Display);
    if (m_ShmAttached) {
        auto* image = static_cast<XImage*>(m_ShmImage);
        const int ok =
            m_Lib->shmGetImage(m_Display, m_Root, image, m_Rect.left, m_Rect.top, kAllPlanes);
        if (!ok || platform::X11ErrorTable::count(m_Display) != errorsBefore || m_Dead.load()) {
            ++m_Errors;
            error = "X11 capture: the X server did not hand over the screen (its layout changed?)";
            return false;
        }
        m_Pixels = reinterpret_cast<const uint8_t*>(m_Segment.shmaddr);
        return true;
    }

    XImage* image =
        m_Lib->getImage(m_Display, m_Root, m_Rect.left, m_Rect.top, static_cast<unsigned>(m_Width),
                        static_cast<unsigned>(m_Height), kAllPlanes, kZPixmap);
    if (!image || platform::X11ErrorTable::count(m_Display) != errorsBefore || m_Dead.load()) {
        if (image) image->f.destroyImage(image);
        ++m_Errors;
        error = "X11 capture: the X server did not hand over the screen (its layout changed?)";
        return false;
    }
    const size_t bytes = static_cast<size_t>(std::max(image->bytesPerLine, 0)) * m_Height;
    const uint32_t fourcc =
        fourccFor(image->redMask, image->greenMask, image->blueMask, image->byteOrder);
    const bool fits = image->data != nullptr && fourcc != 0 &&
                      imageFits(image->width, image->height, image->depth, image->bitsPerPixel,
                                image->bytesPerLine, bytes, m_Width, m_Height);
    if (fits) {
        // Copied out: the image is the library's, and goes now.
        const size_t row = static_cast<size_t>(m_Width) * 4;
        m_Copy.resize(row * m_Height);
        for (int y = 0; y < m_Height; ++y)
            std::memcpy(m_Copy.data() + row * y,
                        image->data + static_cast<size_t>(image->bytesPerLine) * y, row);
        m_Fourcc = fourcc;
        m_Pitch = static_cast<int>(row);
        m_PixelBytes = m_Copy.size();
        m_Pixels = m_Copy.data();
    }
    image->f.destroyImage(image);
    if (!fits) {
        error = "X11 capture: the X server's pixels are not 32-bit RGB";
        return false;
    }
    return true;
}

AcquireStatus X11ShmCapture::acquire(int timeoutMs, KmsFrame& frame)
{
    if (!m_Display) return AcquireStatus::Failed;
    if (m_Dead.load()) {
        log::warning("[native] X11 capture: the X server went away");
        return AcquireStatus::Failed;
    }
    const int64_t start = nowUs();
    const int64_t deadline = start + static_cast<int64_t>(std::max(timeoutMs, 0)) * 1000;
    const int64_t periodUs = 1000000000LL / std::max(m_RefreshMilliHz, 1000);

    for (;;) {
        const int64_t now = nowUs();
        // Without damage to wait on, the display's own rate.
        const bool due =
            !m_FirstDone || (m_Damage ? m_Damage->takeChanged() : now - m_LastGrabUs >= periodUs);
        if (m_CursorFresh.exchange(false)) {
            std::lock_guard<std::mutex> lock(m_CursorMutex);
            m_Cursor = m_PendingCursor;
            // Root coordinates to the display's; shown only on it.
            m_Cursor.x -= m_Rect.left;
            m_Cursor.y -= m_Rect.top;
            const int px = m_Cursor.x + m_Cursor.hotspotX;
            const int py = m_Cursor.y + m_Cursor.hotspotY;
            m_Cursor.visible =
                m_PendingCursor.visible && px >= 0 && py >= 0 && px < m_Width && py < m_Height;
            if (!due) return AcquireStatus::PointerOnly;
        }
        if (due) {
            std::string error;
            if (!grab(error)) {
                log::warning("[native] " + error);
                return m_Dead.load() ? AcquireStatus::Failed : AcquireStatus::Lost;
            }
            m_FirstDone = true;
            m_LastGrabUs = now;
            ++m_Frames;
            frame = KmsFrame{};
            frame.width = m_Width;
            frame.height = m_Height;
            frame.fourcc = m_Fourcc;
            frame.modifier = DRM_FORMAT_MOD_LINEAR;
            frame.planeCount = 1;
            frame.pitches[0] = static_cast<uint32_t>(m_Pitch);
            frame.mapped = m_Pixels;
            frame.mappedSize = m_PixelBytes;
            frame.presentUs = now;
            frame.capturedUs = nowUs();
            frame.sequence = static_cast<int64_t>(m_Frames);
            frame.accumulated = 1;
            return AcquireStatus::Ok;
        }
        if (now >= deadline) return AcquireStatus::Timeout;
        std::this_thread::sleep_for(
            std::chrono::microseconds(std::min<int64_t>(4000, deadline - now)));
    }
}

void X11ShmCapture::destroyImage()
{
    auto* image = static_cast<XImage*>(m_ShmImage);
    m_ShmImage = nullptr;
    if (image) {
        // The pixels are the segment's, not the library's to free.
        image->data = nullptr;
        image->f.destroyImage(image);
    }
    if (m_Segment.shmaddr) ::shmdt(m_Segment.shmaddr);
    m_Segment = ShmSegment{};
}

void X11ShmCapture::stop()
{
    m_PointerReader.stop();
    if (m_Damage) {
        m_Damage->stop();
        m_Damage.reset();
    }
    if (m_Display) {
        std::lock_guard<std::mutex> xlib(platform::xlibMutex());
        // A dead connection is left alone: Xlib allows nothing more on it,
        // closing included (X11Damage).
        if (!m_Dead.load()) {
            if (m_ShmAttached) {
                m_Lib->shmDetach(m_Display, &m_Segment);
                m_Lib->sync(m_Display, 0);
            }
            m_Lib->closeDisplay(m_Display);
        }
        m_Display = nullptr;
        log::info("[native] X11 capture: " + std::to_string(m_Frames) + " frame(s) read, " +
                  std::to_string(m_Errors) + " refused");
    }
    destroyImage();
    m_ShmAttached = false;
    m_Pixels = nullptr;
    m_Copy.clear();
    m_Frames = 0;
    m_Errors = 0;
    m_FirstDone = false;
    m_Cursor = CursorState{};
    m_CursorFresh.store(false);
}

} // namespace mw::native::capture
