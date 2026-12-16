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
 * With several devices on one stream (multi_session_enabled, issue #68), the
 * People button in the header of whoever started the stream: how many devices
 * joined it, and a window that sets what they may do. In a booth (--noadmin),
 * one level for the devices that join next and one for each device already
 * there, never above the server's own limit (multi_session_level). Elsewhere,
 * each device's level, which only comes down from the one it joined at, and
 * a button that sends it away from the stream. Every change is signed by this
 * browser's key, as a join is.
 *
 * A device's name comes from somebody else's machine: always set as text.
 */

import { BackendClient } from '../api/BackendClient.js';
import { t } from '../i18n/i18n.js';
import { Icons } from './icons.js';
import { presenceChanges, toastName } from './SharePresence.js';
import { Toast } from './Toast.js';

const POLL_MS = 5000;
const TOAST_MS = 4000;

/** The four levels, from the least to the most. */
export const LEVELS = Object.freeze(['viewer', 'gamer', 'desktop', 'full']);

/**
 * Whether @p level gives nothing @p ceiling does not: its gamepad and its
 * keyboard and mouse each within the ceiling's — the server's own rule. A
 * ceiling that is not one of the four is a viewer's.
 * @param {string} level
 * @param {string} ceiling
 */
export function levelWithin(level, ceiling) {
    if (!LEVELS.includes(level)) return false;
    const pad = (l) => l === 'gamer' || l === 'full';
    const keys = (l) => l === 'desktop' || l === 'full';
    return (!pad(level) || pad(ceiling)) && (!keys(level) || keys(ceiling));
}

/**
 * What to say when the server refused a level.
 * @param {any} err a BackendError
 */
export function levelErrorText(err) {
    const code = (err && err.responseBody && err.responseBody.error) || '';
    switch (code) {
        case 'pairing_key_required':
        case 'owner_proof_required':
        case 'owner_proof_refused':
            return t('multiSession.peopleNeedsPairing');
        default:
            return t('multiSession.peopleRefused');
    }
}

/**
 * The levels as the server sent them, every field checked. Outside a booth
 * (booth false) a seat's level stays within the one it joined at
 * (entryLevel); a level the server did not name there is a viewer's.
 * @param {any} data
 * @returns {{booth: boolean, defaultLevel: string, ceiling: string, seats: {slot: number, label: string, level: string, entryLevel: string, plainHttp: boolean, streaming: boolean}[]}}
 */
export function readLevels(data) {
    const ceiling = LEVELS.includes(data?.ceiling) ? data.ceiling : 'viewer';
    const seats = (Array.isArray(data?.seats) ? data.seats : [])
        .filter((s) => s && Number.isInteger(s.slot))
        .map((s) => ({
            slot: s.slot,
            label: typeof s.label === 'string' ? s.label : '',
            level: LEVELS.includes(s.level) ? s.level : 'viewer',
            entryLevel: LEVELS.includes(s.entry_level) ? s.entry_level : 'viewer',
            // A TV on plain HTTP holds this seat: said beside its name.
            plainHttp: s.plain_http === true,
            streaming: s.streaming === true,
        }));
    const defaultLevel = LEVELS.includes(data?.default_level) ? data.default_level : ceiling;
    // Nothing said is a booth's window: the one that sends nobody away.
    const booth = data?.booth !== false;
    return { booth, defaultLevel, ceiling, seats };
}

/**
 * The devices on the stream, as the window names them: its label, else
 * "Player N" by its row.
 * @param {ReturnType<typeof readLevels>} levels
 * @returns {Map<string, string>} key to name
 */
export function streamingSeats(levels) {
    const people = new Map();
    (levels?.seats || []).forEach((seat, index) => {
        if (seat.streaming)
            people.set(`s${seat.slot}`, seat.label || t('sharing.playerN', { n: index + 1 }));
    });
    return people;
}

export class JoinedPeople {
    /**
     * @param {HTMLElement} headerEl the .stream-header element
     * @param {HTMLElement|null} beforeEl insert the button before this node (Stop)
     * @param {string} hostUuid the host being streamed
     */
    constructor(headerEl, beforeEl, hostUuid) {
        this.headerEl = headerEl;
        this.beforeEl = beforeEl;
        this.hostUuid = hostUuid;
        /** @type {ReturnType<typeof readLevels>|null} */
        this._levels = null;
        this.btn = null;
        this._timer = null;
        /** @type {HTMLElement|null} */
        this._overlay = null;
        this._busy = false;
        this._msg = '';
        /** @type {Map<string, string>|null} the devices of the last look, null before one */
        this._people = null;
        /** @type {((e: KeyboardEvent) => void)|null} */
        this._onKey = null;
    }

    /**
     * Insert the button. False, with nothing inserted, when the server has no
     * such window for this browser: devices cannot join, or this stream is
     * not this browser's.
     */
    async mount() {
        try {
            this._levels = readLevels(await BackendClient.joinedLevels(this.hostUuid));
            // A first look only sets the scene: who is already there is no news.
            this._people = streamingSeats(this._levels);
        } catch (err) {
            if (err && (err.statusCode === 404 || err.statusCode === 403)) return false;
            // A hiccup: the button still comes, the poll fills it in.
        }
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'stream-presence stream-people';
        btn.innerHTML = `${Icons.users}<span class="stream-presence-count"></span>`;
        btn.addEventListener('click', (e) => {
            e.stopPropagation();
            btn.blur();
            this.open();
        });
        this.headerEl.insertBefore(btn, this.beforeEl);
        this.btn = btn;
        this._paintButton();
        this._timer = setInterval(() => {
            if (!document.hidden) this.refresh();
        }, POLL_MS);
        return true;
    }

    destroy() {
        if (this._timer) clearInterval(this._timer);
        this._timer = null;
        this.close();
        if (this.btn) this.btn.remove();
        this.btn = null;
    }

    async refresh() {
        if (this._busy) return;
        try {
            this._levels = readLevels(await BackendClient.joinedLevels(this.hostUuid));
        } catch (_err) {
            // Not worth interrupting a stream for: the last look stays.
            return;
        }
        this._announceArrivals();
        this._paintButton();
        this._paintWindow();
    }

    /** A toast for each device that came onto the stream since the last look. */
    _announceArrivals() {
        const people = streamingSeats(this._levels);
        if (this._people && this.btn) {
            for (const name of presenceChanges(this._people, people).joined)
                Toast.info(t('multiSession.peopleJoinedToast', { name: toastName(name) }), {
                    durationMs: TOAST_MS,
                });
        }
        this._people = people;
    }

    open() {
        if (this._overlay) return;
        const overlay = document.createElement('div');
        overlay.className = 'pairing-overlay ms-people-overlay';
        overlay.addEventListener('click', (e) => {
            if (e.target === overlay && !this._busy) this.close();
        });
        this._onKey = (e) => {
            if (e.key === 'Escape' && !this._busy) {
                e.stopPropagation();
                this.close();
            }
        };
        document.addEventListener('keydown', this._onKey, true);
        document.body.append(overlay);
        this._overlay = overlay;
        this._msg = '';
        this._paintWindow();
        this.refresh();
    }

    close() {
        if (this._onKey) document.removeEventListener('keydown', this._onKey, true);
        this._onKey = null;
        if (this._overlay) this._overlay.remove();
        this._overlay = null;
    }

    _paintButton() {
        if (!this.btn) return;
        const joined = this._levels ? this._levels.seats.length : 0;
        const count = /** @type {HTMLElement} */ (this.btn.querySelector('.stream-presence-count'));
        // Everyone on the stream, this device too, as a joined device counts
        // them: alone, no number.
        count.textContent = joined > 0 ? String(joined + 1) : '';
        const title = t('multiSession.peopleTitle');
        this.btn.title = title;
        this.btn.setAttribute('aria-label', title);
    }

    /**
     * One level picker: the four levels, those above the server's limit, or
     * above @p entry when one is given, greyed.
     * @param {string} current
     * @param {string} ceiling
     * @param {string} label
     * @param {(level: string) => void} onPick
     * @param {string|null} [entry]
     */
    _picker(current, ceiling, label, onPick, entry = null) {
        const select = document.createElement('select');
        select.className = 'settings-select ms-people-level';
        select.setAttribute('aria-label', label);
        select.disabled = this._busy;
        for (const level of LEVELS) {
            const option = document.createElement('option');
            option.value = level;
            const name = t(`sharing.access.${level}`);
            const allowed =
                levelWithin(level, ceiling) && (entry === null || levelWithin(level, entry));
            option.textContent = allowed
                ? name
                : t('multiSession.peopleAboveCeiling', { level: name });
            option.disabled = !allowed;
            option.selected = level === current;
            select.append(option);
        }
        select.addEventListener('change', () => onPick(select.value));
        return select;
    }

    _paintWindow() {
        const overlay = this._overlay;
        if (!overlay) return;
        // A picker that has the focus keeps it: the poll repaints nothing then.
        if (
            overlay.contains(document.activeElement) &&
            document.activeElement?.tagName === 'SELECT'
        )
            return;
        const levels = this._levels || readLevels(null);

        const dialog = document.createElement('div');
        dialog.className = 'pairing-dialog ms-people';
        dialog.setAttribute('role', 'dialog');
        dialog.setAttribute('aria-modal', 'true');

        const title = document.createElement('h3');
        title.textContent = t('multiSession.peopleTitle');

        // The level of the next devices: a booth's only.
        /** @type {HTMLElement[]} */
        const next = [];
        if (levels.booth) {
            const nextLabel = t('multiSession.peopleNext');
            const row = document.createElement('label');
            row.className = 'ms-people-row ms-people-next';
            const nextText = document.createElement('span');
            nextText.className = 'ms-people-name';
            nextText.textContent = nextLabel;
            row.append(
                nextText,
                this._picker(levels.defaultLevel, levels.ceiling, nextLabel, (level) =>
                    this._set(level, null),
                ),
            );
            next.push(row);
        }

        const list = document.createElement('div');
        list.className = 'ms-people-list';
        if (levels.seats.length === 0) {
            const none = document.createElement('p');
            none.className = 'ms-people-none';
            none.textContent = t('multiSession.peopleNone');
            list.append(none);
        }
        levels.seats.forEach((seat, index) => {
            const name = seat.label || t('sharing.playerN', { n: index + 1 });
            // Outside a booth the row also holds a button: a label would hand
            // its clicks to the picker.
            const row = document.createElement(levels.booth ? 'label' : 'div');
            row.className = 'ms-people-row';
            row.dataset.slot = String(seat.slot);
            const text = document.createElement('span');
            text.className = 'ms-people-name';
            text.textContent = name;
            if (seat.plainHttp) {
                const tag = document.createElement('span');
                tag.className = 'ms-plain-http-tag';
                tag.textContent = t('multiSession.plainHttpTag');
                text.append(' ', tag);
            }
            row.append(
                text,
                this._picker(
                    seat.level,
                    levels.ceiling,
                    name,
                    (level) => this._set(level, seat.slot),
                    levels.booth ? null : seat.entryLevel,
                ),
            );
            if (!levels.booth) {
                const away = document.createElement('button');
                away.type = 'button';
                away.className = 'btn btn-secondary ms-people-away';
                away.textContent = t('multiSession.peopleSendAway');
                away.setAttribute('aria-label', t('multiSession.peopleSendAwayNamed', { name }));
                away.disabled = this._busy;
                away.addEventListener('click', () => this._sendAway(seat.slot));
                row.append(away);
            }
            list.append(row);
        });

        const msg = document.createElement('div');
        msg.className = 'ms-join-msg err';
        msg.setAttribute('role', 'status');
        msg.textContent = this._msg;

        const closeBtn = document.createElement('button');
        closeBtn.type = 'button';
        closeBtn.className = 'btn btn-secondary ms-people-close';
        closeBtn.textContent = t('common.close');
        closeBtn.disabled = this._busy;
        closeBtn.addEventListener('click', () => this.close());

        dialog.append(title, ...next, list, msg, closeBtn);
        overlay.replaceChildren(dialog);
    }

    /** Send one level: of seat @p slot, or with null, of the next devices. */
    async _set(level, slot) {
        if (this._busy) return;
        this._busy = true;
        this._msg = '';
        // The picker gives its focus back, so the window repaints greyed while
        // the server answers, and then shows what it says.
        if (document.activeElement instanceof HTMLElement) document.activeElement.blur();
        this._paintWindow();
        try {
            this._levels = readLevels(
                await BackendClient.setJoinedLevel(this.hostUuid, level, slot),
            );
        } catch (err) {
            this._msg = levelErrorText(err);
        }
        this._busy = false;
        this._paintButton();
        this._paintWindow();
        if (this._msg) this.refresh();
    }

    /** Send the device on seat @p slot away from this stream. */
    async _sendAway(slot) {
        if (this._busy) return;
        this._busy = true;
        this._msg = '';
        if (document.activeElement instanceof HTMLElement) document.activeElement.blur();
        this._paintWindow();
        try {
            this._levels = readLevels(await BackendClient.sendJoinedAway(this.hostUuid, slot));
        } catch (err) {
            const code = (err && err.responseBody && err.responseBody.error) || '';
            this._msg =
                code.startsWith('owner_proof') || code === 'pairing_key_required'
                    ? levelErrorText(err)
                    : t('multiSession.peopleSendAwayRefused');
        }
        this._busy = false;
        this._paintButton();
        this._paintWindow();
        if (this._msg) this.refresh();
    }
}
