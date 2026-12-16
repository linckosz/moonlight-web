/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * « Hide the header » (v0.5.1): off by default, just above « Hide the controls
 * handle ». Ticked, the header slides up out of fullscreen and the picture
 * fills the page (winBar.test.js). Kept by this browser alone: never written
 * to the host's defaults.
 */
import { describe, it, expect, beforeEach, vi } from 'vitest';

vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: {
        getAuthStatus: vi.fn(async () => ({ has_session: false })),
        getStreamingSettings: vi.fn(async () => ({})),
        saveStreamingSettings: vi.fn(async () => ({})),
        getHosts: vi.fn(async () => ({ hosts: [] })),
        getMetricsReporting: vi.fn(),
        setMetricsReporting: vi.fn(async () => ({ enabled: true })),
    },
}));
vi.mock('../js/ui/Toast.js', () => ({
    Toast: { success: vi.fn(), error: vi.fn(), warning: vi.fn(), info: vi.fn() },
}));
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key) => 'text:' + key,
    getLanguage: () => 'en',
    setLanguage: vi.fn(),
    AVAILABLE_LANGUAGES: [{ code: 'en', label: 'English' }],
}));

import { SettingsView } from '../js/ui/SettingsView.js';
import { BackendClient } from '../js/api/BackendClient.js';

describe('SettingsView: hide the header', () => {
    let view;
    const box = () => view.container.querySelector('#settings-hide-header');
    const stored = () => JSON.parse(localStorage.getItem('mw-streaming-settings') || '{}');
    const mount = () => {
        view.render();
        view.bindEvents();
    };

    beforeEach(() => {
        localStorage.clear();
        document.body.innerHTML = '<div id="settings"></div>';
        vi.clearAllMocks();
        view = new SettingsView(document.getElementById('settings'), () => {});
        view._codecSupport = { h264: true, hevc: true, av1: true };
    });

    it('is offered unticked, just above the handle', () => {
        mount();
        expect(box().checked).toBe(false);
        const field = box().closest('.settings-field');
        expect(field.textContent).toContain('text:settings.hideHeader');
        expect(field.textContent).toContain('text:settings.hideHeaderDesc');
        const handle = view.container.querySelector('#settings-hide-fs-handle');
        const fields = Array.from(view.container.querySelectorAll('.settings-field'));
        expect(fields.indexOf(handle.closest('.settings-field'))).toBe(fields.indexOf(field) + 1);
    });

    it('ticked, is kept by this browser', async () => {
        mount();
        box().checked = true;
        box().dispatchEvent(new Event('change'));
        await vi.waitFor(() => expect(stored().hide_header).toBe(true));
        expect(view._hideHeader).toBe(true);
    });

    it('comes back ticked from what this browser kept, and off when nothing was', () => {
        view._applySettings({});
        expect(view._hideHeader).toBe(false);
        view._applySettings({ hide_header: true });
        mount();
        expect(box().checked).toBe(true);
    });

    it('never becomes the default of every other browser', async () => {
        // jsdom runs on localhost, and the host says this browser administers
        // it: the server's defaults are written too, without this one.
        BackendClient.getAuthStatus.mockResolvedValueOnce({ is_localhost: true });
        view._hideHeader = true;
        await view._saveToStorage();
        expect(stored().hide_header).toBe(true);
        expect(BackendClient.saveStreamingSettings).toHaveBeenCalledTimes(1);
        const sent = BackendClient.saveStreamingSettings.mock.calls[0][0];
        expect('hide_header' in sent).toBe(false);
        expect('hide_fs_handle' in sent).toBe(true);
    });
});
