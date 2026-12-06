/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * A browser that signals no UDP candidate of its own (no host candidate, no
 * STUN given) cannot pair on a "-udp" rung. Counted per RTCPeerConnection and
 * judged when its gathering ends: the rung is handed to the chain at once, no
 * silent retry, and the other "-udp" rungs of that launch are skipped. Never
 * remembered for the host, and a launch through the link (a server-reflexive
 * candidate there) is not touched.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { MoonlightApp } from '../js/app.js';
import { StreamView } from '../js/ui/StreamView.js';
import { Toast } from '../js/ui/Toast.js';
import { WebRtcMedia } from '../js/api/WebRtcMedia.js';
import { WebRtcDataChannel } from '../js/api/WebRtcDataChannel.js';
import { usableRung } from '../js/util/RungWalk.js';
import { LocalUdpCount, NO_LOCAL_UDP, endsForNoLocalUdp, isLocalUdp } from '../js/util/LocalUdp.js';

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

describe('a UDP candidate of the browser', () => {
    it('is a host (an mDNS name too), server-reflexive or peer-reflexive one', () => {
        for (const c of [HOST, MDNS, SRFLX, PRFLX, 'a=' + HOST])
            expect(isLocalUdp(c), c).toBe(true);
        expect(isLocalUdp({ candidate: SRFLX })).toBe(true);
    });

    it('is never a relay, a TCP candidate, an empty line or no candidate at all', () => {
        for (const c of [RELAY, TCP_ACTIVE, '', '   ', null, undefined, {}, { candidate: '' }])
            expect(isLocalUdp(c), String(c)).toBe(false);
    });

    it("is read from the browser's own protocol and type first", () => {
        expect(isLocalUdp({ candidate: '', protocol: 'udp', type: 'host' })).toBe(true);
        expect(isLocalUdp({ candidate: 'odd form', protocol: 'UDP', type: 'srflx' })).toBe(true);
        expect(isLocalUdp({ candidate: HOST, protocol: 'tcp', type: 'host' })).toBe(false);
        expect(isLocalUdp({ candidate: HOST, protocol: 'udp', type: 'relay' })).toBe(false);
        // One field alone says too little: the line decides.
        expect(isLocalUdp({ candidate: TCP_ACTIVE, protocol: 'udp', type: null })).toBe(false);
        expect(isLocalUdp({ candidate: HOST, protocol: '', type: 'host' })).toBe(true);
    });

    it('counts a line it cannot read, so that no rung ends on it', () => {
        for (const c of [
            'garbage',
            'candidate:',
            'candidate 1 1 udp 2122260223 192.0.2.10 54321 typ host',
            'candidate:1 1 udp high 192.0.2.10 54321 typ host',
        ]) {
            expect(isLocalUdp(c), c).toBe(true);
            expect(isLocalUdp({ candidate: c }), c).toBe(true);
        }
    });
});

describe('the count of one connection', () => {
    it('ends on the null candidate only, once', () => {
        const n = new LocalUdpCount();
        expect(n.see({ candidate: TCP_ACTIVE })).toBe(false);
        // An end-of-candidates line, where a browser sends one: not a candidate.
        expect(n.see({ candidate: '', sdpMid: '0' })).toBe(false);
        expect(n.ended).toBe(false);
        expect(n.see(null)).toBe(true);
        expect(n.count).toBe(0);
        expect(n.see(null)).toBe(false);
        expect(n.end()).toBe(false);
    });

    it('counts what came until the end, and nothing after', () => {
        const n = new LocalUdpCount();
        n.see({ candidate: HOST });
        n.see({ candidate: RELAY });
        n.see({ candidate: SRFLX });
        expect(n.end()).toBe(true);
        n.see({ candidate: PRFLX });
        expect(n.count).toBe(2);
    });
});

