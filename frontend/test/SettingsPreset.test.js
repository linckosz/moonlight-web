/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The presets on the Settings page (Bruno, 11/11/2026): four buttons at the
 * top of the Video section, a preset's values over the four settings it holds,
 * Custom as soon as one of them is changed by hand (the values of the moment
 * kept, a rule of its own turned into the closest rung), the rule kept through
 * a save of anything else, Power Saving and "Reset to defaults".
 */
import { describe, it, expect, beforeEach, vi } from 'vitest';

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
const settle = () => new Promise((r) => setTimeout(r, 350)); // _autoSave debounces 300 ms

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
        // option holding the rule, and its line says the size it gives here.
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
        expect($('#settings-resolution-desc').textContent).toContain(
            'settings.resolutionBalancedDesc',
        );
        expect($('#settings-video-enhancement').checked).toBe(true);
        expect($('#settings-preset-desc').textContent).toContain('settings.presetBalancedDesc');
    });

    it('gives settings from before presets theirs: the old defaults are Quality', () => {
        open({ stream_resolution: 'auto', stream_fps: 0, video_enhancement: 'off' });
        expect(pressed()).toEqual(['quality']);
        expect(view._streamResolution).toBe('auto');
        expect(view._videoEnhancement).toBe('on');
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

    it('goes back to Quality with "Reset to defaults"', async () => {
        open({
            stream_preset: 'custom',
            stream_fps: 120,
            stream_resolution: 'fixed',
            stream_height: 720,
        });
        await view._resetDefaults();
        expect(view._preset).toBe('quality');
        expect(stored()).toMatchObject({
            stream_preset: 'quality',
            stream_resolution: 'auto',
            stream_fps: 0,
            video_enhancement: 'on',
        });
    });
});
