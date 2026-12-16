/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Settings → Touch input offers Native touch in debug mode only (issue #70).
 * Outside it, the list has two choices, a saved Native touch shows as Touch
 * Screen Mode and stays saved until another choice is made.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: {
        getAuthStatus: vi.fn(async () => ({ has_session: false })),
        getStreamingSettings: vi.fn(async () => ({})),
        saveStreamingSettings: vi.fn(async () => ({})),
        getHosts: vi.fn(async () => ({ hosts: [] })),
        getMetricsReporting: vi.fn(),
        setMetricsReporting: vi.fn(async () => ({ enabled: true })),
        getFeedbackStatus: vi.fn(),
        sendFeedback: vi.fn(),
    },
}));
vi.mock('../js/ui/Toast.js', () => ({
    Toast: { success: vi.fn(), error: vi.fn(), warning: vi.fn(), info: vi.fn() },
}));
vi.mock('../js/ui/FeedbackDialog.js', () => ({ showFeedbackDialog: vi.fn() }));
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key) => 'text:' + key,
    getLanguage: () => 'en',
    setLanguage: vi.fn(),
    AVAILABLE_LANGUAGES: [{ code: 'en', label: 'English' }],
}));
vi.mock('../js/util/BrowserDetect.js', async (importOriginal) => ({
    ...(await importOriginal()),
    supportsGamingMode: () => true,
    IS_TOUCH_DEVICE: true,
    IS_MOBILE_OR_TABLET: true,
    touchEnabled: () => true,
}));

import { SettingsView } from '../js/ui/SettingsView.js';

describe('Settings → Touch input, native touch in debug mode only', () => {
    let view;
    const select = () => view.container.querySelector('#settings-touch-mode');
    const options = () => [...select().options].map((o) => o.value);
    const desc = () => view.container.querySelector('#settings-touch-mode-desc').textContent;
    const mount = (debug, mode) => {
        view._debugBuild = debug;
        view._touchMode = mode;
        view.render();
        view.bindEvents();
    };

    beforeEach(() => {
        localStorage.clear();
        document.body.innerHTML = '<div id="settings"></div>';
        vi.clearAllMocks();
        view = new SettingsView(document.querySelector('#settings'), () => {});
    });

    afterEach(() => {
        view.destroy();
        localStorage.clear();
        document.body.innerHTML = '';
    });

    it('lists native touch in debug mode', () => {
        mount(true, 'native');
        expect(options()).toEqual(['trackpad', 'screen', 'native']);
        expect(select().value).toBe('native');
        expect(desc()).toBe('text:settings.touchModeNativeDesc');
    });

    it('has no native touch in the list outside debug mode', () => {
        for (const mode of ['trackpad', 'screen', 'native']) {
            mount(false, mode);
            expect(options(), mode).toEqual(['trackpad', 'screen']);
        }
    });

    it('shows a saved native touch as Touch Screen Mode outside debug mode', () => {
        mount(false, 'native');
        expect(select().value).toBe('screen');
        expect(desc()).toBe('text:settings.touchScreenDesc');
        expect(view._touchMode).toBe('native');
    });

    it('lets go of a saved native touch only when another choice is made', () => {
        mount(false, 'native');
        select().value = 'trackpad';
        select().dispatchEvent(new Event('change'));
        expect(view._touchMode).toBe('trackpad');
        expect(desc()).toBe('text:settings.touchModeTrackpadDesc');
    });

    it('never takes native touch from a list that says it outside debug mode', () => {
        mount(false, 'trackpad');
        const forged = document.createElement('option');
        forged.value = 'native';
        select().appendChild(forged);
        select().value = 'native';
        select().dispatchEvent(new Event('change'));
        expect(view._touchMode).toBe('screen');
    });
});
