import { afterEach, describe, expect, it, vi } from 'vitest';
import { probeUdp, probeWebRtc } from '../js/api/UdpProbe.js';

/** A fake peer connection that emits the given candidates after the offer. */
function fakePc(candidates, { delayMs = 10, endGathering = false } = {}) {
    return class {
        constructor() {
            this.closed = false;
            this.onicecandidate = null;
        }
        createDataChannel() {}
        async createOffer() {
            return { type: 'offer', sdp: '' };
        }
        async setLocalDescription() {
            let t = 0;
            for (const c of candidates) {
                t += delayMs;
                setTimeout(() => this.onicecandidate?.({ candidate: c }), t);
            }
            if (endGathering)
                setTimeout(() => this.onicecandidate?.({ candidate: null }), t + delayMs);
        }
        close() {
            this.closed = true;
        }
    };
}

const host = {
    type: 'host',
    protocol: 'udp',
    candidate: 'candidate:1 1 udp 1 10.0.0.2 5000 typ host',
};
const srflx = {
    type: 'srflx',
    protocol: 'udp',
    candidate: 'candidate:2 1 udp 1 82.1.2.3 5000 typ srflx raddr 10.0.0.2 rport 5000',
};

describe('probeUdp', () => {
    afterEach(() => {
        vi.unstubAllGlobals();
        vi.useRealTimers();
    });

    it('answers true on the first server-reflexive UDP candidate', async () => {
        vi.stubGlobal('RTCPeerConnection', fakePc([host, srflx]));
        await expect(probeUdp(1500)).resolves.toBe(true);
    });

    it('answers false when only host candidates come and the window closes', async () => {
        vi.useFakeTimers();
        vi.stubGlobal('RTCPeerConnection', fakePc([host]));
        const verdict = probeUdp(1500);
        await vi.advanceTimersByTimeAsync(1600);
        await expect(verdict).resolves.toBe(false);
    });

    it('answers false as soon as gathering ends without an answer', async () => {
        vi.stubGlobal('RTCPeerConnection', fakePc([host], { endGathering: true }));
        await expect(probeUdp(60000)).resolves.toBe(false);
    });

    it('reads the type from the SDP line when the fields are missing', async () => {
        vi.stubGlobal('RTCPeerConnection', fakePc([{ candidate: srflx.candidate }]));
        await expect(probeUdp(1500)).resolves.toBe(true);
    });

    it('answers null where the browser has no WebRTC', async () => {
        vi.stubGlobal('RTCPeerConnection', undefined);
        await expect(probeUdp(1500)).resolves.toBe(null);
    });
});

// Issue #73: browsers whose own settings leave no direct WebRTC path.
describe('probeWebRtc', () => {
    afterEach(() => {
        vi.unstubAllGlobals();
        vi.useRealTimers();
    });

    it('says off where the browser has no RTCPeerConnection', async () => {
        vi.stubGlobal('RTCPeerConnection', undefined);
        await expect(probeWebRtc(1500)).resolves.toEqual({ udp: null, limit: 'off' });
    });

    it('says relay-only when gathering ends without a single candidate', async () => {
        vi.stubGlobal('RTCPeerConnection', fakePc([], { endGathering: true }));
        await expect(probeWebRtc(60000)).resolves.toEqual({ udp: false, limit: 'relay-only' });
    });

    it('does not blame the browser for a network that blocks UDP', async () => {
        vi.stubGlobal('RTCPeerConnection', fakePc([host], { endGathering: true }));
        await expect(probeWebRtc(60000)).resolves.toEqual({ udp: false, limit: null });
    });

    it('says nothing about the browser when only the timer ends the probe', async () => {
        vi.useFakeTimers();
        vi.stubGlobal('RTCPeerConnection', fakePc([]));
        const result = probeWebRtc(1500);
        await vi.advanceTimersByTimeAsync(1600);
        await expect(result).resolves.toEqual({ udp: false, limit: null });
    });

    it('keeps the plain UDP answer when STUN answers', async () => {
        vi.stubGlobal('RTCPeerConnection', fakePc([host, srflx]));
        await expect(probeWebRtc(1500)).resolves.toEqual({ udp: true, limit: null });
    });
});
