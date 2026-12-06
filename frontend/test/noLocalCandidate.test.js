/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * A browser that signals no candidate at all: no host one (a privacy
 * setting), no reflexive one (the host gave no STUN server, its plan for a
 * browser on its own network), and so no TCP one either. No rung can pair: a
 * "-tcp" rung ends at the end of its gathering, like a "-udp" one, and the
 * chain ends on words about the browser, not the path. A count the page could
 * not read, or a connected pair, never ends a rung.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { MoonlightApp } from '../js/app.js';
import { StreamView } from '../js/ui/StreamView.js';
import { Toast } from '../js/ui/Toast.js';
import { t } from '../js/i18n/i18n.js';
import { WebRtcMedia } from '../js/api/WebRtcMedia.js';
import { WebRtcDataChannel } from '../js/api/WebRtcDataChannel.js';
import { chainEndKey } from '../js/util/NoWebCodecs.js';
import {
    LocalUdpCount,
    NO_LOCAL_CANDIDATE,
    NO_LOCAL_UDP,
    endsForNoLocalCandidate,
    isLocalCandidate,
} from '../js/util/LocalUdp.js';

const LOCALES = join(dirname(fileURLToPath(import.meta.url)), '..', 'locales');

// Documentation addresses only.
const HOST = 'candidate:1 1 udp 2122260223 192.0.2.10 54321 typ host generation 0';
const MDNS =
    'candidate:2 1 UDP 2122187007 4f3c2a1e-0d6b-4c55-9b1e-7a0b5e2f1d3c.local 50123 typ host';
const SRFLX =
    'candidate:3 1 udp 1686052607 203.0.113.7 61000 typ srflx raddr 0.0.0.0 rport 0 generation 0';
const PRFLX = 'candidate:4 1 udp 1845501695 192.0.2.11 50000 typ prflx';
const RELAY =
    'candidate:5 1 udp 41885439 198.51.100.3 3478 typ relay raddr 203.0.113.7 rport 61000';
const TCP_ACTIVE = 'candidate:6 1 tcp 1518280447 192.0.2.10 9 typ host tcptype active';

describe('a candidate of the browser, of any protocol', () => {
    it('is a host (mDNS too), reflexive or TCP one', () => {
        for (const c of [HOST, MDNS, SRFLX, PRFLX, TCP_ACTIVE, `a=${HOST}`])
            expect(isLocalCandidate(c), c).toBe(true);
        expect(isLocalCandidate({ candidate: TCP_ACTIVE })).toBe(true);
    });

    it('is never a relay, an empty line or no candidate at all', () => {
        for (const c of [RELAY, '', '   ', null, undefined, { candidate: '' }])
            expect(isLocalCandidate(c), String(c)).toBe(false);
        expect(isLocalCandidate({ type: 'relay', candidate: HOST })).toBe(false);
    });

    it("is read from the browser's own type first", () => {
        expect(isLocalCandidate({ type: 'host', candidate: RELAY })).toBe(true);
        expect(isLocalCandidate({ type: 'srflx' })).toBe(true);
    });

    it('counts a line it cannot read, so that no rung ends on it', () => {
        expect(isLocalCandidate('candidate:garbled')).toBe(true);
        expect(isLocalCandidate({ candidate: 'something else' })).toBe(true);
    });
});

describe('the count of one connection, of all its candidates', () => {
    it('counts TCP ones too, and nothing after the end', () => {
        const c = new LocalUdpCount();
        c.see({ candidate: TCP_ACTIVE });
        c.see({ candidate: RELAY });
        c.see({ candidate: '' });
        expect(c.see(null)).toBe(true);
        c.see({ candidate: HOST });
        expect(c.count).toBe(0);
        expect(c.any).toBe(1);
    });

    it('is none for a browser that signals nothing', () => {
        const c = new LocalUdpCount();
        c.see({ candidate: '' });
        c.see(null);
        expect([c.count, c.any]).toEqual([0, 0]);
    });
});

describe('a rung that ends for want of any candidate', () => {
    it('is a "-udp" or "-tcp" rung, not connected, with none', () => {
        for (const mode of [
            'webrtc-media-udp',
            'webrtc-media-tcp',
            'webrtc-dc-udp',
            'webrtc-dc-tcp',
        ])
            expect(endsForNoLocalCandidate({ mode, connected: false, any: 0 }), mode).toBe(true);
    });

    it('is never wss, a connected one, one with a candidate, or one with no count', () => {
        const no = [
            { mode: 'wss', connected: false, any: 0 },
            { mode: 'webrtc-media-tcp', connected: true, any: 0 },
            { mode: 'webrtc-media-tcp', connected: false, any: 1 },
            { mode: 'webrtc-media-tcp', connected: false, any: undefined },
            { mode: 'webrtc-dc-udp', connected: false },
            { mode: 'auto', connected: false, any: 0 },
            { mode: undefined, connected: false, any: 0 },
        ];
        for (const at of no) expect(endsForNoLocalCandidate(at), JSON.stringify(at)).toBe(false);
    });
});

