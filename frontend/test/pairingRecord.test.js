/*
 * MoonlightWeb — frontend TNR. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The pairing record a proved login keeps (pairingCrypto.commitPairing,
 * BackendClient's PIN, certificate and key logins), on a page the host serves
 * on the LAN: a key made for each pairing, kept only once the host has bound
 * it, in one write; nothing written on a refusal; and a host key other than
 * the one this browser holds never taken from these logins.
 */

// @vitest-environment-options {"url": "https://gaming-pc.local:48443/"}

import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { webcrypto } from 'node:crypto';
import { fakeIndexedDb } from './fixtures/fakeIndexedDb.js';
import { BackendClient } from '../js/api/BackendClient.js';
import {
    bytesToBase64,
    commitPairing,
    isLoopbackPage,
    loadOrCreateIdentity,
    makePendingIdentity,
    rememberHostIdentity,
} from '../js/util/pairingCrypto.js';

const RECORD = 'mw-bind-v1';
let idb;
let post;

/** A host's public key, as a login answers it: a P-256 SPKI in base64. */
async function hostKey() {
    const pair = await crypto.subtle.generateKey({ name: 'ECDSA', namedCurve: 'P-256' }, true, [
        'sign',
        'verify',
    ]);
    return bytesToBase64(new Uint8Array(await crypto.subtle.exportKey('spki', pair.publicKey)));
}

/** This browser paired with the host of @p key: the record an earlier pairing left. */
async function pairedWith(key) {
    await loadOrCreateIdentity();
    expect(await rememberHostIdentity(key, 'HOST-ID-BEFORE')).toBe(true);
    return { ...idb.record(RECORD) };
}

const bound = (key) => ({
    status: 'ok',
    pairing_key: 'bound',
    host_public_key: key,
    host_id: 'HOST-ID',
});

/** The host answers @p answer (or throws it) on the plain routes, and has no MW-PIN-v1 (404). */
function hostAnswers(answer) {
    post.mockImplementation(async (path) => {
        if (path === '/api/auth/pin/start') {
            throw Object.assign(new Error('Not found'), { statusCode: 404 });
        }
        if (answer instanceof Error) throw answer;
        return answer;
    });
}

/** The body this page sent to @p path. */
const sent = (path) => post.mock.calls.find((c) => c[0] === path)?.[1];

beforeEach(() => {
    if (!globalThis.crypto?.subtle) vi.stubGlobal('crypto', webcrypto);
    idb = fakeIndexedDb();
    globalThis.indexedDB = idb;
    post = vi.spyOn(BackendClient, 'post');
    vi.spyOn(console, 'log').mockImplementation(() => {});
    vi.spyOn(console, 'warn').mockImplementation(() => {});
    vi.spyOn(console, 'error').mockImplementation(() => {});
});

afterEach(() => {
    delete globalThis.indexedDB;
    vi.restoreAllMocks();
    vi.unstubAllGlobals();
});

