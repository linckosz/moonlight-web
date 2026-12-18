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
 * The Keyboard Mapping dialog, opened from Settings → Keyboard (Advanced).
 *
 * A list of physical keys and what each is sent as, a target left empty
 * turning its key off. Each key is taken by a press, on a physical or a
 * virtual keyboard. Kept by this browser for every host
 * (util/KeyMapping.js), and read when a stream starts.
 *
 * The dialog comes from pull request #57's key mapping editor.
 */

import { t } from '../i18n/i18n.js';
import { MAX_MAPPINGS, loadMappings, saveMappings } from '../util/KeyMapping.js';
import { StreamView } from './StreamView.js';

function button(parent, key, action, className = 'btn btn-secondary') {
    const b = document.createElement('button');
    b.type = 'button';
    b.className = className;
    b.textContent = t(key);
    b.addEventListener('click', action);
    parent.append(b);
    return b;
}

function paragraph(parent, key) {
    const p = document.createElement('p');
    p.className = 'setting-desc';
    p.textContent = t(key);
    parent.append(p);
    return p;
}

/**
 * Check what the rows say, in order.
 *
 * @param {Array<[string, string]>} rows source and target, as typed
 * @param {Set<string>} valid the codes the stream can send
 * @returns {{mappings: Record<string, string>} | {error: string}} the list, or
 *          the i18n key of what is wrong with it
 */
export function readRows(rows, valid) {
    /** @type {Record<string, string>} */
    const mappings = {};
    for (const [rawFrom, rawTo] of rows) {
        const from = rawFrom.trim();
        const to = rawTo.trim();
        // A row left blank on both sides is no mapping at all.
        if (!from && !to) continue;
        if (!valid.has(from) || (to && !valid.has(to)))
            return { error: 'settings.keyMappingInvalidCode' };
        if (Object.hasOwn(mappings, from)) return { error: 'settings.keyMappingDuplicate' };
        if (from === to) return { error: 'settings.keyMappingSameCode' };
        mappings[from] = to;
    }
    return { mappings };
}

/**
 * The key that types a character, for a key pressed on a virtual keyboard:
 * it has no position, only what it types. The browser's own layout when it
 * tells it (navigator.keyboard.getLayoutMap), the US one otherwise.
 *
 * @param {string} char one character
 * @param {Set<string>} valid the codes the stream can send
 * @param {Map<string, string> | null} [layoutMap] code → character, unshifted
 * @returns {string} the code, or '' where no key types it
 */
export function codeForChar(char, valid, layoutMap = null) {
    if (!char) return '';
    const lower = char.toLowerCase();
    if (layoutMap && typeof layoutMap.forEach === 'function') {
        let found = '';
        layoutMap.forEach((value, code) => {
            if (!found && valid.has(code) && (value === char || value === lower)) found = code;
        });
        if (found) return found;
    }
    for (const [code, chars] of Object.entries(StreamView.US_LAYOUT_CHARS)) {
        if (valid.has(code) && chars.includes(char)) return code;
    }
    return '';
}

/**
 * A field that takes its key by a press. A tap (or Enter, or Space) makes it
 * listen; the next key pressed fills it: a physical key by its code, a
 * virtual keyboard's by the key that types its character. A pick in the list
 * of codes fills it too. Backspace or Delete, while it does not listen, empty
 * it. Leaving it puts back what it held.
 *
 * @param {HTMLInputElement} field
 * @param {Set<string>} valid the codes the stream can send
 * @param {() => Map<string, string> | null} layoutMap the browser's layout, once read
 * @param {(code: string) => void} [onSet] told of each key taken (the
 *        on-screen controller's editor uses the field for one press at a time)
 */
export function takeKeyByPress(field, valid, layoutMap, onSet = null) {
    let kept = field.value;
    let listening = false;
    const placeholder = field.placeholder;
    const stop = () => {
        listening = false;
        field.classList.remove('key-mapping-listening');
        field.placeholder = placeholder;
        field.value = kept;
    };
    const set = (code) => {
        kept = code;
        stop();
        if (onSet) onSet(code);
    };
    const listen = () => {
        listening = true;
        field.classList.add('key-mapping-listening');
        field.placeholder = t('settings.keyMappingPress');
        field.value = '';
    };
    field.addEventListener('pointerdown', () => {
        if (!listening) listen();
    });
    field.addEventListener('keydown', (e) => {
        if (!listening) {
            if (e.key === 'Enter' || e.key === ' ') {
                e.preventDefault();
                listen();
            } else if (e.key === 'Backspace' || e.key === 'Delete') {
                e.preventDefault();
                kept = '';
                field.value = '';
            } else if (e.key && e.key.length === 1 && !e.ctrlKey && !e.metaKey) {
                // Not typed: a key is taken by a press, or picked in the list.
                e.preventDefault();
            }
            return;
        }
        // A virtual keyboard's key has no code: its character comes as input.
        if (e.isComposing || !valid.has(e.code)) return;
        // Escape and Tab too: the key pressed is the key wanted.
        e.preventDefault();
        e.stopPropagation();
        set(e.code);
    });
    field.addEventListener('input', (e) => {
        const value = field.value.trim();
        if (valid.has(value)) {
            set(value);
            return;
        }
        const typed = (e && /** @type {InputEvent} */ (e).data) || field.value;
        const code = listening
            ? codeForChar(Array.from(typed).pop() || '', valid, layoutMap())
            : '';
        if (code) set(code);
        else field.value = listening ? '' : kept;
    });
    field.addEventListener('blur', () => {
        if (listening) stop();
    });
    return {
        clear() {
            kept = '';
            stop();
        },
        listen,
    };
}

