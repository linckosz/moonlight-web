/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The presets of Settings (Bruno, 11/11/2026): the values each gives the four
 * settings it holds, which preset a set of settings is, the settings of
 * before presets given their place once, and Custom: the values of the
 * moment (D6), a preset's own rule of resolution turned into the closest
 * rung (D5).
 */
import { describe, it, expect, vi } from 'vitest';
import {
    CUSTOM_KEEPS_PRESET_BITRATE,
    DEFAULT_PRESET,
    PRESETS,
    PRESET_CUSTOM,
    PRESET_KEYS,
    bitratePresetOf,
    choosePreset,
    currentPreset,
    migratePreset,
    migrateStoredPreset,
    nearestRung,
    presetOf,
    presetValues,
    toCustom,
} from '../js/util/StreamPreset.js';

const s1440 = { width: 2560, height: 1440 };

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
        expect(DEFAULT_PRESET).toBe('quality');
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
        // Quality (Bruno, 11/11): Auto as it was, the enhancement on.
        expect(migratePreset(old)).toEqual({
            ...old,
            video_enhancement: 'on',
            stream_preset: 'quality',
        });
        // Nothing stored at all is the same.
        expect(migratePreset({})).toMatchObject({ stream_preset: 'quality' });
        // Another default can be asked for.
        expect(migratePreset(old, 'balanced')).toMatchObject({
            stream_resolution: 'auto-balanced',
            stream_preset: 'balanced',
        });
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

    it('puts the preset’s values in, and keeps nothing aside', () => {
        const s = choosePreset(custom, 'performance');
        expect(s).toMatchObject({ ...presetValues('performance'), stream_preset: 'performance' });
        // What the preset does not hold stays.
        expect(s.video_codec).toBe('hevc');
        expect(s.stream_custom_backup).toBeUndefined();
    });

    it('makes Custom of the values of the moment', () => {
        // Quality's Auto is an entry of the list: it stays.
        const q = choosePreset(presetValues('quality'), PRESET_CUSTOM, { screen: s1440 });
        expect(q).toMatchObject({ ...presetValues('quality'), stream_preset: PRESET_CUSTOM });
        // The rules of their own become the rung closest to what they stream here.
        const b = choosePreset(presetValues('balanced'), PRESET_CUSTOM, {
            screen: s1440,
            lan: true,
        });
        expect(b).toMatchObject({
            stream_resolution: 'fixed',
            stream_height: 1080,
            video_enhancement: 'on',
            stream_fps: 0,
            stream_bitrate_auto: true,
            stream_preset: PRESET_CUSTOM,
        });
    });

    it('ignores a name it does not know', () => {
        expect(choosePreset(custom, 'ultra')).toEqual(custom);
    });
});

describe('toCustom', () => {
    it('turns Performance into its rung for this network', () => {
        const perf = presetValues('performance');
        expect(toCustom(perf, { screen: s1440, lan: true })).toMatchObject({
            stream_resolution: 'fixed',
            stream_height: 1080,
            video_enhancement: 'off',
        });
        // 768 lines over the Internet: 720p.
        expect(toCustom(perf, { screen: s1440, lan: false }).stream_height).toBe(720);
        // No screen to read: the preset's height alone.
        expect(toCustom(perf, { screen: null, lan: false }).stream_height).toBe(720);
    });

    it('turns Balanced on a 4K screen into 1440p, the rung its 1440 lines are', () => {
        expect(
            toCustom(presetValues('balanced'), { screen: { width: 3840, height: 2160 } })
                .stream_height,
        ).toBe(1440);
    });

    it('leaves a size the viewer named as it is', () => {
        const named = {
            stream_resolution: 'custom',
            stream_custom_width: 1600,
            stream_custom_height: 900,
        };
        expect(toCustom(named, {})).toEqual({ ...named, stream_preset: PRESET_CUSTOM });
    });
});

describe('the preset whose share of the Auto bitrate the settings stream at', () => {
    it("is a preset's own", () => {
        for (const p of PRESETS)
            expect(bitratePresetOf({ ...presetValues(p), stream_preset: p })).toBe(p);
    });

    it("keeps, in Custom, the share of the preset it was left from (Bruno's PB2)", () => {
        expect(CUSTOM_KEEPS_PRESET_BITRATE).toBe(true);
        const left = toCustom(
            { ...presetValues('quality'), stream_preset: 'quality', stream_fps: 120 },
            { screen: s1440 },
        );
        expect(left).toMatchObject({
            stream_preset: PRESET_CUSTOM,
            stream_bitrate_preset: 'quality',
        });
        expect(bitratePresetOf(left)).toBe('quality');
        // Custom left for Custom keeps it; a preset chosen names its own.
        expect(toCustom(left, {}).stream_bitrate_preset).toBe('quality');
        expect(choosePreset(left, 'performance').stream_bitrate_preset).toBe('performance');
    });

    it('is the rule as it is for Custom left from none, or kept from none', () => {
        expect(bitratePresetOf({ stream_preset: PRESET_CUSTOM })).toBe('');
        expect(
            bitratePresetOf({ stream_preset: PRESET_CUSTOM, stream_bitrate_preset: 'custom' }),
        ).toBe('');
        expect(
            bitratePresetOf(
                { stream_preset: PRESET_CUSTOM, stream_bitrate_preset: 'quality' },
                false,
            ),
        ).toBe('');
    });

    it('is the rule as it is under Power Saving, whatever preset it was turned on from', () => {
        expect(
            bitratePresetOf({
                stream_preset: PRESET_CUSTOM,
                stream_bitrate_preset: 'quality',
                power_save: true,
            }),
        ).toBe('');
        expect(
            bitratePresetOf({
                ...presetValues('performance'),
                stream_preset: 'performance',
                power_save: true,
            }),
        ).toBe('');
    });
});

describe('currentPreset and nearestRung', () => {
    it('reads the preset named, or the one the values are', () => {
        expect(currentPreset({ stream_preset: 'performance' })).toBe('performance');
        expect(currentPreset({ ...presetValues('quality'), stream_preset: PRESET_CUSTOM })).toBe(
            PRESET_CUSTOM,
        );
        expect(currentPreset(presetValues('balanced'))).toBe('balanced');
        expect(currentPreset({ stream_resolution: 'fixed', stream_height: 720 })).toBe(
            PRESET_CUSTOM,
        );
    });

    it('takes the closest rung, the smaller on a tie', () => {
        expect(nearestRung(1152)).toBe(1080);
        expect(nearestRung(768)).toBe(720);
        expect(nearestRung(1260)).toBe(1080);
        expect(nearestRung(1728)).toBe(1440);
        expect(nearestRung(2000)).toBe(2160);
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
            stream_preset: 'quality',
            stream_resolution: 'auto',
            video_enhancement: 'on',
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
