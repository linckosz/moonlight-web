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

import { t } from '../i18n/i18n.js';
import { escapeHtml } from '../util/escapeHtml.js';

/**
 * Windows shortcuts sent from the stream bar: the viewer's own system or
 * browser keeps most of them from ever reaching the page.
 *
 * Ctrl+Alt+Del and Win+L are left out: Windows takes neither from an injected
 * key, so on a Sunshine host they would do nothing.
 *
 * @typedef {{name: string, vk: number, ch?: string}} ShortcutKey
 * @typedef {{id: string, label: string, keys: ShortcutKey[]}} HostShortcut
 */

/** @type {Record<string, ShortcutKey>} */
const K = {
    win: { name: 'Win', vk: 0x5b },
    ctrl: { name: 'Ctrl', vk: 0x11 },
    alt: { name: 'Alt', vk: 0x12 },
    shift: { name: 'Shift', vk: 0x10 },
    tab: { name: 'Tab', vk: 0x09 },
    enter: { name: 'Enter', vk: 0x0d },
    esc: { name: 'Esc', vk: 0x1b },
    f4: { name: 'F4', vk: 0x73 },
};

/** A letter: its US key, and the character a host may find it by. */
const letter = (c) => ({ name: c, vk: c.charCodeAt(0), ch: c.toLowerCase() });

/** @returns {HostShortcut[]} */
export function hostShortcuts() {
    return [
        { id: 'startMenu', label: t('hostShortcuts.startMenu'), keys: [K.win] },
        { id: 'switchWindow', label: t('hostShortcuts.switchWindow'), keys: [K.alt, K.tab] },
        { id: 'taskView', label: t('hostShortcuts.taskView'), keys: [K.win, K.tab] },
        { id: 'showDesktop', label: t('hostShortcuts.showDesktop'), keys: [K.win, letter('D')] },
        { id: 'fullscreen', label: t('hostShortcuts.fullscreen'), keys: [K.alt, K.enter] },
        { id: 'closeWindow', label: t('hostShortcuts.closeWindow'), keys: [K.alt, K.f4] },
        {
            id: 'taskManager',
            label: t('hostShortcuts.taskManager'),
            keys: [K.ctrl, K.shift, K.esc],
        },
        { id: 'explorer', label: t('hostShortcuts.explorer'), keys: [K.win, letter('E')] },
        { id: 'gameBar', label: t('hostShortcuts.gameBar'), keys: [K.win, letter('G')] },
        { id: 'settings', label: t('hostShortcuts.settings'), keys: [K.win, letter('I')] },
        { id: 'projection', label: t('hostShortcuts.projection'), keys: [K.win, letter('P')] },
        {
            id: 'screenshot',
            label: t('hostShortcuts.screenshot'),
            keys: [K.win, K.shift, letter('S')],
        },
    ];
}

/** Keys the Suspend button presses, which the window does not list. */
const UNLISTED = {
    run: [K.win, letter('R')],
    enter: [K.enter],
};

/**
 * Whether the stream bar offers them: to whoever owns the stream, on a host not
 * known to run something else than Windows.
 * @param {{playerMode?: boolean, plainHttp?: boolean,
 *          host?: {backendType?: string, hostOs?: string}|null}} who
 * @returns {boolean}
 */
export function canSendShortcuts({ playerMode = false, plainHttp = false, host = null } = {}) {
    if (playerMode || plainHttp || !host || host.backendType === 'wolf') return false;
    return !['linux', 'macos'].includes(String(host.hostOs || '').toLowerCase());
}

/**
 * The input messages of one shortcut: its keys down in order, then up in
 * reverse, the modifiers around the key they apply to.
 * @param {string} id
 * @returns {object[]} empty for an id that is not in the list
 */
export function shortcutMessages(id) {
    const keys = UNLISTED[id] || hostShortcuts().find((s) => s.id === id)?.keys || [];
    const has = (k) => keys.includes(k);
    const mods = {
        ctrlKey: has(K.ctrl),
        shiftKey: has(K.shift),
        altKey: has(K.alt),
        metaKey: has(K.win),
    };
    const message = (type) => (k) => ({
        type,
        keyCode: k.vk,
        code: '',
        key: '',
        ...mods,
        ...(k.ch ? { char: k.ch, chord: true } : {}),
    });
    return [...keys.map(message('keydown')), ...[...keys].reverse().map(message('keyup'))];
}

/** The window's content: one button per shortcut, and Close. */
export function shortcutsHtml() {
    const rows = hostShortcuts()
        .map(({ id, label, keys }) => {
            const kbd = keys
                .map((k) => `<kbd>${escapeHtml(k.name)}</kbd>`)
                .join('<span class="shortcut-plus">+</span>');
            return `<button type="button" class="host-shortcut" data-shortcut="${id}">
                <span class="shortcut-action">${escapeHtml(label)}</span>
                <span class="shortcut-keys">${kbd}</span>
            </button>`;
        })
        .join('');
    return `<div class="share-popin host-shortcuts-popin" role="dialog" aria-modal="true"
                 aria-label="${escapeHtml(t('hostShortcuts.title'))}">
            <h3>${escapeHtml(t('hostShortcuts.title'))}</h3>
            <div class="host-shortcuts-grid">${rows}</div>
            <div class="share-popin-actions">
                <button type="button" class="btn btn-secondary" data-close>${escapeHtml(t('common.close'))}</button>
            </div>
        </div>`;
}
