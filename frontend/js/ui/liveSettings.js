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
import { FIXED_HEIGHTS } from '../util/StreamResolution.js';
import { bitrateSliderMax, limitFps, rungAllowed } from '../util/StreamLimits.js';

/**
 * The stream settings changed while it plays: resolution, frame rate, bitrate
 * and codec, kept in this browser for its next streams (util/liveSettingsStore.js).
 *
 * @typedef {{height?: number|'auto', fps?: number|'auto', mbps?: number|'auto',
 *            codec?: string}} LiveChoice only what changed; codec may be 'auto' too
 * @typedef {{height?: boolean, fps?: boolean, codec?: boolean}} LiveAuto
 *          which of the running values were left to Auto (the bitrate says so itself)
 */

export const LIVE_FPS = [30, 60, 90, 120, 144];
export const LIVE_MBPS = [5, 10, 15, 20, 30, 40, 60, 80, 100, 150];

/** Codecs a host may encode: the bits of its ServerCodecModeSupport. */
const CODECS = [
    { value: 'h264', label: 'H.264', hostMask: 0xff },
    { value: 'hevc', label: 'HEVC (H.265)', hostMask: 0xf00 },
    { value: 'av1', label: 'AV1', hostMask: 0xf0000 },
];

/**
 * What the live stream runs on, in the units of the choices.
 * @param {object} settings the live stream's
 * @param {LiveAuto} [auto]
 */
export function liveValues(settings = {}, auto = {}) {
    return {
        // The host's own size (0) is Auto's as well.
        height: auto.height || !(settings.stream_height > 0) ? 'auto' : settings.stream_height,
        fps: auto.fps || !(settings.stream_fps > 0) ? 'auto' : settings.stream_fps,
        mbps:
            settings.stream_bitrate_auto !== false
                ? 'auto'
                : Math.round((settings.stream_bitrate || 0) / 1000),
        codec: auto.codec || !settings.video_codec ? 'auto' : settings.video_codec,
    };
}

/**
 * The options of each list, under the administrator's ceilings, the value in
 * use always among them.
 * @param {object} settings the live stream's
 * @param {{hostCodecs?: number, decodes?: Record<string, boolean>, auto?: LiveAuto}} [can]
 */
export function liveOptions(settings, { hostCodecs = 1, decodes = {}, auto = {} } = {}) {
    const now = liveValues(settings, auto);
    const number = (list, current) =>
        [...new Set(current > 0 ? [...list, current] : list)].sort((a, b) => a - b);
    const max = bitrateSliderMax();
    // Auto, with what it came to while it is the one in use.
    const autoOption = (name, value) => ({
        value: 'auto',
        label: t('settings.resolutionAuto') + (now[name] === 'auto' && value ? ` (${value})` : ''),
    });
    const lines = settings.stream_height;
    const fps = settings.stream_fps;
    const fpsLabel = (f) => t('settings.fpsSuffix', { fps: f });
    const autoMbps = Math.round((settings.stream_bitrate || 0) / 1000);
    return {
        height: [
            autoOption('height', lines > 0 && `${lines}p`),
            ...number(FIXED_HEIGHTS.filter(rungAllowed), now.height).map((h) => ({
                value: h,
                label: `${h}p`,
            })),
        ],
        fps: [
            autoOption('fps', fps > 0 && fpsLabel(fps)),
            ...number(
                LIVE_FPS.filter((f) => limitFps(f) === f),
                now.fps,
            ).map((f) => ({ value: f, label: fpsLabel(f) })),
        ],
        mbps: [
            autoOption('mbps', autoMbps && `${autoMbps} Mbps`),
            ...number(
                LIVE_MBPS.filter((m) => m <= max),
                now.mbps,
            ).map((m) => ({ value: m, label: `${m} Mbps` })),
        ],
        codec: [
            autoOption('codec', CODECS.find((c) => c.value === settings.video_codec)?.label),
            ...CODECS.filter(
                ({ value, hostMask }) =>
                    value === now.codec ||
                    ((hostCodecs & hostMask) !== 0 && decodes[value] !== false),
            ),
        ],
    };
}

