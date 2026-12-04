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
 * Keyboard mapping, experimental: any physical key sent to the host as
 * another, or not at all.
 *
 * Hidden behind the host's file-only "keyboard_mapping" setting: without it
 * nothing here runs, and the stream reads its keys exactly as before. With it,
 * Settings → Keyboard offers a "Keyboard Mapping" button, and the list it
 * edits is kept by this browser, for every host.
 *
 * The mapping rewrites the keyboard event before the stream reads it, like the
 * Cmd ↔ Ctrl swap (ShortcutSwap.js): held keys, their releases, the heartbeat
 * and the modifier reconciliation then speak of the host's keys alone, while
 * the stream's own combos and the browser's paste event keep reading the real
 * keystroke — no mapping can lock the viewer out of the stream.
 *
 * The mapping model and the editing dialog come from pull request #57.
 */

import { SWAP_CODES } from './ShortcutSwap.js';

/** Where this browser keeps the list. */
export const STORAGE_KEY = 'mw-keyboard-mapping';

/** No more rows than a dialog can sensibly show. */
export const MAX_MAPPINGS = 64;

/** Each modifier key against the DOM flag that says it is held. */
export const MODIFIER_FLAGS = Object.freeze({
    ControlLeft: 'ctrlKey',
    ControlRight: 'ctrlKey',
    ShiftLeft: 'shiftKey',
    ShiftRight: 'shiftKey',
    AltLeft: 'altKey',
    AltRight: 'altKey',
    MetaLeft: 'metaKey',
    MetaRight: 'metaKey',
});

const FLAGS = ['ctrlKey', 'shiftKey', 'altKey', 'metaKey'];

/** The DOM's modifier-state name for each flag, and back. */
const STATE_BY_FLAG = Object.freeze({
    ctrlKey: 'Control',
    shiftKey: 'Shift',
    altKey: 'Alt',
    metaKey: 'Meta',
});
const FLAG_BY_STATE = Object.freeze({
    Control: 'ctrlKey',
    Shift: 'shiftKey',
    Alt: 'altKey',
    Meta: 'metaKey',
});

/** The keys of each modifier, left first. */
const FAMILY = Object.freeze({
    ctrlKey: ['ControlLeft', 'ControlRight'],
    shiftKey: ['ShiftLeft', 'ShiftRight'],
    altKey: ['AltLeft', 'AltRight'],
    metaKey: ['MetaLeft', 'MetaRight'],
});

/** The keys the Cmd ↔ Ctrl swap moves: a list touching one of them replaces it. */
const CMD_CTRL = new Set(Object.keys(SWAP_CODES));

/**
 * The list as the stream may use it: one target per source, a source never its
 * own target, codes the stream knows, an empty target for a key turned off.
 *
 * @param {unknown} value what was stored
 * @param {(code: string) => boolean} validCode
 * @returns {Record<string, string>}
 */
export function normalizeMappings(value, validCode = () => true) {
    const out = {};
    const source = value && typeof value === 'object' ? value.mappings || {} : {};
    if (!source || typeof source !== 'object') return out;
    for (const [from, to] of Object.entries(source).slice(0, MAX_MAPPINGS)) {
        if (typeof from !== 'string' || typeof to !== 'string') continue;
        if (from === to || !validCode(from) || (to !== '' && !validCode(to))) continue;
        out[from] = to;
    }
    return out;
}

/**
 * The list this browser keeps, unchecked: the stream checks it against the
 * keys it knows.
 *
 * @param {Storage} [storage]
 * @returns {Record<string, string>}
 */
export function loadMappings(storage = globalThis.localStorage) {
    try {
        return normalizeMappings(JSON.parse(storage?.getItem(STORAGE_KEY) || '{}'));
    } catch {
        return {};
    }
}

/**
 * @param {Record<string, string>} mappings
 * @param {Storage} [storage]
 */
export function saveMappings(mappings, storage = globalThis.localStorage) {
    storage?.setItem(STORAGE_KEY, JSON.stringify({ mappings }));
}

/** Whether the list moves Cmd or Ctrl, either way. */
export function touchesCmdCtrl(mappings) {
    return Object.entries(mappings || {}).some(
        ([from, to]) => CMD_CTRL.has(from) || CMD_CTRL.has(to),
    );
}

/**
 * e.key for a key the mapping sends in place of another: the modifier's name,
 * the letter or digit it types on a US layout, or the code itself for a named
 * key (Escape, Tab, ArrowUp, F5…).
 *
 * @param {string} code
 * @returns {string}
 */
export function keyName(code) {
    const flag = MODIFIER_FLAGS[code];
    if (flag) return STATE_BY_FLAG[flag];
    if (/^Key[A-Z]$/.test(code)) return code.slice(3).toLowerCase();
    if (/^Digit[0-9]$/.test(code)) return code.slice(5);
    if (code === 'Space') return ' ';
    return code;
}

