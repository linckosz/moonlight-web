/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Issue #73: a browser whose own settings leave WebRTC off or relay-only (a
 * hardened Firefox) cannot use any WebRTC rung. The launch asks for the
 * WebSocket transport first where the browser reached the host directly, and
 * through the rendezvous, where that transport cannot run, it says why before
 * /start: nothing is started on the host, and nothing is quit there either (a
 * game left running must survive a browser that could not have streamed).
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

const tunnel = { on: false };
vi.mock('../js/net/tunnelBridge.js', async (importOriginal) => {
    const real = await importOriginal();
    return { ...real, isTunnelMode: () => tunnel.on, pageCameThroughTunnel: () => tunnel.on };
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

function probeSays(limit) {
    vi.spyOn(MoonlightApp, '_probeUdpCached').mockImplementation(async () => {
        MoonlightApp._udpProbeCache = { at: Date.now(), verdict: limit ? false : true, limit };
        return limit ? false : true;
    });
}

describe('a launch from a browser whose WebRTC is off or relay-only', () => {
    let saved;
    let launch;
    let quit;

    beforeEach(() => {
        saved = { ...MoonlightApp };
        localStorage.clear();
        document.body.innerHTML = '<div id="app"></div>';
        for (const m of ['log', 'info', 'warn', 'error'])
            vi.spyOn(console, m).mockImplementation(() => {});
        for (const m of ['error', 'info', 'warning', 'success'])
            vi.spyOn(Toast, m).mockImplementation(() => {});
        vi.spyOn(Toast, 'dismissAll').mockImplementation(async () => {});
        vi.spyOn(MoonlightApp, 'transition').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_enterLaunchFullscreen').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_startStreamView').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_noteLiveQuality').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_onStreamingQuit').mockImplementation(() => {});
        vi.spyOn(BackendClient, 'getStreamingSettings').mockResolvedValue({ viewer_lan: false });
        quit = vi.spyOn(BackendClient, 'quitApp').mockResolvedValue({});
        MoonlightApp.state = 'app_list';
        MoonlightApp._udpProbeCache = null;
        tunnel.on = false;
        MoonlightApp.hostListView = {
            confirmAppExists: vi.fn(async () => true),
            clearLaunching: vi.fn(),
            start: vi.fn(),
            stop: vi.fn(),
        };
    });
    afterEach(() => {
        vi.restoreAllMocks();
        Object.assign(MoonlightApp, saved);
        localStorage.clear();
        document.body.innerHTML = '';
    });

    function replies(chain, extra = {}) {
        launch = vi.spyOn(BackendClient, 'launchApp').mockResolvedValue({
            status: 'streaming',
            transport_chain: chain,
            transport_index: 0,
            ...extra,
        });
    }

    async function start() {
        await MoonlightApp.launchApp(
            new Host(NATIVE),
            { id: 1, name: 'Desktop' },
            undefined,
            undefined,
            {
                skipSelfStreamWarn: true,
                runningChecked: true,
            },
        );
        await vi.waitFor(() => expect(launch).toHaveBeenCalled());
    }

    it('streams over wss where the backend keeps it, and says why', async () => {
        probeSays('relay-only');
        replies(['wss', 'webrtc-dc-tcp']);
        await start();
        expect(launch.mock.calls[0][2].transport_mode).toBe('wss');
        expect(quit).not.toHaveBeenCalled();
        expect(Toast.error).not.toHaveBeenCalled();
        expect(MoonlightApp._startStreamView).toHaveBeenCalled();
        expect(Toast.warning).toHaveBeenCalled();
    });

    for (const limit of ['off', 'relay-only'])
        it(
            'through the rendezvous (' + limit + '): says why, starts nothing, quits nothing',
            async () => {
                tunnel.on = true;
                probeSays(limit);
                replies(['webrtc-media-udp', 'webrtc-dc-tcp']);
                await MoonlightApp.launchApp(
                    new Host(NATIVE),
                    { id: 1, name: 'Desktop' },
                    undefined,
                    undefined,
                    { skipSelfStreamWarn: true, runningChecked: true },
                );
                await vi.waitFor(() =>
                    expect(Toast.error).toHaveBeenCalledWith(expect.any(String), { sticky: true }),
                );
                expect(launch).not.toHaveBeenCalled();
                expect(quit).not.toHaveBeenCalled();
                expect(MoonlightApp._startStreamView).not.toHaveBeenCalled();
            },
        );

    it('leaves the transport alone for a browser whose WebRTC is whole', async () => {
        probeSays(null);
        replies(['webrtc-media-udp', 'webrtc-dc-tcp']);
        await start();
        expect(launch.mock.calls[0][2].transport_mode).toBeUndefined();
        expect(quit).not.toHaveBeenCalled();
        expect(MoonlightApp._startStreamView).toHaveBeenCalled();
    });
});
