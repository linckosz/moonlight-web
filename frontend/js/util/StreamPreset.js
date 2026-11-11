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
 * The presets of Settings — Performance, Balanced, Quality — and Custom, as in
 * a game's graphics settings (Bruno, 11/11/2026).
 *
 * A preset is a value for each of the four settings it holds (PRESET_KEYS):
 * the resolution, the frame rate, the bitrate and the Enhancer. Its
 * resolution is a rule rather than a size (util/StreamResolution.js):
 *   - Performance, `auto-perf`: Auto under 1080 lines on the host's own
 *     network and 768 over the Internet, no Enhancer;
 *   - Balanced, `auto-balanced`: the host's picture on this screen divided by
 *     a ratio the Enhancer makes up, never under 1080 lines;
 *   - Quality, `auto`: Auto as it always was, with the Enhancer.
 * The network is read at every launch, so one preset serves home and away.
 * Frame rate and bitrate are Auto in all three.
 *
 * Which preset the settings are is read off their values (presetOf): one
 * changed by hand is Custom, and the same values put back are that preset
 * again. `stream_preset` is stored beside them for the server's defaults and
 * for the settings of before presets (migratePreset). While a preset is
 * chosen, the values Custom had are kept aside (`stream_custom_backup`), and
 * choosing Custom again puts them back (choosePreset).
 */

import { readResolutionChoice } from './StreamResolution.js';

/** The presets, in the order Settings shows them; Custom comes after. */
export const PRESETS = ['performance', 'balanced', 'quality'];
export const PRESET_CUSTOM = 'custom';

/** A fresh install's preset, and "Reset to defaults"'s. */
export const DEFAULT_PRESET = 'balanced';

/** The settings a preset holds: changing one of them by hand is Custom.
 *  The codec, HDR, 4:4:4, tearing, sound and input are not a preset's. */
export const PRESET_KEYS = [
    'stream_resolution',
    'stream_fps',
    'stream_bitrate_auto',
    'video_enhancement',
];

/** What Custom keeps aside while a preset is chosen: the held settings and
 *  what they bring along — a rung, a typed size, a bitrate set by hand. */
const CUSTOM_KEYS = [
    ...PRESET_KEYS,
    'stream_height',
    'stream_custom_width',
    'stream_custom_height',
    'stream_bitrate',
];

const VALUES = {
    performance: {
        stream_resolution: 'auto-perf',
        stream_fps: 0,
        stream_bitrate_auto: true,
        video_enhancement: 'off',
    },
    balanced: {
        stream_resolution: 'auto-balanced',
        stream_fps: 0,
        stream_bitrate_auto: true,
        video_enhancement: 'on',
    },
    quality: {
        stream_resolution: 'auto',
        stream_fps: 0,
        stream_bitrate_auto: true,
        video_enhancement: 'on',
    },
};

/** Whether @p name is one of the three presets (Custom is not). */
export function isPreset(name) {
    return PRESETS.includes(name);
}

/** The values @p preset gives the settings it holds, or null. */
export function presetValues(preset) {
    return isPreset(preset) ? { ...VALUES[preset] } : null;
}

/** The held settings of @p settings as a launch reads them. */
function heldValues(settings) {
    const s = settings || {};
    return {
        stream_resolution: readResolutionChoice(s).mode,
        stream_fps: Number.isFinite(s.stream_fps) ? Math.max(0, s.stream_fps) : 0,
        stream_bitrate_auto: s.stream_bitrate_auto !== false,
        video_enhancement: s.video_enhancement === 'on' ? 'on' : 'off',
    };
}

/**
 * Which preset these settings are: the one whose values they hold for every
 * setting a preset holds, Custom otherwise.
 * @param {object} settings
 * @returns {string} a preset, or PRESET_CUSTOM
 */
export function presetOf(settings) {
    const held = heldValues(settings);
    for (const preset of PRESETS) {
        const values = VALUES[preset];
        if (PRESET_KEYS.every((k) => held[k] === values[k])) return preset;
    }
    return PRESET_CUSTOM;
}

/** Whether these settings are still the defaults of before presets: Auto
 *  resolution, Auto frame rate, the estimate's bitrate, no Enhancer. */
function untouchedBeforePresets(settings) {
    const held = heldValues(settings);
    return (
        held.stream_resolution === 'auto' &&
        held.stream_fps === 0 &&
        held.stream_bitrate_auto &&
        held.video_enhancement === 'off'
    );
}

/**
 * The settings with their preset settled, for anything that reads them.
 *
 *   - A preset stored (`stream_preset`) is that preset: its values are put
 *     over the stored ones. This is how a first visit takes the server's
 *     preset, whose settings.json may hold no value of its own.
 *   - Custom stored keeps every value as it is.
 *   - Nothing stored is a browser from before presets: settings still at the
 *     defaults of then take @p defaultPreset, any other stay exactly as they
 *     are, named after the preset they happen to hold (Auto with the Enhancer
 *     is Quality) or Custom.
 *
 * Returns a new object; @p settings is not touched.
 * @param {object} settings
 * @param {string} [defaultPreset]
 */
export function migratePreset(settings, defaultPreset = DEFAULT_PRESET) {
    const s = { ...(settings || {}) };
    const stored = s.stream_preset;
    if (isPreset(stored)) return { ...s, ...VALUES[stored] };
    if (stored === PRESET_CUSTOM) return s;
    if (untouchedBeforePresets(s) && isPreset(defaultPreset))
        return { ...s, ...VALUES[defaultPreset], stream_preset: defaultPreset };
    return { ...s, stream_preset: presetOf(s) };
}

/**
 * The settings once @p preset is chosen.
 *
 * A preset puts its values over the held settings; when Custom was what
 * they were, its values are kept aside first. Custom puts the values kept
 * aside back, when there are any — otherwise the settings stay as they are,
 * and they are Custom as soon as one of them changes.
 *
 * Returns a new object; @p settings is not touched.
 * @param {object} settings
 * @param {string} preset
 */
export function choosePreset(settings, preset) {
    const s = { ...(settings || {}) };
    if (preset === PRESET_CUSTOM) {
        const kept = s.stream_custom_backup;
        if (kept && typeof kept === 'object')
            for (const k of CUSTOM_KEYS) if (k in kept) s[k] = kept[k];
        s.stream_preset = presetOf(s);
        return s;
    }
    if (!isPreset(preset)) return s;
    if (presetOf(s) === PRESET_CUSTOM) {
        const kept = {};
        for (const k of CUSTOM_KEYS) if (k in s) kept[k] = s[k];
        s.stream_custom_backup = kept;
    }
    Object.assign(s, VALUES[preset]);
    s.stream_preset = preset;
    return s;
}

/**
 * The migration above on the settings this browser stored
 * (`mw-streaming-settings`), written back when it changed them. Run at
 * start-up, before anything reads them, as the codec's (util/CodecAuto.js).
 * @param {Storage|null} [s]
 */
export function migrateStoredPreset(s = typeof localStorage !== 'undefined' ? localStorage : null) {
    if (!s) return;
    try {
        const raw = s.getItem('mw-streaming-settings');
        if (!raw) return;
        const settings = JSON.parse(raw);
        if (!settings || typeof settings !== 'object' || 'stream_preset' in settings) return;
        const settled = migratePreset(settings);
        s.setItem('mw-streaming-settings', JSON.stringify(settled));
        console.log('[MW] Presets: the settings stored here are ' + settled.stream_preset);
    } catch (e) {
        // Unreadable settings are the Settings page's to repair, not this.
    }
}
