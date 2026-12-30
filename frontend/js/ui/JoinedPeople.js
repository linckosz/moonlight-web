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
 * Where each stream has a PIN of its own (multi_session_pin_mode "stream"), the
 * window is for the owners of the stream, who may be devices that joined it: the
 * PIN, shown on a click, copied, drawn again; and of each other device, the one
 * that started the stream included, whether it is an owner too, its level, and a
 * button that stops its stream. The server says at each look what this browser
 * may do, and the button comes and goes with it. The PIN stays in this object
 * while the window is open and nowhere else: never stored, never logged.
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
const ROLE_TOAST_MS = 7000;

/**
 * What a browser may do on a stream it is on.
 * @typedef {{readPin: boolean, newPin: boolean, nameOwner: boolean, remove: boolean, lower: boolean, giveLink: boolean}} StreamRights
 */

/** @type {Readonly<StreamRights>} */
const NO_RIGHTS = Object.freeze({
    readPin: false,
    newPin: false,
    nameOwner: false,
    remove: false,
    lower: false,
    giveLink: false,
});

/** The streams this page was told it runs: said once, whatever view shows it. */
const toldRunning = new Set();

/** A stream's number or a device's, as the server writes it, else ''. */
function numberText(value) {
    return typeof value === 'string' && /^[1-9]\d{0,19}$/.test(value) ? value : '';
}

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
 * What to say when the server refused something of a stream that has a PIN of
 * its own: this browser's key first, else @p otherwise.
 * @param {any} err a BackendError
 * @param {string} otherwise
 */
export function streamErrorText(err, otherwise) {
    const code = (err && err.responseBody && err.responseBody.error) || '';
    return code === 'pairing_key_required' || code.startsWith('owner_proof')
        ? t('multiSession.streamNeedsPairing')
        : otherwise;
}

/**
 * The answer of a server where each stream has a PIN of its own, every field
 * checked: readLevels, and what this browser may do, the stream's number, its
 * PIN's generation, whether a PIN is asked at all, and of each device its
 * number, the highest level it may be given, whether it is the host's own PC,
 * whether it started the stream, whether it is an owner and whether it may be
 * one. No right holds without a stream to use it on.
 * @param {any} data
 */
