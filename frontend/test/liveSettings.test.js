/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { MoonlightApp } from '../js/app.js';
import { StreamView } from '../js/ui/StreamView.js';
import { Toast } from '../js/ui/Toast.js';
import { liveChoice, liveOptions, openLiveSettings } from '../js/ui/liveSettings.js';
import { resetStreamLimits, setStreamLimits } from '../js/util/StreamLimits.js';

/**
 * The Settings button of the stream bar: resolution, frame rate, bitrate and
 * codec of the running stream, changed while it plays.
 */

const live = () => ({
    stream_height: 1080,
    stream_aspect: '16:9',
    stream_fps: 60,
    stream_bitrate: 40000,
    stream_bitrate_auto: false,
    video_codec: 'hevc',
    hdr_enabled: true,
    chroma_444_enabled: true,
    stream_resolution: 'auto',
});
const ALL = { hostCodecs: 0x10101, decodes: { hevc: true, av1: true } };
const values = (list) => list.map((o) => o.value);

beforeEach(() => {
    document.body.innerHTML = '';
    resetStreamLimits();
    vi.spyOn(console, 'log').mockImplementation(() => {});
});

afterEach(() => {
    resetStreamLimits();
    vi.restoreAllMocks();
});

describe('the lists', () => {
    it('hold the value in use, even one of no list', () => {
        const o = liveOptions(
            { ...live(), stream_height: 900, stream_fps: 75, stream_bitrate: 33000 },
            ALL,
        );
        expect(values(o.height)).toEqual(['auto', 720, 900, 1080, 1440, 2160]);
        expect(values(o.fps)).toContain(75);
        expect(values(o.mbps)).toContain(33);
    });

    it('all begin with Auto', () => {
        const o = liveOptions(live(), ALL);
        for (const list of Object.values(o)) expect(list[0].value).toBe('auto');
    });

    it('say what Auto came to, only where it is the one in use', () => {
        const on = liveOptions(
            { ...live(), stream_bitrate_auto: true },
            { ...ALL, auto: { height: true, fps: true, codec: true } },
        );
        expect(on.height[0].label).toContain('1080p');
        expect(on.fps[0].label).toContain('(settings.fpsSuffix');
        expect(on.mbps[0].label).toContain('40 Mbps');
        expect(on.codec[0].label).toContain('HEVC');
        for (const list of Object.values(liveOptions(live(), ALL)))
            expect(list[0].label).not.toContain('(');
    });

    it("take the host's own size, a height of 0, for Auto", () => {
        const o = { ...live(), stream_height: 0 };
        expect(liveChoice(o, { height: 'auto', fps: '60', mbps: '40', codec: 'hevc' })).toEqual({});
    });

    it("stay under the administrator's ceilings", () => {
        setStreamLimits({
            max_allowed_frame_rate: 60,
            max_allowed_bitrate: 40,
            max_allowed_stream_width: 1920,
            max_allowed_stream_height: 1080,
        });
        const o = liveOptions(live(), ALL);
        expect(values(o.height)).toEqual(['auto', 720, 1080]);
        expect(Math.max(...values(o.fps).filter(Number))).toBe(60);
        expect(Math.max(...values(o.mbps).filter(Number))).toBe(40);
    });

    it('offer only codecs the host encodes and this browser decodes', () => {
        expect(values(liveOptions(live(), ALL).codec)).toEqual(['auto', 'h264', 'hevc', 'av1']);
        expect(values(liveOptions(live(), { ...ALL, hostCodecs: 0x101 }).codec)).toEqual([
            'auto',
            'h264',
            'hevc',
        ]);
        expect(
            values(liveOptions(live(), { ...ALL, decodes: { hevc: true, av1: false } }).codec),
        ).toEqual(['auto', 'h264', 'hevc']);
    });
});

describe('liveChoice', () => {
    const same = { height: '1080', fps: '60', mbps: '40', codec: 'hevc' };

    it('is empty when nothing changed, and names only what did', () => {
        expect(liveChoice(live(), same)).toEqual({});
        expect(liveChoice(live(), { ...same, fps: '120' })).toEqual({ fps: 120 });
        expect(liveChoice(live(), { ...same, mbps: 'auto' })).toEqual({ mbps: 'auto' });
    });

    it('tells Auto from the same value named', () => {
        const auto = { height: true, fps: true, codec: true };
        const allAuto = { height: 'auto', fps: 'auto', mbps: '40', codec: 'auto' };
        expect(liveChoice(live(), allAuto, auto)).toEqual({});
        expect(liveChoice(live(), same, auto)).toEqual({ height: 1080, fps: 60, codec: 'hevc' });
        expect(liveChoice(live(), allAuto)).toEqual({ height: 'auto', fps: 'auto', codec: 'auto' });
    });
});

