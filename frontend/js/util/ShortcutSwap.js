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
 * Cmd ↔ Ctrl between a Mac and a PC.
 *
 * A Mac's shortcuts sit on Cmd, a PC's on Ctrl. Streaming from one to the
 * other, Cmd+C reaches a Windows host as Win+C, and Ctrl+C reaches a Mac host
 * as Ctrl+C: neither copies. With the swap on, the two keys trade places on
 * the way to the host, so the hand keeps its own habits. Only between two OS
 * families: a Mac streaming a Mac, or a PC a PC, has nothing to swap.
 *
 * The swap rewrites the keyboard event itself, before the stream reads it:
 * every path behind (held keys, their releases, the heartbeat, the modifier
 * reconciliation) then speaks of the host's keys alone. What stays local — the
 * browser's own paste event, the stream's control combos, the character the
 * client's layout types — keeps reading the real event.
 *
 * The idea, and the first implementation, come from pull request #57.
 */

/** The physical codes that trade places. */
export const SWAP_CODES = Object.freeze({
    MetaLeft: 'ControlLeft',
    MetaRight: 'ControlRight',
    ControlLeft: 'MetaLeft',
    ControlRight: 'MetaRight',
});

/** e.key, and getModifierState()'s names, for the same keys. */
const SWAP_NAMES = Object.freeze({ Meta: 'Control', Control: 'Meta' });

/**
 * The browser's legacy keyCode for the same keys: Control is 17, Meta 91 (left)
 * or 92/93 (right, by browser). Only a fallback — the stream takes the virtual
 * key from the code when it knows it, and it knows all four.
 */
const SWAP_VK = Object.freeze({ 17: 91, 91: 17, 92: 17, 93: 17 });

/** The host OS values the backend gives (HostOsProbe::toString). */
const KNOWN_OS = new Set(['windows', 'linux', 'macos']);

/**
 * Whether the swap applies to this stream.
 *
 * An unknown host OS gets no swap: guessing wrong would move the very keys
 * the viewer relies on. The backend says 'unknown' when it could not tell.
 *
 * @param {boolean} enabled the viewer's setting
 * @param {boolean} appleClient this browser runs on a Mac (or an iPad's keyboard)
 * @param {string|null|undefined} hostOs the host's OS as the backend reports it
 * @returns {boolean}
 */
export function swapApplies(enabled, appleClient, hostOs) {
    if (!enabled) return false;
    const os = String(hostOs || '').toLowerCase();
    if (!KNOWN_OS.has(os)) return false;
    return !!appleClient !== (os === 'macos');
}

/**
 * The host's code for a physical key.
 * @param {string} code
 * @returns {string}
 */
export function swapCode(code) {
    return SWAP_CODES[code] ?? code;
}

/**
 * The same keyboard event, as the host is to see it.
 *
 * A plain object, not a KeyboardEvent: it carries what the stream's handlers
 * read, and hands preventDefault() and getModifierState() back to the real
 * event (the latter with Control and Meta traded).
 *
 * @param {KeyboardEvent} e
 * @returns {KeyboardEvent}
 */
export function hostKeyEvent(e) {
    const swapped = Object.hasOwn(SWAP_CODES, e.code);
    const view = {
        type: e.type,
        target: e.target,
        repeat: e.repeat,
        timeStamp: e.timeStamp,
        location: e.location,
        isComposing: e.isComposing,
        code: swapCode(e.code),
        key: swapped ? (SWAP_NAMES[e.key] ?? e.key) : e.key,
        keyCode: swapped ? (SWAP_VK[e.keyCode] ?? e.keyCode) : e.keyCode,
        ctrlKey: !!e.metaKey,
        metaKey: !!e.ctrlKey,
        altKey: !!e.altKey,
        shiftKey: !!e.shiftKey,
        preventDefault: () => e.preventDefault(),
        stopPropagation: () => e.stopPropagation(),
    };
    if (typeof e.getModifierState === 'function') {
        view.getModifierState = (name) => e.getModifierState(SWAP_NAMES[name] ?? name);
    }
    return /** @type {KeyboardEvent} */ (/** @type {unknown} */ (view));
}
