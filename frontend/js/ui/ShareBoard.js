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
 * MoonlightWeb — the sharing board (owner side of session sharing)
 *
 * One overlay, one row per guest the owner can invite. It opens from two places
 * and looks the same from both: the Share button in a running stream's header,
 * and the Share entry in a host's kebab menu, where nothing is streaming yet.
 *
 * What each row holds:
 *   • a state: OFF, SHARED (link out, PIN unspent), BINDED (a device took it)
 *   • a name the owner can type over
 *   • the two input flags, and the access badge they add up to
 *   • START / STOP, and below it the link, the PIN, a lifetime, a regenerate
 *
 * Nothing folds. A board that hides half of itself hides exactly what an owner
 * opened it to check, so a row that has not been started shows the same shape,
 * greyed, with the fields that do not exist yet left empty.
 *
 * Two things this deliberately does differently from the popins it replaces.
 * The permissions are chosen *before* START mints anything, so a link never
 * exists before the owner has decided what it grants; and they keep moving
 * afterwards, mid-stream included, because the backend carries the change down
 * to the running worker instead of freezing it.
 */
import { BackendClient } from '../api/BackendClient.js';
import { t } from '../i18n/i18n.js';
import { sortApps } from '../models/App.js';
import { escapeHtml } from '../util/escapeHtml.js';
import { Icons } from './icons.js';
import { showMultiSessionJoinDialog } from './MultiSessionJoinDialog.js';
import { isStartPinAnswer, joinErrorText } from './MultiSessionText.js';
import { Toast } from './Toast.js';

const POLL_MS = 5000;

/** The lifetimes the backend accepts, in the order the slider walks them. */
const TTL_CHOICES = [3600, 4 * 3600, 8 * 3600, 24 * 3600, 48 * 3600, 0];

const ROW_ICON = {
    off: Icons.userPlus,
    shared: Icons.link,
    binded: Icons.monitor,
};

/**
 * "Chrome · Windows" out of a User-Agent string. Rough on purpose: this is a
 * recognition aid for the person who handed the link out ("yes, that's Marie's
 * laptop"), not telemetry, and a wrong guess costs nothing.
 */
function describeDevice(ua) {
    if (!ua) return t('sharing.deviceUnknown');
    const browser = /\bEdg\//.test(ua)
        ? 'Edge'
        : /\bOPR\//.test(ua)
          ? 'Opera'
          : /\bFirefox\//.test(ua)
            ? 'Firefox'
            : /\bChrome\//.test(ua)
              ? 'Chrome'
              : /\bSafari\//.test(ua)
                ? 'Safari'
                : null;
    const os = /Windows/.test(ua)
        ? 'Windows'
        : /Android/.test(ua)
          ? 'Android'
          : /(iPhone|iPad|iOS)/.test(ua)
            ? 'iOS'
            : /Mac OS X/.test(ua)
              ? 'macOS'
              : /Linux/.test(ua)
                ? 'Linux'
                : null;
    const parts = [browser, os].filter(Boolean);
    return parts.length ? parts.join(' · ') : t('sharing.deviceUnknown');
}

/** "21:04" in the viewer's own locale, from unix seconds. */
function clockTime(secs) {
    if (!secs) return '';
    return new Date(Number(secs) * 1000).toLocaleTimeString([], {
        hour: '2-digit',
        minute: '2-digit',
    });
}

export class ShareBoard {
    /**
     * @param {{hostUuid?: string, hostName?: string, appId?: number,
     *          appName?: string, streaming?: boolean}} [context]
     *   Where the board was opened from. With `streaming` true the invitations
     *   bind to the stream already running and no app is picked here. Otherwise
     *   the board is cold: it needs a host, and an app for the guest's arrival
     *   to launch.
     */
    constructor(context = {}) {
        this.ctx = context;
        this.slots = [];
        this.apps = [];
        /** Chosen app for a cold open; -1 until the owner picks or we default. */
        this.appId = Number.isInteger(context.appId) ? context.appId : -1;
        this._busySlots = new Set();
        /** Writes in flight. While any is, the poll must not repaint. */
        this._writes = 0;
        /** Signature of what is currently on screen; the poll diffs against it. */
        this._painted = '';
        /**
         * Lifetimes the owner has dragged to but not committed. They land on
         * the backend at START or when the board closes, never mid-drag.
         * @type {Map<number, number>}
         */
        this._pendingTtl = new Map();
        /**
         * Rows the owner asked for with "Add another Share link", or stopped,
         * while this board is open. They stay listed while off. Every other off
         * row but the first is left out: the board lists the links that exist,
         * not every seat that could hold one.
         * @type {Set<number>}
         */
        this._added = new Set();
        /** Guest seats on the server, links and joined devices alike; 0 = not said. */
        this._seatsTotal = 0;
        this._pollTimer = null;
        this.overlay = null;
        this._secrets = new Map(); // slot → {url, pin, reach, local_only} | {available:false}
        /**
         * Whether this machine answers from outside at this moment.
         *
         * It changes nothing about the links — an invitation outlives a line
         * that comes and goes, and its characters do not move — so it is not
         * kept per slot and never gates anything. It exists so the board can say
         * "not right now" instead of letting an owner send an address believing
         * it is being answered. Assumed true until told otherwise: crying wolf
         * over a field that did not arrive would be worse than staying quiet.
         */
        this._remoteReachable = true;
        /** Last refusal worth showing the owner; cleared by the next success. */
        this._error = '';
        /**
         * The networks this host's links can carry (`auto`, then the LAN,
         * Tailscale, other cards: LinkAddresses on the backend), and the
         * owner's pick for this host, kept there. A pick whose network is gone
         * stays the pick, flagged missing, while links fall back to Automatic.
         */
        this._linkAddresses = [];
        this._linkAddress = 'auto';
        this._linkAddressMissing = false;
        /**
         * Whether the server asks the stream PIN to share (share_pin_required),
         * and the PIN typed for this opening of the board. Kept in this object
         * only, while the board is up: never stored, never logged, dropped on
         * close and on any refusal of it.
         * @type {boolean}
         */
        this._pinRequired = false;
        /** @type {string|null} */
        this._pin = null;
        /** True when the owner closed the PIN window: the board never opened. */
        this.cancelled = false;
        /**
         * Called once the board is gone, so whoever opened it can refresh what
         * it was covering — a host card's kebab state, the header's guest count.
         * @type {(() => void) | null}
         */
        this.onClose = null;
    }

