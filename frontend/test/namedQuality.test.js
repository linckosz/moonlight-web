/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { MoonlightApp } from '../js/app.js';
import { Toast } from '../js/ui/Toast.js';

/**
 * The congestion ladder leaves alone what the viewer named: a resolution, a
 * bitrate or a frame rate chosen by hand is not lowered, nor raised back later.
 */

const KEYS = [
    'streamView',
    '_lastStreamHost',
    '_lastStreamNative',
    '_lastStreamingSettings',
    '_degradeOverrides',
    '_degradeLevel',
    '_lastDegradeTime',
    '_lastUpgradeTime',
    '_enhancementAutoForced',
    '_originalStreamHeight',
    '_qualityHeldSaid',
    '_fpsAuto',
    '_standbyView',
    '_standbyLaunching',
    '_relaunching',
    '_transportChain',
    '_transportIndex',
    '_autoCeiling',
    '_climbBack',
    '_liveChangePending',
];
let saved;
let overlay;
let relaunch;
let held;

const settings = (over) => ({
    stream_height: 1080,
    stream_aspect: '16:9',
    stream_fps: 120,
    stream_bitrate: 40000,
    stream_bitrate_auto: true,
    stream_resolution: 'auto',
    video_codec: 'hevc',
    ...over,
});
const FIXED = { stream_resolution: 'fixed' };
const MBPS = { stream_bitrate_auto: false };

/** The live stream, congested @p times in a row. */
function congested(over, { fpsAuto = true, times = 1 } = {}) {
    MoonlightApp._lastStreamingSettings = settings(over);
    MoonlightApp._fpsAuto = fpsAuto;
    for (let i = 0; i < times; i++) {
        MoonlightApp._lastDegradeTime = 0;
        MoonlightApp._onStreamCongested();
    }
    return MoonlightApp._degradeOverrides;
}

beforeEach(() => {
    saved = Object.fromEntries(KEYS.map((k) => [k, MoonlightApp[k]]));
    overlay = MoonlightApp._nav.overlay;
    MoonlightApp._nav.overlay = 'streaming';
    Object.assign(MoonlightApp, {
        streamView: { hasActiveShare: () => false, currentFrameHeight: () => 1080 },
        _lastStreamHost: { uuid: 'u', backendType: '' },
        _lastStreamNative: false,
        _degradeOverrides: {},
        _degradeLevel: 0,
        _lastUpgradeTime: 0,
        _enhancementAutoForced: false,
        _originalStreamHeight: undefined,
        _qualityHeldSaid: false,
        _standbyView: null,
        _standbyLaunching: false,
        _relaunching: false,
        _transportChain: ['webrtc-dc-udp', 'webrtc-dc-tcp'],
        _transportIndex: 1,
        _autoCeiling: null,
    });
    relaunch = vi.spyOn(MoonlightApp, '_qualityRelaunch').mockImplementation(() => {});
    held = vi.spyOn(Toast, 'info').mockImplementation(() => {});
    vi.spyOn(Toast, 'warning').mockImplementation(() => {});
    vi.spyOn(console, 'warn').mockImplementation(() => {});
    vi.spyOn(console, 'log').mockImplementation(() => {});
});

afterEach(() => {
    vi.restoreAllMocks();
    Object.assign(MoonlightApp, saved);
    MoonlightApp._nav.overlay = overlay;
});

describe('under congestion', () => {
    it('all Auto: the resolution and the bitrate go down, as before', () => {
        const o = congested({});
        expect(o.stream_height).toBe(720);
        expect(o.stream_bitrate).toBeLessThan(40000);
        expect(relaunch).toHaveBeenCalledTimes(1);
    });

    it('resolution and bitrate named: nothing changes, said once', () => {
        expect(congested({ ...FIXED, ...MBPS }, { times: 3 })).toEqual({});
        expect(relaunch).not.toHaveBeenCalled();
        expect(held).toHaveBeenCalledTimes(1);
    });

    it('resolution named: only the bitrate goes down', () => {
        const o = congested(FIXED);
        expect(Object.keys(o)).toEqual(['stream_bitrate']);
        expect(o.stream_bitrate).toBeLessThan(40000);
    });

    it('bitrate named: it stays while the resolution goes down', () => {
        const o = congested(MBPS);
        expect(o.stream_height).toBe(720);
        expect(o.stream_bitrate).toBeUndefined();
    });

    it('bitrate named: no relaunch in a loop once there is nothing left to lower', () => {
        congested(MBPS, { times: 8 });
        expect(MoonlightApp._degradeOverrides.stream_bitrate).toBeUndefined();
        expect(relaunch.mock.calls.length).toBeLessThanOrEqual(2);
    });

    it('frame rate named: it is never capped at 60', () => {
        congested({}, { fpsAuto: false, times: 12 });
        expect(MoonlightApp._degradeOverrides.stream_fps).toBeUndefined();
        MoonlightApp._degradeOverrides = {};
        congested({}, { times: 12 });
        expect(MoonlightApp._degradeOverrides.stream_fps).toBe(60);
    });
});

describe('naming values while the stream is lowered', () => {
    it('takes the ladder out of it, so nothing climbs back later', () => {
        MoonlightApp._lastStreamingSettings = settings();
        MoonlightApp._degradeOverrides = {
            stream_height: 720,
            stream_bitrate: 6000,
            stream_fps: 60,
            transport_mode: 'webrtc-media-udp',
            video_enhancement: 'on',
        };
        MoonlightApp._applyLiveSettings({ height: 1080, mbps: 40 });
        expect(MoonlightApp._degradeOverrides).toEqual({});
        // The chain without the ladder's transport starts from its first entry.
        expect(relaunch).toHaveBeenCalledWith(0, { byHand: true });
        relaunch.mockClear();
        MoonlightApp._maybeUpgradeQuality();
        expect(relaunch).not.toHaveBeenCalled();
    });
});
