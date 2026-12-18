/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
// What this browser decodes, as each test sets it.
const decode = vi.hoisted(() => ({ hevc: true, failed: false }));
vi.mock('../js/util/BrowserDetect.js', async (importOriginal) => ({
    ...(await importOriginal()),
    hevcClientDecodes: vi.fn(async () => decode.hevc),
}));
vi.mock('../js/util/CodecAuto.js', async (importOriginal) => ({
    ...(await importOriginal()),
    hevcFailedHere: vi.fn(() => decode.failed),
}));

import { MoonlightApp } from '../js/app.js';
import { BackendClient } from '../js/api/BackendClient.js';

/**
 * The owner of a shared app, on the native host (issue #68): the host says
 * which stream to watch — the one encode its guests watch, or an encoder of
 * its own — and the page switches the way it switches quality, with no cut.
 * A switch that fails keeps the live stream as it is, and says nothing of the
 * host's two sessions. On a host that takes one session, the host's order
 * says cut: the stream ends first and starts again onto the feed.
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
        _relaunching: MoonlightApp._relaunching,
        _transportChain: MoonlightApp._transportChain,
    };
    MoonlightApp._standbyView = null;
    MoonlightApp._standbyLaunching = false;
    MoonlightApp._dualSupported = true;
    MoonlightApp._plainHttpTv = false;
    MoonlightApp._transportIndex = 0;
    MoonlightApp._relaunching = false;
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

describe('the cut, on a host that takes one session', () => {
    it('relaunches the stream onto the feed, where the host keeps one session', () => {
        const relaunch = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        const seamless = vi.spyOn(MoonlightApp, '_seamlessRelaunch').mockImplementation(() => {});
        MoonlightApp.streamView = view();
        MoonlightApp._dualSupported = false;
        MoonlightApp._transportIndex = 2;
        MoonlightApp._onFeedMode(true, true);
        expect(relaunch).toHaveBeenCalledWith(2);
        expect(seamless).not.toHaveBeenCalled();
    });

    it('takes the seamless switch when the order has no cut', () => {
        const relaunch = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        const seamless = vi.spyOn(MoonlightApp, '_seamlessRelaunch').mockImplementation(() => {});
        MoonlightApp.streamView = view();
        MoonlightApp._onFeedMode(true, false);
        expect(seamless).toHaveBeenCalledWith(0, { feedSwitch: true });
        expect(relaunch).not.toHaveBeenCalled();
    });

    it('does nothing on a TV on plain HTTP, cut or not', () => {
        const relaunch = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        const seamless = vi.spyOn(MoonlightApp, '_seamlessRelaunch').mockImplementation(() => {});
        MoonlightApp.streamView = view();
        MoonlightApp._plainHttpTv = true;
        MoonlightApp._onFeedMode(true, true);
        MoonlightApp._onFeedMode(true, false);
        expect(relaunch).not.toHaveBeenCalled();
        expect(seamless).not.toHaveBeenCalled();
    });

    it('relaunches onto an encoder of its own when the feed is given up on', () => {
        const relaunch = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        const seamless = vi.spyOn(MoonlightApp, '_seamlessRelaunch').mockImplementation(() => {});
        MoonlightApp.streamView = view({ _fedLeg: true });
        MoonlightApp._transportIndex = 1;
        MoonlightApp._onFeedMode(false, true);
        expect(relaunch).toHaveBeenCalledWith(1);
        expect(seamless).not.toHaveBeenCalled();
    });

    it('does not cut back a stream that is not on the feed', () => {
        const relaunch = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        const seamless = vi.spyOn(MoonlightApp, '_seamlessRelaunch').mockImplementation(() => {});
        MoonlightApp.streamView = view();
        MoonlightApp._onFeedMode(false, true);
        expect(relaunch).not.toHaveBeenCalled();
        expect(seamless).not.toHaveBeenCalled();
    });

    it('does nothing before the first picture, during a relaunch, or on the feed already', () => {
        const relaunch = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        MoonlightApp.streamView = view({ _firstFrameRendered: false });
        MoonlightApp._onFeedMode(true, true);
        MoonlightApp.streamView = view();
        MoonlightApp._relaunching = true;
        MoonlightApp._onFeedMode(true, true);
        MoonlightApp._relaunching = false;
        MoonlightApp.streamView = view({ _fedLeg: true });
        MoonlightApp._onFeedMode(true, true);
        expect(relaunch).not.toHaveBeenCalled();
    });

    it('knows the relaunched stream rides the feed from the host answer', () => {
        const started = view();
        vi.spyOn(MoonlightApp, '_createStreamView').mockReturnValue(started);
        vi.spyOn(MoonlightApp, '_wireLiveView').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_armUpgradeTimer').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_adoptNativeFormat').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_startAspectProbe').mockImplementation(() => {});
        const host = { uuid: 'h' };
        MoonlightApp._startStreamView({ status: 'streaming', slot: 0, fed: true }, host, {}, true);
        expect(started._fedLeg).toBe(true);
        MoonlightApp._startStreamView({ status: 'streaming', slot: 0, fed: 'yes' }, host, {}, true);
        expect(started._fedLeg).toBe(false);
    });
});

describe("the owner's standby on a native host's shared stream", () => {
    /** The body of the standby the switch asks for, on @p backendType. */
    async function standbyAsked(backendType) {
        MoonlightApp.streamView = view();
        MoonlightApp._lastStreamHost = { uuid: 'h', backendType };
        MoonlightApp._lastStreamApp = { id: 7 };
        MoonlightApp._lastStreamingSettings = { video_codec: 'hevc' };
        MoonlightApp._activeSlot = 0;
        const launch = vi
            .spyOn(BackendClient, 'launchApp')
            .mockResolvedValue({ status: 'dual_unavailable' });
        await MoonlightApp._seamlessRelaunch(0, { feedSwitch: true });
        expect(launch).toHaveBeenCalledTimes(1);
        return launch.mock.calls[0][2];
    }

    afterEach(() => {
        decode.hevc = true;
        decode.failed = false;
    });

    it('asks for H.264 when this browser decodes no HEVC', async () => {
        decode.hevc = false;
        expect((await standbyAsked('native')).feed_codec).toBe('h264');
    });

    it('asks for H.264 where HEVC failed before', async () => {
        decode.failed = true;
        expect((await standbyAsked('native')).feed_codec).toBe('h264');
    });

    it('asks nothing of a browser that decodes HEVC', async () => {
        expect(await standbyAsked('native')).not.toHaveProperty('feed_codec');
    });

    it('asks nothing of another host, which has no shared stream', async () => {
        decode.hevc = false;
        expect(await standbyAsked('sunshine')).not.toHaveProperty('feed_codec');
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
