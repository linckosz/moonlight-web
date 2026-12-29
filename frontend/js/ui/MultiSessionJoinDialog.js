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
 * Several devices on one stream (multi_session_enabled, issue #68): another
 * device streams this host, and this one may join their stream. Nobody's
 * stream is ended from here: Join or Cancel. Where the server asks for its
 * stream join PIN, its four digits first; where each stream has a PIN of its
 * own, the six of that stream's.
 *
 * The same window asks the stream join PIN of a stream this device starts
 * itself (purpose 'start'): which app on which host, the four digits, Start;
 * and before the sharing board opens (purpose 'share'): the four digits, Unlock.
 *
 * What the server refused is said in the window itself (MultiSessionText),
 * and a window held back for too many tries stays shut until it opens again.
 * The PIN only ever leaves through onJoin; nothing here keeps it: the field is
 * emptied when the window closes, and its markup goes with it.
 */

import { t } from '../i18n/i18n.js';
import { joinErrorText } from './MultiSessionText.js';

const SERVER_PIN_DIGITS = 4;
const STREAM_PIN_DIGITS = 6;

/** Whether the server refused a join for its PIN: missing, wrong or changed. */
function pinRefused(err) {
    const code = err && err.responseBody && err.responseBody.error;
    return code === 'pin_required' || code === 'pin_invalid' || code === 'pin_changed';
}

/**
 * @param {object} o
 * @param {'join'|'start'|'share'} [o.purpose] 'start': the PIN of a stream this
 *   device starts (always asked, ownerName and joinOffered unread, a refused PIN
 *   empties the field); 'share': the same, before the sharing board of hostName
 *   opens (theirApp unread); 'join' by default
 * @param {string} o.hostName     the host in use
 * @param {string} [o.ownerName]  the machine streaming it
 * @param {string} o.theirApp     what they stream (for 'start': the app to start)
 * @param {boolean} [o.pinRequired] the server asks whoever joins for its PIN
 * @param {boolean} [o.streamPin] that PIN is the stream's own, six digits
 * @param {boolean} [o.joinOffered] false: this caller cannot join (no session
 *   on this PC), so the window says so and offers no Join, no PIN
 * @param {(pin: string) => Promise<void>} o.onJoin  joins; throws what the server refused
 * @param {() => void} [o.onCancel]
 * @param {{text: string, lockoutSeconds: number}} [o.initial] a refusal to show at once
 * @returns {{ el: HTMLElement, close: () => void }}
 */
export function showMultiSessionJoinDialog(o) {
    const overlay = document.createElement('div');
    overlay.className = 'pairing-overlay ms-join-overlay';
    const dialog = document.createElement('div');
    dialog.className = 'pairing-dialog ms-join';
    dialog.setAttribute('role', 'dialog');
    dialog.setAttribute('aria-modal', 'true');

    const sharing = o.purpose === 'share';
    // A PIN this device asks for itself, to start or to share: always asked.
    const starting = o.purpose === 'start' || sharing;
    const title = document.createElement('h3');
    title.textContent = sharing
        ? t('multiSession.sharePinTitle')
        : starting
          ? t('multiSession.startPinTitle')
          : t('multiSession.inUseTitle', { host: o.hostName });

    // "LAPTOP-SAM is playing <b>Elden Ring</b>. …": built from text nodes, the
    // app's name set apart where the sentence has it.
    const offered = starting || o.joinOffered !== false;
    let askPin = starting || (offered && !!o.pinRequired);
    const digitsAsked = o.streamPin ? STREAM_PIN_DIGITS : SERVER_PIN_DIGITS;
    const body = document.createElement('p');
    body.className = 'pairing-instruction';
    const sentence = sharing
        ? t('multiSession.sharePinBody', { host: o.hostName })
        : starting
          ? t('multiSession.startPinBody', { app: o.theirApp, host: o.hostName })
          : t(
                !offered
                    ? 'multiSession.inUseSignIn'
                    : askPin
                      ? o.streamPin
                          ? 'multiSession.inUseStreamPin'
                          : 'multiSession.inUsePin'
                      : 'multiSession.inUsePlaying',
                { owner: o.ownerName, app: o.theirApp },
            );
    const at = o.theirApp ? sentence.lastIndexOf(o.theirApp) : -1;
    if (at >= 0) {
        const b = document.createElement('b');
        b.textContent = o.theirApp;
        body.append(sentence.slice(0, at), b, sentence.slice(at + o.theirApp.length));
    } else {
        body.append(sentence);
    }

    const form = document.createElement('form');
    form.className = 'player-pin-form';
    form.setAttribute('autocomplete', 'off');
    const input = document.createElement('input');
    input.className = 'player-pin-input';
    input.type = 'text';
    input.inputMode = 'numeric';
    input.setAttribute('autocomplete', 'off');
    input.maxLength = digitsAsked;
    input.placeholder = '_'.repeat(digitsAsked);
    input.setAttribute('aria-label', t('multiSession.pin'));
    if (askPin) form.append(input);

    const msg = document.createElement('div');
    msg.className = 'ms-join-msg';
    msg.setAttribute('role', 'status');

    const actions = document.createElement('div');
    actions.className = 'ms-join-actions';
    const joinBtn = document.createElement('button');
    joinBtn.type = 'button';
    joinBtn.className = 'btn btn-primary ms-join-btn';
    joinBtn.textContent = t(
        sharing ? 'multiSession.unlock' : starting ? 'multiSession.start' : 'multiSession.join',
    );
    const cancelBtn = document.createElement('button');
    cancelBtn.type = 'button';
    cancelBtn.className = 'btn btn-secondary ms-join-cancel';
    cancelBtn.textContent = t(offered ? 'common.cancel' : 'common.close');
    if (offered) actions.append(joinBtn);
    actions.append(cancelBtn);

    dialog.append(title, body);
    if (askPin) dialog.append(form);
    dialog.append(msg, actions);
    overlay.append(dialog);

    let busy = false;
    let shutUntil = 0;
    let tick = null;
    const digits = () => input.value.replace(/\D/g, '').slice(0, digitsAsked);
    const ready = () =>
        offered && !busy && Date.now() >= shutUntil && (!askPin || digits().length === digitsAsked);
    const paint = () => {
        const shut = Date.now() < shutUntil;
        input.disabled = busy || shut;
        joinBtn.disabled = !ready();
    };
    const say = (text, isError) => {
        msg.textContent = text || '';
        msg.classList.toggle('err', !!(text && isError));
    };
    const holdFor = (seconds) => {
        if (tick) clearInterval(tick);
        tick = null;
        if (!(seconds > 0)) return;
        shutUntil = Date.now() + seconds * 1000;
        tick = setInterval(() => {
            const left = Math.ceil((shutUntil - Date.now()) / 1000);
            if (left <= 0) {
                clearInterval(tick);
                tick = null;
                say('', false);
            } else {
                say(t('multiSession.tooManyTries', { s: left }), true);
            }
            paint();
        }, 1000);
    };
    const refused = (r) => {
        if (starting) input.value = '';
        say(r.text, true);
        holdFor(r.lockoutSeconds);
        paint();
    };

    const onKey = (e) => {
        if (e.key === 'Escape' && !busy) cancel();
    };
    const close = () => {
        if (tick) clearInterval(tick);
        tick = null;
        input.value = '';
        document.removeEventListener('keydown', onKey);
        overlay.remove();
    };
    const cancel = () => {
        close();
        if (o.onCancel) o.onCancel();
    };

    input.addEventListener('input', () => {
        input.value = digits();
        if (msg.classList.contains('err') && Date.now() >= shutUntil) say('', false);
        paint();
    });
    const join = async () => {
        if (!ready()) return;
        const pin = askPin ? digits() : '';
        busy = true;
        say('', false);
        paint();
        try {
            await o.onJoin(pin);
            close();
        } catch (err) {
            busy = false;
            const wantsPin = pinRefused(err);
            if (!askPin && wantsPin) {
                // The place this device had is gone: it types the PIN after all.
                askPin = true;
                form.append(input);
                msg.before(form);
                refused({ text: t('multiSession.pinRequired'), lockoutSeconds: 0 });
                input.focus();
                return;
            }
            // The stream's PIN is a new one after each device that joins: what
            // was typed is worth nothing more.
            if (o.streamPin && wantsPin) input.value = '';
            refused(joinErrorText(err));
        }
    };
    form.addEventListener('submit', (e) => {
        e.preventDefault();
        join();
    });
    joinBtn.addEventListener('click', join);
    cancelBtn.addEventListener('click', cancel);
    overlay.addEventListener('click', (e) => {
        if (e.target === overlay && !busy) cancel();
    });
    document.addEventListener('keydown', onKey);

    document.body.appendChild(overlay);
    if (o.initial && o.initial.text) refused(o.initial);
    else paint();
    (askPin ? input : offered ? joinBtn : cancelBtn).focus();
    return { el: overlay, close };
}