    /**
     * Build the overlay and fill it. Resolves false — mounting nothing — when
     * the backend has session sharing switched off: every share route then
     * answers 404, which is how the feature disappears.
     */
    async open() {
        try {
            await this._load();
        } catch (err) {
            if (err && err.statusCode === 404) return false;
            console.warn('[ShareBoard] initial status failed:', err);
        }

        // The stream PIN first, when the server asks it: nothing of the board
        // shows, and nothing is handed out, before it is typed right.
        if (this._pinRequired) {
            const pin = await this._askPin();
            if (!pin) {
                this.cancelled = true;
                return false;
            }
            this._pin = pin;
            try {
                await this._load();
            } catch (err) {
                console.warn('[ShareBoard] status failed:', err);
            }
            // Refused while loading (a new PIN drawn meanwhile): not opened.
            if (!this._pin) {
                this.cancelled = true;
                return false;
            }
        }

        // A cold board needs an app to bind invitations to. Fetch the list
        // before painting so the picker is never briefly empty.
        if (!this.ctx.streaming && this.ctx.hostUuid) {
            try {
                const data = await BackendClient.getAppList(this.ctx.hostUuid);
                this.apps = Array.isArray(data?.apps) ? data.apps : [];
                // Preselected: the host's first app (its primary display), as
                // before. Only the list's order follows the hosts page, so an
                // invitation never changes target without the owner choosing.
                if (this.appId < 0 && this.apps.length) this.appId = this.apps[0].id;
                sortApps(this.apps);
            } catch (err) {
                // No list is survivable: the owner cannot pick, so the board
                // says why rather than offering an OPEN that would 404.
                console.warn('[ShareBoard] app list failed:', err);
            }
        }

        this.overlay = document.createElement('div');
        this.overlay.className = 'share-board-overlay';
        this.overlay.innerHTML = `<div class="share-board" role="dialog" aria-modal="true"
             aria-label="${escapeHtml(t('sharing.boardTitle'))}"></div>`;
        document.body.appendChild(this.overlay);
        this.board = /** @type {HTMLElement} */ (this.overlay.querySelector('.share-board'));

        // Deliberately no backdrop dismiss. This board is a place you work in —
        // typing a name, reading a PIN, dragging a lifetime — and a stray click
        // next to it taking the whole thing away is startling out of proportion
        // to the mistake. The ✕ and Escape are the ways out, and both are aimed.
        this._onKey = (e) => {
            if (e.key === 'Escape') {
                e.stopPropagation();
                this.close();
            }
        };
        document.addEventListener('keydown', this._onKey, true);

        this._paint();
        this._startPolling();
        return true;
    }

    close() {
        this._stopPolling();
        document.removeEventListener('keydown', this._onKey, true);
        if (this.overlay) this.overlay.remove();
        this.overlay = null;
        // Closing is the other place a lifetime is committed. Not awaited: the
        // ✕ has to feel instant, and these are idempotent writes that nothing
        // on screen is waiting for any more. They take the PIN with them
        // before it is dropped.
        this._flushTtl();
        this._forget();
        if (this.onClose) this.onClose();
    }

    /**
     * The PIN as the last argument of a board request: none when none was
     * typed.
     * @returns {string[]}
     */
    _pinArg() {
        return this._pin ? [this._pin] : [];
    }

    /** The PIN and every link and PIN read under it: gone. */
    _forget() {
        this._pin = null;
        this._secrets.clear();
    }

    /**
     * The stream PIN window, before the board opens. Resolves the PIN once the
     * server took it, null when the owner closed the window.
     * @returns {Promise<string|null>}
     */
    _askPin() {
        return new Promise((resolve) => {
            showMultiSessionJoinDialog({
                purpose: 'share',
                hostName: this.ctx.hostName || '',
                theirApp: '',
                pinRequired: true,
                onJoin: async (pin) => {
                    // Throws what the server refused: said in the window.
                    await BackendClient.shareCheckPin(pin);
                    resolve(pin);
                },
                onCancel: () => resolve(null),
            });
        });
    }

    /**
     * A request of the board was refused for its PIN (a new one drawn, the
     * tries shut meanwhile): the PIN and what was read under it go, and so
     * does the board. True when @p err was such a refusal.
     */
    _lockedOut(err) {
        if (!isStartPinAnswer(err)) return false;
        const open = !!this.overlay;
        this._pendingTtl.clear();
        this._forget();
        if (open) {
            Toast.show(joinErrorText(err).text, 'error');
            this.close();
        }
        return true;
    }

    /**
     * Send the lifetimes the owner dragged to. Called at START (for that row)
     * and when the board closes (for all of them).
     */
    async _flushTtl(only) {
        // Read now: closing drops it before these writes are sent.
        const pin = this._pinArg();
        const pending = [...this._pendingTtl.entries()].filter(
            ([slot]) => only === undefined || slot === only,
        );
        for (const [slot, secs] of pending) {
            this._pendingTtl.delete(slot);
            const row = this.slots.find((s) => s.slot === slot);
            // An idle row's lifetime rides along with START instead: sending it
            // first would be a second write saying the same thing.
            if (!row || row.state === 'off') continue;
            if (Number(row.ttl_secs) === secs) continue;
            try {
                await this._write(() => BackendClient.shareTtl(slot, secs, ...pin));
            } catch (err) {
                if (this._lockedOut(err)) return;
                console.warn('[ShareBoard] ttl refused:', err);
            }
        }
    }

    // ── State ───────────────────────────────────────────────────────────────

    async _load() {
        const data = await BackendClient.getShareStatus(this.ctx.hostUuid);
        this.slots = Array.isArray(data.slots) ? data.slots : [];
        this._remoteReachable = data.remote_reachable !== false;
        this._linkAddresses = Array.isArray(data.link_addresses) ? data.link_addresses : [];
        this._linkAddress = typeof data.link_address === 'string' ? data.link_address : 'auto';
        this._linkAddressMissing = data.link_address_missing === true;
        this._seatsTotal =
            Number.isInteger(data.seats_total) && data.seats_total > 0 ? data.seats_total : 0;
        this._pinRequired = data.share_pin_required === true;
        // Asked and not typed yet (open() asks it): nothing is read. Asked
        // only since the board opened: what it shows goes, and so does it.
        if (this._pinRequired && !this._pin) {
            if (this.overlay) {
                this._forget();
                this.close();
            }
            return;
        }

        // Every live row shows its link and PIN, so every live row needs them.
        // Only ones we have never read: they do not change under us, and asking
        // again on each poll would hand out a credential every five seconds.
        // Unless the row was opened again since (from another of the owner's
        // devices, between two polls): the pair we hold is then a dead one.
        for (const s of this.slots) {
            const held = this._secrets.get(s.slot);
            if (held && s.opening && held.opening && held.opening !== s.opening) {
                this._secrets.delete(s.slot);
            }
        }
        // A device that joined the stream (issue #68) has no link here, and
        // the server refuses to hand one out.
        await Promise.all(
            this.slots
                .filter((s) => s.state !== 'off' && !s.joined && !this._secrets.has(s.slot))
                .map((s) => this._fetchSecrets(s.slot)),
        );
        for (const s of this.slots) {
            if (s.state === 'off') this._secrets.delete(s.slot);
        }
    }

