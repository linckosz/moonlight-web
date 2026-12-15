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
 * TvPairApproveDialog — a TV on plain HTTP asks to join (issue #42).
 *
 * The TV's QR code opens /tv-pair-<request> over HTTPS (or through the
 * rendezvous, which keeps that path). This question, over the host list, names
 * the TV by its address, says in its own line that it uses plain HTTP and can
 * stream but never administer, and asks for the code the TV shows. The server
 * compares it and, once it matches, the TV signs itself in. The administrator
 * (an admin session, or this server's own computer) lets it in as before. A
 * paired device that is not the administrator may let it in for a few hours,
 * when the host allows it (`short` in the request), its answer signed with its
 * pairing key; anyone else is told so, in one sentence whatever the reason.
 *
 * It looks like PairApproveDialog and shares its styles, but answers on the
 * plain-HTTP routes (/api/lan-http/approve/<id>, /api/lan-http/refuse/<id>).
 */

import { lanHttpApprove, lanHttpRefuse, lanHttpRequest } from '../api/LanHttpApi.js';
import { t } from '../i18n/i18n.js';
import { escapeHtml } from '../util/escapeHtml.js';
import { normalizeCode } from './PairApproveDialog.js';

/** The page a TV's QR code opens: `/tv-pair-<request>`, the id as the host draws it. */
const TV_PAIR_PATH = /^\/tv-pair-([A-Za-z0-9_-]{16,22})$/;

/** The code a TV shows: six characters of Crockford's base32. */
const CODE_LENGTH = 6;

/** The request a TV's QR code names, or null for any other page. */
export function tvPairRequestFromPath(pathname) {
    const match = TV_PAIR_PATH.exec(pathname || '');
    return match ? match[1] : null;
}

/**
 * Why this browser's own session may not let a TV in, as the host's fixed
 * code says it; any other code is the one general answer.
 * @param {unknown} reason
 */
export function notAllowedShortText(reason) {
    switch (reason) {
        case 'setting_off':
            return t('tvPairing.whySettingOff');
        case 'temporary':
            return t('devicePairing.temporary');
        case 'no_key':
            return t('tvPairing.whyNoKey');
        case 'held':
            return t('tvPairing.whyHeld');
        case 'origin':
            return t('tvPairing.whyOrigin');
        case 'booth':
            return t('tvPairing.whyBooth');
        case 'away':
            return t('tvPairing.whyAway');
        default:
            return t('tvPairing.notAllowedShort');
    }
}

/**
 * The end of a short approval as the page says it: the time, with the day
 * before it when it falls on another day than @p now's.
 * @param {Date} end
 * @param {Date} now
 */
export function untilText(end, now) {
    const time = end.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
    if (end.toDateString() === now.toDateString()) return time;
    return `${end.toLocaleDateString([], { weekday: 'short' })} ${time}`;
}

/** What the host's refusal says to the person. */
function problemText(err) {
    const status = err?.statusCode || 0;
    const error = err?.responseBody?.error || '';
    // A paired device that is not the administrator and cannot let this TV
    // in is told why, when it is about its own session.
    if (error === 'not_allowed_short') return notAllowedShortText(err?.responseBody?.reason);
    // The one exception: a device that could let it in, but was paired before
    // the host kept how each device was paired (v0.5.0). The TV keeps waiting.
    if (error === 'reappair_needed') return t('tvPairing.reappairNeeded');
    if (status === 404 || error === 'gone') return t('tvPairing.gone');
    if (error === 'not_allowed' || status === 403) return t('tvPairing.notAllowed');
    if (error === 'admin_locked') return t('devicePairing.locked');
    return t('devicePairing.failed', { message: err?.message || '' });
}

/**
 * Ask whether the TV behind request @p id may come in.
 *
 * @param {string} id
 * @returns {Promise<'approved'|'refused'|'closed'>} once the dialog is closed
 */
export function openTvPairApprove(id) {
    return new Promise((resolve) => {
        const el = document.createElement('div');
        el.className = 'share-popin-overlay pair-approve-overlay';
        el.innerHTML = `
            <div class="share-popin pair-approve" role="dialog" aria-modal="true" aria-labelledby="tv-pair-approve-title">
                <h3 id="tv-pair-approve-title">${escapeHtml(t('devicePairing.title'))}</h3>
                <div class="pair-approve-body"><p>${escapeHtml(t('devicePairing.checking'))}</p></div>
                <div class="share-popin-actions"></div>
            </div>
        `;
        const body = /** @type {HTMLElement} */ (el.querySelector('.pair-approve-body'));
        const actions = /** @type {HTMLElement} */ (el.querySelector('.share-popin-actions'));
        let outcome = /** @type {'approved'|'refused'|'closed'} */ ('closed');
        /** What lanHttpRequest said, which a short approval signs for. */
        let request = /** @type {{short?: boolean, host_id?: string}|null} */ (null);
        let closed = false;
        // While the question is asked, only its own buttons answer it.
        let dismissable = true;

        const done = () => {
            if (closed) return;
            closed = true;
            document.removeEventListener('keydown', onKey, true);
            el.remove();
            resolve(outcome);
        };
        const onKey = (e) => {
            if (e.key !== 'Escape' || !dismissable) return;
            e.preventDefault();
            e.stopPropagation();
            done();
        };
        const closeWith = (text) => {
            dismissable = true;
            body.innerHTML = `<p>${escapeHtml(text)}</p>`;
            const close = escapeHtml(t('common.close'));
            actions.innerHTML = `<button type="button" class="btn" data-close data-nav-initial>${close}</button>`;
            /** @type {HTMLElement|null} */ (actions.querySelector('[data-close]'))?.focus();
        };
        const field = () => /** @type {HTMLInputElement} */ (body.querySelector('[data-code]'));
        const typedInFull = () => normalizeCode(field().value).length === CODE_LENGTH;
        const setButtons = (enabled) => {
            for (const b of actions.querySelectorAll('button')) b.disabled = !enabled;
            const approve = /** @type {HTMLButtonElement} */ (
                actions.querySelector('[data-approve]')
            );
            if (approve && enabled) approve.disabled = !typedInFull();
        };

        const answer = async (yes) => {
            const code = yes ? normalizeCode(field().value) : '';
            setButtons(false);
            try {
                if (yes) await lanHttpApprove(id, code, request || undefined);
                else await lanHttpRefuse(id, request || undefined);
                outcome = yes ? 'approved' : 'refused';
                closeWith(yes ? t('tvPairing.approved') : t('devicePairing.refused'));
            } catch (err) {
                if (yes && err?.responseBody?.error === 'wrong_code') {
                    // The question stays, emptied: the TV still shows its code.
                    const line = /** @type {HTMLElement} */ (body.querySelector('[data-error]'));
                    line.textContent = t('tvPairing.wrongCode');
                    line.hidden = false;
                    field().value = '';
                    setButtons(true);
                    field().focus();
                    return;
                }
                closeWith(problemText(err));
            }
        };

        const ask = (shown) => {
            dismissable = false;
            request = shown;
            const who = t('tvPairing.browserAt', { address: shown.address || '' });
            // A paired device that is not the administrator lets the TV in for
            // a few hours only (the host's setting), never past its own session.
            let hint = `<p class="pair-approve-hint">${escapeHtml(t('tvPairing.hint'))}</p>`;
            let yes = t('devicePairing.approve');
            if (shown.short) {
                // The end the host will keep, as it said it: never worked out
                // again here. An older host gave only how long.
                const endsAt = Number(shown.ends_at) || 0;
                const endMs =
                    endsAt > 0
                        ? endsAt * 1000
                        : Date.now() + Math.max(0, Number(shown.ends_in) || 0) * 1000;
                const secs = Math.max(0, Math.round((endMs - Date.now()) / 1000));
                const hours = Math.max(1, Math.round(secs / 3600));
                const until = untilText(new Date(endMs), new Date());
                hint = `
                    <p class="pair-approve-hint">${escapeHtml(t('tvPairing.shortHint', { hours, until }))}</p>
                    <p class="pair-approve-hint">${escapeHtml(t('tvPairing.shortHintEarlier'))}</p>
                `;
                yes = t('tvPairing.shortApprove', { until });
            }
            body.innerHTML = `
                <p class="pair-approve-lead">${escapeHtml(t('devicePairing.asks', { name: who }))}</p>
                <p class="tv-pair-plain-http">${escapeHtml(t('tvPairing.plainHttp'))}</p>
                <label class="pair-approve-label" for="tv-pair-approve-code">${escapeHtml(t('devicePairing.typeCode'))}</label>
                <input id="tv-pair-approve-code" class="share-pin pair-approve-code" type="text" maxlength="10"
                    autocomplete="off" autocapitalize="characters" spellcheck="false" data-code data-nav-initial>
                <p class="pair-approve-error" data-error hidden></p>
                ${hint}
            `;
            actions.innerHTML = `
                <button type="button" class="btn btn-secondary" data-refuse>${escapeHtml(t('devicePairing.refuse'))}</button>
                <button type="button" class="btn" data-approve disabled>${escapeHtml(yes)}</button>
            `;
            const approve = /** @type {HTMLButtonElement} */ (
                actions.querySelector('[data-approve]')
            );
            const refuse = /** @type {HTMLElement} */ (actions.querySelector('[data-refuse]'));
            field().addEventListener('input', () => {
                approve.disabled = !typedInFull();
            });
            field().addEventListener('keydown', (e) => {
                if (e.key !== 'Enter' || approve.disabled) return;
                e.preventDefault();
                answer(true);
            });
            approve.addEventListener('click', () => answer(true));
            refuse.addEventListener('click', () => answer(false));
            field().focus();
        };

        const look = async () => {
            try {
                ask(await lanHttpRequest(id));
            } catch (err) {
                closeWith(problemText(err));
            }
        };

        el.addEventListener('click', (e) => {
            const target = /** @type {Element} */ (e.target);
            if (target.closest('[data-close]') || (target === el && dismissable)) done();
        });
        document.addEventListener('keydown', onKey, true);
        document.body.appendChild(el);
        look();
    });
}
