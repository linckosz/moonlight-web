/*
 * MoonlightWeb — frontend TNR. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * A browser whose own settings rule out the connection to its machine (issue
 * #73): WebRTC turned off, or allowed through relay servers only — a hardened
 * Firefox's media.peerconnection.ice.relay_only — when there is no relay. The
 * entry page tells these apart by the rule of the application's own probe (a
 * gathering that ENDS without a single candidate), asks nothing of the machine
 * (no hello: no offer, no port of its router), and says what to change, in
 * fixed words, without calling again. A network that blocks UDP still yields
 * the browser's own address and keeps the network's explanation.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

function memoryStorage() {
    const map = new Map();
    return {
        getItem: (k) => (map.has(k) ? map.get(k) : null),
        setItem: (k, v) => map.set(k, String(v)),
        removeItem: (k) => map.delete(k),
    };
}

// The pairing layer needs WebCrypto and IndexedDB, which is not what is under
// test: an identity, a hello and an offer that checks out are all it takes.
vi.mock('../../bootstrap/v1/pairing.js', () => ({
    loadIdentity: async () => ({ keyId: 'k', publicKeyBase64: 'p' }),
    helloMessage: () => ({ type: 'hello' }),
    verifyOffer: async () => ({ ok: true, firstContact: false, fingerprintHost: 'f' }),
    signAnswer: async () => ({}),
}));

const HOST = 'a'.repeat(26);

/** A WebSocket that records what the page sends and lets a test feed it frames. */
class FakeWebSocket {
    static last = null;
    static OPEN = 1;
    constructor(url) {
        this.url = String(url);
        this.readyState = FakeWebSocket.OPEN;
        this.sent = [];
        this.closed = false;
        FakeWebSocket.last = this;
    }
    send(s) {
        this.sent.push(s);
    }
    close() {
        this.closed = true;
    }
    frame(obj) {
        this.onmessage({ data: JSON.stringify(obj) });
    }
    types() {
        return this.sent.map((s) => JSON.parse(s).d.type);
    }
}

/**
 * A peer connection whose gathering yields `candidates` once the offer is set,
 * then ends. The probe's and the connection's alike.
 */
function fakePc(candidates, { throwFrom = Infinity } = {}) {
    const made = [];
    class FakePc {
        constructor(config) {
            if (made.length >= throwFrom) throw new Error('raw exception text 4f2a');
            this.config = config;
            this.iceGatheringState = 'new';
            made.push(this);
        }
        createDataChannel() {}
        createOffer() {
            return Promise.resolve({});
        }
        setLocalDescription() {
            setTimeout(() => {
                for (const c of candidates) this.onicecandidate?.({ candidate: c });
                this.iceGatheringState = 'complete';
                this.onicecandidate?.({ candidate: null });
            }, 0);
            return Promise.resolve();
        }
        close() {
            this.closed = true;
        }
    }
    return { FakePc, made };
}

const HOST_CAND = {
    type: 'host',
    protocol: 'udp',
    candidate: 'candidate:1 1 udp 1 x.local 5 typ host',
};
const SRFLX_CAND = {
    type: 'srflx',
    protocol: 'udp',
    candidate: 'candidate:2 1 udp 1 y 6 typ srflx',
};

let tunnelModule;

beforeEach(async () => {
    vi.stubGlobal('sessionStorage', memoryStorage());
    vi.stubGlobal('localStorage', memoryStorage());
    vi.stubGlobal('WebSocket', FakeWebSocket);
    FakeWebSocket.last = null;
    vi.resetModules();
    tunnelModule = await import('../../bootstrap/v1/tunnel.js');
    tunnelModule.forgetNoRoute();
});

afterEach(() => {
    vi.unstubAllGlobals();
});

/** connect() up to the ready frame; resolves to { t, ws, pending }. */
async function toReady() {
    const t = new tunnelModule.Tunnel(HOST, 'https://example.test');
    const pending = t.connect();
    pending.catch(() => {});
    await vi.waitFor(() => expect(FakeWebSocket.last).not.toBeNull());
    const ws = FakeWebSocket.last;
    ws.frame({ t: 'ready', v: 1 });
    return { t, ws, pending };
}