    /**
     * Everything the board draws from, flattened. The poll compares this and
     * repaints only when it moved: rebuilding identical markup every few
     * seconds destroyed the selection under the owner's cursor, which made the
     * link and the PIN impossible to select by hand — on a board whose whole
     * job is handing those two out.
     */
    _signature() {
        return JSON.stringify([
            this.appId,
            this._remoteReachable,
            this._linkAddress,
            this._linkAddressMissing,
            this._linkAddresses.map((a) => `${a.id}=${a.address || ''}`),
            this._seatsTotal,
            this.slots.map((s) => [
                this._added.has(s.slot),
                s.slot,
                s.state,
                s.joined === true,
                s.name,
                s.permissions?.gamepad,
                s.permissions?.keyboardMouse,
                s.permissions?.hid,
                s.streaming,
                s.ttl_secs,
                s.devices?.length,
                s.devices?.[0]?.bound_at,
                s.last_refused?.at,
                this._busySlots.has(s.slot),
                this._secrets.get(s.slot)?.url || this._secrets.get(s.slot)?.available,
            ]),
        ]);
    }

    async refresh() {
        // A write is in flight: its answer is newer than anything this poll can
        // return, and repainting from the older one would put the owner's own
        // click back where it was.
        if (this._writes > 0) return;
        try {
            await this._load();
            if (this._writes > 0) return;
            const signature = this._signature();
            if (signature === this._painted) {
                // Nothing moved. The one thing that still ages on its own is the
                // countdown, and that is a text node, not a rebuild.
                this._paintExpiry();
                return;
            }
            this._paint();
        } catch (err) {
            // A status that cannot be read is not worth tearing the board down
            // for: keep the last known rows and try again on the next tick.
            console.warn('[ShareBoard] status failed:', err);
        }
    }

    /**
     * Age the countdowns and drain the bars in place, leaving every other node
     * alone. This is what makes the yellow bar actually shrink while a share
     * runs, without the rebuild that would take the owner's selection with it.
     */
    _paintExpiry() {
        if (!this.board) return;
        for (const row of this.slots) {
            const detail = this.board.querySelector(`.share-brow-detail[data-slot="${row.slot}"]`);
            if (!detail) continue;

            const label = detail.querySelector('.share-expiry');
            if (label) label.textContent = `(${this._remaining(row)})`;

            const track = /** @type {HTMLElement} */ (detail.querySelector('.share-ttl-track'));
            const slider = /** @type {HTMLInputElement} */ (
                detail.querySelector('.share-ttl-slider')
            );
            if (track && slider) {
                track.style.setProperty('--live', this._livePercent(row, Number(slider.value)));
            }
        }
    }

    /** Run a write with the poll held off for its duration. */
    async _write(fn) {
        this._writes++;
        try {
            return await fn();
        } finally {
            this._writes--;
        }
    }

    _startPolling() {
        this._stopPolling();
        this._pollTimer = setInterval(() => {
            if (document.hidden) return;
            // Never repaint under a field the owner is typing in: it would eat
            // the caret mid-name.
            if (this.board?.querySelector('.share-name-input:focus')) return;
            this.refresh();
        }, POLL_MS);
    }

    _stopPolling() {
        if (this._pollTimer) clearInterval(this._pollTimer);
        this._pollTimer = null;
    }

    // ── Painting ────────────────────────────────────────────────────────────

    _paint() {
        if (!this.board) return;
        // Remembered so the poll can tell "nothing moved" from "redraw needed".
        this._painted = this._signature();

        const subtitle = [this.ctx.hostName, this._appLabel()].filter(Boolean).join(' · ');
        this.board.innerHTML = `
            <div class="share-board-head">
                <span class="share-board-title">${escapeHtml(t('sharing.boardTitle'))}</span>
                <span class="share-board-context">${escapeHtml(subtitle)}</span>
                <button class="share-board-close" type="button"
                        aria-label="${escapeHtml(t('common.close'))}">✕</button>
            </div>
            ${this._appPickerHtml()}
            ${this._linkAddressHtml()}
            ${
                this._error
                    ? `<p class="share-board-note is-warning">${escapeHtml(this._error)}</p>`
                    : ''
            }
            <div class="share-board-rows">
                ${this.slots
                    .map((s, i) => (this._rowShown(s) ? this._playerRowHtml(s, i) : ''))
                    .join('')}
            </div>
            ${this._footHtml()}
        `;

        this.board
            .querySelector('.share-board-close')
            .addEventListener('click', () => this.close());
        this._wireAppPicker();
        this._wireLinkAddress();
        this.slots.forEach((s) => this._wirePlayerRow(s));
        this.board.querySelector('.share-add-btn')?.addEventListener('click', () => {
            const next = this._nextHiddenRow();
            if (!next) return;
            this._added.add(next.slot);
            this._paint();
            /** @type {HTMLElement | null} */ (
                this.board?.querySelector(`.share-brow[data-slot="${next.slot}"] .share-name-input`)
            )?.focus();
        });
    }

    // ── Which rows are listed ───────────────────────────────────────────────

    /**
     * Every seat a guest can hold on this server, links and joined devices
     * alike. The one place the board reads that maximum: the server's count
     * when it gives one, else one seat per row it sent.
     */
    _seatCapacity() {
        return this._seatsTotal || this.slots.length;
    }

    /** Seats held now: live links, whether opened or not, and joined devices. */
    _seatsTaken() {
        return this.slots.filter((s) => s.joined === true || (s.state && s.state !== 'off')).length;
    }

    /** The invitation row that is always listed, link or not: the lowest one. */
    _firstInviteSlot() {
        const slots = this.slots.filter((s) => !s.joined).map((s) => s.slot);
        return slots.length ? Math.min(...slots) : -1;
    }

