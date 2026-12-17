/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Settings → Touch input offers Native touch to every viewer (issue #70), and
 * a saved Native touch shows as chosen.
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

describe('Settings → Touch input, Native touch', () => {
    let view;
    const select = () => view.container.querySelector('#settings-touch-mode');
    const options = () => [...select().options].map((o) => o.value);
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
        view.destroy?.();
        localStorage.clear();
        document.body.innerHTML = '';
    });

    it('is offered with the two other choices, debug mode or not', () => {
        for (const debug of [false, true, undefined]) {
            mount(debug, 'trackpad');
            expect(options(), String(debug)).toEqual(['trackpad', 'screen', 'native']);
        }
    });

    it('shows a saved Native touch as chosen', () => {
        mount(false, 'native');
        expect(select().value).toBe('native');
    });
});