describe('the probe of the browser', () => {
    it('says off without RTCPeerConnection', async () => {
        vi.stubGlobal('RTCPeerConnection', undefined);
        expect(await tunnelModule.probeBrowser('example.test', 10)).toEqual({
            udp: null,
            limit: 'off',
        });
        // udpGetsOut keeps its own answer
        expect(await tunnelModule.udpGetsOut('example.test', 10)).toBe(null);
    });

    it('says relay-only when the gathering ENDS with nothing at all', async () => {
        const { FakePc } = fakePc([]);
        vi.stubGlobal('RTCPeerConnection', FakePc);
        expect(await tunnelModule.probeBrowser('example.test', 1000)).toEqual({
            udp: false,
            limit: 'relay-only',
        });
    });

    it("takes the browser's own address, and nothing else, for no limit: a network that blocks UDP", async () => {
        const { FakePc } = fakePc([HOST_CAND]);
        vi.stubGlobal('RTCPeerConnection', FakePc);
        expect(await tunnelModule.probeBrowser('example.test', 1000)).toEqual({
            udp: false,
            limit: null,
        });
    });

    it('is a yes with no limit on a server-reflexive UDP candidate', async () => {
        const { FakePc } = fakePc([HOST_CAND, SRFLX_CAND]);
        vi.stubGlobal('RTCPeerConnection', FakePc);
        expect(await tunnelModule.probeBrowser('example.test', 1000)).toEqual({
            udp: true,
            limit: null,
        });
    });

    it('says nothing of the browser when cut short by its timer, or when it cannot ask', async () => {
        class Silent {
            createDataChannel() {}
            createOffer() {
                return Promise.resolve({});
            }
            setLocalDescription() {
                return Promise.resolve();
            }
            close() {}
        }
        vi.stubGlobal('RTCPeerConnection', Silent);
        expect(await tunnelModule.probeBrowser('example.test', 5)).toEqual({
            udp: false,
            limit: null,
        });
        vi.stubGlobal(
            'RTCPeerConnection',
            class {
                constructor() {
                    throw new Error('no');
                }
            },
        );
        expect(await tunnelModule.probeBrowser('example.test', 5)).toEqual({
            udp: null,
            limit: null,
        });
    });
});

describe('a browser that rules the connection out', () => {
    for (const [label, setUp, limit] of [
        ['WebRTC off', () => vi.stubGlobal('RTCPeerConnection', undefined), 'off'],
        ['relay only', () => vi.stubGlobal('RTCPeerConnection', fakePc([]).FakePc), 'relay-only'],
    ]) {
        it(`${label}: no hello, a fixed answer, and no call again`, async () => {
            setUp();
            const { ws, pending } = await toReady();
            const err = await pending.then(
                () => null,
                (e) => e,
            );
            expect(err).not.toBeNull();
            expect(err.browserLimit).toBe(limit);
            // Not the network's, not the machine's, and nothing passes by waiting
            expect(err.mayPass).toBeUndefined();
            expect(err.transient).toBeUndefined();
            expect(err.answered).toBeUndefined();
            expect(err.message).toMatch(/^This browser /);
            expect(err.hint).toMatch(/open this link in another browser\.$/);
            if (limit === 'relay-only')
                expect(err.hint).toContain('media.peerconnection.ice.relay_only');
            // Nothing was asked of the machine: no hello, so no offer, no 443
            expect(ws.types()).toEqual([]);
        });
    }

    it('says off in fixed words when the connection itself cannot be made', async () => {
        // The probe's peer connection is made; the connection's is refused
        const { FakePc } = fakePc([HOST_CAND, SRFLX_CAND], { throwFrom: 1 });
        vi.stubGlobal('RTCPeerConnection', FakePc);
        const { ws, pending } = await toReady();
        await vi.waitFor(() => expect(ws.types()).toEqual(['hello']));
        ws.frame({ t: 'msg', d: { type: 'sdp', sdp: 'v=0', nonce: 'n' } });
        const err = await pending.then(
            () => null,
            (e) => e,
        );
        expect(err.browserLimit).toBe('off');
        expect(err.message).toBe('This browser has WebRTC turned off.');
        expect(`${err.message} ${err.hint}`).not.toContain('4f2a');
    });

    it('a browser that finds its own address keeps the hello as it was', async () => {
        vi.stubGlobal('RTCPeerConnection', fakePc([HOST_CAND, SRFLX_CAND]).FakePc);
        const { ws } = await toReady();
        await vi.waitFor(() => expect(ws.types()).toEqual(['hello']));
        expect('needs443' in JSON.parse(ws.sent[0]).d).toBe(false);
    });
});

describe('the connection that gathered nothing', () => {
    /** A Tunnel past the offer, with a stand-in peer connection. */
    function pastOffer(gathering, localCount) {
        const t = new tunnelModule.Tunnel(HOST, 'https://example.test');
        t._ws = { readyState: WebSocket.OPEN, send: () => {} };
        t._pc = {
            iceConnectionState: 'failed',
            connectionState: 'failed',
            iceGatheringState: gathering,
            getStats: async () => new Map(),
        };
        t._localCount = localCount;
        t._answeredAt = performance.now();
        return t;
    }

    it("is the browser's settings when its gathering ended empty", () => {
        const err = pastOffer('complete', 0)._deadlineError();
        expect(err.browserLimit).toBe('relay-only');
        expect(err.mayPass).toBeUndefined();
    });

    it("is the network's when it found an address, or has not finished", () => {
        for (const t of [pastOffer('complete', 1), pastOffer('gathering', 0)]) {
            const err = t._deadlineError();
            expect(err.browserLimit).toBeUndefined();
            expect(err).toMatchObject({ answered: true, mayPass: true });
        }
    });

    it('does not make the next try ask for 443', async () => {
        await pastOffer('complete', 0)._reportNoRoute('failed');
        vi.stubGlobal('RTCPeerConnection', fakePc([HOST_CAND, SRFLX_CAND]).FakePc);
        const { ws } = await toReady();
        await vi.waitFor(() => expect(ws.types()).toEqual(['hello']));
        expect('needs443' in JSON.parse(ws.sent[0]).d).toBe(false);
    });

    it('a connection that found an address still makes the next try ask for 443', async () => {
        await pastOffer('complete', 1)._reportNoRoute('failed');
        vi.stubGlobal('RTCPeerConnection', fakePc([HOST_CAND, SRFLX_CAND]).FakePc);
        const { ws } = await toReady();
        await vi.waitFor(() => expect(ws.types()).toEqual(['hello']));
        expect(JSON.parse(ws.sent[0]).d.needs443).toBe(true);
    });
});

