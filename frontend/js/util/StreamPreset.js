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
 * `stream_preset` names the one chosen; changing a setting it holds makes it
 * Custom, which keeps the values of the moment and nothing else (Bruno's D6).
 * The two rules of their own have no entry in the Resolution list (his D5):
 * Custom turns them into the rung closest to what they stream here
 * (toCustom).
 */

import {
    FIXED_HEIGHTS,
    presetBox,
    presetFixedHeight,
    readResolutionChoice,
} from './StreamResolution.js';

/** The presets, in the order Settings shows them; Custom comes after. */
export const PRESETS = ['performance', 'balanced', 'quality'];
export const PRESET_CUSTOM = 'custom';

/** A fresh install's preset, and "Reset to defaults"'s: Quality (Bruno,
 *  11/11/2026, on the ratio bench of the preset plan — no ratio of Balanced
 *  came close to the screen's own picture at the Auto bitrate, LAN or
 *  Internet, and the native stream never needed more of it). */
export const DEFAULT_PRESET = 'quality';

/** The settings a preset holds: changing one of them by hand is Custom.
 *  The codec, HDR, 4:4:4, tearing, sound and input are not a preset's. */
export const PRESET_KEYS = [
    'stream_resolution',
    'stream_fps',
    'stream_bitrate_auto',
    'video_enhancement',
];

/** The resolution modes that are a preset's rule and nobody else's. */
const RULE_MODES = ['auto-perf', 'auto-balanced'];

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

/**
 * Custom with the bitrate on Auto streams the share of the Auto bitrate of
 * the preset it was left from (Bruno's PB2, 12/11/2026), as Custom keeps the
 * values of the moment (his D6): changing the frame rate under Quality keeps
 * Quality's third more. False would stream the Auto rule as it is.
 */
export const CUSTOM_KEEPS_PRESET_BITRATE = true;

/**
 * The preset whose share of the Auto bitrate these settings stream at
 * (util/AutoBitrate.js PRESET_BITRATE_RATIOS): a preset's own; Custom's, the
 * one it was left from (`stream_bitrate_preset`) while @p keepsLeft holds;
 * '' — the rule as it is — otherwise, and always under Power Saving, which
 * spares the battery and the data whatever preset it was turned on from.
 * @param {object} settings
 * @param {boolean} [keepsLeft]
 * @returns {string}
 */
export function bitratePresetOf(settings, keepsLeft = CUSTOM_KEEPS_PRESET_BITRATE) {
    const s = settings || {};
    if (s.power_save === true) return '';
    const preset = currentPreset(s);
    if (isPreset(preset)) return preset;
    return keepsLeft && isPreset(s.stream_bitrate_preset) ? s.stream_bitrate_preset : '';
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
 * The preset whose values these settings hold for every setting a preset
 * holds, Custom otherwise. What settings that never named one are.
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

/**
 * The preset these settings are: the one they name, held to its values;
 * the one their values are when they name none.
 * @param {object} settings
 */
export function currentPreset(settings) {
    const s = settings || {};
    if (isPreset(s.stream_preset) || s.stream_preset === PRESET_CUSTOM) return s.stream_preset;
    return presetOf(s);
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

/** The rung of the Resolution list closest to @p lines; a tie goes to the
 *  smaller one (latency first). */
export function nearestRung(lines) {
    let best = FIXED_HEIGHTS[0];
    for (const rung of FIXED_HEIGHTS)
        if (Math.abs(rung - lines) < Math.abs(best - lines)) best = rung;
    return best;
}

/**
 * Custom, from whatever the settings are: the values of the moment (D6), the
 * rule of Performance or Balanced turned into the rung closest to what it
 * streams here (D5: it has no entry in the Resolution list) — Balanced's
 * 2048x1152 on a 1440p screen becomes 1080p, Performance's 768 lines over the
 * Internet 720p. Quality's Auto is an entry of the list and stays.
 *
 * Returns a new object; @p settings is not touched.
 * @param {object} settings
 * @param {{screen?: {width:number,height:number}|null, touch?: boolean,
 *          tv?: boolean, lan?: boolean, maxHeight?: number}} [here]
 *        this screen and network, as presetBox reads them
 */
export function toCustom(settings, here) {
    const s = { ...(settings || {}) };
    const mode = readResolutionChoice(s).mode;
    if (RULE_MODES.includes(mode)) {
        const h = here || {};
        const box = presetBox(mode, h);
        const lines = box ? box.height : presetFixedHeight(mode, h.tv, h.lan);
        s.stream_resolution = 'fixed';
        s.stream_height = nearestRung(lines);
    }
    // The preset left, for its share of the Auto bitrate (bitratePresetOf);
    // Custom left for Custom keeps the one it had.
    if (isPreset(s.stream_preset)) s.stream_bitrate_preset = s.stream_preset;
    s.stream_preset = PRESET_CUSTOM;
    return s;
}

/**
 * The settings once @p preset is chosen: a preset puts its values over the
 * ones it holds; Custom keeps them (toCustom).
 *
 * Returns a new object; @p settings is not touched.
 * @param {object} settings
 * @param {string} preset
 * @param {object} [here] this screen and network, for Custom (toCustom)
 */
export function choosePreset(settings, preset, here) {
    if (preset === PRESET_CUSTOM) return toCustom(settings, here);
    const s = { ...(settings || {}) };
    if (!isPreset(preset)) return s;
    Object.assign(s, VALUES[preset]);
    s.stream_preset = preset;
    s.stream_bitrate_preset = preset;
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
