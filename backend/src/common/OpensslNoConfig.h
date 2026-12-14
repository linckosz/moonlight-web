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

/**
 * OpenSSL's configuration file: the server never reads one.
 *
 * Everything the server needs from OpenSSL is set in code. A configuration
 * file can load providers and modules, so the server starts OpenSSL without
 * it, whatever the environment or the library's built-in path says.
 */
namespace mw::opensslcfg {

/// Starts OpenSSL with its configuration file turned off. Call it first in
/// main(), before anything else uses OpenSSL: OpenSSL starts only once, so
/// every later start keeps this choice. Returns false if OpenSSL could not
/// start at all.
bool refuseConfigFile();

} // namespace mw::opensslcfg
