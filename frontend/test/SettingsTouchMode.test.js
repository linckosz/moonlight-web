/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Settings → Touch input (issue #70): read from a save older than the list,
 * written so a page older than the list still reads its box, and the help that
 * goes with each choice.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { BackendClient } from '../js/api/BackendClient.js';
import { SettingsView } from '../js/ui/SettingsView.js';

describe('Settings → Touch input', () => {
    let view;

    beforeEach(() => {
        localStorage.clear();
        document.body.innerHTML = '<div id="settings"></div>';
        view = new SettingsView(document.getElementById('settings'), () => {});
        vi.spyOn(BackendClient, 'getAuthStatus').mockResolvedValue({ authenticated: true });
        vi.spyOn(console, 'warn').mockImplementation(() => {});
    });

    afterEach(() => {
        view.destroy?.();
        vi.restoreAllMocks();
        localStorage.clear();
        document.body.innerHTML = '';
    });

    const saved = () => JSON.parse(localStorage.getItem('mw-streaming-settings') || '{}');

    it('is the trackpad until the viewer picks otherwise', () => {
        expect(view._touchMode).toBe('trackpad');
    });

    it('reads the old Touch Screen Mode box from a save made before the list', () => {
        view._applySettings({ touch_screen: true });
        expect(view._touchMode).toBe('screen');
        view._applySettings({ touch_screen: false });
        expect(view._touchMode).toBe('trackpad');
    });

    it('reads the list first', () => {
        view._applySettings({ touch_mode: 'native', touch_screen: true });
        expect(view._touchMode).toBe('native');
    });

    it('writes the list, and the old box for a page from before it', async () => {
        for (const [mode, box] of [
            ['trackpad', false],
            ['screen', true],
            ['native', true],
        ]) {
            view._touchMode = mode;
            await view._saveToStorage();
            expect(saved()).toMatchObject({ touch_mode: mode, touch_screen: box });
        }
    });

    it('lists native touch’s line in the help, over the touch-screen gestures', () => {
        view._debugBuild = true;
        view._touchMode = 'native';
        expect(view._helpOpts()).toMatchObject({ touchScreen: true, nativeTouch: true });
        view._touchMode = 'screen';
        expect(view._helpOpts()).toMatchObject({ touchScreen: true, nativeTouch: false });
        view._touchMode = 'trackpad';
        expect(view._helpOpts()).toMatchObject({ touchScreen: false, nativeTouch: false });
    });

    it('outside debug mode, gives a saved native touch Touch Screen Mode’s help', () => {
        view._debugBuild = false;
        view._touchMode = 'native';
        expect(view._helpOpts()).toMatchObject({ touchScreen: true, nativeTouch: false });
    });

    it('keeps a saved native touch in the save outside debug mode', async () => {
        view._debugBuild = false;
        view._touchMode = 'native';
        await view._saveToStorage();
        expect(saved()).toMatchObject({ touch_mode: 'native', touch_screen: true });
    });
});
