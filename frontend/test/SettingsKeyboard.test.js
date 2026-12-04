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
import { BackendClient } from '../js/api/BackendClient.js';
import { readRows } from '../js/ui/KeyMappingDialog.js';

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
        document.querySelectorAll('dialog').forEach((d) => d.remove());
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

    // ── Keyboard Mapping, experimental (pull request #57) ──────────────────
    const mappingButton = () => q('#btn-keyboard-mapping');
    const hostSays = async (data) => {
        BackendClient.getStreamingSettings.mockResolvedValueOnce(data);
        await view._loadState();
        mount();
    };

    it('has no Keyboard Mapping button unless the host turns it on', async () => {
        await hostSays({});
        expect(mappingButton()).toBeNull();
        await hostSays({ keyboard_mapping: 'yes' });
        expect(mappingButton()).toBeNull();
    });

    it("shows the button where the host's settings.json says so", async () => {
        await hostSays({ keyboard_mapping: true });
        expect(q('.settings-section-keyboard').contains(mappingButton())).toBe(true);
        expect(mappingButton().textContent).toContain('text:settings.keyboardMapping');
    });

    it('opens the list this browser keeps, and keeps what is applied', async () => {
        localStorage.setItem(
            'mw-keyboard-mapping',
            JSON.stringify({ mappings: { AltLeft: 'MetaLeft' } }),
        );
        await hostSays({ keyboard_mapping: true });
        mappingButton().click();
        const dialog = document.querySelector('dialog.key-mapping-dialog');
        expect(dialog).not.toBeNull();
        const fields = () => Array.from(dialog.querySelectorAll('tbody input'));
        expect(fields().map((f) => f.value)).toEqual(['AltLeft', 'MetaLeft']);
        const button = (key) =>
            Array.from(dialog.querySelectorAll('button')).find(
                (b) => b.textContent === 'text:settings.' + key,
            );
        button('keyMappingAdd').click();
        fields()[2].value = 'CapsLock';
        button('keyMappingApply').click();
        expect(JSON.parse(localStorage.getItem('mw-keyboard-mapping'))).toEqual({
            mappings: { AltLeft: 'MetaLeft', CapsLock: '' },
        });
        expect(document.querySelector('dialog.key-mapping-dialog')).toBeNull();
    });

    it('says what is wrong with a row, and keeps nothing of it', async () => {
        await hostSays({ keyboard_mapping: true });
        mappingButton().click();
        const dialog = document.querySelector('dialog.key-mapping-dialog');
        const button = (key) =>
            Array.from(dialog.querySelectorAll('button')).find(
                (b) => b.textContent === 'text:settings.' + key,
            );
        button('keyMappingAdd').click();
        dialog.querySelector('tbody input').value = 'NoSuchKey';
        button('keyMappingApply').click();
        expect(dialog.querySelector('.key-mapping-status').textContent).toBe(
            'text:settings.keyMappingInvalidCode',
        );
        expect(localStorage.getItem('mw-keyboard-mapping')).toBeNull();
    });

    it('reads the rows: blank ones skipped, a key twice or onto itself refused', () => {
        const valid = new Set(['AltLeft', 'MetaLeft', 'KeyA']);
        expect(
            readRows(
                [
                    ['AltLeft', ' MetaLeft '],
                    ['', ''],
                ],
                valid,
            ),
        ).toEqual({
            mappings: { AltLeft: 'MetaLeft' },
        });
        expect(
            readRows(
                [
                    ['AltLeft', 'MetaLeft'],
                    ['AltLeft', 'KeyA'],
                ],
                valid,
            ),
        ).toEqual({
            error: 'settings.keyMappingDuplicate',
        });
        expect(readRows([['KeyA', 'KeyA']], valid)).toEqual({
            error: 'settings.keyMappingSameCode',
        });
        expect(readRows([['KeyA', 'Nope']], valid)).toEqual({
            error: 'settings.keyMappingInvalidCode',
        });
    });
});
