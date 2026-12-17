/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { MoonlightApp } from '../js/app.js';
import { Host } from '../js/models/Host.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { Toast } from '../js/ui/Toast.js';
import { t } from '../js/i18n/i18n.js';

/**
 * A launch refused because the page's list is stale (410): a display not there
 * now, unplugged or asleep (display_gone), or an app gone from the host's
 * settings (app_gone). The list is asked again either way; a display keeps the
 * server's words, which say to wake it, and is never retried a rung lower.
 */

const PAIRED = { uuid: 'host-1', name: 'Desk', state: 'online', pairState: 'paired' };
const DISPLAY_TEXT =
    'That display is not connected, or its screen is asleep. Wake it, then start the stream again';
const refusal = (code, text) =>
    Object.assign(new Error(text), {
        statusCode: 410,
        responseBody: { code, error: text, status: 410 },
    });

describe('a launch refused for a stale list', () => {
    let saved;
    let launch;
    let toast;

    beforeEach(() => {
        saved = { ...MoonlightApp };
        document.body.innerHTML = '<div id="app"></div>';
        vi.spyOn(console, 'error').mockImplementation(() => {});
        vi.spyOn(console, 'warn').mockImplementation(() => {});
        vi.spyOn(console, 'log').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_noteLiveQuality').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, 'transition').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_enterLaunchFullscreen').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_probeUdpCached').mockImplementation(async () => null);
        vi.spyOn(Toast, 'dismissAll').mockImplementation(async () => {});
        toast = vi.spyOn(Toast, 'error').mockImplementation(() => {});
        MoonlightApp._startupAborted = false;
        // The card is gone from the list asked again.
        MoonlightApp.hostListView = {
            confirmAppExists: vi.fn(async () => false),
            clearLaunching: vi.fn(),
            start: vi.fn(),
        };
    });
    afterEach(() => {
        vi.restoreAllMocks();
        Object.assign(MoonlightApp, saved);
        document.body.innerHTML = '';
    });

    const settle = () => new Promise((resolve) => setTimeout(resolve, 20));
    const start = (app) =>
        MoonlightApp.launchApp(new Host(PAIRED), app, undefined, undefined, {
            skipSelfStreamWarn: true,
            runningChecked: true,
        });

    it('asks the list again and says a display is gone in the language of the page', async () => {
        launch = vi
            .spyOn(BackendClient, 'launchApp')
            .mockRejectedValue(refusal('display_gone', DISPLAY_TEXT));
        await start({ id: 2, name: 'Display 2' });
        await settle();
        expect(launch).toHaveBeenCalledTimes(1);
        expect(MoonlightApp.hostListView.confirmAppExists).toHaveBeenCalledTimes(1);
        expect(toast).toHaveBeenCalledTimes(1);
        expect(toast).toHaveBeenCalledWith(t('launch.displayGone'));
    });

    it('says an app is gone once the list asked again has no card for it', async () => {
        launch = vi
            .spyOn(BackendClient, 'launchApp')
            .mockRejectedValue(refusal('app_gone', "That app is no longer in the host's settings"));
        await start({ id: 2000, name: 'Game' });
        await settle();
        expect(launch).toHaveBeenCalledTimes(1);
        expect(MoonlightApp.hostListView.confirmAppExists).toHaveBeenCalledTimes(1);
        expect(toast).toHaveBeenLastCalledWith(t('launch.appGone', { name: 'Game' }));
    });
});