    /**
     * Listed: a joined device, the first invitation row, a live link, a row
     * the owner named (Stop keeps it), and a row added or stopped here.
     */
    _rowShown(row) {
        if (row.joined) return true;
        return (
            row.slot === this._firstInviteSlot() ||
            (!!row.state && row.state !== 'off') ||
            !!row.name ||
            this._added.has(row.slot) ||
            this._busySlots.has(row.slot)
        );
    }

    /** The lowest invitation row not listed yet: what "Add" brings in. */
    _nextHiddenRow() {
        return this.slots
            .filter((s) => !s.joined && !this._rowShown(s))
            .sort((a, b) => a.slot - b.slot)[0];
    }

    _footHtml() {
        const total = this._seatCapacity();
        const taken = Math.min(this._seatsTaken(), total);
        const full = taken >= total;
        const canAdd = !full && !!this._nextHiddenRow();
        return `
            <div class="share-board-foot">
                <button class="share-add-btn" type="button" ${canAdd ? '' : 'disabled'}>
                    ${Icons.plus}<span>${escapeHtml(t('sharing.addLink'))}</span>
                </button>
                <span class="share-seats" ${full ? 'data-full="1"' : ''}>${escapeHtml(
                    full
                        ? t('sharing.seatsFull', { total })
                        : t('sharing.seatsTaken', { taken, total }),
                )}</span>
            </div>
        `;
    }

    _appLabel() {
        if (this.ctx.streaming) return this.ctx.appName || '';
        const app = this.apps.find((a) => a.id === this.appId);
        return app ? app.name : '';
    }

    /**
     * What Start shares, next to it, on a cold board: the picker's current
     * app, the very one _openRow sends (this.appId). Nothing with a stream
     * running, where the context line already names it.
     */
    _startTargetText() {
        if (this.ctx.streaming || !this.ctx.hostUuid) return '';
        const name = this._appLabel();
        return name ? t('sharing.startTarget', { app: name }) : '';
    }

    _startTargetHtml() {
        const text = this._startTargetText();
        return text ? `<span class="share-start-target">${escapeHtml(text)}</span>` : '';
    }

    /**
     * Only on a cold board. With a stream running the app is not a choice —
     * a guest joins what the owner is already playing.
     */
    _appPickerHtml() {
        if (this.ctx.streaming || !this.ctx.hostUuid) return '';
        if (!this.apps.length) {
            return `<p class="share-board-note is-warning">${escapeHtml(t('sharing.noApps'))}</p>`;
        }
        const options = this.apps
            .map(
                (a) =>
                    `<option value="${a.id}" ${a.id === this.appId ? 'selected' : ''}>` +
                    `${escapeHtml(a.name)}</option>`,
            )
            .join('');
        return `
            <div class="share-board-app">
                <label class="share-field-label" for="share-app-select">${escapeHtml(
                    t('sharing.appLabel'),
                )}</label>
                <select class="share-app-select" id="share-app-select">${options}</select>
                <p class="share-board-note">${escapeHtml(t('sharing.appHint'))}</p>
            </div>
        `;
    }

    /** The name a pick goes by in a sentence: "Tailscale", a card's own name. */
    _linkAddressName(id = this._linkAddress) {
        if (id === 'domain') return t('sharing.networkDomain');
        if (id === 'lan') return t('sharing.networkLan');
        if (id === 'tailscale') return 'Tailscale';
        const entry = this._linkAddresses.find((a) => a.id === id);
        return entry?.adapter || id.replace(/^iface:/, '');
    }

    /** One menu entry: the network, and the address a guest would open. */
    _linkAddressLabel(entry) {
        if (entry.id === 'auto') return t('sharing.linkAddressAuto');
        const vars = { address: entry.address, name: entry.adapter };
        if (entry.kind === 'domain') return t('sharing.linkAddressDomain', vars);
        if (entry.kind === 'lan') return t('sharing.linkAddressLan', vars);
        if (entry.kind === 'tailscale') return t('sharing.linkAddressTailscale', vars);
        return t('sharing.linkAddressOther', vars);
    }

    /**
     * Which address this host's guest links carry. Only once the PC has a
     * network to offer besides Automatic, and only on a board that knows its
     * host, since the pick is kept per host.
     */
    _linkAddressHtml() {
        if (!this.ctx.hostUuid || this._linkAddresses.length < 2) return '';
        const options = this._linkAddresses.map(
            (a) =>
                `<option value="${escapeHtml(a.id)}" ${a.id === this._linkAddress ? 'selected' : ''}>` +
                `${escapeHtml(this._linkAddressLabel(a))}</option>`,
        );
        const name = this._linkAddressName();
        if (this._linkAddressMissing) {
            // Still the pick, shown as such: the owner chose it, and it comes
            // back by itself once the network does.
            options.push(
                `<option value="${escapeHtml(this._linkAddress)}" selected disabled>` +
                    `${escapeHtml(t('sharing.linkAddressGone', { name }))}</option>`,
            );
        }
        return `
            <div class="share-board-address">
                <label class="share-field-label" for="share-address-select">${escapeHtml(
                    t('sharing.linkAddressLabel'),
                )}</label>
                <select class="share-app-select share-address-select"
                        id="share-address-select">${options.join('')}</select>
                ${
                    this._linkAddressMissing
                        ? `<p class="share-board-note is-warning">${escapeHtml(
                              t('sharing.linkAddressMissing', { name }),
                          )}</p>`
                        : ''
                }
            </div>
        `;
    }

    _nameFieldHtml(value, key) {
        return `
            <span class="share-name-field">
                <input class="share-name-input" type="text" data-name-for="${key}"
                       value="${escapeHtml(value)}" maxlength="32"
                       aria-label="${escapeHtml(t('sharing.nameLabel'))}">
                <span class="share-name-pencil" aria-hidden="true">${Icons.pencil}</span>
            </span>
        `;
    }

