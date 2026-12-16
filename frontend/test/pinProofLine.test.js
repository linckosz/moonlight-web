/*
 * MoonlightWeb — frontend TNR. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * A login through the rendezvous (BackendClient.validatePin,
 * validateCertificate, redeemHomeScreenKey) registers the line's own key: the
 * one the bootstrap's hello presented, kept in the record this page shares
 * with it. A host refuses any key other than the line's. The record keeps
 * that key, and the host key rules of commitPairing hold as elsewhere. A line
 * whose key cannot be read ends the login before any request.
 */

// @vitest-environment-options {"url": "https://gaming-pc.local:48443/"}

import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { webcrypto } from 'node:crypto';
import { fakeIndexedDb } from './fixtures/fakeIndexedDb.js';

const tb = vi.hoisted(() => ({ id: 'HOST-LINE' }));
vi.mock('../js/net/tunnelBridge.js', async (importOriginal) => ({
    ...(await importOriginal()),
    tunnelHostId: () => tb.id,
}));

import { BackendClient } from '../js/api/BackendClient.js';
import {
    base64ToBytes,
    bytesToBase64,
    clearPinRebind,
    loadOrCreateIdentity,
    rememberHostIdentity,
} from '../js/util/pairingCrypto.js';
import { associatedData, finishB, lineChannel, pinScalar, shareB } from '../js/util/spake2.js';

const RECORD = 'mw-bind-v1:HOST-LINE';
let idb;
let post;

async function hostKey() {
    const pair = await crypto.subtle.generateKey({ name: 'ECDSA', namedCurve: 'P-256' }, true, [
        'sign',
        'verify',
    ]);
    return bytesToBase64(new Uint8Array(await crypto.subtle.exportKey('spki', pair.publicKey)));
}

/** The line's key, as the bootstrap made it before this page loaded. */
async function lineKey() {
    const identity = await loadOrCreateIdentity();
    return { ...idb.record(RECORD), base64: identity.publicKeyBase64 };
}

/** A host on the line: it refuses, 400, any public_key other than @p line's. */
function hostOnLine({ line, key, pin = '424242' }) {
    const notTheLine = () =>
        Object.assign(new Error("'public_key' is not this line's key"), {
            statusCode: 400,
            responseBody: { error: "'public_key' is not this line's key" },
        });
    const host = { keys: null };
    post.mockImplementation(async (path, body) => {
        if (path === '/api/auth/pin/start') {
            if (body.public_key !== line) throw notTheLine();
            const w = await pinScalar(pin);
            const b = shareB(w);
            host.keys = await finishB(
                w,
                b,
                base64ToBytes(body.pa),
                base64ToBytes(body.public_key),
                base64ToBytes(key),
                associatedData(await lineChannel(base64ToBytes(key))),
            );
            return {
                protocol: 'MW-PIN-v1',
                exchange: 'EXCHANGE-1',
                pb: bytesToBase64(b.element),
                host_public_key: key,
                host_id: 'HOST-LINE',
            };
        }
        if (path === '/api/auth/pin/finish') {
            return {
                status: 'ok',
                protocol: 'MW-PIN-v1',
                remembered: true,
                confirm: bytesToBase64(host.keys.confirmB),
                pairing_key: 'bound',
                host_public_key: key,
                host_id: 'HOST-LINE',
            };
        }
        if (path === '/api/auth/validate' || path === '/api/auth/home-screen') {
            if (body.public_key !== line) throw notTheLine();
            return {
                status: 'ok',
                pairing_key: 'bound',
                host_public_key: key,
                host_id: 'HOST-LINE',
            };
        }
        throw new Error(`no ${path} here`);
    });
}

const logins = {
    pin: () => BackendClient.validatePin('424242', 'phone'),
    certificate: () => BackendClient.validateCertificate('CERT', 'phone'),
    'home-screen key': () => BackendClient.redeemHomeScreenKey('hs-KEY', 'phone'),
};

