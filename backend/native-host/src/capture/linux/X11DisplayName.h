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

#include <cstddef>
#include <string>

// Which X displays the X11 capture (X11ShmCapture.h) may read: the ones on this
// machine's own socket, and no other.
//
// ":N", ":N.S", "unix:N" and "unix:N.S" name the server listening on
// /tmp/.X11-unix/XN. Every other form reaches a server over a network, or
// through a transport the host has no reason to use: "localhost:N" and
// "host:N" are TCP, "tcp/host:N" and "host/unix:N" name the transport
// themselves, "host::N" is DECnet. A desktop read over TCP is a desktop of
// another machine, or one anybody on the network could have stood up in its
// place: refused, whatever DISPLAY says.

namespace mw::native::capture {

/// Whether @p name is a local X display, as above. Digits only for N and S,
/// at most 9 of each: no sign, no blank, nothing after.
inline bool isLocalX11Display(const std::string& name)
{
    size_t i = 0;
    if (name.compare(0, 4, "unix") == 0) i = 4;
    if (i >= name.size() || name[i] != ':') return false;
    ++i;
    const auto digits = [&name](size_t& at) {
        const size_t from = at;
        while (at < name.size() && name[at] >= '0' && name[at] <= '9')
            ++at;
        return at > from && at - from <= 9;
    };
    if (!digits(i)) return false;
    if (i == name.size()) return true;
    if (name[i] != '.') return false;
    ++i;
    return digits(i) && i == name.size();
}

/// The display's number alone (":0" for "unix:0.1"), for a log line: the
/// rest says nothing a reader needs.
inline std::string x11DisplayForLog(const std::string& name)
{
    if (!isLocalX11Display(name)) return "(not local)";
    const size_t colon = name.find(':');
    const size_t dot = name.find('.', colon);
    return name.substr(colon, dot == std::string::npos ? std::string::npos : dot - colon);
}

} // namespace mw::native::capture