/**
 * What differs between the form and the live stream.
 * @param {object} settings
 * @param {{height: string, fps: string, mbps: string, codec: string}} form
 * @param {LiveAuto} [auto]
 * @returns {LiveChoice}
 */
export function liveChoice(settings, form, auto) {
    const now = liveValues(settings, auto);
    const value = (v) => (v === 'auto' ? v : Number(v));
    const asked = {
        height: value(form.height),
        fps: value(form.fps),
        mbps: value(form.mbps),
        codec: form.codec,
    };
    return Object.fromEntries(Object.entries(asked).filter(([k, v]) => v !== now[k]));
}

/**
 * The window over the stream. Apply hands the choice over and closes it.
 * @param {{root: HTMLElement, settings: object, hostCodecs?: number,
 *          decodes?: Record<string, boolean>, auto?: LiveAuto,
 *          onApply: (choice: LiveChoice) => void, onClose?: () => void}} opts
 */
export function openLiveSettings({ root, settings, hostCodecs, decodes, auto, onApply, onClose }) {
    if (root.querySelector('.live-settings-overlay')) return;
    const options = liveOptions(settings, { hostCodecs, decodes, auto });
    const now = liveValues(settings, auto);
    const field = (name, label) => `
        <label class="live-settings-field">
            <span>${escapeHtml(label)}</span>
            <select class="settings-select" name="${name}">
                ${options[name]
                    .map(
                        (o) =>
                            `<option value="${o.value}"${o.value === now[name] ? ' selected' : ''}>${escapeHtml(o.label)}</option>`,
                    )
                    .join('')}
            </select>
        </label>`;
    const overlay = document.createElement('div');
    overlay.className = 'share-popin-overlay live-settings-overlay';
    overlay.innerHTML = `
        <form class="share-popin" role="dialog" aria-modal="true"
              aria-label="${escapeHtml(t('liveSettings.title'))}">
            <h3>${escapeHtml(t('liveSettings.title'))}</h3>
            <p>${escapeHtml(t('liveSettings.note'))}</p>
            <div class="live-settings-grid">
                ${field('height', t('settings.resolution'))}
                ${field('fps', t('settings.frameRate'))}
                ${field('mbps', t('liveSettings.bitrate'))}
                ${field('codec', t('settings.videoCodec'))}
            </div>
            <div class="share-popin-actions">
                <button type="button" class="btn btn-secondary" data-close>${escapeHtml(t('common.cancel'))}</button>
                <button type="submit" class="btn">${escapeHtml(t('liveSettings.apply'))}</button>
            </div>
        </form>`;
    const close = () => {
        document.removeEventListener('keydown', onKey, true);
        overlay.remove();
        if (onClose) onClose();
    };
    const onKey = (e) => {
        // The stream ended under the window: nothing left to close.
        if (!overlay.isConnected) {
            document.removeEventListener('keydown', onKey, true);
            return;
        }
        if (e.key !== 'Escape') return;
        e.preventDefault();
        e.stopPropagation();
        close();
    };
    // Capture: the stream's own Escape handling must not see this one.
    document.addEventListener('keydown', onKey, true);
    overlay.addEventListener('click', (e) => {
        const target = /** @type {Element} */ (e.target);
        if (target === overlay || target.closest('[data-close]')) close();
    });
    const form = /** @type {HTMLFormElement} */ (overlay.querySelector('form'));
    form.addEventListener('submit', (e) => {
        e.preventDefault();
        const value = (name) =>
            /** @type {HTMLSelectElement} */ (form.elements.namedItem(name)).value;
        const asked = {
            height: value('height'),
            fps: value('fps'),
            mbps: value('mbps'),
            codec: value('codec'),
        };
        const choice = liveChoice(settings, asked, auto);
        close();
        if (Object.keys(choice).length) onApply(choice);
    });
    root.appendChild(overlay);
    // Focus in the window, or what is typed over it goes to the host.
    /** @type {HTMLElement|null} */ (overlay.querySelector('select'))?.focus();
}
