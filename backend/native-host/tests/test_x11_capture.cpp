/*
 * MoonlightWeb — native capture & encoding engine tests.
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

#include "native_test_framework.h"

#include "capture/linux/X11DisplayName.h"
#include "platform/linux/X11Errors.h"
#if defined(MW_NATIVE_LINUX_GFX)
#include "capture/linux/X11ShmCapture.h"
#include <drm_fourcc.h>
#endif

#include <cstdint>
#include <string>

using namespace mw::native::capture;

// The X11 capture (X11ShmCapture.h): which X servers it reads, when it
// refuses, which images it takes, and that an X error is counted rather than
// the end of the process. The X server itself is not asked here.

using mw::native::platform::X11ErrorHandler;
using mw::native::platform::X11ErrorInstaller;
using mw::native::platform::X11ErrorTable;

namespace {

X11ErrorHandler g_Installed = nullptr;
int g_Sets = 0;

/// XSetErrorHandler, as Xlib does it: installs, returns the one before.
X11ErrorHandler fakeSetErrorHandler(X11ErrorHandler handler)
{
    ++g_Sets;
    const X11ErrorHandler before = g_Installed;
    g_Installed = handler;
    return before;
}

} // namespace

void run_x11_capture_tests()
{
    SECTION("X11 capture — only a local X server");

    for (const char* local : {":0", ":1", ":0.0", ":12.3", "unix:0", "unix:10.1"})
        CHECK(isLocalX11Display(local));
    for (const char* other : {"",
                              ":",
                              "localhost:0",
                              "127.0.0.1:0",
                              "host:0",
                              "host/unix:0",
                              "tcp/host:0",
                              "host::0",
                              "::0",
                              ":0.",
                              ":a",
                              ":0 ",
                              " :0",
                              ":-1",
                              "unix",
                              "unix:",
                              "unix:0.a",
                              ":0.0.0",
                              ":1234567890",
                              "[::1]:0",
                              "unixx:0",
                              "/tmp/launch-abc/org.xquartz:0"})
        CHECK(!isLocalX11Display(other));

    CHECK_EQ(x11DisplayForLog(":0"), std::string(":0"));
    CHECK_EQ(x11DisplayForLog("unix:2.1"), std::string(":2"));
    CHECK_EQ(x11DisplayForLog("remote:0"), std::string("(not local)"));

    SECTION("X11 — one error handler for the process, installed once");
    {
        g_Installed = nullptr;
        g_Sets = 0;
        X11ErrorInstaller installer;
        const auto install = [] { fakeSetErrorHandler(&X11ErrorTable::handler); };
        installer(install);
        installer(install);
        installer(install);
        CHECK_EQ(g_Sets, 1);
        CHECK(g_Installed == &X11ErrorTable::handler);
    }

    SECTION("X11 — an X error is counted against its own connection, and not fatal");
    {
        // Two connections, as the capture's and the pointer reader's would
        // be: addresses only, never dereferenced.
        static char capture = 0;
        static char pointer = 0;
        const uint64_t captureBefore = X11ErrorTable::count(&capture);
        const uint64_t pointerBefore = X11ErrorTable::count(&pointer);
        // What Xlib does on BadWindow: calls the handler, and goes on.
        CHECK_EQ(X11ErrorTable::handler(&pointer, nullptr), 0);
        CHECK_EQ(X11ErrorTable::handler(&pointer, nullptr), 0);
        CHECK_EQ(X11ErrorTable::count(&pointer), pointerBefore + 2);
        // The capture's own calls did not fail.
        CHECK_EQ(X11ErrorTable::count(&capture), captureBefore);
        CHECK_EQ(X11ErrorTable::handler(&capture, nullptr), 0);
        CHECK_EQ(X11ErrorTable::count(&capture), captureBefore + 1);
        CHECK_EQ(X11ErrorTable::count(&pointer), pointerBefore + 2);
    }

#if defined(MW_NATIVE_LINUX_GFX)
    SECTION("X11 capture — refused as root, without a local X server, under Wayland");

    CHECK(!X11ShmCapture::refusalFor(0, ":0", nullptr, "x11").empty());
    CHECK_EQ(X11ShmCapture::refusalFor(1000, nullptr, nullptr, nullptr), std::string("no DISPLAY"));
    CHECK_EQ(X11ShmCapture::refusalFor(1000, "", nullptr, nullptr), std::string("no DISPLAY"));
    CHECK(!X11ShmCapture::refusalFor(1000, "localhost:0", nullptr, "x11").empty());
    CHECK(!X11ShmCapture::refusalFor(1000, "tcp/host:0", nullptr, "x11").empty());
    CHECK(!X11ShmCapture::refusalFor(1000, ":0", "wayland-0", nullptr).empty());
    CHECK(!X11ShmCapture::refusalFor(1000, ":0", nullptr, "wayland").empty());
    CHECK(X11ShmCapture::refusalFor(1000, ":0", nullptr, "x11").empty());
    CHECK(X11ShmCapture::refusalFor(1000, "unix:1", "", nullptr).empty());

    SECTION("X11 capture — the images it reads");

    const size_t full = size_t(7680) * 1080;
    CHECK(X11ShmCapture::imageFits(1920, 1080, 24, 32, 7680, full, 1920, 1080));
    CHECK(X11ShmCapture::imageFits(1920, 1080, 32, 32, 7680, full, 1920, 1080));
    // Padded rows are fine, as long as the bytes are there.
    CHECK(X11ShmCapture::imageFits(1920, 1080, 24, 32, 7744, size_t(7744) * 1080, 1920, 1080));
    CHECK(!X11ShmCapture::imageFits(1920, 1080, 24, 32, 7744, full, 1920, 1080));
    CHECK(!X11ShmCapture::imageFits(1280, 1080, 24, 32, 7680, full, 1920, 1080));
    CHECK(!X11ShmCapture::imageFits(1920, 720, 24, 32, 7680, full, 1920, 1080));
    CHECK(!X11ShmCapture::imageFits(1920, 1080, 16, 16, 3840, full, 1920, 1080));
    CHECK(!X11ShmCapture::imageFits(1920, 1080, 24, 24, 5760, full, 1920, 1080));
    CHECK(!X11ShmCapture::imageFits(1920, 1080, 24, 32, 7676, full, 1920, 1080));
    CHECK(!X11ShmCapture::imageFits(1920, 1080, 24, 32, -7680, full, 1920, 1080));
    CHECK(!X11ShmCapture::imageFits(0, 0, 24, 32, 0, 0, 0, 0));

    CHECK_EQ(X11ShmCapture::fourccFor(0xff0000, 0xff00, 0xff, 0), uint32_t(DRM_FORMAT_XRGB8888));
    CHECK_EQ(X11ShmCapture::fourccFor(0xff, 0xff00, 0xff0000, 0), uint32_t(DRM_FORMAT_XBGR8888));
    CHECK_EQ(X11ShmCapture::fourccFor(0xff0000, 0xff00, 0xff, 1), uint32_t(0));
    CHECK_EQ(X11ShmCapture::fourccFor(0xf800, 0x7e0, 0x1f, 0), uint32_t(0));
#endif
}