class FakePc {
    constructor() {
        this.iceConnectionState = 'new';
        this.iceGatheringState = 'gathering';
    }
    createDataChannel(label) {
        return { label, readyState: 'connecting', close() {} };
    }
    close() {}
}

describe.each([
    ['WebRtcMedia', () => new WebRtcMedia('wss://host.invalid/ws')],
    ['WebRtcDataChannel', () => new WebRtcDataChannel('wss://host.invalid/ws')],
])('%s at the end of its gathering', (_name, make) => {
    function transport() {
        vi.stubGlobal('RTCPeerConnection', FakePc);
        const tr = make();
        tr._createPeerConnection();
        const told = [];
        tr.onGatheringEnd = (...args) => told.push(args);
        return { tr, told };
    }

    beforeEach(() => {
        for (const m of ['warn', 'log', 'error']) vi.spyOn(console, m).mockImplementation(() => {});
    });
    afterEach(() => {
        vi.unstubAllGlobals();
        vi.restoreAllMocks();
    });

    it('says how many candidates it signalled in all', () => {
        const { tr, told } = transport();
        tr.pc.onicecandidate({ candidate: { candidate: TCP_ACTIVE } });
        tr.pc.onicecandidate({ candidate: null });
        expect(told).toEqual([[0, false, 1]]);
    });

    it('says none when the browser signalled none', () => {
        const { tr, told } = transport();
        tr.pc.iceGatheringState = 'complete';
        tr.pc.onicegatheringstatechange();
        expect(told).toEqual([[0, false, 0]]);
    });
});

describe('StreamView at the end of a rung’s gathering, with no candidate', () => {
    function view(mode, over = {}) {
        const v = Object.create(StreamView.prototype);
        Object.assign(v, {
            webrtc: { connect() {} },
            _transport: mode.startsWith('webrtc-media') ? 'webrtc-media' : 'webrtc',
            _transportMode: mode,
            _nativeAudio: true,
            _everConnected: false,
            _quitting: false,
            _manualQuitting: false,
            _connectionFailureReported: false,
            onConnectionFailed: vi.fn(),
            ...over,
        });
        StreamView.prototype.setupWebRtc.call(v);
        return v;
    }

    beforeEach(() => {
        vi.useFakeTimers();
        for (const m of ['warn', 'log', 'error']) vi.spyOn(console, m).mockImplementation(() => {});
    });
    afterEach(() => {
        vi.useRealTimers();
        vi.restoreAllMocks();
    });

    it('hands a "-tcp" or "-udp" rung to the chain at once', () => {
        for (const mode of ['webrtc-media-tcp', 'webrtc-dc-tcp', 'webrtc-media-udp']) {
            const v = view(mode);
            const failed = v.onConnectionFailed;
            v.webrtc.onGatheringEnd(0, false, 0);
            vi.runAllTimers();
            expect(failed, mode).toHaveBeenCalledWith(NO_LOCAL_CANDIDATE);
        }
    });

    it('keeps the UDP reason when the browser has a candidate, TCP only', () => {
        const v = view('webrtc-media-udp');
        const failed = v.onConnectionFailed;
        v.webrtc.onGatheringEnd(0, false, 1);
        vi.runAllTimers();
        expect(failed).toHaveBeenCalledWith(NO_LOCAL_UDP);
    });

    it('leaves a connected rung, a rung with a candidate, or a count it lacks, to its ICE time', () => {
        for (const [mode, args, over] of [
            ['webrtc-media-tcp', [0, true, 0], {}],
            ['webrtc-media-tcp', [0, false, 1], {}],
            ['webrtc-media-tcp', [0, false], {}],
            ['webrtc-media-tcp', [0, false, 0], { _everConnected: true }],
            ['webrtc-media-tcp', [0, false, 0], { _quitting: true }],
        ]) {
            const v = view(mode, over);
            const failed = v.onConnectionFailed;
            v.webrtc.onGatheringEnd(...args);
            vi.runAllTimers();
            expect(failed, JSON.stringify(args)).not.toHaveBeenCalled();
        }
    });
});