/**
 * The keyboard event as the host is to see it, through a mapping.
 *
 * It keeps which real keys are down, because a modifier flag does not say
 * which of its two keys holds it: with only the left Alt mapped, Alt held on
 * the right stays Alt.
 */
export class KeyMapper {
    /**
     * @param {Record<string, string>} table every source and its target ('' = off)
     * @param {(code: string) => number} vk the host's virtual key for a code
     * @param {Set<string>} [userCodes] the viewer's own sources, as opposed to
     *        the swap's: only those make a keystroke positional (positional())
     */
    constructor(table, vk, userCodes = new Set(Object.keys(table))) {
        this.table = table;
        this.vk = vk;
        this.user = userCodes;
        /** @type {Set<string>} the real codes down now */
        this.held = new Set();
    }

    /** The host's code for a real key; '' when the mapping turns it off. */
    hostCode(code) {
        return Object.hasOwn(this.table, code) ? this.table[code] : code;
    }

    /** Nothing is held any more (focus lost, every key released). */
    reset() {
        this.held.clear();
    }

    /**
     * The modifier flags the host is to see.
     *
     * @param {(flag: string) => boolean} has whether a real flag is set
     * @returns {{ctrlKey: boolean, shiftKey: boolean, altKey: boolean, metaKey: boolean}}
     */
    hostFlags(has) {
        const out = { ctrlKey: false, shiftKey: false, altKey: false, metaKey: false };
        for (const flag of FLAGS) {
            if (!has(flag)) continue;
            const down = FAMILY[flag].filter((code) => this.held.has(code));
            // Held from before the stream had the focus: no press says which
            // side, and the left one is the one people hold.
            const sources = down.length ? down : [FAMILY[flag][0]];
            for (const code of sources) {
                const target = MODIFIER_FLAGS[this.hostCode(code)];
                if (target) out[target] = true;
            }
        }
        // A key that is no modifier here, sent as one (CapsLock → Ctrl).
        for (const code of this.held) {
            if (MODIFIER_FLAGS[code]) continue;
            const target = MODIFIER_FLAGS[this.hostCode(code)];
            if (target) out[target] = true;
        }
        return out;
    }

    /**
     * Whether this keystroke goes by its position alone, with no character:
     * the key itself is one of the viewer's mappings, or a modifier the viewer
     * mapped is held. The character the browser reports was chosen with the
     * real modifiers — Option+E is "é" on a Mac — and the host sees others.
     *
     * @param {KeyboardEvent} real
     */
    positional(real) {
        if (this.user.has(real.code)) return true;
        for (const code of this.held) {
            if (MODIFIER_FLAGS[code] && this.user.has(code)) return true;
        }
        return false;
    }

    /**
     * The same keyboard event, as the host is to see it. A plain object, as
     * with the swap; `ignored` when the mapping turns the key off.
     *
     * @param {KeyboardEvent} e
     * @returns {KeyboardEvent & {ignored?: boolean}}
     */
    hostEvent(e) {
        if (e.type === 'keydown') this.held.add(e.code);
        else if (e.type === 'keyup') this.held.delete(e.code);
        const code = this.hostCode(e.code);
        const mapped = code !== e.code;
        const flags = this.hostFlags((flag) => !!e[flag]);
        const view = {
            type: e.type,
            target: e.target,
            repeat: e.repeat,
            timeStamp: e.timeStamp,
            location: e.location,
            isComposing: e.isComposing,
            code,
            key: mapped ? keyName(code) : e.key,
            keyCode: mapped ? this.vk(code) || 0 : e.keyCode,
            ...flags,
            ignored: mapped && code === '',
            preventDefault: () => e.preventDefault(),
            stopPropagation: () => e.stopPropagation(),
        };
        if (typeof e.getModifierState === 'function') {
            view.getModifierState = (name) => {
                const flag = FLAG_BY_STATE[name];
                if (!flag) return e.getModifierState(name);
                return this.hostFlags((f) => !!e.getModifierState(STATE_BY_FLAG[f]))[flag];
            };
        }
        return /** @type {KeyboardEvent & {ignored?: boolean}} */ (/** @type {unknown} */ (view));
    }
}

/**
 * The mapper a stream uses, or null when the viewer mapped nothing.
 *
 * The swap alone keeps its own path (ShortcutSwap.hostKeyEvent). With a list,
 * the swap joins it unless the list moves Cmd or Ctrl itself: then the list
 * decides for those keys, and the swap is off for the stream.
 *
 * @param {{swap: boolean, mappings: Record<string, string>|null, vk: (code: string) => number}} o
 * @returns {KeyMapper|null}
 */
export function keyMapperFor({ swap, mappings, vk }) {
    if (!mappings || Object.keys(mappings).length === 0) return null;
    const table = { ...(swap && !touchesCmdCtrl(mappings) ? SWAP_CODES : {}), ...mappings };
    return new KeyMapper(table, vk, new Set(Object.keys(mappings)));
}
