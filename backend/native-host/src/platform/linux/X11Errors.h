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

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <utility>

#if defined(__linux__)
#include "XlibLock.h"

#include <dlfcn.h>
#endif

// X errors counted, never the end of the process.
//
// Xlib's default error handler prints and EXITS: a BadWindow on the pointer
// reader's connection, a BadDamage on the damage watch's, a BadMatch on an
// image read while the layout changes, and the whole stream worker would go.
// The handler is the process's, one for every connection of every module
// (X11Layout, X11Pointer, X11Damage, XFixesCursor, X11ShmCapture), so ONE is
// put in place, once, before the first connection any of them opens, and
// never taken back: installX11ErrorHandler(), called by each before its
// XOpenDisplay, outside the Xlib lock (it takes it).
//
// It counts the errors per connection: a module that wants to know whether
// ITS calls failed compares its own display's count before and after them
// (X11ErrorTable::count), and an error on another module's connection is not
// its failure.
//
// X11Layout puts its own counter in place for the length of its read and puts
// the previous handler back after it — this one, since it is installed first.
//
// A connection that dies is the other handler's business: Xlib's IO error
// exit handler, per display, which each module sets on its own.

namespace mw::native::platform {

/// Xlib's XErrorHandler, its display and event as opaque pointers.
using X11ErrorHandler = int (*)(void*, void*);
using X11SetErrorHandler = X11ErrorHandler (*)(X11ErrorHandler);

/// The errors seen, per display. A few slots are enough: one is taken by a
/// display at its first error only, and a module compares counts, so a slot
/// a closed display left to a new one at the same address is harmless.
class X11ErrorTable
{
public:
    static constexpr size_t kSlots = 32;

    /// The handler: counts against @p display, and returns — Xlib goes on.
    static int handler(void* display, void* /*event*/)
    {
        for (Slot& s : slots())
            if (s.display.load() == display) {
                s.errors.fetch_add(1);
                return 0;
            }
        for (Slot& s : slots()) {
            void* empty = nullptr;
            if (s.display.compare_exchange_strong(empty, display) || empty == display) {
                s.errors.fetch_add(1);
                return 0;
            }
        }
        // No slot left: counted against every display, so none misses it.
        unattributed().fetch_add(1);
        return 0;
    }

    /// The errors seen on @p display so far (and those no slot could hold).
    static uint64_t count(const void* display)
    {
        uint64_t n = unattributed().load();
        for (Slot& s : slots())
            if (s.display.load() == display) n += s.errors.load();
        return n;
    }

private:
    struct Slot
    {
        std::atomic<void*> display{nullptr};
        std::atomic<uint64_t> errors{0};
    };
    static Slot (&slots())[kSlots]
    {
        static Slot s[kSlots];
        return s;
    }
    static std::atomic<uint64_t>& unattributed()
    {
        static std::atomic<uint64_t> n{0};
        return n;
    }
};

/// Runs what it is given once, whoever asks and however often.
class X11ErrorInstaller
{
public:
    template <typename Install> void operator()(Install&& install)
    {
        std::call_once(m_Once, std::forward<Install>(install));
    }

private:
    std::once_flag m_Once;
};

#if defined(__linux__)
/// The process's X error handler, installed once (see the file comment).
/// libX11 is opened here too and never closed: the handler lives on in it
/// whichever module closes its own handle.
inline void installX11ErrorHandler()
{
    static X11ErrorInstaller installer;
    installer([] {
        void* x11 = ::dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
        if (!x11) return;
        auto set = reinterpret_cast<X11SetErrorHandler>(::dlsym(x11, "XSetErrorHandler"));
        if (!set) return;
        std::lock_guard<std::mutex> xlib(xlibMutex());
        set(&X11ErrorTable::handler);
    });
}
#endif

} // namespace mw::native::platform
