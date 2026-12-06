/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * What /start is asked by a browser without WebCodecs (a hardened Firefox):
 * its own WebRTC video, webrtc-media-udp, in H.264 without HDR or 4:4:4,
 * whatever codec was chosen, after every codec step of the launch. A browser
 * with a VideoDecoder sends its usual request.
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

const KEYS = ['video_codec', 'hdr_enabled', 'chroma_444_enabled', 'transport_mode'];

function probeSays(limit) {
    vi.spyOn(MoonlightApp, '_probeUdpCached').mockImplementation(async () => {
        MoonlightApp._udpProbeCache = { at: Date.now(), verdict: limit ? false : true, limit };
        return limit ? false : true;
    });
}

class FakePc {}
class FakeDecoder {}

describe('a launch from a browser without WebCodecs', () => {
    let saved;
    let launch;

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
        vi.spyOn(BackendClient, 'quitApp').mockResolvedValue({});
        launch = vi.spyOn(BackendClient, 'launchApp').mockResolvedValue({
            status: 'streaming',
            transport_chain: ['webrtc-media-udp', 'webrtc-media-tcp', 'webrtc-dc-udp'],
            transport_index: 0,
        });
        MoonlightApp.state = 'app_list';
        MoonlightApp._udpProbeCache = null;
        tunnel.on = false;
        MoonlightApp.hostListView = {
            confirmAppExists: vi.fn(async () => true),
            clearLaunching: vi.fn(),
            start: vi.fn(),
            stop: vi.fn(),
        };
        // WebRTC is there; WebCodecs is not, unless a test puts it back
        vi.stubGlobal('RTCPeerConnection', FakePc);
        vi.stubGlobal('VideoDecoder', undefined);
    });
    afterEach(() => {
        vi.unstubAllGlobals();
        vi.restoreAllMocks();
        Object.assign(MoonlightApp, saved);
        localStorage.clear();
        document.body.innerHTML = '';
    });

    async function asked(stored) {
        if (stored) localStorage.setItem('mw-streaming-settings', JSON.stringify(stored));
        await MoonlightApp.launchApp(
            new Host(NATIVE),
            { id: 1, name: 'Desktop' },
            undefined,
            undefined,
            { skipSelfStreamWarn: true, runningChecked: true },
        );
        await vi.waitFor(() => expect(launch).toHaveBeenCalled());
        const body = launch.mock.calls[0][2];
        return Object.fromEntries(KEYS.map((k) => [k, body[k]]));
    }

    const OWN_VIDEO = {
        video_codec: 'h264',
        hdr_enabled: false,
        chroma_444_enabled: false,
        transport_mode: 'webrtc-media-udp',
    };

    it('asks its own WebRTC video in H.264 for Auto', async () => {
        probeSays(null);
        expect(await asked({ video_codec: 'auto' })).toEqual(OWN_VIDEO);
    });

    it('asks the same over a codec chosen by hand, HDR and 4:4:4 ticked', async () => {
        probeSays(null);
        expect(
            await asked({ video_codec: 'hevc', hdr_enabled: true, chroma_444_enabled: true }),
        ).toEqual(OWN_VIDEO);
    });

    it('asks the same through the rendezvous', async () => {
        tunnel.on = true;
        probeSays(null);
        expect(await asked({ video_codec: 'auto' })).toEqual(OWN_VIDEO);
    });

    it('leaves the #73 rule last on its own network: wss, still in H.264', async () => {
        probeSays('relay-only');
        expect(await asked({ video_codec: 'auto' })).toEqual({
            ...OWN_VIDEO,
            transport_mode: 'wss',
        });
    });

    it('sends its usual request where there is a VideoDecoder', async () => {
        probeSays(null);
        const without = await asked({ video_codec: 'hevc' });
        launch.mockClear();
        vi.stubGlobal('VideoDecoder', FakeDecoder);
        MoonlightApp._udpProbeCache = null;
        const withDecoder = await asked({ video_codec: 'hevc' });
        expect(without.transport_mode).toBe('webrtc-media-udp');
        expect(withDecoder.transport_mode).toBeUndefined();
        expect(withDecoder.video_codec).toBe('hevc');
        expect(withDecoder.hdr_enabled).not.toBe(true);
    });

    it('sends its usual request where WebRTC itself is missing', async () => {
        vi.stubGlobal('RTCPeerConnection', undefined);
        probeSays(null);
        const body = await asked({ video_codec: 'hevc' });
        expect(body.transport_mode).toBeUndefined();
        expect(body.video_codec).toBe('hevc');
    });
});
