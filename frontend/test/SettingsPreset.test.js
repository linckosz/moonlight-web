/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The presets on the Settings page (Bruno, 11/11/2026): four buttons at the
 * top of the Video section, a preset's values over the four settings it holds,
 * Custom as soon as one of them is changed by hand (the values of the moment
 * kept, a rule of its own turned into the closest rung), the rule kept through
 * a save of anything else, Power Saving and "Reset to defaults"; Custom's
 * values brought back when it is pressed again, and the note under each
 * setting a preset holds (03/12/2026).
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: {
        getAuthStatus: vi.fn(async () => ({ has_session: false })),
        getStreamingSettings: vi.fn(async () => ({})),
        saveStreamingSettings: vi.fn(async () => ({})),
        getMetricsReporting: vi.fn(),
        setMetricsReporting: vi.fn(async () => ({ enabled: true })),
    },
}));
vi.mock('../js/ui/Toast.js', () => ({
    Toast: { success: vi.fn(), error: vi.fn(), warning: vi.fn(), info: vi.fn() },
}));
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key, params) => 'text:' + key + (params ? ':' + JSON.stringify(params) : ''),
    getLanguage: () => 'en',
    setLanguage: vi.fn(),
    AVAILABLE_LANGUAGES: [{ code: 'en', label: 'English' }],
}));

import { SettingsView } from '../js/ui/SettingsView.js';
import { bitratePresetOf } from '../js/util/StreamPreset.js';

const STORAGE_KEY = 'mw-streaming-settings';
const wait = (ms) => new Promise((r) => setTimeout(r, ms));

