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
 * What several devices on one stream (multi_session_enabled, issue #68) say
 * in words: a join the server refused, a stream that ended because nobody
 * used it, and a Stop that only left. Plain strings, never markup: whoever
 * shows them escapes them, since a machine's name comes from somebody else's
 * device.
 */

import { t } from '../i18n/i18n.js';

/**
 * What to tell the person whose join the server refused, and how long the
 * prompt stays shut.
 * @param {any} err a BackendError (statusCode, message, responseBody)
 * @returns {{text: string, lockoutSeconds: number}}
 */
export function joinErrorText(err) {
    const body = (err && err.responseBody) || {};
    const code = body.error || (err && err.message) || '';
    const lockout = Number(body.lockout_seconds) > 0 ? Math.ceil(Number(body.lockout_seconds)) : 0;
    switch (code) {
        case 'pin_invalid': {
            if (lockout > 0)
                return {
                    text: t('multiSession.tooManyTries', { s: lockout }),
                    lockoutSeconds: lockout,
                };
            const n = Number(body.remaining);
            return {
                text:
                    n === 1
                        ? t('multiSession.wrongPinOne')
                        : t('multiSession.wrongPin', { n: n > 0 ? n : 0 }),
                lockoutSeconds: 0,
            };
        }
        case 'pin_required':
            return { text: t('multiSession.pinRequired'), lockoutSeconds: 0 };
        case 'pin_changed':
            return { text: t('multiSession.pinChanged'), lockoutSeconds: 0 };
        case 'rate_limited':
            return {
                text: t('multiSession.tooManyTries', { s: lockout || 30 }),
                lockoutSeconds: lockout || 30,
            };
        case 'room_full':
            return { text: t('multiSession.roomFull'), lockoutSeconds: 0 };
        case 'no_stream':
            return { text: t('multiSession.streamEnded'), lockoutSeconds: 0 };
        case 'session_required':
            return { text: t('multiSession.signInFirst'), lockoutSeconds: 0 };
        case 'sent_away':
            return { text: t('multiSession.sentAway'), lockoutSeconds: 0 };
        case 'pairing_key_required':
        case 'owner_proof_required':
        case 'owner_proof_refused':
            return { text: t('multiSession.needsPairing'), lockoutSeconds: 0 };
        default:
            return { text: (err && err.message) || t('launch.failed'), lockoutSeconds: 0 };
    }
}

/**
 * Whether a refused /start is the server asking for its stream join PIN, or
 * refusing the one sent: 401 pin_required or pin_invalid, 429 rate_limited.
 * @param {any} err a BackendError
 * @returns {boolean}
 */
export function isStartPinAnswer(err) {
    const code = err && err.responseBody && err.responseBody.error;
    if (!err) return false;
    if (err.statusCode === 401) return code === 'pin_required' || code === 'pin_invalid';
    return err.statusCode === 429 && code === 'rate_limited';
}

/**
 * Whether a refused /start asks for the stream join PIN, none having been sent.
 * @param {any} err a BackendError
 * @returns {boolean}
 */
export function isStartPinRequired(err) {
    return !!err && err.statusCode === 401 && err.responseBody?.error === 'pin_required';
}

/**
 * The minutes of a stream that ended because nobody used it, as its end
 * notice says them ({reason: 'idle', idle_minutes}), or 0 for any other end.
 * @param {any} notice
 * @returns {number}
 */
export function idleMinutes(notice) {
    if (!notice || notice.reason !== 'idle') return 0;
    const minutes = notice.idle_minutes;
    return Number.isInteger(minutes) && minutes > 0 ? minutes : 0;
}

/**
 * Why a stream nobody used ended, for whoever was on it, or '' when @p notice
 * says no such thing.
 * @param {any} notice
 * @returns {string}
 */
export function idleEndBody(notice) {
    const minutes = idleMinutes(notice);
    if (!minutes) return '';
    return minutes === 1 ? t('multiSession.idleBodyOne') : t('multiSession.idleBody', { minutes });
}

/**
 * What a device sent away from the stream it had joined is told, or '' when
 * @p notice says no such thing ({reason: 'sent_away'}).
 * @param {any} notice
 * @returns {string}
 */
export function sentAwayBody(notice) {
    return notice && notice.reason === 'sent_away' ? t('multiSession.sentAway') : '';
}

/**
 * The toast a device that joined a stream reads back on the app list once that
 * stream ended for everyone.
 * @param {any} notice the end notice, if any
 * @param {string} host the host's name
 * @returns {string}
 */
export function joinedEndToast(notice, host) {
    const away = sentAwayBody(notice);
    if (away) return away;
    const minutes = idleMinutes(notice);
    if (minutes === 1) return t('multiSession.idleToastOne', { host });
    if (minutes > 1) return t('multiSession.idleToast', { host, minutes });
    return t('multiSession.streamEndedToast', { host });
}

/**
 * What a Stop that only left the stream says (/quit: {left, others_on_stream}),
 * or '' for a Stop that ended it.
 * @param {any} result the /quit answer
 * @returns {string}
 */
export function leftStreamText(result) {
    if (!result || result.left !== true) return '';
    const n = result.others_on_stream;
    if (!Number.isInteger(n) || n < 1) return t('multiSession.leftOthers');
    return n === 1 ? t('multiSession.leftOne') : t('multiSession.leftMany', { count: n });
}
