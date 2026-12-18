/*
 * MoonlightWeb - browser-based Sunshine/GameStream client.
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
 * LinkRejoin - a stream whose link went in a network cut is taken back.
 *
 * A Wi-Fi that roams, a phone moving from Wi-Fi to 4G, a router that blinks:
 * the link goes, the stream on the host does not. The page keeps the last
 * picture under the "Reconnecting..." veil and asks the host about its stream,
 * again and again, until the network answers:
 *
 *   live      the host still streams it: taken back (rejoin_of)
 *   dropped   the host saw the link go and holds the stream for this page a
 *             while (StreamEnds::Dropped): taken back the same way
 *   unknown   no answer (this page's network is still down): asked again,
 *             1, 2, then every 4 s
 *   crashed,  the crash's own way (stream/CrashRelaunch.js)
 *   signed_in
 *   anything  ended (the app closed), stopped (Stop, a take-over elsewhere):
 *   else      the stream ends as it always has; never started again
 *
 * Within REJOIN_WINDOW_MS of the cut, twice at most in five minutes, a count
 * of its own beside the crashes'. A launch the viewer makes themselves starts
 * it again.
 */

export const REJOIN_MAX = 2;
export const REJOIN_HISTORY_MS = 5 * 60 * 1000;
/** How long after the cut the page keeps asking before it ends the stream. */
export const REJOIN_WINDOW_MS = 45 * 1000;
/** The waits between two questions to the host, the last one repeated. */
export const REJOIN_BACKOFF_MS = [1000, 2000, 4000];
/**
 * How long ICE may stay `disconnected` after a connection before the link
 * counts as lost: it often comes back by itself (a Wi-Fi roaming, a mobile
 * handover). `failed` is lost at once.
 */
export const ICE_DISCONNECT_GRACE_MS = 4000;

/** What the host says of a stream that is worth waiting for. */
const WAIT_STATES = new Set(['live', 'dropped', 'unknown']);
/** What the host says of a stream this page takes back. */
const REJOIN_STATES = new Set(['live', 'dropped']);

/**
 * Whether a link lost with the host saying @p state is waited out.
 * @param {string} state
 * @param {number[]} history when the previous rejoins happened (ms)
 * @param {number} now
 * @returns {boolean}
 */
export function shouldTryRejoin(state, history, now) {
    if (!WAIT_STATES.has(state)) return false;
    return recentRejoins(history, now).length < REJOIN_MAX;
}

/**
 * The history with this rejoin in it, and without what has aged out.
 * @param {number[]} history
 * @param {number} now
 * @returns {number[]}
 */
export function recordRejoin(history, now) {
    return [...recentRejoins(history, now), now];
}

/**
 * Asks the host about the lost stream until it can be taken back, the host
 * says it is over, the window runs out or the viewer gives up.
 *
 * Resolves with 'rejoin' (take it back), 'cancelled' (@p cancelled said so,
 * nothing more to do), 'timeout' (the window ran out), or the host's own word
 * for a stream that is not waited for ('ended', 'stopped', 'crashed',
 * 'signed_in'...), for the caller to end it or hand it to the crash's way.
 *
 * @param {{
 *   ask: () => Promise<string>,
 *   cancelled: () => boolean,
 *   now?: () => number,
 *   sleep?: (ms: number) => Promise<void>,
 *   windowMs?: number,
 * }} opts
 * @returns {Promise<string>}
 */
export async function waitToRejoin({
    ask,
    cancelled,
    now = () => Date.now(),
    sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms)),
    windowMs = REJOIN_WINDOW_MS,
}) {
    const deadline = now() + windowMs;
    for (let attempt = 0; ; attempt++) {
        const wait = REJOIN_BACKOFF_MS[Math.min(attempt, REJOIN_BACKOFF_MS.length - 1)];
        if (now() + wait > deadline) return 'timeout';
        await sleep(wait);
        if (cancelled()) return 'cancelled';
        let state;
        try {
            state = await ask();
        } catch {
            state = 'unknown';
        }
        if (cancelled()) return 'cancelled';
        if (REJOIN_STATES.has(state)) return 'rejoin';
        if (state !== 'unknown') return state;
    }
}

/**
 * Holds ICE's `disconnected` for ICE_DISCONNECT_GRACE_MS before the link
 * counts as lost, and lets a return to `connected` or `completed` within it
 * pass unnoticed. Every ICE state of a connection that was up goes through
 * update(); @p onLost is called once, with the state that lost it.
 */
export class IceDisconnectGrace {
    /**
     * @param {(state: string) => void} onLost
     * @param {number} [graceMs]
     */
    constructor(onLost, graceMs = ICE_DISCONNECT_GRACE_MS) {
        this._onLost = onLost;
        this._graceMs = graceMs;
        /** @type {ReturnType<typeof setTimeout>|null} */
        this._timer = null;
        this._lost = false;
    }

    /** @param {string} state the connection's ICE state now */
    update(state) {
        if (this._lost) return;
        if (state === 'connected' || state === 'completed') {
            this.cancel();
        } else if (state === 'failed') {
            this.cancel();
            this._lose(state);
        } else if ((state === 'disconnected' || state === 'checking') && !this._timer) {
            // Checking again is not back yet: the grace runs on.
            this._timer = setTimeout(() => {
                this._timer = null;
                this._lose('disconnected');
            }, this._graceMs);
        }
    }

    /** Whether a `disconnected` is being waited out. */
    get waiting() {
        return this._timer !== null;
    }

    /** Stops waiting, without losing anything: the connection is closing. */
    cancel() {
        if (this._timer) clearTimeout(this._timer);
        this._timer = null;
    }

    /** @param {string} state */
    _lose(state) {
        this._lost = true;
        this._onLost(state);
    }
}

/**
 * @param {number[]} history
 * @param {number} now
 * @returns {number[]}
 */
function recentRejoins(history, now) {
    return (history || []).filter((at) => now - at < REJOIN_HISTORY_MS);
}
