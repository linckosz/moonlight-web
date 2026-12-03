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
 * A preset is a value for each of the settings it holds (PRESET_KEYS): the
 * resolution, the frame rate, the bitrate, the Enhancer and the codec. Its
 * resolution is a rule rather than a size (util/StreamResolution.js):
 *   - Performance, `auto-perf`: Auto under 1080 lines on the host's own
 *     network and 768 over the Internet, no Enhancer;
 *   - Balanced, `auto-balanced`: the host's picture on this screen divided by
 *     a ratio the Enhancer makes up, never under 1080 lines;
 *   - Quality, `auto`: Auto as it always was, with the Enhancer.
 * The network is read at every launch, so one preset serves home and away.
 * Frame rate, bitrate and codec are Auto in all three; Auto under Performance
 * asks H.264 first at a launch, where this browser decodes it by the hardware
 * (app.js, 03/12/2026).
 *
 * `stream_preset` names the one chosen; changing a setting it holds makes it
 * Custom, which keeps the values of the moment. Custom left for
 * a preset is remembered (`stream_custom`): choosing Custom again brings all
 * its values back (03/12/2026). The two rules of their own have no
 * entry in the Resolution list: Custom with nothing remembered turns
 * them into the rung closest to what they stream here (toCustom).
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

/** A fresh install's preset, and "Reset to defaults"'s: Balanced
 *  (03/12/2026, after trying the presets; Quality before). A Quality already
 *  stored stays Quality: it cannot say whether it was chosen. */
export const DEFAULT_PRESET = 'balanced';

/** The settings a preset holds: changing one of them by hand is Custom.
 *  The codec is one since 03/12/2026. HDR, 4:4:4, tearing, sound and
 *  input are not a preset's. */
export const PRESET_KEYS = [
    'stream_resolution',
    'stream_fps',
    'stream_bitrate_auto',
    'video_enhancement',
    'video_codec',
];

/** The resolution modes that are a preset's rule and nobody else's. */
const RULE_MODES = ['auto-perf', 'auto-balanced'];

const VALUES = {
    performance: {
        stream_resolution: 'auto-perf',
        stream_fps: 0,
        stream_bitrate_auto: true,
        video_enhancement: 'off',
        video_codec: 'auto',
    },
    balanced: {
        stream_resolution: 'auto-balanced',
        stream_fps: 0,
        stream_bitrate_auto: true,
        video_enhancement: 'on',
        video_codec: 'auto',
    },
    quality: {
        stream_resolution: 'auto',
        stream_fps: 0,
        stream_bitrate_auto: true,
        video_enhancement: 'on',
        video_codec: 'auto',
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
        // None stored is the server's default, which becomes Auto
        // (util/CodecAuto.js codecAfterAutoMigration).
        video_codec: typeof s.video_codec === 'string' && s.video_codec ? s.video_codec : 'auto',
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
 *  resolution, Auto frame rate, the estimate's bitrate, no Enhancer, Auto
 *  codec. */
function untouchedBeforePresets(settings) {
    const held = heldValues(settings);
    return (
        held.stream_resolution === 'auto' &&
        held.stream_fps === 0 &&
        held.stream_bitrate_auto &&
        held.video_enhancement === 'off' &&
        held.video_codec === 'auto'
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
 * What Custom remembers when a preset is chosen over it (`stream_custom`):
 * every setting a preset holds, with what comes with each — the rung and the
 * free size of the resolution, the bitrate set by hand — and the share of the
 * Auto bitrate Custom streamed at.
 */
export const CUSTOM_MEMORY_KEYS = [
    'stream_resolution',
    'stream_height',
    'stream_custom_width',
    'stream_custom_height',
    'stream_fps',
    'stream_bitrate_auto',
    'stream_bitrate',
    'video_enhancement',
    'video_codec',
    'stream_bitrate_preset',
];

/** Custom's values in @p settings, to remember (CUSTOM_MEMORY_KEYS). */
function rememberCustom(settings) {
    const kept = {};
    for (const k of CUSTOM_MEMORY_KEYS) if (settings[k] !== undefined) kept[k] = settings[k];
    return kept;
}

/**
 * What these settings remember of Custom, its keys only, or null when they
 * remember nothing usable. A preset's own rule is never Custom's: one found
 * there is dropped with the rung that came with it.
 * @param {object} settings
 * @returns {object|null}
 */
export function customMemoryOf(settings) {
    const m = settings && settings.stream_custom;
    if (!m || typeof m !== 'object' || Array.isArray(m)) return null;
    const kept = rememberCustom(m);
    if (RULE_MODES.includes(kept.stream_resolution)) {
        delete kept.stream_resolution;
        delete kept.stream_height;
    }
    return Object.keys(kept).length ? kept : null;
}

/**
 * The settings once @p preset is chosen: a preset puts its values over the
 * ones it holds, Custom's remembered first when they were Custom's; Custom
 * brings back the values it remembers (03/12/2026), and with nothing
 * remembered keeps the values of the moment (toCustom).
 *
 * Returns a new object; @p settings is not touched.
 * @param {object} settings
 * @param {string} preset
 * @param {object} [here] this screen and network, for Custom (toCustom)
 */
export function choosePreset(settings, preset, here) {
    if (preset === PRESET_CUSTOM) {
        const kept = customMemoryOf(settings);
        if (!kept) return toCustom(settings, here);
        const s = { ...settings, ...kept, stream_preset: PRESET_CUSTOM };
        // A memory without its resolution: the rule of the moment as a rung.
        return RULE_MODES.includes(readResolutionChoice(s).mode) ? toCustom(s, here) : s;
    }
    const s = { ...(settings || {}) };
    if (!isPreset(preset)) return s;
    if (currentPreset(s) === PRESET_CUSTOM) s.stream_custom = rememberCustom(s);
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
