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

/**
 * A device that joined another device's stream (multi_session_enabled, issue
 * #68) sits on a guest's seat, which the join hands over as an invitation's
 * address ("/p/<token>"). The stream opens on the device's own page: only the
 * token is read from that address.
 */

/**
 * The invitation token of the seat a join answered with, or '' for anything
 * but a guest page's path.
 * @param {unknown} path the join's answer ("/p/<token>")
 * @returns {string}
 */
export function seatTokenOf(path) {
    if (typeof path !== 'string' || !path.startsWith('/p/')) return '';
    try {
        return decodeURIComponent(path.slice('/p/'.length));
    } catch {
        return '';
    }
}
