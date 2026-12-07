/*
 * MoonlightWeb — frontend TNR. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * On this machine's own loopback page, the direct host key (#k=) may renew
 * the host identity the pairing record holds; a PIN still may not.
 */

// @vitest-environment-options {"url": "https://localhost:48443/"}

import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { webcrypto } from 'node:crypto';
import { fakeIndexedDb } from './fixtures/fakeIndexedDb.js';
import { BackendClient } from '../js/api/BackendClient.js';
import {
    bytesToBase64,
    isLoopbackPage,
    loadOrCreateIdentity,
    rememberHostIdentity,
} from '../js/util/pairingCrypto.js';

const RECORD = 'mw-bind-v1';
let idb;
let post;

async function hostKey() {
    const pair = await crypto.subtle.generateKey({ name: 'ECDSA', namedCurve: 'P-256' }, true, [
        'sign',
        'verify',
    ]);
    return bytesToBase64(new Uint8Array(await crypto.subtle.exportKey('spki', pair.publicKey)));
}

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

describe("this machine's loopback page", () => {
    it('is one', () => {
        expect(isLoopbackPage()).toBe(true);
    });

    it('lets the direct host key renew the host identity', async () => {
        await pairedWith(await hostKey());
        const renewed = await hostKey();
        hostAnswers(bound(renewed));
        const resp = await BackendClient.redeemHostKey('LINK-KEY', { direct: true });
        expect(resp.mwBind).toEqual({ stored: true, hostKeyChanged: true, reason: '' });
        const after = idb.record(RECORD);
        expect(after.hostPublicKey).toBe(renewed);
        expect(bytesToBase64(after.publicKeySpki)).toBe(sent('/api/auth/host-key').public_key);
        expect(after.hostKeyProof).toBe('loopback');
        expect(console.log).toHaveBeenCalledWith(
            '[MW-BIND] pairing record replaced (host key changed: yes)',
        );
    });

    it('gives the PIN to a host without MW-PIN-v1 here, though its key was proved', async () => {
        await pairedWith(await hostKey());
        const renewed = await hostKey();
        hostAnswers(bound(renewed));
        await BackendClient.redeemHostKey('LINK-KEY', { direct: true });
        expect(idb.record(RECORD).hostKeyProof).toBe('loopback');
        hostAnswers(bound(renewed));
        const resp = await BackendClient.validatePin('123456', 'pc');
        expect(sent('/api/auth/validate')).toBeTruthy();
        expect(resp.mwBind.stored).toBe(true);
    });

    it('still refuses another host key from a PIN', async () => {
        const before = await pairedWith(await hostKey());
        hostAnswers(bound(await hostKey()));
        const resp = await BackendClient.validatePin('123456', 'pc');
        expect(resp.mwBind.reason).toBe('host_key_changed');
        expect(idb.record(RECORD).hostPublicKey).toBe(before.hostPublicKey);
        expect(idb.record(RECORD).privateKey).toBe(before.privateKey);
    });
});