describe('the window', () => {
    function open(over = {}) {
        const root = document.createElement('div');
        document.body.appendChild(root);
        const onApply = vi.fn();
        const onClose = vi.fn();
        openLiveSettings({ root, settings: live(), ...ALL, onApply, onClose, ...over });
        return { root, onApply, onClose };
    }
    const overlays = () => document.querySelectorAll('.live-settings-overlay');
    const submit = () =>
        document
            .querySelector('.live-settings-overlay form')
            .dispatchEvent(new Event('submit', { cancelable: true }));

    it('shows what the stream runs on, and takes the keyboard', () => {
        const { root } = open();
        const at = (n) => root.querySelector(`[name="${n}"]`).value;
        expect([at('height'), at('fps'), at('mbps'), at('codec')]).toEqual([
            '1080',
            '60',
            '40',
            'hevc',
        ]);
        expect(StreamView.isLocalKeyboardTarget(document.activeElement)).toBe(true);
    });

    it('applies what changed, and closes', () => {
        const { root, onApply, onClose } = open();
        root.querySelector('[name="height"]').value = '720';
        submit();
        expect(onApply).toHaveBeenCalledWith({ height: 720 });
        expect(onClose).toHaveBeenCalledTimes(1);
        expect(overlays()).toHaveLength(0);
    });

    it('applies nothing when nothing changed, nor on Cancel or Escape', () => {
        const { onApply } = open();
        submit();
        open({ onApply });
        document.querySelector('[data-close]').click();
        open({ onApply });
        document.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape' }));
        expect(overlays()).toHaveLength(0);
        expect(onApply).not.toHaveBeenCalled();
    });
});