    _playerRowHtml(row, index) {
        if (row.joined) return this._joinedRowHtml(row, index);
        const slot = row.slot;
        const busy = this._busySlots.has(slot);
        const state = row.state || 'off';
        const live = state !== 'off';
        const name = row.name || t('sharing.playerN', { n: index + 1 });
        const perms = row.permissions || { gamepad: false, keyboardMouse: false, hid: false };
        const level = row.access_level || 'viewer';
        // Nothing to delete on the first row while it is a blank one: it stays
        // listed whatever happens, so the button would do nothing.
        const deletable = live || !!row.name || slot !== this._firstInviteSlot();

        // Header and detail are one block, not two stacked ones: the status rail
        // runs the full height of the player it belongs to, so where one guest
        // ends and the next begins is never a question.
        return `
          <div class="share-player" data-state="${escapeHtml(state)}" data-slot="${slot}"
               ${row.streaming ? 'data-streaming="1"' : ''}>
            <div class="share-brow" data-state="${escapeHtml(state)}" data-slot="${slot}"
                 ${row.streaming ? 'data-streaming="1"' : ''}>
                <span class="status-icon ${state === 'off' ? 'offline' : 'ready'}">
                    ${ROW_ICON[state] || ''}
                </span>
                <span class="share-brow-state">${escapeHtml(t(`sharing.state.${state}`))}</span>
                <span class="share-brow-id">
                    ${this._nameFieldHtml(name, String(slot))}
                    <span class="share-brow-hint">${escapeHtml(this._hintFor(row))}</span>
                </span>
                <span class="share-brow-perms">
                    <label class="share-check">
                        <input type="checkbox" class="share-perm-gamepad"
                               ${perms.gamepad ? 'checked' : ''} ${busy ? 'disabled' : ''}>
                        <span>${escapeHtml(t('sharing.gamepad'))}</span>
                    </label>
                    <label class="share-check">
                        <input type="checkbox" class="share-perm-km"
                               ${perms.keyboardMouse ? 'checked' : ''} ${busy ? 'disabled' : ''}>
                        <span>${escapeHtml(t('sharing.keyboardMouse'))}</span>
                    </label>
                    <label class="share-check" title="${escapeHtml(t('sharing.hidDesc'))}">
                        <input type="checkbox" class="share-perm-hid"
                               ${perms.gamepad && perms.hid ? 'checked' : ''}
                               ${busy || !perms.gamepad ? 'disabled' : ''}>
                        <span>${escapeHtml(t('sharing.hid'))}</span>
                    </label>
                </span>
                <span class="share-access-badge" data-level="${escapeHtml(level)}">${escapeHtml(
                    t(`sharing.access.${level}`),
                )}</span>
                <span class="share-brow-action">
                    ${live ? '' : this._startTargetHtml()}
                    <button class="btn ${live ? 'btn-secondary' : 'btn-primary'} share-toggle-btn"
                            type="button" ${busy ? 'disabled' : ''}>
                        ${escapeHtml(busy ? t('sharing.working') : live ? t('sharing.stop') : t('sharing.start'))}
                    </button>
                    ${
                        deletable
                            ? `<button class="btn btn-secondary share-delete-btn" type="button"
                                       ${busy ? 'disabled' : ''}
                                       title="${escapeHtml(t('sharing.deleteLink'))}"
                                       aria-label="${escapeHtml(t('sharing.deleteLink'))}">${Icons.trash}</button>`
                            : ''
                    }
                </span>
            </div>
            ${this._detailHtml(row)}
          </div>
        `;
    }

    /**
     * A device that joined the stream itself (multi_session_enabled, issue
     * #68): listed, and managed by nobody from here, so no inputs, no button
     * and no link.
     */
    _joinedRowHtml(row, index) {
        const name = row.name || t('sharing.playerN', { n: index + 1 });
        const level = row.access_level || 'viewer';
        return `
          <div class="share-player share-player-joined" data-state="joined" data-slot="${row.slot}"
               ${row.streaming ? 'data-streaming="1"' : ''}>
            <div class="share-brow" data-state="joined" data-slot="${row.slot}"
                 ${row.streaming ? 'data-streaming="1"' : ''}>
                <span class="status-icon ready">${Icons.monitor}</span>
                <span class="share-brow-state">${escapeHtml(t('sharing.state.joined'))}</span>
                <span class="share-brow-id">
                    <span class="share-name-text">${escapeHtml(name)}</span>
                    ${
                        row.plain_http === true
                            ? `<span class="ms-plain-http-tag">${escapeHtml(
                                  t('multiSession.plainHttpTag'),
                              )}</span>`
                            : ''
                    }
                    <span class="share-brow-hint">${escapeHtml(this._hintFor(row))}</span>
                </span>
                <span class="share-access-badge" data-level="${escapeHtml(level)}">${escapeHtml(
                    t(`sharing.access.${level}`),
                )}</span>
            </div>
          </div>
        `;
    }

    /** The one line under a row's name: what an owner needs to know at a glance. */
    _hintFor(row) {
        if (row.state === 'off') return t('sharing.hint.off');
        if (row.state === 'shared') return t('sharing.hint.shared');
        const device = row.devices && row.devices.length ? row.devices[0] : null;
        const who = describeDevice(device?.user_agent);
        return row.streaming
            ? t('sharing.hint.streamingSince', { device: who, time: clockTime(device?.bound_at) })
            : t('sharing.hint.bindedSince', { device: who, time: clockTime(device?.bound_at) });
    }

