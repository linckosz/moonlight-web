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
 * HostPointer - the host's pointer, drawn where the host has it.
 *
 * Two pages see no pointer of their own over the picture that means anything:
 *
 *  - a page whose mouse is captured (gaming mode) on a shared feed: the feed's
 *    picture never carries the pointer, and the captured mouse has no arrow;
 *  - a page without the mouse on the host: its arrow is its own, and says
 *    nothing of where the host's pointer is or what it points at.
 *
 * Both draw the host's pointer, in its own shape, at the place the host
 * reports, from nothing else: the page asks for it (`cursorfollow`), and the
 * host then sends its position once per frame, marked `follow`. A report not
 * so marked is for a page that steers its own drawing (a touch screen) and is
 * not one to draw from; a page that does not ask draws nothing here.
 *
 * Pure state: StreamView draws it.
 */

/**
 * Whether this page draws the host's pointer where the host has it.
 *
 * @param {{ pointerLocked: boolean, mouseAllowed: boolean | undefined }} state
 * @returns {boolean}
 */
export function hostPointerWanted(state) {
    return !!state.pointerLocked || state.mouseAllowed === false;
}

export class HostPointer {
    constructor() {
        /** Whether the page draws it (hostPointerWanted). */
        this.wanted = false;
        /** @type {{ x: number, y: number } | null} frame pixels, the hotspot */
        this.pos = null;
    }

    /**
     * The page starts or stops drawing it. A page that stops forgets where it
     * was: the next time, the host says it again.
     *
     * @param {boolean} wanted
     * @returns {boolean} whether it changed
     */
    setWanted(wanted) {
        wanted = !!wanted;
        if (wanted === this.wanted) return false;
        this.wanted = wanted;
        if (!wanted) this.pos = null;
        return true;
    }

    /**
     * A `cursorpos` report from the host.
     *
     * @param {{ x?: unknown, y?: unknown, visible?: unknown, follow?: unknown }} msg
     * @returns {boolean} whether the drawing changed
     */
    noteReport(msg) {
        if (!this.wanted || !msg || msg.follow !== true) return false;
        if (msg.visible === false) {
            const had = this.pos !== null;
            this.pos = null;
            return had;
        }
        const x = Number(msg.x);
        const y = Number(msg.y);
        if (!Number.isFinite(x) || !Number.isFinite(y)) return false;
        this.pos = { x, y };
        return true;
    }

    /** A new link: where the pointer was is the old link's word. */
    reset() {
        this.pos = null;
    }
}
