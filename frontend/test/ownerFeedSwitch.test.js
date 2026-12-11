/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { MoonlightApp } from '../js/app.js';
import { BackendClient } from '../js/api/BackendClient.js';

/**
 * The owner of a shared app, on the native host (issue #68): the host says
 * which stream to watch — the one encode its guests watch, or an encoder of
 * its own — and the page switches the way it switches quality, with no cut.
 * A switch that fails keeps the live stream as it is, and says nothing of the
 * host's two sessions.
 */

function view(extra = {}) {
    return { quit: vi.fn(async () => {}), _firstFrameRendered: true, ...extra };
}

let saved;

beforeEach(() => {
    saved = {
        streamView: MoonlightApp.streamView,
        _standbyView: MoonlightApp._standbyView,
        _standbyResult: MoonlightApp._standbyResult,
        _standbyTimer: MoonlightApp._standbyTimer,
        _standbyLaunching: MoonlightApp._standbyLaunching,
        _dualSupported: MoonlightApp._dualSupported,
        _plainHttpTv: MoonlightApp._plainHttpTv,
        _transportIndex: MoonlightApp._transportIndex,
        _lastStreamHost: MoonlightApp._lastStreamHost,
        _lastStreamApp: MoonlightApp._lastStreamApp,
        _lastStreamingSettings: MoonlightApp._lastStreamingSettings,
        _activeSlot: MoonlightApp._activeSlot,
        _liveQuality: MoonlightApp._liveQuality,
    };
    MoonlightApp._standbyView = null;
    MoonlightApp._standbyLaunching = false;
    MoonlightApp._dualSupported = true;
    MoonlightApp._plainHttpTv = false;
    MoonlightApp._transportIndex = 0;
    vi.spyOn(console, 'log').mockImplementation(() => {});
    vi.spyOn(console, 'warn').mockImplementation(() => {});
});

afterEach(() => {
    vi.restoreAllMocks();
    Object.assign(MoonlightApp, saved);
});

describe("the host's word on the owner's stream", () => {
    it('starts the seamless switch to the shared feed, past the share pin', () => {
        const seamless = vi.spyOn(MoonlightApp, '_seamlessRelaunch').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_sharePinsQuality').mockReturnValue(true);
        MoonlightApp.streamView = view();
        MoonlightApp._onFeedMode(true);
        expect(seamless).toHaveBeenCalledWith(0, { feedSwitch: true });
    });

    it('does nothing when the live stream already is the one asked for', () => {
        const seamless = vi.spyOn(MoonlightApp, '_seamlessRelaunch').mockImplementation(() => {});
        MoonlightApp.streamView = view({ _fedLeg: true });
        MoonlightApp._onFeedMode(true);
        MoonlightApp.streamView = view();
        MoonlightApp._onFeedMode(false);
        expect(seamless).not.toHaveBeenCalled();
    });

    it('does nothing before the first picture, or while a standby is on its way', () => {
        const seamless = vi.spyOn(MoonlightApp, '_seamlessRelaunch').mockImplementation(() => {});
        MoonlightApp.streamView = view({ _firstFrameRendered: false });
        MoonlightApp._onFeedMode(true);
        MoonlightApp.streamView = view();
        MoonlightApp._standbyLaunching = true;
        MoonlightApp._onFeedMode(true);
        MoonlightApp._standbyLaunching = false;
        MoonlightApp._standbyView = view();
        MoonlightApp._onFeedMode(true);
        expect(seamless).not.toHaveBeenCalled();
    });

    it('swaps the display only on the first picture of the new leg', async () => {
        MoonlightApp.streamView = view();
        MoonlightApp._lastStreamHost = { uuid: 'h' };
        MoonlightApp._lastStreamApp = { id: 7 };
        MoonlightApp._lastStreamingSettings = {};
        MoonlightApp._activeSlot = 0;
        vi.spyOn(BackendClient, 'launchApp').mockResolvedValue({
            status: 'streaming',
            slot: 1,
            fed: true,
        });
        const standby = view({ _firstFrameRendered: false });
        vi.spyOn(MoonlightApp, '_createStreamView').mockReturnValue(standby);
        const live = MoonlightApp.streamView;
        await MoonlightApp._seamlessRelaunch(0, { feedSwitch: true });
        expect(MoonlightApp.streamView).toBe(live);
        expect(MoonlightApp._standbyView).toBe(standby);
        expect(standby._fedLeg).toBe(true);
        clearTimeout(MoonlightApp._standbyTimer);
        MoonlightApp._standbyTimer = null;
    });
});

describe('a feed switch that fails', () => {
    it('keeps the live stream when the host gives no standby, and the host keeps two sessions', async () => {
        const relaunch = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        MoonlightApp.streamView = view();
        MoonlightApp._lastStreamHost = { uuid: 'h' };
        MoonlightApp._lastStreamApp = { id: 7 };
        MoonlightApp._lastStreamingSettings = {};
        vi.spyOn(BackendClient, 'launchApp').mockResolvedValue({ status: 'dual_unavailable' });
        await MoonlightApp._seamlessRelaunch(0, { feedSwitch: true });
        expect(relaunch).not.toHaveBeenCalled();
        expect(MoonlightApp._dualSupported).toBe(true);
        expect(MoonlightApp._standbyView).toBe(null);
    });

    it('drops a standby that shows no picture without marking the host', async () => {
        const relaunch = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        const live = view();
        const standby = view({ _feedSwitch: true });
        MoonlightApp.streamView = live;
        MoonlightApp._standbyView = standby;
        MoonlightApp._standbyResult = { slot: 1 };
        await MoonlightApp._failStandby('timeout');
        expect(relaunch).not.toHaveBeenCalled();
        expect(MoonlightApp.streamView).toBe(live);
        expect(MoonlightApp._dualSupported).toBe(true);
        expect(standby.quit).toHaveBeenCalledWith({
            silent: true,
            retire: true,
            dualFailed: false,
        });
    });
});
