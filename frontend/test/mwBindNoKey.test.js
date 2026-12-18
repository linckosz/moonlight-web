/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { webcrypto } from 'node:crypto';
import { fakeIndexedDb } from './fixtures/fakeIndexedDb.js';
import { WebRtcDataChannel } from '../js/api/WebRtcDataChannel.js';
import { WebRtcMedia } from '../js/api/WebRtcMedia.js';
import {
    KEY_REFUSED,
    KEY_UNREADABLE,
    NO_KEY_REASONS,
    beginHandshake,
    bindRefusedReason,
    isBindRefusal,
    noKeyHelloMessage,
} from '../js/util/pairingCrypto.js';

/**
 * A browser that cannot read its pairing key says so in its hello, instead of
 * staying silent until the host gives up; and the host's bind_refused ends the
 * launch with no next transport.
 */

/** An IndexedDB whose open() answers with @p how: 'error', 'blocked' or never. */
function failingIndexedDb(how) {
    return {
        open: () => {
            const req = { onsuccess: null, onerror: null, onblocked: null };
            queueMicrotask(() => {
                if (how === 'error') {
                    req.error = new Error('denied');
                    req.onerror?.();
                } else if (how === 'blocked') {
                    req.onblocked?.();
                }
            });
            return req;
        },
    };
}

beforeEach(() => {
    if (!globalThis.crypto?.subtle) vi.stubGlobal('crypto', webcrypto);
    vi.stubGlobal('location', { protocol: 'https:', hostname: 'host.test' });
    vi.spyOn(console, 'log').mockImplementation(() => {});
    vi.spyOn(console, 'warn').mockImplementation(() => {});
});

afterEach(() => {
    delete globalThis.indexedDB;
    vi.restoreAllMocks();
    vi.unstubAllGlobals();
});

describe('beginHandshake', () => {
    it('gives the identity and a nonce when the key can be read', async () => {
        globalThis.indexedDB = fakeIndexedDb();
        const { identity, why } = await beginHandshake();
        expect(why).toBe('');
        expect(identity.keyId).toBeTruthy();
        expect(identity.nonceB).toHaveLength(32);
    });

    it('says no_crypto without IndexedDB', async () => {
        expect(await beginHandshake()).toEqual({ identity: null, why: 'no_crypto' });
    });

    it('says store when the store refuses to open', async () => {
        globalThis.indexedDB = failingIndexedDb('error');
        expect(await beginHandshake()).toEqual({ identity: null, why: 'store' });
    });

    it('says store when another tab blocks the store', async () => {
        globalThis.indexedDB = failingIndexedDb('blocked');
        expect(await beginHandshake()).toEqual({ identity: null, why: 'store' });
    });

    it('says timeout when the store never answers, and never rejects', async () => {
        globalThis.indexedDB = failingIndexedDb('never');
        expect(await beginHandshake({ timeoutMs: 20 })).toEqual({
            identity: null,
            why: 'timeout',
        });
    });

    it("says loopback on the first-run wizard's origin", async () => {
        vi.stubGlobal('location', { protocol: 'http:', hostname: 'localhost' });
        globalThis.indexedDB = fakeIndexedDb();
        expect(await beginHandshake()).toEqual({ identity: null, why: 'loopback' });
    });
});

describe('the hello without a key', () => {
    it('names no key, says why in a word of the list, and carries nothing else', () => {
        for (const why of NO_KEY_REASONS) {
            const m = noKeyHelloMessage(why);
            expect(m).toEqual({ type: 'hello', protocol: m.protocol, key_id: '', why });
            expect(m.protocol).toBeTruthy();
        }
        expect(noKeyHelloMessage('anything else').why).toBe('error');
    });
});

describe("the host's bind_refused", () => {
    it('is KEY_UNREADABLE for no_key and KEY_REFUSED otherwise, both final', () => {
        expect(bindRefusedReason({ why: 'no_key' })).toBe(KEY_UNREADABLE);
        for (const why of ['other_key', 'no_hello', 'bad_sig', 'unknown', undefined]) {
            expect(bindRefusedReason({ why })).toBe(KEY_REFUSED);
        }
        expect(isBindRefusal(KEY_UNREADABLE)).toBe(true);
        expect(isBindRefusal(KEY_REFUSED)).toBe(true);
    });
});

describe.each([
    ['WebRtcDataChannel', () => new WebRtcDataChannel('ws://test.invalid')],
    ['WebRtcMedia', () => new WebRtcMedia('ws://test.invalid')],
])('%s', (_name, make) => {
    it('sends the hello without a key, and says why once', async () => {
        const t = make();
        const ws = {};
        t.signalingWs = ws;
        const sent = vi.spyOn(t, '_sendSignaling').mockImplementation(() => {});
        const err = vi.spyOn(console, 'error').mockImplementation(() => {});

        t._announceKey(ws);
        await vi.waitFor(() => expect(sent).toHaveBeenCalledTimes(1));

        expect(sent.mock.calls[0][0]).toMatchObject({
            type: 'hello',
            key_id: '',
            why: 'no_crypto',
        });
        expect(sent.mock.calls[0][0].nonce).toBeUndefined();
        const said = err.mock.calls.filter((c) => String(c[0]).startsWith('[MW-BIND]'));
        expect(said).toEqual([['[MW-BIND] No pairing key to announce: no_crypto']]);
    });

    it('sends nothing once the socket is no longer the launch’s', async () => {
        const t = make();
        t.signalingWs = {};
        const sent = vi.spyOn(t, '_sendSignaling').mockImplementation(() => {});
        vi.spyOn(console, 'error').mockImplementation(() => {});
        t._announceKey({});
        await new Promise((r) => setTimeout(r, 10));
        expect(sent).not.toHaveBeenCalled();
    });

    it('ends the launch once on bind_refused, from its own socket only', () => {
        const t = make();
        const ws = {};
        t.signalingWs = ws;
        const onError = vi.fn();
        t.onError = onError;
        vi.spyOn(console, 'error').mockImplementation(() => {});

        t._onBindRefused({ type: 'bind_refused', why: 'no_key' }, {});
        expect(onError).not.toHaveBeenCalled();

        t._onBindRefused({ type: 'bind_refused', why: 'no_key' }, ws);
        t._onBindRefused({ type: 'bind_refused', why: 'other_key' }, ws);
        expect(onError).toHaveBeenCalledTimes(1);
        expect(onError.mock.calls[0][0].message).toBe(KEY_UNREADABLE);
    });

    it('ignores bind_refused once the connection is up', () => {
        const t = make();
        const ws = {};
        t.signalingWs = ws;
        t._iceConnected = true;
        const onError = vi.fn();
        t.onError = onError;
        t._onBindRefused({ type: 'bind_refused', why: 'bad_sig' }, ws);
        expect(onError).not.toHaveBeenCalled();
    });
});
