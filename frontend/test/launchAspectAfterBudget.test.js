/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Quality on a 16:10 screen at 120 Hz, a native 16:9 host: the pixel budget
 * cut Auto's 2216:1440 box to 1920:1080,
 * but the launch then wrote the box's shape back over it, so the host was asked
 * 1080 lines at 2216:1440 — a 1662x1080 box — and streamed 1662x934 of its
 * 16:9 picture in it. The shape the host is asked is the one the budget left.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

vi.mock('../js/util/RefreshRate.js', async (importOriginal) => {
    const real = await importOriginal();
    return { ...real, autoFps: () => 120, measuredFps: () => 120 };
});

const { MoonlightApp } = await import('../js/app.js');
const { Host } = await import('../js/models/Host.js');
const { BackendClient } = await import('../js/api/BackendClient.js');
const { Toast } = await import('../js/ui/Toast.js');

const NATIVE = {
    uuid: 'host-native',
    name: 'Native host',
    state: 'online',
    pairState: 'paired',
    backendType: 'native',
};

describe('the shape a launch asks of a native host', () => {
    let saved;
    let screenWas;
    let dprWas;

    beforeEach(() => {
        saved = { ...MoonlightApp };
        localStorage.clear();
        document.body.innerHTML = '<div id="app"></div>';
        screenWas = Object.getOwnPropertyDescriptor(window, 'screen');
        dprWas = window.devicePixelRatio;
        Object.defineProperty(window, 'screen', {
            value: { width: 1800, height: 1169 },
            configurable: true,
        });
        window.devicePixelRatio = 2;
        for (const m of ['log', 'info', 'warn', 'error'])
            vi.spyOn(console, m).mockImplementation(() => {});
        vi.spyOn(Toast, 'error').mockImplementation(() => {});
        vi.spyOn(Toast, 'info').mockImplementation(() => {});
        vi.spyOn(Toast, 'warning').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, 'transition').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_enterLaunchFullscreen').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_probeUdpCached').mockImplementation(async () => null);
        vi.spyOn(MoonlightApp, '_onStreamingQuit').mockImplementation(() => {});
        vi.spyOn(BackendClient, 'getStreamingSettings').mockResolvedValue({ viewer_lan: true });
        MoonlightApp.state = 'app_list';
        MoonlightApp.hostListView = {
            confirmAppExists: vi.fn(async () => true),
            clearLaunching: vi.fn(),
            start: vi.fn(),
        };
        localStorage.setItem(
            'mw-streaming-settings',
            JSON.stringify({
                video_codec: 'hevc',
                stream_fps: 0,
                stream_bitrate_auto: true,
                stream_resolution: 'auto',
                stream_preset: 'quality',
                video_enhancement: 'on',
                hdr_enabled: false,
            }),
        );
        localStorage.setItem('mw_codec_auto', '1');
    });
    afterEach(() => {
        vi.restoreAllMocks();
        Object.assign(MoonlightApp, saved);
        if (screenWas) Object.defineProperty(window, 'screen', screenWas);
        window.devicePixelRatio = dprWas;
        localStorage.clear();
        document.body.innerHTML = '';
    });

    it("is the budget's, not Auto's box: 1080 lines at 1920:1080", async () => {
        const launch = vi
            .spyOn(BackendClient, 'launchApp')
            .mockRejectedValue(Object.assign(new Error('stop here'), { statusCode: 400 }));
        await MoonlightApp.launchApp(
            new Host(NATIVE),
            { id: 1, name: 'Display 1' },
            undefined,
            undefined,
            { skipSelfStreamWarn: true, runningChecked: true },
        );
        await vi.waitFor(() => expect(launch).toHaveBeenCalled());
        const asked = launch.mock.calls[0][2];
        expect(asked.stream_fps).toBe(120);
        expect(asked.stream_height).toBe(1080);
        expect(asked.stream_aspect).toBe('1920:1080');
        expect(asked.stream_fit_box).toBe(true);
    });
});