describe('a connection stuck with no address of its own', () => {
    /**
     * Peer connections by order of making: the probe's finds its address; then
     * one per call, stuck (a gathering that never yields nor ends) or working.
     */
    function calls(...stuck) {
        const made = [];
        class Pc {
            constructor() {
                this.n = made.length;
                this.iceGatheringState = 'new';
                this.iceConnectionState = 'new';
                this.connectionState = 'new';
                made.push(this);
            }
            createDataChannel() {}
            createOffer() {
                return Promise.resolve({});
            }
            setRemoteDescription() {
                return Promise.resolve();
            }
            createAnswer() {
                return Promise.resolve({ type: 'answer', sdp: 'v=0' });
            }
            setLocalDescription() {
                if (this.n > 0 && stuck[this.n - 1]) {
                    this.iceGatheringState = 'gathering';
                    return Promise.resolve();
                }
                setTimeout(() => {
                    const c = this.n === 0 ? SRFLX_CAND : HOST_CAND;
                    this.onicecandidate?.({ candidate: c });
                    this.iceGatheringState = 'complete';
                    this.onicecandidate?.({ candidate: null });
                }, 0);
                return Promise.resolve();
            }
            getStats() {
                return Promise.resolve(new Map());
            }
            close() {
                this.closed = true;
            }
        }
        return { Pc, made };
    }

    const sent = (ws) => ws.sent.map((s) => JSON.parse(s).d);
    const step = (ms = 1) => vi.advanceTimersByTimeAsync(ms);

    /** The machine's offer on `ws`, and the page's answer back. */
    async function offer(ws) {
        ws.frame({ t: 'ready', v: 1 });
        await step();
        ws.frame({ t: 'msg', d: { type: 'sdp', sdp: 'v=0', nonce: 'n' } });
        await step();
        expect(ws.types()).toContain('sdp');
    }

    beforeEach(() => vi.useFakeTimers());
    afterEach(() => vi.useRealTimers());

    it('tells its machine, asks for no 443, and tries once more on a fresh line', async () => {
        const { Pc, made } = calls(true, false);
        vi.stubGlobal('RTCPeerConnection', Pc);
        const t = new tunnelModule.Tunnel(HOST, 'https://example.test');
        const pending = t.connect();
        let result = 'pending';
        pending.then(
            () => (result = 'open'),
            (e) => (result = e),
        );
        await step();
        const first = FakeWebSocket.last;
        await offer(first);

        await step(5000);
        const diag = sent(first).find((m) => m.type === 'diag');
        expect(diag).toMatchObject({ why: 'nothing', cand: {} });
        expect(first.closed).toBe(true);
        expect(made[1].closed).toBe(true);

        const second = FakeWebSocket.last;
        expect(second).not.toBe(first);
        await offer(second);
        const hello = sent(second).find((m) => m.type === 'hello');
        expect('needs443' in hello).toBe(false);
        expect(made).toHaveLength(3);

        made[2].ondatachannel({ channel: { readyState: 'open', send() {}, close() {} } });
        await step();
        expect(result).toBe('open');
        expect(t.connected).toBe(true);
    });

    it('a second stuck call waits for the deadline and is not tried again', async () => {
        const { Pc, made } = calls(true, true);
        vi.stubGlobal('RTCPeerConnection', Pc);
        const t = new tunnelModule.Tunnel(HOST, 'https://example.test');
        const pending = t.connect();
        let result = 'pending';
        pending.catch((e) => (result = e));
        await step();
        await offer(FakeWebSocket.last);
        await step(5000);
        const second = FakeWebSocket.last;
        await offer(second);
        await step(5000);
        expect(sent(second).filter((m) => m.type === 'diag')).toHaveLength(1);
        expect(result).toBe('pending');

        await step(25000);
        expect(made).toHaveLength(3);
        expect(FakeWebSocket.last).toBe(second);
        // The network's words: nothing new on screen
        expect(result).toMatchObject({ answered: true, mayPass: true });
        expect(result.browserLimit).toBeUndefined();
        t.close();
    });

    it('a call that finds its address is left alone', async () => {
        const { Pc } = calls(false);
        vi.stubGlobal('RTCPeerConnection', Pc);
        const t = new tunnelModule.Tunnel(HOST, 'https://example.test');
        t.connect().catch(() => {});
        await step();
        const ws = FakeWebSocket.last;
        await offer(ws);
        await step(6000);
        expect(ws.types()).not.toContain('diag');
        expect(FakeWebSocket.last).toBe(ws);
        t.close();
    });
});