describe('SettingsView presets', () => {
    let view;

    const stored = () => JSON.parse(localStorage.getItem(STORAGE_KEY));
    const $ = (sel) => view.container.querySelector(sel);
    const pressed = () =>
        [...view.container.querySelectorAll('.settings-preset-btn')]
            .filter((b) => b.getAttribute('aria-pressed') === 'true')
            .map((b) => b.dataset.preset);
    const open = (data) => {
        view._applySettings(data);
        view.render();
        view.bindEvents();
    };
    const change = (el, value) => {
        if (typeof value === 'boolean') el.checked = value;
        else el.value = value;
        el.dispatchEvent(new Event('change'));
    };

    // _autoSave debounces 300 ms, from after a preset's button has saved and
    // drawn the page again: on a slow machine (the CI's coverage run) its
    // timer starts well after the click, so the wait goes on until the view
    // has no save pending.
    const settle = async () => {
        await wait(350);
        while (view._saveTimer) await wait(20);
    };

    // A save still pending would land in the next test's storage.
    afterEach(() => {
        clearTimeout(view._saveTimer);
        view._saveTimer = null;
    });

    beforeEach(() => {
        localStorage.clear();
        document.body.innerHTML = '<div id="settings"></div>';
        vi.clearAllMocks();
        view = new SettingsView(document.getElementById('settings'), () => {});
    });

    it('shows four buttons, the stored preset pressed, its values in the fields', () => {
        open({ stream_preset: 'balanced' });
        const buttons = [...view.container.querySelectorAll('.settings-preset-btn')];
        expect(buttons.map((b) => b.dataset.preset)).toEqual([
            'performance',
            'balanced',
            'quality',
            'custom',
        ]);
        expect(pressed()).toEqual(['balanced']);
        // Balanced's rule has no entry of its own: the list reads Auto, a hidden
        // option holding the rule; its line stays the setting's own, the note
        // under it says the preset and the size it gives here.
        expect($('#settings-stream-height').value).toBe('auto-balanced');
        expect($('#settings-stream-height').selectedOptions[0].hidden).toBe(true);
        const visible = [...$('#settings-stream-height').options].filter((o) => !o.hidden);
        expect(visible.map((o) => o.value)).toEqual([
            'auto',
            'device',
            'custom',
            '2160',
            '1440',
            '1080',
            '720',
        ]);
        expect($('#settings-resolution-desc').textContent).toBe('text:settings.resolutionDesc');
        const note = $('[data-preset-note="resolution"]');
        expect(note.hidden).toBe(false);
        expect(note.textContent).toContain('settings.presetNoteValue');
        expect(note.textContent).toContain('settings.presetBalanced');
        expect(note.textContent).toContain('settings.presetNoteMax');
        expect($('#settings-video-enhancement').checked).toBe(true);
        expect($('#settings-preset-desc').textContent).toContain('settings.presetBalancedDesc');
    });

    it('gives settings from before presets theirs: the old defaults are Balanced', () => {
        open({ stream_resolution: 'auto', stream_fps: 0, video_enhancement: 'off' });
        expect(pressed()).toEqual(['balanced']);
        expect(view._streamResolution).toBe('auto-balanced');
        expect(view._videoEnhancement).toBe('on');
        // A Quality already stored stays Quality.
        view = new SettingsView(document.getElementById('settings'), () => {});
        open({ stream_preset: 'quality' });
        expect(pressed()).toEqual(['quality']);
        // Anything chosen stays as it was, and is Custom.
        view = new SettingsView(document.getElementById('settings'), () => {});
        open({ stream_resolution: 'fixed', stream_height: 1440, video_enhancement: 'off' });
        expect(pressed()).toEqual(['custom']);
        expect(view._streamHeight).toBe(1440);
    });

    it('puts a preset’s values in when its button is pressed', async () => {
        open({ stream_preset: 'balanced' });
        $('.settings-preset-btn[data-preset="performance"]').click();
        await settle();
        expect(pressed()).toEqual(['performance']);
        expect(stored()).toMatchObject({
            stream_preset: 'performance',
            stream_resolution: 'auto-perf',
            stream_fps: 0,
            stream_bitrate_auto: true,
            video_enhancement: 'off',
        });
        $('.settings-preset-btn[data-preset="quality"]').click();
        await settle();
        expect(stored()).toMatchObject({
            stream_preset: 'quality',
            stream_resolution: 'auto',
            video_enhancement: 'on',
        });
    });

    it('says what Performance gives on the network this page is on', () => {
        view._viewerPath = 'lan';
        open({ stream_preset: 'performance' });
        expect($('#settings-preset-desc').textContent).toContain('presetPerformanceDescLan');
        view._viewerPath = 'internet';
        view.render();
        expect($('#settings-preset-desc').textContent).toContain('presetPerformanceDescInternet');
    });

    it('is Custom as soon as the frame rate changes, the rule turned into its rung', async () => {
        open({ stream_preset: 'balanced' });
        change($('#settings-stream-fps'), '60');
        await settle();
        expect(pressed()).toEqual(['custom']);
        // No screen in this test: Balanced's 1080 lines, the 1080p rung.
        expect($('#settings-stream-height').value).toBe('1080');
        expect(stored()).toMatchObject({
            stream_preset: 'custom',
            stream_resolution: 'fixed',
            stream_height: 1080,
            stream_fps: 60,
            video_enhancement: 'on',
        });
    });

    it('keeps, in Custom, the share of the Auto bitrate of the preset it left', async () => {
        open({ stream_preset: 'quality' });
        const quality = view._estimateBitrate();
        change($('#settings-stream-fps'), '60');
        await settle();
        expect(pressed()).toEqual(['custom']);
        expect(stored()).toMatchObject({
            stream_preset: 'custom',
            stream_bitrate_preset: 'quality',
        });
        // Quality's third more stays (Bruno's PB2): the rule as it is gives less.
        const kept = view._estimateBitrate();
        expect(kept).toBe(quality);
        view._bitratePresetLeft = '';
        expect(view._estimateBitrate()).toBeLessThan(kept);
        // Read back as it was saved.
        view = new SettingsView(document.getElementById('settings'), () => {});
        open({ stream_preset: 'custom', stream_bitrate_preset: 'performance' });
        expect(bitratePresetOf(view._heldSettings())).toBe('performance');
    });

    it('streams the Auto bitrate as it is under Power Saving, the share kept for after', async () => {
        open({ stream_preset: 'quality' });
        await view._togglePowerSave(true);
        expect(view._bitratePresetLeft).toBe('quality');
        // Power Saving spares the data: not Quality's third more (720p over
        // the Internet: 6 Mbps, where Quality's share would make it 7).
        const saving = view._estimateBitrate();
        expect(saving).toBe(6);
        view._bitratePresetLeft = '';
        expect(view._estimateBitrate()).toBe(saving);
        view._bitratePresetLeft = 'quality';
        // A rate of the user's own meanwhile: Custom after, at Quality's share.
        change($('#settings-stream-fps'), '30');
        await settle();
        await view._togglePowerSave(false);
        expect(view._preset).toBe('custom');
        expect(bitratePresetOf(view._heldSettings())).toBe('quality');
    });

    it('is Custom with the resolution picked, the rest of the preset kept', async () => {
        open({ stream_preset: 'balanced' });
        change($('#settings-stream-height'), '1440');
        await settle();
        expect(pressed()).toEqual(['custom']);
        expect(stored()).toMatchObject({
            stream_preset: 'custom',
            stream_resolution: 'fixed',
            stream_height: 1440,
            video_enhancement: 'on',
            stream_fps: 0,
        });
    });

    it('is Custom when the Enhancer is switched, Auto kept for Quality', async () => {
        open({ stream_preset: 'quality' });
        change($('#settings-video-enhancement'), false);
        await settle();
        expect(pressed()).toEqual(['custom']);
        expect(stored()).toMatchObject({
            stream_preset: 'custom',
            stream_resolution: 'auto',
            video_enhancement: 'off',
        });
    });

    it('is Custom when the codec is picked, the preset’s Auto left (03/12/2026)', async () => {
        open({ stream_preset: 'performance' });
        expect($('#settings-video-codec').value).toBe('auto');
        change($('#settings-video-codec'), 'h264');
        await settle();
        expect(pressed()).toEqual(['custom']);
        expect(stored()).toMatchObject({ stream_preset: 'custom', video_codec: 'h264' });
    });

    it('keeps the preset through a save of a setting it does not hold', async () => {
        open({ stream_preset: 'balanced' });
        change($('#settings-mute-host'), false);
        await settle();
        expect(pressed()).toEqual(['balanced']);
        expect(stored()).toMatchObject({
            stream_preset: 'balanced',
            stream_resolution: 'auto-balanced',
            mute_host_audio: false,
        });
    });

    it('keeps the values of the moment when Custom is pressed', async () => {
        open({ stream_preset: 'performance' });
        $('.settings-preset-btn[data-preset="custom"]').click();
        await settle();
        expect(pressed()).toEqual(['custom']);
        expect(stored()).toMatchObject({
            stream_preset: 'custom',
            stream_resolution: 'fixed',
            // Over the Internet (nothing said here): 768 lines, the 720p rung.
            stream_height: 720,
            video_enhancement: 'off',
        });
    });

    it('locks the buttons under Power Saving and gives the preset back after', async () => {
        open({ stream_preset: 'balanced' });
        await view._togglePowerSave(true);
        expect(view._preset).toBe('custom');
        expect($('.settings-preset-btn').disabled).toBe(true);
        await view._togglePowerSave(false);
        expect(view._preset).toBe('balanced');
        expect(view._streamResolution).toBe('auto-balanced');
    });

    it('goes back to Balanced with "Reset to defaults", remembering no Custom', async () => {
        open({
            stream_preset: 'custom',
            stream_fps: 120,
            stream_resolution: 'fixed',
            stream_height: 720,
            stream_custom: { stream_fps: 30 },
        });
        await view._resetDefaults();
        expect(view._preset).toBe('balanced');
        expect(stored()).toMatchObject({
            stream_preset: 'balanced',
            stream_resolution: 'auto-balanced',
            stream_fps: 0,
            video_enhancement: 'on',
        });
        expect(stored().stream_custom).toBeUndefined();
    });

    describe('Custom pressed again (03/12/2026)', () => {
        const mine = {
            stream_preset: 'custom',
            stream_resolution: 'fixed',
            stream_height: 1440,
            stream_fps: 120,
            stream_bitrate_auto: false,
            stream_bitrate: 45000,
            video_enhancement: 'off',
        };
        const press = async (p) => {
            $(`.settings-preset-btn[data-preset="${p}"]`).click();
            await settle();
        };

        it('brings the resolution back', async () => {
            open(mine);
            await press('balanced');
            expect($('#settings-stream-height').value).toBe('auto-balanced');
            await press('custom');
            expect($('#settings-stream-height').value).toBe('1440');
            expect(stored()).toMatchObject({ stream_resolution: 'fixed', stream_height: 1440 });
        });

        it('brings a free size back', async () => {
            open({
                ...mine,
                stream_resolution: 'custom',
                stream_custom_width: 1600,
                stream_custom_height: 1000,
            });
            await press('performance');
            await press('custom');
            expect($('#settings-stream-height').value).toBe('custom');
            expect($('#settings-custom-width').value).toBe('1600');
            expect($('#settings-custom-height').value).toBe('1000');
        });

        it('brings the frame rate back', async () => {
            open(mine);
            await press('performance');
            expect($('#settings-stream-fps').value).toBe('0');
            await press('custom');
            expect($('#settings-stream-fps').value).toBe('120');
            expect(stored().stream_fps).toBe(120);
        });

        it('brings the bitrate set by hand back', async () => {
            open(mine);
            await press('quality');
            await press('custom');
            expect(view._bitrateAuto).toBe(false);
            expect($('#settings-stream-bitrate').value).toBe('45');
            expect(stored()).toMatchObject({ stream_bitrate_auto: false, stream_bitrate: 45000 });
        });

        it('brings the enhancement back', async () => {
            open(mine);
            await press('quality');
            expect($('#settings-video-enhancement').checked).toBe(true);
            await press('custom');
            expect($('#settings-video-enhancement').checked).toBe(false);
            expect(stored().video_enhancement).toBe('off');
        });

        it('brings the codec back', async () => {
            open({ ...mine, video_codec: 'av1' });
            await press('performance');
            expect(view._videoCodec).toBe('auto');
            await press('custom');
            expect(view._videoCodec).toBe('av1');
            expect(stored().video_codec).toBe('av1');
        });

        it('remembers through a reload, under the preset chosen meanwhile', async () => {
            open(mine);
            await press('balanced');
            expect(stored().stream_custom).toMatchObject({ stream_fps: 120, stream_height: 1440 });
            view = new SettingsView(document.getElementById('settings'), () => {});
            open(stored());
            expect(pressed()).toEqual(['balanced']);
            await press('custom');
            expect(stored()).toMatchObject({
                stream_preset: 'custom',
                stream_fps: 120,
                stream_height: 1440,
                stream_bitrate_auto: false,
            });
        });
    });

    describe('the note under each setting a preset holds (03/12/2026)', () => {
        const notes = () =>
            Object.fromEntries(
                [...view.container.querySelectorAll('[data-preset-note]')].map((el) => [
                    el.dataset.presetNote,
                    el.hidden ? '' : el.textContent,
                ]),
            );

        it('sits under resolution, frame rate, bitrate, enhancement and codec', () => {
            open({ stream_preset: 'quality' });
            const n = notes();
            expect(Object.keys(n).sort()).toEqual([
                'bitrate',
                'codec',
                'enhancement',
                'fps',
                'resolution',
            ]);
            // The bitrate, the enhancement and the codec show their value: the
            // preset alone.
            expect(n.bitrate).toBe(
                'text:settings.presetNote:' +
                    JSON.stringify({ name: 'text:settings.presetQuality' }),
            );
            expect(n.enhancement).toBe(n.bitrate);
            expect(n.codec).toBe(n.bitrate);
            // The resolution says the most it streams here.
            expect(n.resolution).toContain('settings.presetNoteMax');
            for (const el of view.container.querySelectorAll('[data-preset-note]'))
                expect(el.classList.contains('setting-desc--preset')).toBe(true);
        });

        // A test of the presets (04/12/2026): "2216×1440 max" under Quality and
        // "2048×1152" under Balanced on a Mac read as Quality the smaller one,
        // and on a phone Quality's 4096×1440 box read as a size. The note and
        // Balanced's line say the lines a 16:9 host streams.
        it('says the lines each preset streams here, Quality the most', () => {
            const screenWas = Object.getOwnPropertyDescriptor(window, 'screen');
            const dprWas = window.devicePixelRatio;
            // A 13-inch MacBook Air: 1280×832 points at 2x.
            Object.defineProperty(window, 'screen', {
                value: { width: 1280, height: 832 },
                configurable: true,
            });
            window.devicePixelRatio = 2;
            try {
                const linesOf = (preset) => {
                    view = new SettingsView(document.getElementById('settings'), () => {});
                    open({ stream_preset: preset });
                    const m = /(\d+)p/.exec(notes().resolution);
                    expect(notes().resolution).not.toContain('×');
                    return m ? Number(m[1]) : 0;
                };
                expect(linesOf('quality')).toBe(1440);
                expect(linesOf('balanced')).toBe(1152);
                expect($('#settings-preset-desc').textContent).toContain('1152p');
                expect($('#settings-preset-desc').textContent).not.toContain('×');
                expect(linesOf('performance')).toBeLessThanOrEqual(1080);
            } finally {
                if (screenWas) Object.defineProperty(window, 'screen', screenWas);
                else delete window.screen;
                window.devicePixelRatio = dprWas;
            }
        });

        it('leaves the setting’s own line in place', () => {
            open({ stream_preset: 'performance' });
            expect($('#settings-resolution-desc').textContent).toBe('text:settings.resolutionDesc');
            expect(notes().resolution).toContain('settings.presetPerformance');
        });

        it('gives Quality the same line, not a size of this screen', () => {
            open({ stream_preset: 'quality' });
            expect($('#settings-stream-height').value).toBe('auto');
            expect($('#settings-resolution-desc').textContent).toBe('text:settings.resolutionDesc');
            expect($('#settings-resolution-desc').textContent).not.toContain('×');
        });

        it('is gone under Custom, and as soon as a setting is changed by hand', async () => {
            open({ stream_preset: 'custom', stream_resolution: 'fixed', stream_height: 720 });
            expect(Object.values(notes()).every((v) => v === '')).toBe(true);
            view = new SettingsView(document.getElementById('settings'), () => {});
            open({ stream_preset: 'balanced' });
            expect(notes().fps).not.toBe('');
            change($('#settings-stream-fps'), '60');
            await settle();
            expect(Object.values(notes()).every((v) => v === '')).toBe(true);
        });
    });
});
