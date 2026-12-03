/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The Keyboard section of Settings, before Controllers: « Keep my shortcuts
 * between Mac and PC (Cmd ↔ Ctrl) » (pull request #57) and « Fullscreen: send
 * every key to the host » (discussion #80). Both off by default and kept by
 * this browser; the second only where the browser has Keyboard Lock. Neither
 * where no keyboard and mouse drive the stream.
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
const gaming = { on: true };
vi.mock('../js/util/BrowserDetect.js', async (importOriginal) => ({
    ...(await importOriginal()),
    supportsGamingMode: () => gaming.on,
}));

import { SettingsView } from '../js/ui/SettingsView.js';

describe('SettingsView: the Keyboard section', () => {
    let view;
    const q = (sel) => view.container.querySelector(sel);
    const swap = () => q('#settings-cmd-ctrl-swap');
    const allKeys = () => q('#settings-fullscreen-all-keys');
    const stored = () => JSON.parse(localStorage.getItem('mw-streaming-settings') || '{}');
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
        document.body.innerHTML = '<div id="settings"></div>';
        vi.clearAllMocks();
        gaming.on = true;
        view = new SettingsView(document.getElementById('settings'), () => {});
        view._codecSupport = { h264: true, hevc: true, av1: true };
    });
    afterEach(() => {
        delete navigator.keyboard;
    });

    it('comes right before Controllers, both switches unticked', () => {
        withKeyboardLock();
        mount();
        const sections = Array.from(view.container.querySelectorAll('.settings-section'));
        const keyboard = q('.settings-section-keyboard');
        expect(keyboard.textContent).toContain('text:settings.keyboard');
        expect(sections.indexOf(q('.settings-section-controllers'))).toBe(
            sections.indexOf(keyboard) + 1,
        );
        expect(swap().checked).toBe(false);
        expect(allKeys().checked).toBe(false);
        expect(keyboard.contains(allKeys())).toBe(true);
    });

    it('has no fullscreen switch where the browser cannot take the system keys', () => {
        mount();
        expect(swap()).not.toBeNull();
        expect(allKeys()).toBeNull();
    });

    it('is not shown where no keyboard and mouse drive the stream', () => {
        gaming.on = false;
        withKeyboardLock();
        mount();
        expect(q('.settings-section-keyboard')).toBeNull();
    });

    it('ticked, both are kept by this browser', async () => {
        withKeyboardLock();
        mount();
        swap().checked = true;
        swap().dispatchEvent(new Event('change'));
        await vi.waitFor(() => expect(stored().cmd_ctrl_swap).toBe(true));
        allKeys().checked = true;
        allKeys().dispatchEvent(new Event('change'));
        await vi.waitFor(() => expect(stored().fullscreen_all_keys).toBe(true));
        expect(view._cmdCtrlSwap).toBe(true);
        expect(view._fullscreenAllKeys).toBe(true);
    });

    it('comes back ticked from what this browser kept, and off when nothing was', () => {
        withKeyboardLock();
        view._applySettings({});
        expect(view._cmdCtrlSwap).toBe(false);
        expect(view._fullscreenAllKeys).toBe(false);
        view._applySettings({ cmd_ctrl_swap: true, fullscreen_all_keys: true });
        mount();
        expect(swap().checked).toBe(true);
        expect(allKeys().checked).toBe(true);
    });
});
