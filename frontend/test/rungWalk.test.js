/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Where the transport chain goes next. A browser with WebRTC and no
 * VideoDecoder only sees a picture on a MediaTrack rung (webrtc-media-*): the
 * DataChannel and WebSocket rungs decode with WebCodecs, so the chain walks
 * past them from its first failure on. Any other browser, and a TV on plain
 * HTTP, walk the whole chain.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { MoonlightApp } from '../js/app.js';
import { Toast } from '../js/ui/Toast.js';
import { t } from '../js/i18n/i18n.js';
import { isMediaRung, usableRung } from '../js/util/RungWalk.js';

const FIVE = ['webrtc-media-udp', 'webrtc-media-tcp', 'webrtc-dc-udp', 'webrtc-dc-tcp', 'wss'];

class FakePc {}
class FakeDecoder {}

describe('the next usable rung', () => {
    it('is the very next one when every rung will do', () => {
        expect(usableRung(FIVE, 1)).toBe(1);
        expect(usableRung(FIVE, 4)).toBe(4);
        expect(usableRung(FIVE, 5)).toBe(5);
    });

    it('is the next MediaTrack rung when only those will do', () => {
        expect(usableRung(FIVE, 0, { mediaOnly: true })).toBe(0);
        expect(usableRung(FIVE, 1, { mediaOnly: true })).toBe(1);
        expect(usableRung(FIVE, 2, { mediaOnly: true })).toBe(5);
        expect(
            usableRung(['webrtc-dc-udp', 'wss', 'webrtc-media-tcp'], 0, { mediaOnly: true }),
        ).toBe(2);
    });

    it('is past the end of an empty or missing chain', () => {
        expect(usableRung([], 0, { mediaOnly: true })).toBe(0);
        expect(usableRung(undefined, 0)).toBe(0);
        expect(usableRung(null, 3, { mediaOnly: true })).toBe(3);
    });

    it('knows a MediaTrack rung by its name', () => {
        expect(isMediaRung('webrtc-media-udp')).toBe(true);
        expect(isMediaRung('webrtc-media-tcp')).toBe(true);
        for (const m of ['webrtc-dc-udp', 'webrtc-dc-tcp', 'wss', '', undefined])
            expect(isMediaRung(m), String(m)).toBe(false);
    });
});

const FIELDS = [
    'streamView',
    '_nav',
    '_lastStreamHost',
    '_transportIndex',
    '_transportChain',
    '_launchRetried',
    '_firstTransportRetried',
    '_startupAborted',
    '_standbyView',
    '_climbBack',
    '_viewerOnLan',
    '_udpFailedHere',
    '_plainHttpTv',
];

describe('a failed rung in a browser without a VideoDecoder', () => {
    let saved;
    let relaunch;
    let ended;

    beforeEach(() => {
        saved = Object.fromEntries(FIELDS.map((f) => [f, MoonlightApp[f]]));
        for (const m of ['warn', 'log', 'error']) vi.spyOn(console, m).mockImplementation(() => {});
        vi.spyOn(Toast, 'error').mockImplementation(() => {});
        vi.spyOn(Toast, 'warning').mockImplementation(() => {});
        relaunch = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        ended = vi.spyOn(MoonlightApp, '_endAfterFailedLaunch').mockImplementation(() => {});
        vi.stubGlobal('RTCPeerConnection', FakePc);
        vi.stubGlobal('VideoDecoder', undefined);
        Object.assign(MoonlightApp, {
            streamView: { _firstFrameRendered: false, quit: vi.fn(async () => {}) },
            _nav: { ...(MoonlightApp._nav || {}), overlay: 'streaming' },
            _lastStreamHost: { uuid: 'h1' },
            _transportChain: FIVE,
            _transportIndex: 0,
            _launchRetried: false,
            _firstTransportRetried: true,
            _startupAborted: false,
            _standbyView: null,
            _climbBack: null,
            _viewerOnLan: true,
            _udpFailedHere: false,
            _plainHttpTv: false,
        });
    });

    afterEach(() => {
        vi.unstubAllGlobals();
        vi.restoreAllMocks();
        Object.assign(MoonlightApp, saved);
    });

    it('goes on to the next MediaTrack rung', () => {
        MoonlightApp._onTransportFailed('ICE failed');
        expect(relaunch).toHaveBeenCalledWith(1);
        expect(ended).not.toHaveBeenCalled();
    });

    it('ends after the last MediaTrack rung, without the DataChannel or wss rungs', () => {
        MoonlightApp._transportIndex = 1;
        MoonlightApp._onTransportFailed('no_video');
        expect(relaunch).not.toHaveBeenCalled();
        expect(Toast.error).toHaveBeenCalledWith(t('transport.allFailed'));
        expect(ended).toHaveBeenCalledOnce();
    });

    it('skips the same rungs when a launch fails after a transport failure', () => {
        MoonlightApp._transportChain = [
            'webrtc-dc-tcp',
            'webrtc-dc-udp',
            'wss',
            'webrtc-media-tcp',
        ];
        MoonlightApp._launchRetried = true;
        MoonlightApp._onTransportFailed('launch_failed');
        expect(relaunch).toHaveBeenCalledWith(3);

        relaunch.mockClear();
        MoonlightApp._transportChain = FIVE;
        MoonlightApp._transportIndex = 1;
        MoonlightApp._onTransportFailed('launch_failed');
        expect(relaunch).not.toHaveBeenCalled();
        expect(ended).toHaveBeenCalledOnce();
    });

    it('walks every rung where there is a VideoDecoder', () => {
        vi.stubGlobal('VideoDecoder', FakeDecoder);
        MoonlightApp._transportIndex = 1;
        MoonlightApp._onTransportFailed('no_video');
        expect(relaunch).toHaveBeenCalledWith(2);
        expect(ended).not.toHaveBeenCalled();
    });

    it('walks every rung where there is no WebRTC either', () => {
        vi.stubGlobal('RTCPeerConnection', undefined);
        MoonlightApp._transportIndex = 1;
        MoonlightApp._onTransportFailed('no_video');
        expect(relaunch).toHaveBeenCalledWith(2);
    });

    it('leaves a TV on plain HTTP walking its whole chain', () => {
        MoonlightApp._plainHttpTv = true;
        MoonlightApp._transportIndex = 1;
        MoonlightApp._onTransportFailed('no_video');
        expect(relaunch).toHaveBeenCalledWith(2);
    });
});
