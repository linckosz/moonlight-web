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
 * The Keyboard Mapping dialog (experimental), opened from Settings → Keyboard
 * where the host's settings.json says "keyboard_mapping": true.
 *
 * A list of physical keys and what each is sent as, a target left empty
 * turning its key off. Kept by this browser for every host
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
 * Open the dialog over the page.
 *
 * @param {{codes?: string[], storage?: Storage}} [options] the key codes
 *        offered (the stream's, by default) and where the list is kept
 * @returns {HTMLDialogElement}
 */
export function openKeyMappingDialog(options = {}) {
    const codes = options.codes || StreamView.KEY_CODES;
    const storage = options.storage || globalThis.localStorage;
    document.querySelector('dialog.key-mapping-dialog')?.remove();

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
            cell.append(field);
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
        if (!from) fields[0].focus();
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
                new Set(codes),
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