describe('a PIN login keeps the pairing the host bound', () => {
    it('writes nothing on a wrong PIN', async () => {
        const before = await pairedWith(await hostKey());
        hostAnswers(Object.assign(new Error('invalid_pin'), { statusCode: 401 }));
        await expect(BackendClient.validatePin('000000', 'pc')).rejects.toThrow();
        const after = idb.record(RECORD);
        expect(after.privateKey).toBe(before.privateKey);
        expect(after.publicKeySpki).toBe(before.publicKeySpki);
        expect(after.hostPublicKey).toBe(before.hostPublicKey);
    });

    it('keeps a new key of its own, the one it sent, with the same host key', async () => {
        const key = await hostKey();
        const before = await pairedWith(key);
        hostAnswers(bound(key));
        const resp = await BackendClient.validatePin('123456', 'pc');
        const after = idb.record(RECORD);
        expect(resp.mwBind).toEqual({ stored: true, hostKeyChanged: false, reason: '' });
        expect(after.privateKey).not.toBe(before.privateKey);
        expect(bytesToBase64(after.publicKeySpki)).not.toBe(bytesToBase64(before.publicKeySpki));
        expect(bytesToBase64(after.publicKeySpki)).toBe(sent('/api/auth/validate').public_key);
        expect(after.hostPublicKey).toBe(key);
        expect(after.hostId).toBe('HOST-ID');
    });

    it('refuses a host key other than the one it holds, and writes nothing', async () => {
        const before = await pairedWith(await hostKey());
        hostAnswers(bound(await hostKey()));
        const resp = await BackendClient.validatePin('123456', 'pc');
        expect(resp.mwBind).toEqual({
            stored: false,
            hostKeyChanged: true,
            reason: 'host_key_changed',
        });
        const after = idb.record(RECORD);
        expect(after.privateKey).toBe(before.privateKey);
        expect(after.hostPublicKey).toBe(before.hostPublicKey);
    });

    it('takes the host key of a first pairing', async () => {
        const key = await hostKey();
        hostAnswers(bound(key));
        const resp = await BackendClient.validatePin('123456', 'pc');
        expect(resp.mwBind.stored).toBe(true);
        expect(idb.record(RECORD).hostPublicKey).toBe(key);
    });

    it.each([
        ['the host bound no key', (key) => ({ ...bound(key), pairing_key: 'rejected' })],
        ['the answer names no host key', (key) => ({ ...bound(key), host_public_key: undefined })],
        ['the answer names no host id', (key) => ({ ...bound(key), host_id: '' })],
    ])('writes nothing when %s', async (_name, answer) => {
        const key = await hostKey();
        const before = await pairedWith(key);
        hostAnswers(answer(key));
        const resp = await BackendClient.validatePin('123456', 'pc');
        expect(resp.mwBind.stored).toBe(false);
        expect(idb.record(RECORD).privateKey).toBe(before.privateKey);
    });
});

describe('the other proved logins follow the same rule', () => {
    it('a certificate refuses a host key other than the one it holds', async () => {
        const before = await pairedWith(await hostKey());
        hostAnswers(bound(await hostKey()));
        const resp = await BackendClient.validateCertificate('CERT', 'pc');
        expect(resp.mwBind.reason).toBe('host_key_changed');
        expect(idb.record(RECORD).hostPublicKey).toBe(before.hostPublicKey);
    });

    it('a home-screen key refuses a host key other than the one it holds', async () => {
        const before = await pairedWith(await hostKey());
        hostAnswers(bound(await hostKey()));
        const resp = await BackendClient.redeemHomeScreenKey('hs-KEY', 'pc');
        expect(resp.mwBind.reason).toBe('host_key_changed');
        expect(idb.record(RECORD).hostPublicKey).toBe(before.hostPublicKey);
    });

    it('a direct host key on a LAN page refuses a host key other than the one it holds', async () => {
        expect(isLoopbackPage()).toBe(false);
        const before = await pairedWith(await hostKey());
        hostAnswers(bound(await hostKey()));
        const resp = await BackendClient.redeemHostKey('LINK-KEY', { direct: true });
        expect(resp.mwBind.reason).toBe('host_key_changed');
        expect(idb.record(RECORD).privateKey).toBe(before.privateKey);
        expect(idb.record(RECORD).hostPublicKey).toBe(before.hostPublicKey);
    });

    it('the silent path still refuses another host key', async () => {
        const before = await pairedWith(await hostKey());
        expect(await rememberHostIdentity(await hostKey(), 'OTHER')).toBe(false);
        expect(idb.record(RECORD).hostPublicKey).toBe(before.hostPublicKey);
    });
});

