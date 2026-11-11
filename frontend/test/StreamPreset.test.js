/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The presets of Settings (Bruno, 11/11/2026): the values each gives the four
 * settings it holds, which preset a set of settings is, the settings of
 * before presets given their place once, and Custom kept aside while a
 * preset is tried.
 */
import { describe, it, expect, vi } from 'vitest';
import {
    DEFAULT_PRESET,
    PRESETS,
    PRESET_CUSTOM,
    PRESET_KEYS,
    choosePreset,
    migratePreset,
    migrateStoredPreset,
    presetOf,
    presetValues,
} from '../js/util/StreamPreset.js';

describe('presetValues', () => {
    it('gives each preset its rule, Auto frame rate and bitrate, and its Enhancer', () => {
        expect(presetValues('performance')).toEqual({
            stream_resolution: 'auto-perf',
            stream_fps: 0,
            stream_bitrate_auto: true,
            video_enhancement: 'off',
        });
        expect(presetValues('balanced')).toMatchObject({
            stream_resolution: 'auto-balanced',
            video_enhancement: 'on',
        });
        expect(presetValues('quality')).toMatchObject({
            stream_resolution: 'auto',
            video_enhancement: 'on',
        });
        expect(presetValues(PRESET_CUSTOM)).toBeNull();
        expect(DEFAULT_PRESET).toBe('balanced');
        expect(PRESETS).toEqual(['performance', 'balanced', 'quality']);
    });

    it('hands out copies', () => {
        presetValues('balanced').video_enhancement = 'off';
        expect(presetValues('balanced').video_enhancement).toBe('on');
    });
});

describe('presetOf', () => {
    it('names the preset whose values the settings hold', () => {
        for (const p of PRESETS) expect(presetOf(presetValues(p))).toBe(p);
    });

    it('is Custom as soon as one held setting differs', () => {
        const balanced = presetValues('balanced');
        expect(presetOf({ ...balanced, stream_fps: 60 })).toBe(PRESET_CUSTOM);
        expect(presetOf({ ...balanced, stream_bitrate_auto: false })).toBe(PRESET_CUSTOM);
        expect(presetOf({ ...balanced, video_enhancement: 'off' })).toBe(PRESET_CUSTOM);
        expect(presetOf({ ...balanced, stream_resolution: 'fixed' })).toBe(PRESET_CUSTOM);
    });

    it('does not care about the settings a preset does not hold', () => {
        expect(
            presetOf({
                ...presetValues('quality'),
                video_codec: 'av1',
                hdr_enabled: true,
                tearing_enabled: false,
                mute_host_audio: false,
            }),
        ).toBe('quality');
        expect(PRESET_KEYS).toHaveLength(4);
    });

    it('reads the settings as a launch does', () => {
        // Missing frame rate and bitrate flag are Auto; an unknown mode is Auto.
        expect(presetOf({ stream_resolution: 'nonsense', video_enhancement: 'on' })).toBe(
            'quality',
        );
    });
});

describe('migratePreset', () => {
    it('gives the untouched defaults of before presets the default preset', () => {
        const old = {
            stream_resolution: 'auto',
            stream_fps: 0,
            stream_bitrate_auto: true,
            stream_bitrate: 20000,
            video_enhancement: 'off',
            video_codec: 'auto',
        };
        expect(migratePreset(old)).toEqual({
            ...old,
            stream_resolution: 'auto-balanced',
            video_enhancement: 'on',
            stream_preset: 'balanced',
        });
        // Nothing stored at all is the same.
        expect(migratePreset({})).toMatchObject({ stream_preset: 'balanced' });
    });

    it('names Auto with the Enhancer Quality, and leaves anything chosen as it was', () => {
        expect(
            migratePreset({ stream_resolution: 'auto', video_enhancement: 'on' }).stream_preset,
        ).toBe('quality');
        const tuned = {
            stream_resolution: 'fixed',
            stream_height: 1440,
            stream_fps: 120,
            video_enhancement: 'off',
        };
        expect(migratePreset(tuned)).toEqual({ ...tuned, stream_preset: PRESET_CUSTOM });
    });

    it('puts a stored preset’s values over the stored ones', () => {
        // A first visit takes the server's preset, whose settings.json may say
        // no more than its name.
        expect(
            migratePreset({ stream_preset: 'performance', video_enhancement: 'on' }),
        ).toMatchObject({ stream_resolution: 'auto-perf', video_enhancement: 'off' });
    });

    it('keeps Custom’s values exactly, and does not touch its input', () => {
        const custom = { stream_preset: PRESET_CUSTOM, stream_resolution: 'auto' };
        const out = migratePreset(custom);
        expect(out).toEqual(custom);
        expect(out).not.toBe(custom);
    });
});

describe('choosePreset', () => {
    const custom = {
        stream_resolution: 'fixed',
        stream_height: 1440,
        stream_fps: 120,
        stream_bitrate_auto: false,
        stream_bitrate: 50000,
        video_enhancement: 'off',
        video_codec: 'hevc',
    };

    it('puts the preset’s values in, Custom’s aside', () => {
        const s = choosePreset(custom, 'performance');
        expect(s).toMatchObject({ ...presetValues('performance'), stream_preset: 'performance' });
        // What the preset does not hold stays.
        expect(s.video_codec).toBe('hevc');
        expect(s.stream_custom_backup).toMatchObject({
            stream_resolution: 'fixed',
            stream_height: 1440,
            stream_fps: 120,
            stream_bitrate: 50000,
        });
    });

    it('gives Custom back its values, after any number of presets tried', () => {
        let s = choosePreset(custom, 'performance');
        s = choosePreset(s, 'quality');
        s = choosePreset(s, 'balanced');
        // Moving between presets keeps the Custom of before, not a preset.
        expect(s.stream_custom_backup.stream_resolution).toBe('fixed');
        s = choosePreset(s, PRESET_CUSTOM);
        expect(s).toMatchObject({ ...custom, stream_preset: PRESET_CUSTOM });
    });

    it('leaves the settings as they are for Custom with nothing kept aside', () => {
        const s = choosePreset(presetValues('balanced'), PRESET_CUSTOM);
        expect(s).toMatchObject(presetValues('balanced'));
        // Values that are a preset's are that preset.
        expect(s.stream_preset).toBe('balanced');
    });

    it('ignores a name it does not know', () => {
        expect(choosePreset(custom, 'ultra')).toEqual(custom);
    });
});

describe('migrateStoredPreset', () => {
    const storage = (value) => {
        const data = { 'mw-streaming-settings': value };
        return {
            getItem: (k) => (k in data ? data[k] : null),
            setItem: vi.fn((k, v) => {
                data[k] = v;
            }),
            data,
        };
    };

    it('writes the settings of before presets back, once', () => {
        const s = storage(JSON.stringify({ stream_resolution: 'auto', video_enhancement: 'off' }));
        migrateStoredPreset(s);
        expect(JSON.parse(s.data['mw-streaming-settings'])).toMatchObject({
            stream_preset: 'balanced',
            stream_resolution: 'auto-balanced',
        });
        migrateStoredPreset(s);
        expect(s.setItem).toHaveBeenCalledTimes(1);
    });

    it('leaves nothing stored, and unreadable settings, alone', () => {
        const none = storage(undefined);
        delete none.data['mw-streaming-settings'];
        migrateStoredPreset(none);
        const junk = storage('{not json');
        migrateStoredPreset(junk);
        expect(none.setItem).not.toHaveBeenCalled();
        expect(junk.setItem).not.toHaveBeenCalled();
    });
});
