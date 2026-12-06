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
 * #68) watches it on the guest page its join handed over (/p/…). Unlike an
 * invitation's guest it is signed in here, and has an app list to go back to:
 * once the stream ends, or once it leaves, it goes there.
 *
 * This tab's memory of that join (sessionStorage: this tab only, gone with
 * it), and the line the app list says when it opens again.
 */

import { tunnelHostId } from '../net/tunnelBridge.js';

const SEAT_KEY = 'mw-joined-seat';
const TOAST_KEY = 'mw-joined-seat-toast';

/** @returns {Storage|null} */
function store() {
    try {
        return window.sessionStorage;
    } catch {
        return null;
    }
}

/** The invitation token of a guest page's path ("/p/<token>"), or ''. */
function tokenOf(path) {
    if (typeof path !== 'string' || !path.startsWith('/p/')) return '';
    try {
        return decodeURIComponent(path.slice('/p/'.length));
    } catch {
        return '';
    }
}

/**
 * Where the guest page of @p path is opened from this page: as it is on a
 * direct address; through the introduction server, the bootstrap's own
 * address with the token in the fragment, which it hands to /p.
 * @param {string} path the join's answer ("/p/<token>")
 * @returns {string}
 */
export function guestPageAddress(path) {
    const id = tunnelHostId();
    const token = tokenOf(path);
    return id && token ? `/${id}#t=${encodeURIComponent(token)}` : path;
}

/** This page's app list: the root, or the bootstrap's address through the tunnel. */
function appsAddress() {
    const id = tunnelHostId();
    return id ? `/${id}` : '/';
}

/**
 * Remember that this tab joined a stream through @p path (the guest page the
 * join answered with), on the host named @p hostName.
 * @param {string} path
 * @param {string} hostName
 */
export function rememberJoin(path, hostName) {
    const s = store();
    const token = tokenOf(path);
    if (!s || !token) return;
    try {
        s.setItem(SEAT_KEY, JSON.stringify({ token, host: String(hostName || '') }));
    } catch {}
}

/**
 * The join the guest page of @p token came from, or null: an invitation's
 * guest, or a page opened anywhere else.
 * @param {string} token this guest page's invitation token
 * @returns {{token: string, host: string}|null}
 */
export function joinedHere(token) {
    const s = store();
    if (!s || !token) return null;
    try {
        const seat = JSON.parse(s.getItem(SEAT_KEY) || 'null');
        if (!seat || seat.token !== token) return null;
        return { token: seat.token, host: typeof seat.host === 'string' ? seat.host : '' };
    } catch {
        return null;
    }
}

/**
 * Leave the guest page for the app list, which says @p toast once it opens
 * (nothing when empty: a device's own Leave). The join is forgotten.
 * @param {string} [toast]
 */
export function backToApps(toast) {
    const s = store();
    if (s) {
        try {
            s.removeItem(SEAT_KEY);
            if (toast) s.setItem(TOAST_KEY, toast);
            else s.removeItem(TOAST_KEY);
        } catch {}
    }
    location.assign(appsAddress());
}

/**
 * The line the app list says once, after a joined stream ended: read and
 * forgotten. '' when there is none.
 * @returns {string}
 */
export function takeAppsToast() {
    const s = store();
    if (!s) return '';
    try {
        const text = s.getItem(TOAST_KEY) || '';
        s.removeItem(TOAST_KEY);
        return text;
    } catch {
        return '';
    }
}