describe('commitPairing writes a whole record, or nothing', () => {
    it('refuses a host key that is not a P-256 public key', async () => {
        const pending = await makePendingIdentity();
        const out = await commitPairing(pending, bytesToBase64(new Uint8Array(65)), 'HOST-ID');
        expect(out).toEqual({ stored: false, hostKeyChanged: false, reason: 'host_key_invalid' });
        expect(idb.record(RECORD)).toBeUndefined();
    });

    it('writes nothing with a part missing', async () => {
        const pending = await makePendingIdentity();
        const key = await hostKey();
        expect((await commitPairing(pending, key, '')).reason).toBe('incomplete');
        expect((await commitPairing(pending, '', 'HOST-ID')).reason).toBe('incomplete');
        expect((await commitPairing({ ...pending, privateKey: null }, key, 'HOST-ID')).reason).toBe(
            'incomplete',
        );
        expect((await commitPairing(null, key, 'HOST-ID')).reason).toBe('incomplete');
        expect(idb.record(RECORD)).toBeUndefined();
    });

    it('renews a host key only when the proof carried it', async () => {
        await pairedWith(await hostKey());
        const pending = await makePendingIdentity();
        const renewed = await hostKey();
        const out = await commitPairing(pending, renewed, 'HOST-ID', { hostKeyProof: 'pin-v1' });
        expect(out).toEqual({ stored: true, hostKeyChanged: true, reason: '' });
        const after = idb.record(RECORD);
        expect(after.hostPublicKey).toBe(renewed);
        expect(after.privateKey).toBe(pending.privateKey);
    });
});

describe('the proof a kept host key carries', () => {
    it('a proof is never lowered under the same host key', async () => {
        const key = await hostKey();
        const first = await makePendingIdentity();
        await commitPairing(first, key, 'HOST-ID', { hostKeyProof: 'pin-v1' });
        expect(idb.record(RECORD).hostKeyProof).toBe('pin-v1');
        const again = await makePendingIdentity();
        expect((await commitPairing(again, key, 'HOST-ID')).stored).toBe(true);
        expect(idb.record(RECORD).hostKeyProof).toBe('pin-v1');
        expect(await rememberHostIdentity(key, 'HOST-ID')).toBe(true);
        expect(idb.record(RECORD).hostKeyProof).toBe('pin-v1');
    });

    it('a proof under a new host key is the new one', async () => {
        const first = await makePendingIdentity();
        await commitPairing(first, await hostKey(), 'HOST-ID', { hostKeyProof: 'pin-v1' });
        const renewed = await makePendingIdentity();
        await commitPairing(renewed, await hostKey(), 'HOST-ID', { hostKeyProof: 'loopback' });
        expect(idb.record(RECORD).hostKeyProof).toBe('loopback');
    });

    it('a first pairing that proves nothing is taken on first use', async () => {
        const pending = await makePendingIdentity();
        await commitPairing(pending, await hostKey(), 'HOST-ID');
        expect(idb.record(RECORD).hostKeyProof).toBe('tofu');
    });

    it('an option it does not know proves nothing', async () => {
        await pairedWith(await hostKey());
        const pending = await makePendingIdentity();
        const out = await commitPairing(pending, await hostKey(), 'HOST-ID', {
            hostKeyProof: 'server-said',
            hostKeyProved: true,
        });
        expect(out.reason).toBe('host_key_changed');
    });

    it('is never taken from an answer of the host', async () => {
        const key = await hostKey();
        hostAnswers({ ...bound(key), host_key_proof: 'pin-v1', hostKeyProof: 'pin-v1' });
        await BackendClient.validatePin('123456', 'pc');
        expect(idb.record(RECORD).hostKeyProof).toBe('tofu');
    });
});

describe("this machine's loopback page, by its exact name", () => {
    const at = (hostname) => ({ hostname });
    it.each(['localhost', '127.0.0.1', '[::1]'])('holds for %s', (name) => {
        expect(isLoopbackPage(at(name))).toBe(true);
    });
    it.each([
        'localhost.example',
        'sub.localhost',
        '127.0.0.2',
        '::1',
        'gaming-pc.local',
        '192.168.1.20',
        '',
    ])('does not hold for %s', (name) => {
        expect(isLoopbackPage(at(name))).toBe(false);
    });
    it('does not hold without a location', () => {
        expect(isLoopbackPage(null)).toBe(false);
    });
});