export function readStream(data) {
    const stream = numberText(data?.stream);
    const may = (name) => stream !== '' && data?.rights?.[name] === true;
    const rows = Array.isArray(data?.seats) ? data.seats : [];
    const levels = readLevels(data);
    return {
        ...levels,
        perStream: true,
        stream,
        generation: Number.isInteger(data?.generation) ? data.generation : 0,
        pinAsked: data?.pin_asked !== false,
        rights: {
            readPin: may('read_pin'),
            newPin: may('new_pin'),
            nameOwner: may('name_owner'),
            remove: may('remove'),
            lower: may('lower'),
            giveLink: may('give_link'),
        },
        seats: levels.seats
            .map((seat) => {
                const row = rows.find((r) => r && r.slot === seat.slot);
                return {
                    ...seat,
                    seat: numberText(row.seat),
                    highestLevel: LEVELS.includes(row.highest_level) ? row.highest_level : 'viewer',
                    thisPc: row.this_pc === true,
                    starter: row.starter === true,
                    owner: row.owner === true,
                    ownerAwaited: row.owner_awaited === true,
                    present: row.present === true,
                    mayOwn: row.may_own === true,
                };
            })
            .filter((seat) => seat.seat !== ''),
    };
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
     * @param {{appId?: number, joined?: boolean, onRights?: (rights: Readonly<StreamRights>) => void, onButton?: (there: boolean) => void}} [opts]
     *   the app streamed, when known; whether this device joined the stream;
     *   and where each stream has a PIN of its own, who hears what this browser
     *   may do there, at the first look and at each change; and who hears
     *   that the button comes or goes
     */
    constructor(headerEl, beforeEl, hostUuid, opts = {}) {
        this.headerEl = headerEl;
        this.beforeEl = beforeEl;
        this.hostUuid = hostUuid;
        this.appId = opts.appId > 0 ? opts.appId : 0;
        this.joined = opts.joined === true;
        this.onRights = opts.onRights || null;
        this.onButton = opts.onButton || null;
        /** @type {any} what readLevels or readStream read last, null before */
        this._levels = null;
        /** Whether each stream has a PIN of its own, as the server last said. */
        this._perStream = BackendClient.multiSessionPinPerStream === true;
        /** @type {StreamRights|null} the rights of the last look */
        this._rights = null;
        /** Whether this browser shares a host of separate sessions (_offStream). */
        this._ownShare = false;
        /** How many are on the stream, as GuestPresence counts them (setCount). */
        this._onStream = 0;
        /** The stream this browser was an owner of at the last look that said so. */
        this._owned = '';
        /** Whether the server ever told this window of a stream. */
        this._hadStream = false;
        this._destroyed = false;
        /** What the window shows, so that a look that brings nothing leaves it. */
        this._painted = '';
        /** The PIN shown, while the window is open, and its generation. */
        this._pin = '';
        this._pinGeneration = -1;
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
     * not this browser's. Where each stream has a PIN of its own, true, and the
     * button is there for as long as this browser has a use for it.
     */
    async mount() {
        try {
            this._read(await this._look());
            // A first look only sets the scene: who is already there is no news.
            this._people = streamingSeats(this._levels);
        } catch (err) {
            if (err && err.statusCode === 404) return false;
            if (!this._perStream && err && err.statusCode === 403) return false;
            // A hiccup: the button still comes, the poll fills it in.
            if (this._perStream) this._offStream(err);
        }
        if (this._destroyed) return false;
        if (this._perStream) this._applyRights();
        else this._addButton();
        this._timer = setInterval(() => {
            if (!document.hidden) this.refresh();
        }, POLL_MS);
        return true;
    }

    _look() {
        return this.appId
            ? BackendClient.joinedLevels(this.hostUuid, this.appId)
            : BackendClient.joinedLevels(this.hostUuid);
    }

    /** Take an answer of the server's as what the window shows. */
    _read(data) {
        this._perStream = data?.per_stream === true;
        this._levels = this._perStream ? readStream(data) : readLevels(data);
        this._hadStream = true;
    }

    /**
     * The server told nothing of a stream with a PIN of its own: @p err. This
     * browser is on none (403, 409) and may do nothing; anything else is a
     * hiccup, and the last look stays.
     */
    _offStream(err) {
        const status = err && err.statusCode;
        if (status !== 403 && status !== 409) return;
        // A host that gives each device its own session has no such stream:
        // the one that streams there shares its own, and the server checks it.
        const own = status === 409 && !this.joined && !this._hadStream;
        this._levels = null;
        if (own === this._ownShare) return;
        this._ownShare = own;
        if (this.onRights) this.onRights({ ...NO_RIGHTS, giveLink: own });
    }

    /**
     * What this browser may do on the stream, as of the last look: the button
     * comes or goes, a change is said, and onRights hears it.
     */
    _applyRights() {
        const before = this._rights;
        const now = this._levels ? this._levels.rights : null;
        if (!now) {
            if (before && this.onRights) this.onRights(NO_RIGHTS);
            this._rights = null;
            this._removeButton();
            return;
        }
        this._rights = now;
        this._ownShare = false;
        const changed =
            !before || Object.keys(NO_RIGHTS).some((name) => before[name] !== now[name]);
        this._sayRights(before, now);
        if (now.remove) this._addButton();
        else this._removeButton();
        if (changed && this.onRights) this.onRights(now);
    }

    /** A toast once this device is an owner of the stream, or is one no more. */
    _sayRights(before, now) {
        const say = (key) => Toast.info(t(key), { durationMs: ROLE_TOAST_MS });
        const { stream } = this._levels;
        if (now.remove) {
            this._owned = stream;
            // The one who started the stream knows; a device that joined may
            // have been made an owner before its first look.
            if (toldRunning.has(stream)) return;
            if (before ? !before.remove : this.joined) say('multiSession.youRunStream');
            toldRunning.add(stream);
            return;
        }
        if (!before || !before.remove) return;
        say('multiSession.youRunStreamNoMore');
        toldRunning.delete(this._owned);
    }

    _addButton() {
        if (this.btn) return;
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
        if (this.onButton) this.onButton(true);
    }

    _removeButton() {
        this.close();
        if (!this.btn) return;
        this.btn.remove();
        this.btn = null;
        if (this.onButton) this.onButton(false);
    }

    destroy() {
        this._destroyed = true;
        if (this._timer) clearInterval(this._timer);
        this._timer = null;
        this._removeButton();
    }

    async refresh() {
        if (this._busy) return;
        try {
            const data = await this._look();
            // Something was asked meanwhile: its own answer is the newer one.
            if (this._busy || this._destroyed) return;
            this._read(data);
        } catch (err) {
            // Not worth interrupting a stream for: the last look stays.
            if (this._destroyed || !this._perStream) return;
            this._offStream(err);
            this._applyRights();
            return;
        }
        if (this._perStream) this._applyRights();
        // Shown, and drawn again since: the new one takes its place.
        if (this._pin && this._pinGeneration !== this._levels.generation)
            await this._askPin('read', true);
        this._announceArrivals();
        this._paintButton();
        this._paintWindow();
    }

    /** A toast for each device that came onto the stream since the last look. */
    _announceArrivals() {
        // An owner alone is told of the devices: the first look since it is one
        // only sets the scene.
        if (this._perStream && !this._levels?.rights.remove) {
            this._people = null;
            return;
        }
        const people = streamingSeats(this._levels);
        // A device that joined hears of the others from GuestPresence.
        if (this._people && this.btn && !this.joined) {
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
        this._forgetPin();
    }

    _forgetPin() {
        this._pin = '';
        this._pinGeneration = -1;
    }

    /**
     * How many are on the stream, for a device that joined it: the same number
     * whatever it may do there.
     * @param {number} count
     */
    setCount(count) {
        this._onStream = count > 0 ? count : 0;
        this._paintButton();
    }

    _paintButton() {
        if (!this.btn) return;
        const joined = this._levels ? this._levels.seats.length : 0;
        const people = this._onStream || (joined > 0 ? joined + 1 : 0);
        const count = /** @type {HTMLElement} */ (this.btn.querySelector('.stream-presence-count'));
        // Everyone on the stream, this device too, as a joined device counts
        // them: alone, no number. A device that joined has the guests' count.
        count.textContent = people > 0 ? String(people) : '';
        const title = t('multiSession.peopleTitle');
        this.btn.title = title;
        this.btn.setAttribute('aria-label', title);
    }

    /**
     * One level picker: the four levels, those above the server's limit, or
     * above @p entry when one is given, greyed. Where each stream has a PIN of
     * its own, @p ceiling is the highest this owner may give.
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
                : t(
                      this._perStream
                          ? 'multiSession.peopleAboveYours'
                          : 'multiSession.peopleAboveCeiling',
                      { level: name },
                  );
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
        if (this._perStream) {
            const shows = JSON.stringify([levels, this._busy, this._msg, this._pinGeneration]);
            if (overlay.firstChild && shows === this._painted) return;
            this._painted = shows;
        }

        const dialog = document.createElement('div');
        dialog.className = 'pairing-dialog ms-people';
        dialog.setAttribute('role', 'dialog');
        dialog.setAttribute('aria-modal', 'true');

        const title = document.createElement('h3');
        title.textContent = t('multiSession.peopleTitle');

        if (this._perStream) {
            dialog.append(title, ...this._streamParts(), ...this._endParts());
            overlay.replaceChildren(dialog);
            return;
        }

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
            row.className = levels.booth ? 'ms-people-row' : 'ms-people-row ms-people-device';
            row.dataset.slot = String(seat.slot);
            const text = document.createElement('span');
            text.className = 'ms-people-name';
            text.textContent = name;
            if (seat.plainHttp) text.append(' ', this._plainHttpTag());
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
                away.textContent = t('sharing.stop');
                away.setAttribute('aria-label', t('multiSession.peopleSendAwayNamed', { name }));
                away.disabled = this._busy;
                away.addEventListener('click', () => this._sendAway(seat.slot));
                row.append(away);
            }
            list.append(row);
        });

        dialog.append(title, ...next, list, ...this._endParts());
        overlay.replaceChildren(dialog);
    }

    _plainHttpTag() {
        const tag = document.createElement('span');
        tag.className = 'ms-plain-http-tag';
        tag.textContent = t('multiSession.plainHttpTag');
        return tag;
    }

    /** What ends the window: what was refused, and Close. */
    _endParts() {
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

        return [msg, closeBtn];
    }

    /** A small button of the window. */
    _button(text, onClick) {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'btn btn-secondary ms-people-small';
        btn.textContent = text;
        btn.disabled = this._busy;
        btn.addEventListener('click', onClick);
        return btn;
    }

    /** The window where each stream has a PIN of its own. */
    _streamParts() {
        const s = this._levels || readStream(null);
        /** @type {HTMLElement[]} */
        const parts = [this._pinBlock(s)];
        if (s.booth && s.rights.lower) {
            const label = t('multiSession.peopleNext');
            const row = document.createElement('label');
            row.className = 'ms-people-row ms-people-next';
            const text = document.createElement('span');
            text.className = 'ms-people-name';
            text.textContent = label;
            row.append(
                text,
                this._picker(s.defaultLevel, s.ceiling, label, (level) =>
                    this._change(
                        () => BackendClient.setStreamLevel(this.hostUuid, s.stream, level, null),
                        t('multiSession.peopleRefused'),
                    ),
                ),
            );
            parts.push(row);
        }

        const list = document.createElement('div');
        list.className = 'ms-people-list';
        if (s.seats.length === 0) {
            const none = document.createElement('p');
            none.className = 'ms-people-none';
            none.textContent = t('multiSession.peopleNone');
            list.append(none);
        }
        s.seats.forEach((seat, index) => list.append(this._deviceRow(s, seat, index)));
        parts.push(list);
        return parts;
    }

    /** The stream's PIN: hidden until asked for, then copied or drawn again. */
    _pinBlock(s) {
        const block = document.createElement('div');
        block.className = 'ms-stream-pin';
        if (!s.pinAsked) {
            const off = document.createElement('p');
            off.className = 'ms-people-none';
            off.textContent = t('multiSession.streamPinOff');
            block.append(off);
            return block;
        }
        const row = document.createElement('div');
        row.className = 'ms-stream-pin-row';
        const label = document.createElement('span');
        label.className = 'ms-people-name';
        label.textContent = t('multiSession.streamPinTitle');
        row.append(label);
        if (this._pin) {
            const code = document.createElement('span');
            code.className = 'ms-stream-pin-code';
            code.textContent = this._pin;
            row.append(
                code,
                this._button(t('common.copy'), () => this._copyPin(code)),
            );
        } else {
            row.append(
                this._button(t('multiSession.streamPinShow'), () => this._askPin('read', false)),
            );
        }
        if (s.rights.newPin)
            row.append(
                this._button(t('admin.joinPinRegenerate'), () => this._askPin('new', false)),
            );
        const hint = document.createElement('p');
        hint.className = 'ms-people-none';
        hint.textContent = t('multiSession.streamPinHint');
        block.append(row, hint);
        return block;
    }

    /** One device on the stream: its level, the end of its stream, whether it is an owner. */
    _deviceRow(s, seat, index) {
        const host = seat.thisPc && seat.starter ? t('sharing.presenceHost') : '';
        const name = seat.label || host || t('sharing.playerN', { n: index + 1 });
        const row = document.createElement('div');
        row.className = 'ms-people-row ms-people-device';
        row.dataset.slot = String(seat.slot);
        const text = document.createElement('span');
        text.className = 'ms-people-name';
        text.textContent = name;
        if (seat.plainHttp) text.append(' ', this._plainHttpTag());
        row.append(text);
        // The one who started it is given a level while it is no owner.
        if (s.rights.lower && !(seat.starter && seat.owner))
            row.append(
                this._picker(seat.level, seat.highestLevel, name, (level) =>
                    this._change(
                        () => BackendClient.setStreamLevel(this.hostUuid, s.stream, level, seat),
                        t('multiSession.peopleRefused'),
                    ),
                ),
            );
        const away = this._button(t('sharing.stop'), () =>
            this._change(
                () => BackendClient.removeFromStream(this.hostUuid, s.stream, seat),
                t('multiSession.peopleSendAwayRefused'),
            ),
        );
        away.className = 'btn btn-secondary ms-people-away';
        away.setAttribute('aria-label', t('multiSession.peopleSendAwayNamed', { name }));
        row.append(away);

        // The host's own PC that joined and a TV on plain HTTP own no stream.
        if (seat.thisPc && !seat.mayOwn) {
            const note = document.createElement('p');
            note.className = 'ms-people-none ms-people-note';
            note.textContent = t('multiSession.peopleThisPc');
            row.append(note);
        } else if (s.rights.nameOwner && seat.mayOwn) {
            const owns = document.createElement('label');
            owns.className = 'ms-people-note ms-people-owns';
            const box = document.createElement('input');
            box.type = 'checkbox';
            // Named while its link is down: it is one once back.
            box.checked = seat.owner || seat.ownerAwaited;
            // Gone for longer than it may come back in, or not in yet.
            box.disabled = this._busy || (!box.checked && !seat.present);
            box.setAttribute('aria-label', t('multiSession.peopleOwnerNamed', { name }));
            box.addEventListener('change', () => {
                const owner = box.checked;
                this._change(
                    () => BackendClient.setStreamOwner(this.hostUuid, s.stream, seat, owner),
                    t('multiSession.peopleOwnerRefused'),
                );
            });
            owns.append(box, ' ', t('multiSession.peopleOwner'));
            row.append(owns);
        }
        return row;
    }

    /**
     * Ask the server for something on this stream, then show what it holds.
     * @param {() => Promise<any>} send
     * @param {string} refusedText
     */
    async _change(send, refusedText) {
        if (this._busy) return;
        this._busy = true;
        this._msg = '';
        if (document.activeElement instanceof HTMLElement) document.activeElement.blur();
        this._paintWindow();
        try {
            this._read(await send());
        } catch (err) {
            this._msg = streamErrorText(err, refusedText);
        }
        this._busy = false;
        if (this._destroyed) return;
        this._paintButton();
        this._paintWindow();
        // Its rights, and a PIN drawn again by what was done, are in that look.
        await this.refresh();
    }

    /**
     * The stream's PIN, read or drawn again, shown in the window while it is
     * open. @p quiet: the window's own doing, which says nothing.
     * @param {'read'|'new'} action
     * @param {boolean} quiet
     */
    async _askPin(action, quiet) {
        if (this._busy || !this._overlay || !this._levels) return;
        const overlay = this._overlay;
        this._busy = true;
        if (!quiet) {
            this._msg = '';
            this._paintWindow();
        }
        try {
            const answer = await BackendClient.streamPin(
                this.hostUuid,
                this._levels.stream,
                action,
            );
            const pin = typeof answer?.pin === 'string' ? answer.pin : '';
            // Closed meanwhile: nothing is kept.
            if (this._overlay === overlay && /^\d{6}$/.test(pin)) {
                this._pin = pin;
                this._pinGeneration = answer.generation;
                if (this._levels) this._levels.generation = answer.generation;
            }
        } catch (err) {
            this._forgetPin();
            if (!quiet) this._msg = streamErrorText(err, t('multiSession.streamPinRefused'));
        }
        this._busy = false;
        if (this._overlay === overlay) this._paintWindow();
    }

    /** @param {HTMLElement} code where the PIN shows, selected when it cannot be copied */
    async _copyPin(code) {
        try {
            await navigator.clipboard.writeText(this._pin);
            Toast.success(t('admin.pinCopied'));
        } catch {
            const range = document.createRange();
            range.selectNodeContents(code);
            const selection = window.getSelection();
            selection?.removeAllRanges();
            selection?.addRange(range);
            Toast.info(t('admin.pinSelected'));
        }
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