    /**
     * The row's own half, always on screen. A board that folds hides exactly
     * what an owner opened it to check, so nothing folds: a row that has not
     * been started shows the same shape, greyed, with the fields that do not
     * exist yet left empty.
     *
     * The lifetime is not one of those. It is a choice made *before* START,
     * like the two input boxes, so it stays live on an idle row.
     */
    _detailHtml(row) {
        const slot = row.slot;
        const live = row.state !== 'off';
        const creds = this._secrets.get(slot);
        const lost = live && creds && creds.available === false;
        const spent = row.state === 'binded';
        const off = live ? '' : 'disabled';

        const ttl = this._chosenTtl(row);
        const index = Math.max(0, TTL_CHOICES.indexOf(ttl));
        const ticks = TTL_CHOICES.map(
            (secs) =>
                `<span class="share-ttl-tick ${secs === ttl ? 'is-on' : ''}"
                       data-ttl="${secs}">${escapeHtml(this._ttlLabel(secs))}</span>`,
        ).join('');

        // What is wrong with this link, if anything. Two causes, and they must
        // never be confused: one says the link cannot leave this network at all,
        // the other says it can and the machine simply is not answering just now.
        // The first is fixed by turning internet access on; the second fixes
        // itself, and the link is already in someone's chat window either way.
        //
        // A link the owner pinned to one network says which, rather than
        // pointing at internet access as if the LAN were an accident.
        //
        // The owner's own domain, or the name they opened this board on
        // ("domain", "direct"), goes straight to this PC by a road nothing here
        // can test: no sentence either way.
        let reach = '';
        if (live && creds?.available !== false) {
            const where = creds?.reach || (creds?.local_only ? 'lan' : 'public');
            if (where === 'lan') reach = this._linkAddress === 'lan' ? 'reachLan' : 'lanOnly';
            else if (where === 'tailscale') reach = 'reachTailscale';
            else if (where === 'other') reach = 'reachOther';
            else if (where === 'public' && !this._remoteReachable) reach = 'offline';
        }

        // Built, then hidden by CSS (.share-warning). The badge already names
        // the level and the board is meant to stay scannable, so the sentence is
        // noise today — but whether people actually understand what "desktop"
        // hands over is a question user feedback answers, not this file. Kept
        // one CSS line away from coming back.
        const level = row.access_level || 'viewer';
        const warning =
            level === 'desktop' || level === 'full'
                ? `<p class="share-warning" data-level="${escapeHtml(level)}">${escapeHtml(
                      t(`sharing.warning.${level}`),
                  )}</p>`
                : '';

        return `
            <div class="share-brow-detail" data-slot="${slot}" data-live="${live ? '1' : '0'}">
                <div class="share-detail-line ${live ? '' : 'is-idle'}">
                    <label class="share-field-label">${escapeHtml(t('sharing.linkLabel'))}</label>
                    <div class="share-copy-row">
                        <input class="share-link-input" type="text" readonly ${off}
                               value="${escapeHtml(lost ? '' : creds?.url || '')}">
                        <button class="btn btn-secondary share-copy-btn" type="button" ${off}>${escapeHtml(
                            t('common.copy'),
                        )}</button>
                        <button class="btn btn-secondary share-regen-btn" type="button" ${off}
                                title="${escapeHtml(t('sharing.regenerateHint'))}">
                            ${Icons.refresh}<span>${escapeHtml(t('sharing.regenerate'))}</span>
                        </button>
                    </div>
                    ${
                        reach
                            ? `<p class="share-reach" data-reach="${reach}">${escapeHtml(
                                  t(`sharing.${reach}`, { name: this._linkAddressName() }),
                              )}</p>`
                            : ''
                    }
                    ${
                        reach === 'reachTailscale'
                            ? `<p class="share-reach share-tailscale-hint">${escapeHtml(
                                  t('sharing.tailscaleHint'),
                              )}</p>`
                            : ''
                    }
                </div>

                <div class="share-detail-line share-detail-split">
                    <div class="share-detail-pin ${live ? '' : 'is-idle'}">
                        <label class="share-field-label">${escapeHtml(t('sharing.pinLabel'))}</label>
                        ${
                            spent
                                ? `<p class="share-pin-spent">${escapeHtml(t('sharing.pinSpent'))}</p>`
                                : `<div class="share-copy-row">
                                       <input class="share-pin" type="text" readonly ${off}
                                              value="${escapeHtml(lost ? '' : creds?.pin || '')}"
                                              aria-label="${escapeHtml(t('sharing.pinLabel'))}">
                                       <button class="btn btn-secondary share-copy-btn"
                                               type="button" ${off}>${escapeHtml(t('common.copy'))}</button>
                                   </div>`
                        }
                    </div>
                    <div class="share-detail-ttl">
                        <label class="share-field-label">${escapeHtml(
                            t('sharing.expiresLabel'),
                        )} <span class="share-expiry">(${escapeHtml(this._remaining(row))})</span></label>
                        <div class="share-ttl-body">
                            <span class="share-ttl-track"
                                  style="--fill:${this._fillPercent(
                                      index,
                                  )};--live:${this._livePercent(row, index)}">
                                <input class="settings-slider share-ttl-slider" type="range" min="0"
                                       max="${TTL_CHOICES.length - 1}" step="1" value="${index}"
                                       aria-label="${escapeHtml(t('sharing.expiresLabel'))}">
                            </span>
                            <div class="share-ttl-scale">${ticks}</div>
                        </div>
                    </div>
                </div>

                ${lost ? `<p class="share-pin-hint">${escapeHtml(t('sharing.secretsLost'))}</p>` : ''}
                ${warning}
                ${this._refusedHtml(row)}
            </div>
        `;
    }

    /**
     * Someone else opened this link with the right PIN and was turned away.
     * The owner had no way of seeing this before; now it is on the row.
     */
    _refusedHtml(row) {
        if (!row.last_refused) return '';
        return `<p class="share-refused">${escapeHtml(
            t('sharing.refused', {
                device: describeDevice(row.last_refused.user_agent),
                time: clockTime(row.last_refused.at),
            }),
        )}</p>`;
    }

    _ttlLabel(secs) {
        if (secs === 0) return t('sharing.ttlUnlimited');
        return secs % 3600 === 0 ? t('sharing.ttlHours', { h: secs / 3600 }) : `${secs}s`;
    }

    /**
     * The lifetime this row is currently set to: what the owner has dragged the
     * slider to since the board opened, or what the server holds if they have
     * not touched it.
     */
    _chosenTtl(row) {
        return this._pendingTtl.has(row.slot)
            ? this._pendingTtl.get(row.slot)
            : Number(row.ttl_secs ?? 0);
    }

    /** Where the thumb sits: the chosen lifetime, as a percentage of the track. */
    _fillPercent(index) {
        return `${(index / (TTL_CHOICES.length - 1)) * 100}%`;
    }

    /**
     * Where the solid bar ends. The bar starts at the left and its length *is*
     * the time left, so it drains towards zero while the gap between it and the
     * thumb (the time already spent) opens up. Both live inside the chosen
     * lifetime; the track beyond the thumb is untouched scale.
     */
    _livePercent(row, index) {
        const fill = (index / (TTL_CHOICES.length - 1)) * 100;
        const chosen = this._chosenTtl(row);
        if (!chosen) return `${fill}%`; // unlimited: nothing is draining
        const ratio = Math.max(0, Math.min(1, this._remainingSecs(row) / chosen));
        return `${ratio * fill}%`;
    }

    /**
     * Seconds left on this row, Infinity when unlimited.
     *
     * Counted from now and capped by the lifetime currently dragged to, so
     * moving to 8 h reads 8 h when there was more than that left and leaves
     * 3 h alone when there was less. Mirrors what the backend will do when this
     * is committed (ShareManager::setTtl).
     */
    _remainingSecs(row) {
        const chosen = this._chosenTtl(row);
        // Nothing started yet: there is no deadline to count down to, only the
        // length the next invitation will be minted with.
        if (row.state === 'off') return chosen || Infinity;
        const live = row.expires_at
            ? Math.max(0, Number(row.expires_at) - Date.now() / 1000)
            : Infinity;
        return chosen ? Math.min(chosen, live) : live;
    }