/**
 * Open the dialog over the page.
 *
 * @param {{codes?: string[], storage?: Storage}} [options] the key codes
 *        offered (the stream's, by default) and where the list is kept
 * @returns {HTMLDialogElement}
 */
export function openKeyMappingDialog(options = {}) {
    const codes = options.codes || StreamView.KEY_CODES;
    const storage = options.storage || globalThis.localStorage;
    const valid = new Set(codes);
    document.querySelector('dialog.key-mapping-dialog')?.remove();
    // The browser's layout, where it tells it: a virtual keyboard's character
    // then names the key that types it here.
    /** @type {Map<string, string> | null} */
    let layoutMap = null;
    try {
        globalThis.navigator?.keyboard
            ?.getLayoutMap?.()
            .then((map) => (layoutMap = map))
            .catch(() => {});
    } catch {
        // No layout: the US one names the keys.
    }

    const dialog = document.createElement('dialog');
    dialog.className = 'key-mapping-dialog';
    // Where <dialog> has no close() (older engines), it simply goes.
    const close = () => {
        if (typeof dialog.close === 'function') dialog.close();
        else dialog.remove();
    };
    dialog.setAttribute('aria-label', t('settings.keyboardMapping'));
    const title = document.createElement('h2');
    title.textContent = t('settings.keyboardMapping');
    dialog.append(title);

    // Plain lines, as everywhere in Settings: the example is read, not hunted
    // for behind an icon.
    paragraph(dialog, 'settings.keyMappingHint');
    paragraph(dialog, 'settings.keyMappingExample');
    paragraph(dialog, 'settings.keyMappingSwapNote');

    const status = document.createElement('p');
    status.className = 'key-mapping-status';
    status.setAttribute('role', 'status');
    dialog.append(status);

    const table = document.createElement('table');
    const head = document.createElement('thead');
    const headings = document.createElement('tr');
    for (const key of ['keyMappingFrom', 'keyMappingTo', 'keyMappingRemove']) {
        const th = document.createElement('th');
        th.textContent = t('settings.' + key);
        headings.append(th);
    }
    head.append(headings);
    table.append(head);
    const body = document.createElement('tbody');
    table.append(body);
    dialog.append(table);

    const list = document.createElement('datalist');
    list.id = 'key-mapping-codes';
    for (const code of codes) {
        const option = document.createElement('option');
        option.value = code;
        list.append(option);
    }
    dialog.append(list);

    /** @type {Array<{row: HTMLTableRowElement, fields: HTMLInputElement[]}>} */
    const rows = [];
    const addRow = (from = '', to = '') => {
        if (rows.length >= MAX_MAPPINGS) return;
        const row = document.createElement('tr');
        const fields = [];
        const taking = [];
        for (const [side, value] of [from, to].entries()) {
            const cell = document.createElement('td');
            const field = document.createElement('input');
            field.type = 'text';
            field.className = 'settings-input';
            field.value = value;
            field.setAttribute('list', list.id);
            field.setAttribute(
                'aria-label',
                t(side ? 'settings.keyMappingTo' : 'settings.keyMappingFrom'),
            );
            field.placeholder = t(
                side ? 'settings.keyMappingIgnoreHint' : 'settings.keyMappingKeyCode',
            );
            field.autocomplete = 'off';
            field.spellcheck = false;
            field.setAttribute('autocapitalize', 'off');
            const taken = takeKeyByPress(field, valid, () => layoutMap);
            taking.push(taken);
            const clear = document.createElement('button');
            clear.type = 'button';
            clear.className = 'btn btn-secondary btn-small key-mapping-clear';
            clear.textContent = '×';
            clear.setAttribute('aria-label', t('settings.keyMappingClear'));
            clear.title = t('settings.keyMappingClear');
            clear.addEventListener('click', () => taken.clear());
            cell.append(field, clear);
            row.append(cell);
            fields.push(field);
        }
        const cell = document.createElement('td');
        button(cell, 'settings.keyMappingRemove', () => {
            rows.splice(
                rows.findIndex((r) => r.row === row),
                1,
            );
            row.remove();
        });
        row.append(cell);
        body.append(row);
        rows.push({ row, fields });
        // A new row listens at once: the next key pressed is its key.
        if (!from) {
            fields[0].focus();
            taking[0].listen();
        }
    };
    for (const [from, to] of Object.entries(loadMappings(storage))) addRow(from, to);

    const actions = document.createElement('div');
    actions.className = 'key-mapping-actions';
    dialog.append(actions);
    const add = button(actions, 'settings.keyMappingAdd', () => addRow());
    button(
        actions,
        'settings.keyMappingApply',
        () => {
            const read = readRows(
                rows.map(({ fields: [source, target] }) => [source.value, target.value]),
                valid,
            );
            if ('error' in read) {
                status.textContent = t(read.error);
                return;
            }
            saveMappings(read.mappings, storage);
            close();
        },
        'btn btn-primary',
    );
    button(actions, 'settings.keyMappingClose', close);

    dialog.addEventListener('close', () => dialog.remove());
    document.body.append(dialog);
    if (typeof dialog.showModal === 'function') dialog.showModal();
    else dialog.setAttribute('open', '');
    // The first field, or Add on an empty list: a modal dialog otherwise puts
    // the focus on its first control, whatever that is.
    (body.querySelector('input') || add).focus({ preventScroll: true });
    return dialog;
}