describe('applying to the live stream', () => {
    const KEYS = [
        'streamView',
        '_lastStreamHost',
        '_lastStreamingSettings',
        '_degradeOverrides',
        '_enhancementAutoForced',
        '_standbyView',
        '_standbyLaunching',
        '_relaunching',
        '_transportIndex',
        '_liveChangePending',
        '_sizeFollowsScreen',
        '_fpsAuto',
        '_codecAuto',
        '_climbBack',
        '_lastDegradeTime',
        '_originalStreamHeight',
        '_liveQuality',
        '_autoResolution',
        '_autoCeiling',
        '_liveChoice',
        '_launchCalls',
    ];
    let saved;
    let relaunch;
    let toast;

    beforeEach(() => {
        saved = Object.fromEntries(KEYS.map((k) => [k, MoonlightApp[k]]));
        Object.assign(MoonlightApp, {
            streamView: { sendClientBitrate: vi.fn(), hasActiveShare: () => false },
            _lastStreamHost: { uuid: 'u', backendType: '' },
            _lastStreamingSettings: live(),
            _degradeOverrides: {},
            _enhancementAutoForced: false,
            _standbyView: null,
            _standbyLaunching: false,
            _relaunching: false,
            _transportIndex: 2,
            _fpsAuto: false,
            _codecAuto: false,
            _autoResolution: 'auto-balanced',
            _autoCeiling: null,
        });
        relaunch = vi.spyOn(MoonlightApp, '_qualityRelaunch').mockImplementation(() => {});
        toast = vi.spyOn(Toast, 'info').mockImplementation(() => {});
    });

    afterEach(() => {
        Object.assign(MoonlightApp, saved);
        localStorage.clear();
    });

    const settings = () => MoonlightApp._lastStreamingSettings;

    it('relaunches once, on the same transport, by hand', () => {
        MoonlightApp._applyLiveSettings({ height: 720, fps: 30, mbps: 10 });
        expect(settings()).toMatchObject({
            stream_height: 720,
            stream_resolution: 'fixed',
            stream_fps: 30,
            stream_bitrate: 10000,
            stream_bitrate_auto: false,
        });
        expect(relaunch).toHaveBeenCalledTimes(1);
        expect(relaunch).toHaveBeenCalledWith(2, { byHand: true });
    });

    const KEY = 'mw-streaming-settings';
    const kept = () => JSON.parse(localStorage.getItem(KEY));

    it('keeps the choice in this browser once a picture came with it, not before', () => {
        localStorage.setItem(
            KEY,
            JSON.stringify({ stream_preset: 'balanced', mute_host_audio: 1 }),
        );
        MoonlightApp._applyLiveSettings({ height: 720, mbps: 10 });
        expect(kept()).toEqual({ stream_preset: 'balanced', mute_host_audio: 1 });
        const sv = {};
        MoonlightApp._wireLiveView(sv);
        sv.onLive();
        expect(kept()).toMatchObject({
            stream_preset: 'custom',
            stream_resolution: 'fixed',
            stream_height: 720,
            stream_bitrate_auto: false,
            stream_bitrate: 10000,
            mute_host_audio: 1,
        });
        // Once: a later picture writes nothing over what Settings may hold by then.
        localStorage.setItem(KEY, '{"stream_preset":"quality"}');
        sv.onLive();
        expect(kept()).toEqual({ stream_preset: 'quality' });
    });

    it('does not keep a choice whose stream never showed', async () => {
        localStorage.setItem(KEY, '{"stream_preset":"balanced"}');
        MoonlightApp._applyLiveSettings({ codec: 'av1' });
        // The decoder gave up: the fallback launch, here one that is ignored.
        const state = MoonlightApp.state;
        MoonlightApp.state = 'streaming';
        vi.spyOn(console, 'warn').mockImplementation(() => {});
        await MoonlightApp.launchApp({ uuid: 'u' }, { name: 'Desktop' }, 'h264');
        MoonlightApp.state = state;
        MoonlightApp._keepLiveChoice();
        expect(kept()).toEqual({ stream_preset: 'balanced' });
    });

    it('an automatic bitrate follows the new size; a named one stays', () => {
        MoonlightApp._applyLiveSettings({ height: 720 });
        expect(settings().stream_bitrate).toBe(40000);
        MoonlightApp._applyLiveSettings({ mbps: 'auto' });
        const at720 = settings().stream_bitrate;
        MoonlightApp._applyLiveSettings({ height: 1440 });
        expect(settings().stream_bitrate).toBeGreaterThan(at720);
    });

    it('what is named outranks what congestion had brought down, the rest stays', () => {
        settings().stream_bitrate_auto = true;
        MoonlightApp._degradeOverrides = { stream_height: 720, stream_fps: 60 };
        MoonlightApp._applyLiveSettings({ height: 1440 });
        expect(MoonlightApp._degradeOverrides).toEqual({ stream_fps: 60 });
    });

    it('H.264 drops HDR and 4:4:4, which it would carry in a form few decode', () => {
        MoonlightApp._applyLiveSettings({ codec: 'h264' });
        expect(settings()).toMatchObject({
            video_codec: 'h264',
            codec_auto: false,
            hdr_enabled: false,
            chroma_444_enabled: false,
        });
    });

    it('goes back to the Auto the launch had for the resolution', () => {
        MoonlightApp._applyLiveSettings({ height: 720 });
        expect(settings().stream_resolution).toBe('fixed');
        MoonlightApp._applyLiveSettings({ height: 'auto' });
        expect(settings().stream_resolution).toBe('auto-balanced');
        expect(settings().stream_height).toBeGreaterThan(720);
    });

    it('Auto frame rate and codec are resolved, and marked as Auto', async () => {
        settings().stream_fps = 30;
        settings().video_codec = 'av1';
        await MoonlightApp._applyLiveSettings({ fps: 'auto', codec: 'auto' });
        expect(MoonlightApp._fpsAuto).toBe(true);
        expect(settings().stream_fps).not.toBe(30);
        expect(settings().stream_fps).not.toBe('auto');
        expect(MoonlightApp._codecAuto).toBe(true);
        expect(settings()).toMatchObject({ video_codec: 'hevc', codec_auto: true });
        expect(relaunch).toHaveBeenCalledTimes(1);
        await MoonlightApp._applyLiveSettings({ fps: 90, codec: 'h264' });
        expect(MoonlightApp._fpsAuto).toBe(false);
        expect(MoonlightApp._codecAuto).toBe(false);
        expect(settings()).toMatchObject({ stream_fps: 90, video_codec: 'h264' });
    });

    it("moves a bitrate alone on the native host's encoder, without a relaunch", () => {
        MoonlightApp._lastStreamHost = { uuid: 'u', backendType: 'native' };
        MoonlightApp._applyLiveSettings({ mbps: 20 });
        expect(MoonlightApp.streamView.sendClientBitrate).toHaveBeenCalledWith(20000);
        expect(relaunch).not.toHaveBeenCalled();
    });

    it('changes nothing while another change is on its way', () => {
        MoonlightApp._relaunching = true;
        MoonlightApp._applyLiveSettings({ height: 720 });
        expect(settings()).toEqual(live());
        expect(relaunch).not.toHaveBeenCalled();
        expect(toast).toHaveBeenCalledTimes(1);
    });

    it('a share does not hold back what the owner chooses', () => {
        relaunch.mockRestore();
        const legacy = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        MoonlightApp.streamView.hasActiveShare = () => true;
        MoonlightApp._applyLiveSettings({ height: 720 });
        expect(legacy).toHaveBeenCalledTimes(1);
        MoonlightApp._qualityRelaunch(0);
        expect(legacy).toHaveBeenCalledTimes(1);
    });
});

describe('the button on the bar', () => {
    const P = StreamView.prototype;
    function bar(over = {}) {
        const root = document.createElement('div');
        root.innerHTML = '<div class="stream-header"><button id="btn-stream-quit"></button></div>';
        document.body.appendChild(root);
        const v = { _rootEl: root, _playerMode: false, onLiveSettings: vi.fn(), ...over };
        P._mountLiveSettingsButton.call(v);
        P._mountLiveSettingsButton.call(v);
        return { v, btns: root.querySelectorAll('#btn-stream-settings') };
    }

    it('is there once for the owner, and opens the window', () => {
        const { v, btns } = bar();
        expect(btns).toHaveLength(1);
        btns[0].click();
        expect(v.onLiveSettings).toHaveBeenCalledTimes(1);
    });

    it('is absent for a guest', () => {
        expect(bar({ _playerMode: true }).btns).toHaveLength(0);
    });
});