    _remaining(row) {
        const secs = this._remainingSecs(row);
        if (!Number.isFinite(secs)) return t('sharing.expiresNever');
        if (row.state === 'off') return this._ttlLabel(this._chosenTtl(row));

        const whole = Math.round(secs);
        const h = Math.floor(whole / 3600);
        const m = Math.floor((whole % 3600) / 60);
        return h > 0 ? t('sharing.expiresInH', { h, m }) : t('sharing.expiresInM', { m });
    }

    // ── Wiring ──────────────────────────────────────────────────────────────

    _wireAppPicker() {
        const select = /** @type {HTMLSelectElement} */ (
            this.board.querySelector('.share-app-select')
        );
        if (!select) return;
        select.addEventListener('change', () => {
            // Only affects rows opened from now on: an invitation already out
            // there is bound to the app it was minted with, and silently moving
            // it would change what a guest lands in without telling them.
            this.appId = Number(select.value);
            const context = /** @type {HTMLElement} */ (
                this.board.querySelector('.share-board-context')
            );
            if (context) {
                context.textContent = [this.ctx.hostName, this._appLabel()]
                    .filter(Boolean)
                    .join(' · ');
            }
            // Every Start says the new target at once: what is shown is what
            // the next Start sends.
            const text = this._startTargetText();
            this.board.querySelectorAll('.share-start-target').forEach((el) => {
                el.textContent = text;
            });
        });
    }

    _wireLinkAddress() {
        const select = /** @type {HTMLSelectElement | null} */ (
            this.board.querySelector('.share-address-select')
        );
        if (!select) return;
        select.addEventListener('change', async () => {
            const id = select.value;
            const was = this._linkAddress;
            const wasMissing = this._linkAddressMissing;
            this._linkAddress = id;
            this._linkAddressMissing = false;
            try {
                const data = await this._write(() =>
                    BackendClient.shareLinkAddress(this.ctx.hostUuid, id),
                );
                if (typeof data?.link_address === 'string') this._linkAddress = data.link_address;
                // A live row keeps its token and PIN: only the address in front
                // of them moved, so its link is read again.
                const live = this.slots.filter((s) => s.state !== 'off' && !s.joined);
                live.forEach((s) => this._secrets.delete(s.slot));
                await this._write(() => Promise.all(live.map((s) => this._fetchSecrets(s.slot))));
            } catch (err) {
                console.warn('[ShareBoard] link address refused:', err);
                this._linkAddress = was;
                this._linkAddressMissing = wasMissing;
            }
            this._paint();
        });
    }

    _wirePlayerRow(row) {
        // A joined device's row has nothing to wire.
        if (row.joined) return;
        const slot = row.slot;
        const el = /** @type {HTMLElement} */ (
            this.board.querySelector(`.share-brow[data-slot="${slot}"]`)
        );
        if (!el) return;

        const nameInput = /** @type {HTMLInputElement} */ (el.querySelector('.share-name-input'));
        this._wireNameInput(nameInput, (value) => BackendClient.shareRename(slot, value));

        const gamepad = /** @type {HTMLInputElement} */ (el.querySelector('.share-perm-gamepad'));
        const km = /** @type {HTMLInputElement} */ (el.querySelector('.share-perm-km'));
        const hid = /** @type {HTMLInputElement} */ (el.querySelector('.share-perm-hid'));
        const pushPerms = async () => {
            // A wheel sent as itself is a game controller too: without the
            // gamepad the box is off and greyed, and the backend agrees.
            hid.disabled = !gamepad.checked;
            if (!gamepad.checked) hid.checked = false;
            const perms = {
                gamepad: gamepad.checked,
                keyboardMouse: km.checked,
                hid: gamepad.checked && hid.checked,
            };
            // Repaint the badge from the boxes immediately: the owner is
            // watching the label, and a round trip before it moves reads as a
            // click that did not register.
            const badge = /** @type {HTMLElement} */ (el.querySelector('.share-access-badge'));
            const level =
                perms.gamepad && perms.keyboardMouse
                    ? 'full'
                    : perms.keyboardMouse
                      ? 'desktop'
                      : perms.gamepad
                        ? 'gamer'
                        : 'viewer';
            badge.dataset.level = level;
            badge.textContent = t(`sharing.access.${level}`);

            const local = this.slots.find((s) => s.slot === slot);
            if (local) {
                local.permissions = perms;
                local.access_level = level;
            }
            // Sent whatever the row's state. On an idle row the backend records
            // it as what START will mint; not sending it was what let the next
            // poll repaint the tick away a second after the click.
            try {
                await this._write(() =>
                    BackendClient.sharePermissions(slot, perms, ...this._pinArg()),
                );
            } catch (err) {
                if (this._lockedOut(err)) return;
                console.warn('[ShareBoard] permissions refused:', err);
                await this.refresh();
            }
        };
        gamepad.addEventListener('change', pushPerms);
        km.addEventListener('change', pushPerms);
        hid.addEventListener('change', pushPerms);

        el.querySelector('.share-toggle-btn').addEventListener('click', () => {
            if (row.state === 'off') this._openRow(slot);
            else this._closeRow(slot);
        });
        el.querySelector('.share-delete-btn')?.addEventListener('click', () =>
            this._deleteRow(slot),
        );

        this._wireDetail(row);
    }

    /** Commit a name on blur and on Enter, never on every keystroke. */
    _wireNameInput(input, commit) {
        if (!input) return;
        let last = input.value;
        const send = async () => {
            const value = input.value.trim();
            if (value === last) return;
            last = value;
            try {
                await this._write(() => commit(value));
            } catch (err) {
                console.warn('[ShareBoard] rename failed:', err);
                await this.refresh();
            }
        };
        input.addEventListener('blur', send);
        input.addEventListener('keydown', (e) => {
            if (e.key === 'Enter') {
                e.preventDefault();
                input.blur();
            } else if (e.key === 'Escape') {
                e.stopPropagation(); // the board's own Escape must not fire
                input.value = last;
                input.blur();
            }
        });
    }

