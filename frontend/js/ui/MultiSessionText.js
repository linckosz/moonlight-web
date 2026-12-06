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
        case 'rate_limited':
            return {
                text: t('multiSession.tooManyTries', { s: lockout || 30 }),
                lockoutSeconds: lockout || 30,
            };
        case 'room_full':
            return { text: t('multiSession.roomFull'), lockoutSeconds: 0 };
        case 'no_stream':
            return { text: t('multiSession.streamEnded'), lockoutSeconds: 0 };
        case 'pairing_key_required':
        case 'owner_proof_required':
        case 'owner_proof_refused':
            return { text: t('multiSession.needsPairing'), lockoutSeconds: 0 };
        default:
            return { text: (err && err.message) || t('launch.failed'), lockoutSeconds: 0 };
    }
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
 * The toast a device that joined a stream reads back on the app list once that
 * stream ended for everyone.
 * @param {any} notice the end notice, if any
 * @param {string} host the host's name
 * @returns {string}
 */
export function joinedEndToast(notice, host) {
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

/** The codecs by the names a person reads. */
export const CODEC_NAMES = { h264: 'H.264', hevc: 'HEVC', av1: 'AV1' };

/**
 * The server's video for every device on one stream (multi_session_video,
 * GET /api/settings/streaming), in one line: "1080p · 60 fps · H.264 ·
 * automatic bitrate".
 * @param {any} video
 * @returns {string}
 */
export function serverVideoText(video) {
    const v = video || {};
    const parts = [];
    const width = Number(v.stream_width) || 0;
    const height = Number(v.stream_height) || 0;
    if (width > 0 && height > 0) parts.push(`${width}×${height}`);
    else if (height > 0) parts.push(`${height}p`);
    const fps = Number(v.stream_fps) || 0;
    if (fps > 0) parts.push(t('settings.fpsSuffix', { fps }));
    parts.push(CODEC_NAMES[v.video_codec] || CODEC_NAMES.h264);
    const kbps = Number(v.stream_bitrate) || 0;
    parts.push(
        v.stream_bitrate_auto === false && kbps > 0
            ? `${Math.round(kbps / 1000)} ${t('settings.bitrateUnit')}`
            : t('multiSession.bitrateAuto'),
    );
    return parts.join(' · ');
}
