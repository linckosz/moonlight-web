/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Settings in Simple and Advanced. Simple hides the rows most people never
 * touch and nothing else; Advanced is the page as it always was, plus the
 * switch. Feedback sits after Buy me a coffee, in both modes, where the
 * server can send it.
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
// Off: the page drawn without Simple at all, which is the page before it.
const simpleOff = { v: false };
vi.mock('../js/ui/viewMode.js', async (importOriginal) => {
    const real = await importOriginal();
    return {
        ...real,
        applyViewMode: (...a) => (simpleOff.v ? undefined : real.applyViewMode(...a)),
        mountViewModeSwitch: (...a) => (simpleOff.v ? null : real.mountViewModeSwitch(...a)),
    };
});

import { SettingsView } from '../js/ui/SettingsView.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { showFeedbackDialog } from '../js/ui/FeedbackDialog.js';

describe('SettingsView: Simple and Advanced', () => {
    let view;
    const q = (sel) => view.container.querySelector(sel);
    const hidden = (sel) => {
        const el = q(sel);
        expect(el, sel).not.toBeNull();
        return !!el.closest('[data-mw-adv]') && !!el.closest('.mw-simple');
    };
    const mount = () => {
        view.render();
        view.bindEvents();
    };
    const withKeyboardLock = () =>
        Object.defineProperty(navigator, 'keyboard', {
            configurable: true,
            value: { lock: () => Promise.resolve(), unlock: () => {} },
        });

    beforeEach(() => {
        localStorage.clear();
        simpleOff.v = false;
        document.body.innerHTML = '<div id="settings"></div>';
        vi.clearAllMocks();
        withKeyboardLock();
        view = new SettingsView(document.querySelector('#settings'), () => {});
    });

    afterEach(() => {
        view.destroy();
        delete navigator.keyboard;
    });

    it('opens in Simple, the switch before the close button', () => {
        mount();
        expect(q('.settings-view').classList.contains('mw-simple')).toBe(true);
        const sw = q('.settings-header .view-mode-switch');
        expect(sw).not.toBeNull();
        expect(sw.nextElementSibling.id).toBe('btn-settings-close');
    });

    it('hides the advanced rows in Simple', () => {
        mount();
        for (const sel of [
            '#settings-stream-bitrate',
            '#settings-video-enhancement',
            '#settings-video-codec',
            '#settings-quit-app-on-stop',
            '#settings-hide-fs-handle',
            '#settings-tearing',
            '#settings-chroma-444',
            '#settings-mouse-sensitivity',
            '#settings-invert-wheel',
            '#settings-sensitivity',
            '#settings-fullscreen-all-keys',
            '#settings-touch-pad-edit',
            '#settings-touch-pad-vibrate',
            '#settings-touch-pad-outside',
        ]) {
            expect(hidden(sel), sel).toBe(true);
        }
    });

    it('keeps in Simple what most people use, and four more rows', () => {
        mount();
        for (const sel of [
            '#settings-stream-height',
            '#settings-stream-fps',
            '#settings-hdr',
            '#settings-mute-host',
            '#settings-mic-device',
            '#settings-fullscreen-on-start',
            '#settings-touch-screen',
            '#settings-language',
            '#settings-cmd-ctrl-swap',
            '#settings-touch-pad-mode',
            '#btn-settings-reset',
            // Mouse Gaming Mode, Show Performance Stats, Remap buttons (the
            // controllers' section) and In-stream controls.
            '#settings-gaming-mode',
            '#settings-show-perf-stats',
            '.settings-section-controllers .settings-pads',
            '.settings-section-shortcuts .settings-section-title',
        ]) {
            expect(hidden(sel), sel).toBe(false);
        }
    });

    it('shows every row in Advanced, and remembers it for this page only', () => {
        mount();
        q('.view-mode-switch button[data-mode="advanced"]').click();
        expect(q('.settings-view').classList.contains('mw-simple')).toBe(false);
        expect(hidden('#settings-stream-bitrate')).toBe(false);
        expect(localStorage.getItem('mw_view_mode_settings')).toBe('advanced');
        expect(localStorage.getItem('mw_view_mode_admin')).toBeNull();
        view.destroy();
        view = new SettingsView(document.querySelector('#settings'), () => {});
        mount();
        expect(q('.settings-view').classList.contains('mw-simple')).toBe(false);
    });

    it('draws in Advanced the very page it drew before Simple existed', () => {
        localStorage.setItem('mw_view_mode_settings', 'advanced');
        simpleOff.v = true;
        mount();
        const before = q('.settings-view').outerHTML;
        view.destroy();

        simpleOff.v = false;
        document.body.innerHTML = '<div id="settings"></div>';
        view = new SettingsView(document.querySelector('#settings'), () => {});
        mount();
        const root = q('.settings-view').cloneNode(true);
        root.querySelector('.view-mode-switch').remove();
        for (const el of root.querySelectorAll('[data-mw-adv]')) {
            el.removeAttribute('data-mw-adv');
            el.removeAttribute('data-mw-adv-auto');
        }
        expect(root.outerHTML).toBe(before);
    });

    it('has no Feedback section when the server cannot send it', () => {
        mount();
        expect(q('#settings-section-feedback')).toBeNull();
    });

    it('puts Feedback after Buy me a coffee, shown in Simple, and opens the dialog', () => {
        view._feedback = { available: true, max_message: 900 };
        mount();
        const section = q('#settings-section-feedback');
        expect(section).not.toBeNull();
        expect(section.previousElementSibling.id).toBe('settings-section-support');
        expect(hidden('#btn-send-feedback')).toBe(false);
        q('#btn-send-feedback').click();
        expect(showFeedbackDialog).toHaveBeenCalledTimes(1);
        expect(showFeedbackDialog.mock.calls[0][0].maxMessage).toBe(900);
    });

    it('asks the server, and leaves the section out on any failure', async () => {
        BackendClient.getFeedbackStatus.mockResolvedValueOnce({ available: true });
        await view._loadFeedback();
        expect(view._feedback).toEqual({ available: true });
        BackendClient.getFeedbackStatus.mockRejectedValueOnce(new Error('Admin only'));
        await view._loadFeedback();
        expect(view._feedback).toBeNull();
        BackendClient.getFeedbackStatus.mockResolvedValueOnce({ available: false });
        await view._loadFeedback();
        expect(view._feedback).toBeNull();
    });
});