describe('a rung that ends for want of a UDP candidate', () => {
    it('is a "-udp" rung, not connected, with none', () => {
        expect(endsForNoLocalUdp({ mode: 'webrtc-media-udp', connected: false, count: 0 })).toBe(
            true,
        );
        expect(endsForNoLocalUdp({ mode: 'webrtc-dc-udp', count: 0 })).toBe(true);
    });

    it('is never a TCP or wss rung, a connected one, or one with a candidate', () => {
        const no = [
            { mode: 'webrtc-media-tcp', connected: false, count: 0 },
            { mode: 'webrtc-dc-tcp', connected: false, count: 0 },
            { mode: 'wss', connected: false, count: 0 },
            { mode: 'webrtc-media-udp', connected: true, count: 0 },
            { mode: 'webrtc-media-udp', connected: false, count: 1 },
            { mode: 'auto', connected: false, count: 0 },
            { mode: undefined, connected: false, count: 0 },
        ];
        for (const at of no) expect(endsForNoLocalUdp(at), JSON.stringify(at)).toBe(false);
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
        const t = make();
        t._createPeerConnection();
        const told = [];
        t.onGatheringEnd = (count, connected) => told.push([count, connected]);
        return { t, told };
    }

    beforeEach(() => {
        for (const m of ['warn', 'log', 'error']) vi.spyOn(console, m).mockImplementation(() => {});
    });
    afterEach(() => {
        vi.unstubAllGlobals();
        vi.restoreAllMocks();
    });

    it('says how many UDP candidates it signalled, once', () => {
        const { t, told } = transport();
        t.pc.onicecandidate({ candidate: { candidate: TCP_ACTIVE } });
        t.pc.onicecandidate({ candidate: null });
        t.pc.iceGatheringState = 'complete';
        t.pc.onicegatheringstatechange();
        expect(told).toEqual([[0, false]]);
    });

    it('counts its host and reflexive candidates, on "complete" too', () => {
        const { t, told } = transport();
        t.pc.onicecandidate({ candidate: { candidate: MDNS } });
        t.pc.onicecandidate({ candidate: { candidate: SRFLX } });
        t.pc.iceConnectionState = 'connected';
        t.pc.iceGatheringState = 'complete';
        t.pc.onicegatheringstatechange();
        t.pc.onicecandidate({ candidate: null });
        expect(told).toEqual([[2, true]]);
    });

    it('keeps a rung through the link: a server-reflexive candidate alone is one', () => {
        const { t, told } = transport();
        t.pc.onicecandidate({ candidate: { candidate: SRFLX } });
        t.pc.onicecandidate({ candidate: null });
        expect(told).toEqual([[1, false]]);
        const [[count, connected]] = told;
        expect(endsForNoLocalUdp({ mode: 'webrtc-media-udp', connected, count })).toBe(false);
    });
});

describe('StreamView at the end of a rung’s gathering', () => {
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

    it('hands a "-udp" rung with no UDP candidate to the chain at once', () => {
        const v = view('webrtc-media-udp');
        const failed = v.onConnectionFailed;
        v.webrtc.onGatheringEnd(0, false);
        vi.runAllTimers();
        expect(failed).toHaveBeenCalledWith(NO_LOCAL_UDP);
    });

    it('leaves every other rung to its ICE time', () => {
        for (const [mode, count, connected, over] of [
            ['webrtc-media-udp', 1, false, {}],
            ['webrtc-dc-udp', 0, true, {}],
            ['webrtc-media-tcp', 0, false, {}],
            ['webrtc-dc-udp', 0, false, { _everConnected: true }],
            ['webrtc-dc-udp', 0, false, { _manualQuitting: true }],
        ]) {
            const v = view(mode, over);
            const failed = v.onConnectionFailed;
            v.webrtc.onGatheringEnd(count, connected);
            vi.runAllTimers();
            expect(failed, mode).not.toHaveBeenCalled();
        }
    });
});

describe('the chain after a rung with no UDP candidate', () => {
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
    ];
    const FIVE = ['webrtc-dc-udp', 'webrtc-dc-tcp', 'webrtc-media-udp', 'webrtc-media-tcp', 'wss'];
    let saved;
    let relaunch;

    beforeEach(() => {
        saved = Object.fromEntries(FIELDS.map((f) => [f, MoonlightApp[f]]));
        localStorage.removeItem('mw_udp_failed');
        for (const m of ['warn', 'log', 'error']) vi.spyOn(console, m).mockImplementation(() => {});
        vi.spyOn(Toast, 'error').mockImplementation(() => {});
        vi.spyOn(Toast, 'warning').mockImplementation(() => {});
        relaunch = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_endAfterFailedLaunch').mockImplementation(() => {});
        Object.assign(MoonlightApp, {
            streamView: { _firstFrameRendered: false, quit: vi.fn(async () => {}) },
            _nav: { ...(MoonlightApp._nav || {}), overlay: 'streaming' },
            _lastStreamHost: { uuid: 'h1' },
            _transportChain: FIVE,
            _transportIndex: 0,
            _launchRetried: false,
            _firstTransportRetried: false,
            _startupAborted: false,
            _standbyView: null,
            _climbBack: null,
            _viewerOnLan: false,
            _udpFailedHere: false,
            _noLocalUdp: false,
        });
    });

    afterEach(() => {
        vi.restoreAllMocks();
        Object.assign(MoonlightApp, saved);
        localStorage.removeItem('mw_udp_failed');
    });

    it('moves on with no silent retry, past every other "-udp" rung', () => {
        MoonlightApp._onTransportFailed(NO_LOCAL_UDP);
        expect(relaunch).toHaveBeenCalledOnce();
        expect(relaunch).toHaveBeenCalledWith(1);

        relaunch.mockClear();
        MoonlightApp._transportIndex = 1;
        MoonlightApp._onTransportFailed('ICE failed');
        expect(relaunch).toHaveBeenCalledWith(3);
    });

    it('is never remembered for the host', () => {
        MoonlightApp._onTransportFailed(NO_LOCAL_UDP);
        expect(MoonlightApp._udpFailedHere).toBe(false);
        MoonlightApp._transportIndex = 1;
        MoonlightApp._noteRungCarried();
        expect(localStorage.getItem('mw_udp_failed')).toBe(null);
    });

    it('leaves the walk as it was for any other failure', () => {
        MoonlightApp._onTransportFailed('ICE failed');
        expect(relaunch).toHaveBeenCalledWith(0);
        relaunch.mockClear();
        MoonlightApp._transportIndex = 1;
        MoonlightApp._onTransportFailed('ICE failed');
        expect(relaunch).toHaveBeenCalledWith(2);
        expect(MoonlightApp._noLocalUdp).toBe(false);
    });

    it('skips no rung unless asked to', () => {
        expect(usableRung(FIVE, 2)).toBe(2);
        expect(usableRung(FIVE, 2, { noUdp: true })).toBe(3);
        expect(usableRung(FIVE, 0, { noUdp: true, mediaOnly: true })).toBe(3);
        expect(usableRung(FIVE, 4, { noUdp: true, mediaOnly: true })).toBe(5);
    });
});