describe('the words at the end of a chain with no candidate', () => {
    const DC = ['webrtc-dc-udp', 'webrtc-dc-tcp'];
    it("are the browser's when every failed rung had none", () => {
        expect(chainEndKey(NO_LOCAL_CANDIDATE, DC, 1, { noCandidate: true })).toBe(
            'transport.noCandidate',
        );
        expect(chainEndKey('ICE failed', DC, 1, { noCandidate: true })).toBe(
            'transport.noCandidate',
        );
    });

    it("are the transports' otherwise, and the decoder's first", () => {
        expect(chainEndKey(NO_LOCAL_CANDIDATE, DC, 1, { noCandidate: false })).toBe(
            'transport.allFailed',
        );
        expect(chainEndKey(NO_LOCAL_CANDIDATE, DC, 1)).toBe('transport.allFailed');
        expect(chainEndKey('decoder_unsupported', DC, 1, { noCandidate: true })).toBe(
            'transport.noDecoder',
        );
    });

    it('are written in every language', () => {
        for (const loc of ['en', 'fr', 'tr', 'zh']) {
            const words = JSON.parse(readFileSync(join(LOCALES, `${loc}.json`), 'utf8')).transport
                .noCandidate;
            expect(typeof words, loc).toBe('string');
            expect(words.length, loc).toBeGreaterThan(20);
        }
    });
});

describe('a launch where no rung had a candidate', () => {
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
        '_noLocalUdp',
        '_noCandidateAtAll',
    ];
    const MEDIA = ['webrtc-media-udp', 'webrtc-media-tcp'];
    let saved;
    let relaunch;
    let ended;

    beforeEach(() => {
        saved = Object.fromEntries(FIELDS.map((f) => [f, MoonlightApp[f]]));
        localStorage.removeItem('mw_udp_failed');
        for (const m of ['warn', 'log', 'error']) vi.spyOn(console, m).mockImplementation(() => {});
        vi.spyOn(Toast, 'error').mockImplementation(() => {});
        vi.spyOn(Toast, 'warning').mockImplementation(() => {});
        relaunch = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        ended = vi.spyOn(MoonlightApp, '_endAfterFailedLaunch').mockImplementation(() => {});
        Object.assign(MoonlightApp, {
            streamView: { _firstFrameRendered: false, quit: vi.fn(async () => {}) },
            _nav: { ...(MoonlightApp._nav || {}), overlay: 'streaming' },
            _lastStreamHost: { uuid: 'h1' },
            _transportChain: MEDIA,
            _transportIndex: 0,
            _launchRetried: false,
            _firstTransportRetried: false,
            _startupAborted: false,
            _standbyView: null,
            _climbBack: null,
            _viewerOnLan: true,
            _udpFailedHere: false,
            _noLocalUdp: false,
            _noCandidateAtAll: undefined,
        });
    });

    afterEach(() => {
        vi.restoreAllMocks();
        Object.assign(MoonlightApp, saved);
        localStorage.removeItem('mw_udp_failed');
    });

    it("walks on with no retry, and ends on the browser's words", () => {
        MoonlightApp._onTransportFailed(NO_LOCAL_CANDIDATE);
        expect(relaunch).toHaveBeenCalledOnce();
        expect(relaunch).toHaveBeenCalledWith(1);
        expect(MoonlightApp._noLocalUdp).toBe(true);
        expect(MoonlightApp._udpFailedHere).toBe(false);

        MoonlightApp._transportIndex = 1;
        MoonlightApp._onTransportFailed(NO_LOCAL_CANDIDATE);
        expect(Toast.error).toHaveBeenCalledWith(t('transport.noCandidate'));
        expect(ended).toHaveBeenCalledOnce();
    });

    it("keeps the transports' words when one rung failed otherwise", () => {
        MoonlightApp._onTransportFailed(NO_LOCAL_CANDIDATE);
        MoonlightApp._transportIndex = 1;
        MoonlightApp._onTransportFailed('ICE failed');
        expect(Toast.error).toHaveBeenCalledWith(t('transport.allFailed'));

        Toast.error.mockClear();
        Object.assign(MoonlightApp, { _transportIndex: 0, _noCandidateAtAll: undefined });
        MoonlightApp._onTransportFailed(NO_LOCAL_UDP);
        MoonlightApp._transportIndex = 1;
        MoonlightApp._onTransportFailed(NO_LOCAL_CANDIDATE);
        expect(Toast.error).toHaveBeenCalledWith(t('transport.allFailed'));
    });
});