beforeEach(() => {
    if (!globalThis.crypto?.subtle) vi.stubGlobal('crypto', webcrypto);
    tb.id = 'HOST-LINE';
    idb = fakeIndexedDb();
    globalThis.indexedDB = idb;
    post = vi.spyOn(BackendClient, 'post');
    vi.spyOn(console, 'log').mockImplementation(() => {});
    vi.spyOn(console, 'warn').mockImplementation(() => {});
    vi.spyOn(console, 'error').mockImplementation(() => {});
});

afterEach(() => {
    clearPinRebind();
    delete globalThis.indexedDB;
    vi.restoreAllMocks();
    vi.unstubAllGlobals();
});

describe("a login through the rendezvous registers the line's key", () => {
    for (const [name, login] of Object.entries(logins)) {
        it(`${name}: the line's key is sent, and the record keeps it`, async () => {
            const line = await lineKey();
            const key = await hostKey();
            hostOnLine({ line: line.base64, key });
            const resp = await login();
            expect(resp.status).toBe('ok');
            expect(resp.mwBind.stored).toBe(true);
            const after = idb.record(RECORD);
            expect(bytesToBase64(after.publicKeySpki)).toBe(line.base64);
            expect(after.privateKey).toBe(line.privateKey);
            expect(after.hostPublicKey).toBe(key);
            expect(after.hostId).toBe('HOST-LINE');
        });
    }

    it('the PIN goes to the proof only, never to the plain route', async () => {
        const line = await lineKey();
        hostOnLine({ line: line.base64, key: await hostKey() });
        await logins.pin();
        expect(post.mock.calls.some((c) => c[0] === '/api/auth/validate')).toBe(false);
    });
});

describe('the host key rules hold on the line', () => {
    it('a certificate answered with another host key leaves the record as it was', async () => {
        const line = await lineKey();
        const first = await hostKey();
        expect(await rememberHostIdentity(first, 'HOST-LINE')).toBe(true);
        hostOnLine({ line: line.base64, key: await hostKey() });
        const resp = await logins.certificate();
        expect(resp.mwBind).toEqual({
            stored: false,
            hostKeyChanged: true,
            reason: 'host_key_changed',
        });
        const after = idb.record(RECORD);
        expect(bytesToBase64(after.publicKeySpki)).toBe(line.base64);
        expect(after.privateKey).toBe(line.privateKey);
        expect(after.hostPublicKey).toBe(first);
    });
});

describe('a line whose key cannot be read sends nothing', () => {
    for (const [name, login] of Object.entries(logins)) {
        it(`${name}: no record on the line`, async () => {
            hostOnLine({ line: 'none', key: await hostKey() });
            const err = await login().then(
                () => null,
                (e) => e,
            );
            expect(err?.responseBody?.error).toBe('pin_proof_failed');
            expect(post).not.toHaveBeenCalled();
            expect(idb.record(RECORD)).toBeUndefined();
        });

        it(`${name}: a store that cannot be opened`, async () => {
            globalThis.indexedDB = {
                open: () => {
                    throw new Error('blocked');
                },
            };
            hostOnLine({ line: 'none', key: await hostKey() });
            const err = await login().then(
                () => null,
                (e) => e,
            );
            expect(err?.responseBody?.error).toBe('pin_proof_failed');
            expect(post).not.toHaveBeenCalled();
        });
    }
});

describe('off the line', () => {
    it('a login sends a fresh key of its own, not the record one', async () => {
        tb.id = null;
        const held = await loadOrCreateIdentity();
        const key = await hostKey();
        let sent = null;
        post.mockImplementation(async (path, body) => {
            sent = body.public_key;
            return { status: 'ok', pairing_key: 'bound', host_public_key: key, host_id: 'H' };
        });
        await logins.certificate();
        expect(sent).toBeTruthy();
        expect(sent).not.toBe(held.publicKeyBase64);
    });
});
