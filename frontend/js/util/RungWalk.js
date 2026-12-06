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
 * Where a launch's transport chain goes next (app.js, _onTransportFailed).
 *
 * The chain is the host's (POST /start echoes it); the page walks it one rung
 * at a time. Some rungs cannot show anything in some browsers, and trying
 * them only spends the user's time: a DataChannel or WebSocket rung decodes
 * the picture with WebCodecs, so a browser without a VideoDecoder never gets
 * one from them, while a MediaTrack rung (webrtc-media-*) is decoded by the
 * browser's own media stack. And a browser that signals no UDP candidate of
 * its own (util/LocalUdp.js) cannot pair on any "-udp" rung of that launch.
 */

/** A MediaTrack rung: its picture goes to a <video> the browser decodes. */
export function isMediaRung(mode) {
    return String(mode || '').startsWith('webrtc-media');
}

/**
 * The first rung at or after `from` that this launch can use, or chain.length
 * when none is left.
 *
 * @param {string[]} chain - the launch's transport chain.
 * @param {number} from - the first index to consider.
 * @param {{mediaOnly?: boolean, noUdp?: boolean}} [opts] - mediaOnly: only
 *   MediaTrack rungs; noUdp: no "-udp" rung.
 * @returns {number}
 */
export function usableRung(chain, from, { mediaOnly = false, noUdp = false } = {}) {
    const list = Array.isArray(chain) ? chain : [];
    const usable = (mode) =>
        (!mediaOnly || isMediaRung(mode)) && (!noUdp || !String(mode || '').endsWith('-udp'));
    let i = Math.max(0, Math.trunc(Number(from) || 0));
    while (i < list.length && !usable(list[i])) i++;
    return i;
}