    _wireDetail(row) {
        const detail = /** @type {HTMLElement} */ (
            this.board.querySelector(`.share-brow-detail[data-slot="${row.slot}"]`)
        );
        if (!detail) return;

        detail.querySelectorAll('.share-copy-row').forEach((copyRow) => {
            const input = /** @type {HTMLInputElement} */ (copyRow.querySelector('input'));
            const btn = /** @type {HTMLElement} */ (copyRow.querySelector('.share-copy-btn'));
            if (!input || !btn) return;
            input.addEventListener('focus', () => input.select());
            btn.addEventListener('click', async () => {
                try {
                    await navigator.clipboard.writeText(input.value);
                } catch (_) {
                    // The clipboard API needs a secure context and a permission
                    // the browser may withhold — select it so Ctrl+C works.
                    input.select();
                }
                btn.textContent = t('common.copied');
                setTimeout(() => {
                    btn.textContent = t('common.copy');
                }, 1500);
            });
        });

        const slider = /** @type {HTMLInputElement} */ (detail.querySelector('.share-ttl-slider'));
        if (slider) {
            const track = /** @type {HTMLElement} */ (detail.querySelector('.share-ttl-track'));
            const expiry = /** @type {HTMLElement} */ (detail.querySelector('.share-expiry'));
            // Dragging commits nothing. The lifetime lands on the backend when
            // the row is started, or when the board closes — moving the thumb
            // through 1 h on the way to 48 h must not cut an invitation short
            // in passing.
            const preview = () => {
                const index = Number(slider.value);
                const secs = TTL_CHOICES[index];
                this._pendingTtl.set(row.slot, secs);
                detail.querySelectorAll('.share-ttl-tick').forEach((tick, i) => {
                    tick.classList.toggle('is-on', TTL_CHOICES[i] === secs);
                });
                if (track) {
                    track.style.setProperty('--fill', this._fillPercent(index));
                    track.style.setProperty('--live', this._livePercent(row, index));
                }
                if (expiry) expiry.textContent = `(${this._remaining(row)})`;
            };
            slider.addEventListener('input', preview);
            slider.addEventListener('change', preview);
        }

        const regen = /** @type {HTMLButtonElement} */ (detail.querySelector('.share-regen-btn'));
        if (regen && !regen.disabled) {
            regen.addEventListener('click', async () => {
                regen.disabled = true;
                // Minting is destructive by design: the backend revokes the old
                // activation (link, PIN, bound device and any live stream on it)
                // before handing back a new pair.
                await this._openRow(row.slot, true);
            });
        }
    }

    // ── Actions ─────────────────────────────────────────────────────────────

    async _fetchSecrets(slot) {
        try {
            const creds = await BackendClient.shareCredentials(slot, ...this._pinArg());
            // Dropped meanwhile (the board closed, a PIN refused): not kept.
            if (this._pinRequired && !this._pin) return;
            this._secrets.set(slot, creds);
        } catch (err) {
            if (this._lockedOut(err)) return;
            // Falls through to the "cannot show them again" copy. An owner who
            // still has the link in their chat window is not blocked by this.
            console.warn('[ShareBoard] credentials failed:', err);
            this._secrets.set(slot, { available: false });
        }
    }

    /**
     * START (or regenerate): mint the link and PIN for this row. Regenerating
     * names the opening it replaces; the server never ends a live link that a
     * START does not name, so two boards cannot take the same row.
     */
    async _openRow(slot, regenerate = false) {
        this._busySlots.add(slot);
        this._paint();
        try {
            const local = this.slots.find((s) => s.slot === slot);
            // START is where a dragged lifetime becomes real, so it travels
            // with the activation rather than as a second call after it.
            const chosen = local ? this._chosenTtl(local) : TTL_CHOICES[2];
            this._pendingTtl.delete(slot);
            const target = { ttl_secs: chosen };
            // The host this board is about, always: with a stream running the
            // invitation binds to this device's stream of it.
            if (this.ctx.hostUuid) target.host_uuid = this.ctx.hostUuid;
            if (!this.ctx.streaming) target.app_id = this.appId;
            if (regenerate) {
                const opening = this._secrets.get(slot)?.opening || local?.opening;
                if (opening) target.opening = opening;
            }
            const data = await this._write(() =>
                BackendClient.shareActivate(slot, target, ...this._pinArg()),
            );
            // Closed meanwhile: what was minted is not kept here.
            if (!this.overlay) return;
            this._secrets.set(slot, {
                available: true,
                url: data.url,
                pin: data.pin,
                local_only: data.local_only,
                opening: data.opening,
            });
            this._error = '';
        } catch (err) {
            if (this._lockedOut(err)) return;
            // The refusals worth reading are the owner's to fix: no host picked,
            // an app that has gone away. Say so on the board, since a row that
            // simply stayed off would leave them clicking it again.
            console.warn('[ShareBoard] start failed:', err);
            // No seat left, or this row taken meanwhile by another board or a
            // device that joined: words, not the server's code. The refresh
            // below shows who has the row now.
            const code = err?.responseBody?.error;
            this._error =
                code === 'room_full'
                    ? t('sharing.seatsFull', { total: this._seatCapacity() })
                    : code === 'slot_taken' || code === 'joined_seat'
                      ? t('sharing.slotTaken')
                      : code === 'not_owner' || code === 'no_stream'
                        ? t('sharing.onlyRunner')
                        : code || t('sharing.openFailed');
        } finally {
            this._busySlots.delete(slot);
            await this.refresh();
        }
    }

    /** STOP: revoke the link, the PIN, the bound device and any live stream. */
    async _closeRow(slot) {
        this._busySlots.add(slot);
        this._paint();
        // A stopped row stays listed, ready to start again as it was set.
        this._added.add(slot);
        try {
            await this._write(() => BackendClient.shareDeactivate(slot));
            this._secrets.delete(slot);
        } catch (err) {
            console.warn('[ShareBoard] stop failed:', err);
        } finally {
            this._busySlots.delete(slot);
            await this.refresh();
        }
    }

    /**
     * DELETE: what STOP does, and the row forgets its name, rights and
     * lifetime. It then leaves the list, unless it is the first row, which is
     * always there and simply starts again from the defaults.
     */
    async _deleteRow(slot) {
        this._added.delete(slot);
        this._pendingTtl.delete(slot);
        this._busySlots.add(slot);
        this._paint();
        try {
            await this._write(() => BackendClient.shareDelete(slot));
            this._secrets.delete(slot);
            const local = this.slots.find((s) => s.slot === slot);
            if (local) {
                local.state = 'off';
                local.name = '';
            }
        } catch (err) {
            console.warn('[ShareBoard] delete failed:', err);
        } finally {
            this._busySlots.delete(slot);
            await this.refresh();
        }
    }
}
