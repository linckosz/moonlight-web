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
 * Fingers as fingers (issue #70): each one a contact of the host's own touch
 * screen, for a host that takes them (inputcaps `touch`). What goes on the
 * wire, with no DOM in it so the tests can hold it — ui/StreamViewNativeTouch.js
 * feeds it the browser's touches.
 *
 * The message, read on a white list by the relay (InputMsg::readTouch):
 *   {"type":"touch","event":"down"|"move"|"up"|"cancel",
 *    "points":[{"id":0,"x":0.5,"y":0.25,"p":0.4}]}
 * `points` are the fingers the browser event changed, numbered 0..9, at
 * fractions of the picture; `p`, the pressure, only where the browser measures
 * one. A cancel carries the numbers alone.
 */

/** Contacts sent at once, numbered 0..MAX_CONTACTS-1 (TouchInput.h). */
export const MAX_CONTACTS = 10;

/** What a finger does on the host (Settings → Touch input). */
export const TOUCH_MODES = /** @type {const} */ (['trackpad', 'screen', 'native']);

/**
 * The saved choice: `touch_mode`, or, from a save older than it, what the
 * Touch Screen Mode box said (`touch_screen`).
 * @param {{touch_mode?: unknown, touch_screen?: unknown} | null | undefined} settings
 * @returns {'trackpad' | 'screen' | 'native'}
 */
export function touchModeOf(settings) {
    const mode = settings ? settings.touch_mode : undefined;
    const known = TOUCH_MODES.find((m) => m === mode);
    if (known) return known;
    return settings && settings.touch_screen === true ? 'screen' : 'trackpad';
}

/**
 * The choices Settings offers: Native touch only in debug mode (a debug build,
 * or debug mode on the server). Anything but a true flag means no debug mode.
 * @param {unknown} debug
 * @returns {Array<'trackpad' | 'screen' | 'native'>}
 */
export function touchModesFor(debug) {
    return TOUCH_MODES.filter((m) => m !== 'native' || debug === true);
}

/**
 * The mode a stream plays: the saved one, except that outside debug mode a
 * saved Native touch plays Touch Screen Mode. The saved value is not changed.
 * @param {{touch_mode?: unknown, touch_screen?: unknown} | null | undefined} settings
 * @param {unknown} debug
 * @returns {'trackpad' | 'screen' | 'native'}
 */
export function launchTouchMode(settings, debug) {
    const mode = touchModeOf(settings);
    return mode === 'native' && debug !== true ? 'screen' : mode;
}

/**
 * The mode Settings saves from its list. Outside debug mode the list has no
 * Native touch: a field that says it anyway gives Touch Screen Mode, and a
 * saved Native touch, shown there as Touch Screen Mode, is kept while the
 * field still says so.
 * @param {unknown} field the list's value
 * @param {'trackpad' | 'screen' | 'native'} saved the mode saved before
 * @param {unknown} debug
 * @returns {'trackpad' | 'screen' | 'native'}
 */
export function savedTouchMode(field, saved, debug) {
    const mode = touchModeOf({ touch_mode: field });
    if (debug === true) return mode;
    if (mode === 'native') return 'screen';
    if (mode === 'screen' && saved === 'native') return 'native';
    return mode;
}

const round5 = (v) => Math.round(v * 1e5) / 1e5;
const clamp01 = (v) => Math.min(1, Math.max(0, v));
const inPicture = (v) => Number.isFinite(v) && v >= 0 && v <= 1;

/**
 * @typedef {object} TouchSample
 * @property {number} identifier the browser's Touch.identifier
 * @property {number} x fraction across the picture (outside 0..1 over the bars)
 * @property {number} y fraction down the picture
 * @property {number} [force] Touch.force: 0 where the browser measures none
 */

/**
 * The fingers this page gives the host, and the number each one goes by.
 *
 * A finger is the host's from the touchstart that put it on the picture to its
 * touchend or touchcancel. Each gets the smallest number free; an eleventh, or
 * one put down over the bars around the picture, is ignored until it lifts —
 * neither sent nor handed to the gestures, so no half of one gesture goes each
 * way. One that slides off the picture stays at its edge.
 *
 * Cancelled from the page (cancelAll: the tab hidden, the window left, the
 * host no longer taking touch), a finger still on the glass stays ignored too
 * until it lifts: a contact cancelled on a real screen never comes back.
 */
export class NativeTouches {
    /** @param {(msg: object) => void} send */
    constructor(send) {
        this._send = send;
        /** @type {Map<number, {id: number, x: number, y: number}>} */
        this._slots = new Map();
        /** Fingers ignored until they lift. @type {Set<number>} */
        this._ignored = new Set();
    }

    /** Whether the finger is this object's: sent to the host, or ignored. */
    owns(identifier) {
        return this._slots.has(identifier) || this._ignored.has(identifier);
    }

    /** Whether any contact is down on the host. */
    get anyDown() {
        return this._slots.size > 0;
    }

    /** @param {TouchSample[]} samples fingers just put down */
    down(samples) {
        const points = [];
        for (const s of samples) {
            if (this.owns(s.identifier)) continue;
            const id = this._freeId();
            if (id < 0 || !inPicture(s.x) || !inPicture(s.y)) {
                this._ignored.add(s.identifier);
                continue;
            }
            const slot = { id, x: s.x, y: s.y };
            this._slots.set(s.identifier, slot);
            points.push(this._point(slot, s.force));
        }
        if (points.length) this._send({ type: 'touch', event: 'down', points });
    }

    /** @param {TouchSample[]} samples fingers that moved */
    move(samples) {
        const points = [];
        for (const s of samples) {
            const slot = this._place(s);
            if (slot) points.push(this._point(slot, s.force));
        }
        if (points.length) this._send({ type: 'touch', event: 'move', points });
    }

    /** @param {TouchSample[]} samples fingers lifted */
    up(samples) {
        const points = [];
        for (const s of samples) {
            const slot = this._place(s);
            if (slot) points.push(this._point(slot, s.force));
            this._slots.delete(s.identifier);
            this._ignored.delete(s.identifier);
        }
        if (points.length) this._send({ type: 'touch', event: 'up', points });
    }

    /** @param {{identifier: number}[]} samples fingers the browser cancelled */
    cancel(samples) {
        const points = [];
        for (const s of samples) {
            const slot = this._slots.get(s.identifier);
            if (slot) points.push({ id: slot.id });
            this._slots.delete(s.identifier);
            this._ignored.delete(s.identifier);
        }
        if (points.length) this._send({ type: 'touch', event: 'cancel', points });
    }

    /**
     * Cancel every contact down on the host. Their fingers stay this object's,
     * ignored, until they lift.
     */
    cancelAll() {
        if (this._slots.size === 0) return;
        const points = [];
        for (const [identifier, slot] of this._slots) {
            points.push({ id: slot.id });
            this._ignored.add(identifier);
        }
        this._slots.clear();
        this._send({ type: 'touch', event: 'cancel', points });
    }

    /** The smallest number no finger goes by, or -1 when all ten are down. */
    _freeId() {
        const used = new Set(Array.from(this._slots.values(), (s) => s.id));
        for (let id = 0; id < MAX_CONTACTS; id++) if (!used.has(id)) return id;
        return -1;
    }

    /** The finger's slot, moved to where it is now, held to the picture's edge. */
    _place(s) {
        const slot = this._slots.get(s.identifier);
        if (!slot) return null;
        if (Number.isFinite(s.x)) slot.x = clamp01(s.x);
        if (Number.isFinite(s.y)) slot.y = clamp01(s.y);
        return slot;
    }

    _point(slot, force) {
        /** @type {{id: number, x: number, y: number, p?: number}} */
        const point = { id: slot.id, x: round5(slot.x), y: round5(slot.y) };
        if (Number.isFinite(force) && force > 0) point.p = Math.round(clamp01(force) * 1e4) / 1e4;
        return point;
    }
}
