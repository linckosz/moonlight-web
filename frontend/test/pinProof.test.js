/*
 * MoonlightWeb — frontend TNR. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * A PIN login proved rather than sent (MW-PIN-v1, BackendClient.validatePin),
 * against a host that runs the other half of SPAKE2 here: the pairing it
 * proves is kept, a host key other than the one this browser holds included;
 * any failure once the exchange has begun ends the login, with nothing kept
 * and the PIN sent nowhere else; the host key kept is the transcript's own.
 */

// @vitest-environment-options {"url": "https://gaming-pc.local:48443/"}

import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { webcrypto } from 'node:crypto';
import { fakeIndexedDb } from './fixtures/fakeIndexedDb.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { t } from '../js/i18n/i18n.js';
import {
    askPinRebind,
    base64ToBytes,
    bytesToBase64,
    clearPinRebind,
    commitPairing,
    loadOrCreateIdentity,
    makePendingIdentity,
    pinRebindAsked,
    rememberHostIdentity,
} from '../js/util/pairingCrypto.js';
import {
    associatedData,
    finishB,
    lineChannel,
    pinScalar,
    sameBytes,
    shareB,
    tlsChannelOfDigest,
} from '../js/util/spake2.js';

const RECORD = 'mw-bind-v1';
const SEVENS = new Uint8Array(32).fill(7);
const b64url = (bytes) =>
    Buffer.from(bytes)
        .toString('base64')
        .replace(/\+/g, '-')
        .replace(/\//g, '_')
        .replace(/=+$/, '');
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

/**
 * A host that proves PINs, showing @p pin under @p key. What it may do wrong:
 * answer the first round with @p startError, send @p pb in place of its share,
 * a @p tlsKey of its own wording, a wrong confirmation (@p badConfirm), name
 * another key or id in the second round's answer, or answer the second round
 * with @p finishError.
 */
function provingHost({
    pin,
    key,
    tunnel = false,
    startError = null,
    pb = null,
    tlsKey = null,
    badConfirm = false,
    finishKey = null,
    finishId = null,
    finishError = null,
}) {
    const host = { keys: null, clientKey: null };
    post.mockImplementation(async (path, body) => {
        if (path === '/api/auth/pin/start') {
            if (startError) throw startError;
            const w = await pinScalar(pin);
            const b = shareB(w);
            const channel = tunnel
                ? await lineChannel(base64ToBytes(key))
                : tlsChannelOfDigest(SEVENS);
            host.clientKey = body.public_key;
            host.keys = await finishB(
                w,
                b,
                base64ToBytes(body.pa),
                base64ToBytes(body.public_key),
                base64ToBytes(key),
                associatedData(channel),
            );
            return {
                protocol: 'MW-PIN-v1',
                exchange: 'EXCHANGE-1',
                pb: pb ?? bytesToBase64(b.element),
                host_public_key: key,
                host_id: 'HOST-ID',
                ...(tunnel ? {} : { tls_key: tlsKey ?? b64url(SEVENS) }),
            };
        }
        if (path === '/api/auth/pin/finish') {
            if (finishError) throw finishError;
            if (!host.keys || !sameBytes(base64ToBytes(body.confirm), host.keys.confirmA)) {
                throw Object.assign(new Error('invalid_pin'), {
                    statusCode: 401,
                    responseBody: { status: 'error', error: 'invalid_pin', remaining: 4 },
                });
            }
            return {
                status: 'ok',
                protocol: 'MW-PIN-v1',
                remembered: true,
                confirm: bytesToBase64(badConfirm ? new Uint8Array(32) : host.keys.confirmB),
                pairing_key: 'bound',
                host_public_key: finishKey ?? key,
                host_id: finishId ?? 'HOST-ID',
            };
        }
        if (path === '/api/auth/logout') return { status: 'ok' };
        throw new Error(`no ${path} here`);
    });
    return host;
}

const called = (path) => post.mock.calls.some((c) => c[0] === path);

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
    clearPinRebind();
    delete globalThis.indexedDB;
    vi.restoreAllMocks();
    vi.unstubAllGlobals();
});

describe('a PIN proved to the host', () => {
    it('keeps the pairing it proved, a renewed host key included', async () => {
        await pairedWith(await hostKey());
        const renewed = await hostKey();
        const host = provingHost({ pin: '424242', key: renewed });
        const resp = await BackendClient.validatePin('424242', 'pc');
        expect(resp.status).toBe('ok');
        expect(resp.mwBind).toEqual({ stored: true, hostKeyChanged: true, reason: '' });
        const after = idb.record(RECORD);
        expect(after.hostPublicKey).toBe(renewed);
        expect(after.hostId).toBe('HOST-ID');
        expect(bytesToBase64(after.publicKeySpki)).toBe(host.clientKey);
        expect(called('/api/auth/validate')).toBe(false);
        expect(console.log).toHaveBeenCalledWith(
            '[MW-BIND] pairing record replaced (host key changed: yes)',
        );
    });

    it('keeps a new key of its own under the same host key', async () => {
        const key = await hostKey();
        const before = await pairedWith(key);
        provingHost({ pin: '424242', key });
        const resp = await BackendClient.validatePin('424242', 'pc');
        expect(resp.mwBind).toEqual({ stored: true, hostKeyChanged: false, reason: '' });
        expect(idb.record(RECORD).privateKey).not.toBe(before.privateKey);
    });

    it('proves itself on the line, by the host key', async () => {
        const key = await hostKey();
        provingHost({ pin: '424242', key, tunnel: true });
        const resp = await BackendClient.validatePin('424242', 'pc');
        expect(resp.mwBind.stored).toBe(true);
        expect(idb.record(RECORD).hostPublicKey).toBe(key);
    });

    it('sends the PIN to no route at all', async () => {
        provingHost({ pin: '424242', key: await hostKey() });
        await BackendClient.validatePin('424242', 'pc');
        for (const [, body] of post.mock.calls) {
            expect(JSON.stringify(body ?? {})).not.toContain('424242');
        }
    });
});

describe('a PIN that does not prove keeps nothing and goes nowhere else', () => {
    async function refused(options, status = 0) {
        const before = await pairedWith(await hostKey());
        provingHost(options);
        const err = await BackendClient.validatePin('424242', 'pc').then(
            () => null,
            (e) => e,
        );
        expect(err).not.toBeNull();
        expect(err.statusCode).toBe(status);
        const after = idb.record(RECORD);
        expect(after.privateKey).toBe(before.privateKey);
        expect(after.hostPublicKey).toBe(before.hostPublicKey);
        expect(called('/api/auth/validate')).toBe(false);
        return err;
    }

    it('a wrong PIN', async () => {
        const err = await refused({ pin: '999999', key: await hostKey() }, 401);
        expect(err.responseBody.remaining).toBe(4);
    });

    it('a second round answered as missing, or lost on the way', async () => {
        for (const finishError of [
            Object.assign(new Error('Not found'), { statusCode: 404 }),
            new TypeError('Failed to fetch'),
        ]) {
            idb = fakeIndexedDb();
            globalThis.indexedDB = idb;
            post.mockReset();
            const before = await pairedWith(await hostKey());
            provingHost({ pin: '424242', key: await hostKey(), finishError });
            await expect(BackendClient.validatePin('424242', 'pc')).rejects.toBe(finishError);
            expect(called('/api/auth/pin/finish')).toBe(true);
            expect(called('/api/auth/validate')).toBe(false);
            expect(idb.record(RECORD).privateKey).toBe(before.privateKey);
            expect(idb.record(RECORD).hostPublicKey).toBe(before.hostPublicKey);
        }
    });

    it("the host's confirmation that does not verify", async () => {
        await refused({ pin: '424242', key: await hostKey(), badConfirm: true });
        expect(called('/api/auth/logout')).toBe(true);
    });

    it('another host key named in the second round than the transcript holds', async () => {
        await refused({ pin: '424242', key: await hostKey(), finishKey: await hostKey() });
        expect(called('/api/auth/logout')).toBe(true);
    });

    it('another host id named in the second round', async () => {
        await refused({ pin: '424242', key: await hostKey(), finishId: 'ANOTHER-ID' });
    });

    it('a share that is no point of the curve: the second round is never sent', async () => {
        const off = new Uint8Array(65);
        off[0] = 4;
        off[64] = 1;
        await refused({ pin: '424242', key: await hostKey(), pb: bytesToBase64(off) });
        expect(called('/api/auth/pin/finish')).toBe(false);
    });

    it('a TLS key that is no base64url', async () => {
        await refused({ pin: '424242', key: await hostKey(), tlsKey: '!!not base64!!' });
        expect(called('/api/auth/pin/finish')).toBe(false);
    });

    it('a first round refused other than as missing', async () => {
        for (const status of [429, 503, 400]) {
            idb = fakeIndexedDb();
            globalThis.indexedDB = idb;
            post.mockReset();
            const startError = Object.assign(new Error('refused'), { statusCode: status });
            await refused({ pin: '424242', key: await hostKey(), startError }, status);
        }
    });
});

describe('a host with no MW-PIN-v1', () => {
    it('is given the PIN, and its key is taken only as a first pairing', async () => {
        const key = await hostKey();
        post.mockImplementation(async (path) => {
            if (path === '/api/auth/pin/start') {
                throw Object.assign(new Error('Not found'), { statusCode: 404 });
            }
            return { status: 'ok', pairing_key: 'bound', host_public_key: key, host_id: 'HOST-ID' };
        });
        const resp = await BackendClient.validatePin('424242', 'pc');
        expect(called('/api/auth/validate')).toBe(true);
        expect(resp.mwBind.stored).toBe(true);
        expect(idb.record(RECORD).hostPublicKey).toBe(key);
    });
});

/** The paths this page posted to, in order. */
const paths = () => post.mock.calls.map((c) => c[0]);

/** No body this page sent holds @p pin. */
function pinSentNowhere(pin = '424242') {
    for (const [, body] of post.mock.calls) {
        expect(JSON.stringify(body ?? {})).not.toContain(pin);
    }
}

/** A host with no MW-PIN-v1 here (404), that would bind whatever it is given. */
function hostWithoutProof(key) {
    post.mockImplementation(async (path) => {
        if (path === '/api/auth/pin/start') {
            throw Object.assign(new Error('Not found'), { statusCode: 404 });
        }
        if (path === '/api/auth/logout') return { status: 'ok' };
        return { status: 'ok', pairing_key: 'bound', host_public_key: key, host_id: 'HOST-ID' };
    });
}

/** This browser paired with the host of @p key through a PIN it proved. */
async function provedWith(key) {
    const pending = await makePendingIdentity();
    const out = await commitPairing(pending, key, 'HOST-ID', { hostKeyProof: 'pin-v1' });
    expect(out.stored).toBe(true);
    return { ...idb.record(RECORD) };
}

describe('after a refused identity sent this tab to the PIN screen', () => {
    it('a host that cannot prove is given no PIN, and nothing is let go', async () => {
        const before = await pairedWith(await hostKey());
        askPinRebind();
        hostWithoutProof(await hostKey());
        const err = await BackendClient.validatePin('424242', 'pc').then(
            () => null,
            (e) => e,
        );
        expect(err.responseBody.error).toBe('pin_proof_unavailable');
        expect(err.message).toBe(t('login.proofUnavailable'));
        expect(paths()).toEqual(['/api/auth/pin/start']);
        pinSentNowhere();
        expect(idb.record(RECORD).privateKey).toBe(before.privateKey);
        expect(idb.record(RECORD).hostPublicKey).toBe(before.hostPublicKey);
        expect(pinRebindAsked()).toBe(true);
    });

    it('a proved PIN ends the old session before the new one, and replaces the pairing', async () => {
        await pairedWith(await hostKey());
        askPinRebind();
        const renewed = await hostKey();
        provingHost({ pin: '424242', key: renewed });
        const resp = await BackendClient.validatePin('424242', 'pc');
        expect(resp.mwBind).toEqual({ stored: true, hostKeyChanged: true, reason: '' });
        expect(paths()).toEqual([
            '/api/auth/pin/start',
            '/api/auth/logout',
            '/api/auth/pin/finish',
        ]);
        expect(idb.record(RECORD).hostPublicKey).toBe(renewed);
        expect(idb.record(RECORD).hostKeyProof).toBe('pin-v1');
        expect(pinRebindAsked()).toBe(false);
        pinSentNowhere();
    });

    it('a wrong PIN: start, the old session ended, finish, nothing else, nothing kept', async () => {
        const before = await pairedWith(await hostKey());
        askPinRebind();
        provingHost({ pin: '999999', key: await hostKey() });
        await expect(BackendClient.validatePin('424242', 'pc')).rejects.toMatchObject({
            statusCode: 401,
        });
        expect(paths()).toEqual([
            '/api/auth/pin/start',
            '/api/auth/logout',
            '/api/auth/pin/finish',
        ]);
        pinSentNowhere();
        expect(idb.record(RECORD).privateKey).toBe(before.privateKey);
        expect(idb.record(RECORD).hostPublicKey).toBe(before.hostPublicKey);
        expect(pinRebindAsked()).toBe(true);
    });

    it('lets nothing else go: no other host, no setting', async () => {
        await pairedWith(await hostKey());
        const other = await makePendingIdentity();
        await commitPairing(other, await hostKey(), 'OTHER-ID', { forHost: 'other' });
        const otherBefore = { ...idb.record('mw-bind-v1:other') };
        localStorage.setItem('mw-streaming-settings', '{"codec":"h264"}');
        localStorage.setItem('mw_client_uniqueid', 'DEVICE');
        askPinRebind();
        provingHost({ pin: '424242', key: await hostKey() });
        await BackendClient.validatePin('424242', 'pc');
        expect(idb.record('mw-bind-v1:other')).toEqual(otherBefore);
        expect(localStorage.getItem('mw-streaming-settings')).toBe('{"codec":"h264"}');
        expect(localStorage.getItem('mw_client_uniqueid')).toBe('DEVICE');
        localStorage.removeItem('mw-streaming-settings');
        localStorage.removeItem('mw_client_uniqueid');
    });

    it('a logout that fails does not stop the exchange', async () => {
        await pairedWith(await hostKey());
        askPinRebind();
        const host = provingHost({ pin: '424242', key: await hostKey() });
        const proving = post.getMockImplementation();
        post.mockImplementation(async (path, body) => {
            if (path === '/api/auth/logout') throw new TypeError('Failed to fetch');
            return proving(path, body);
        });
        const resp = await BackendClient.validatePin('424242', 'pc');
        expect(resp.mwBind.stored).toBe(true);
        expect(bytesToBase64(idb.record(RECORD).publicKeySpki)).toBe(host.clientKey);
    });

    it.each([
        [
            'a share that is no point of the curve',
            () => ({ pb: bytesToBase64(new Uint8Array(65)) }),
        ],
        ['a TLS key that is no base64url', () => ({ tlsKey: '!!not base64!!' })],
    ])('%s: no logout, no second round, nothing sent elsewhere', async (_case, wrong) => {
        const before = await pairedWith(await hostKey());
        askPinRebind();
        provingHost({ pin: '424242', key: await hostKey(), ...wrong() });
        await expect(BackendClient.validatePin('424242', 'pc')).rejects.toBeTruthy();
        expect(paths()).toEqual(['/api/auth/pin/start']);
        expect(idb.record(RECORD).privateKey).toBe(before.privateKey);
    });
});

describe('a host that proved its key to this browser', () => {
    it('answering it can prove no more: no PIN sent, nothing let go', async () => {
        const key = await hostKey();
        const before = await provedWith(key);
        hostWithoutProof(key);
        const err = await BackendClient.validatePin('424242', 'pc').then(
            () => null,
            (e) => e,
        );
        expect(err.responseBody.error).toBe('pin_proof_unavailable');
        expect(paths()).toEqual(['/api/auth/pin/start']);
        pinSentNowhere();
        expect(idb.record(RECORD).privateKey).toBe(before.privateKey);
    });

    it('proving again: the old session stays until the new one is set', async () => {
        const key = await hostKey();
        await provedWith(key);
        provingHost({ pin: '424242', key });
        const resp = await BackendClient.validatePin('424242', 'pc');
        expect(resp.mwBind.stored).toBe(true);
        expect(paths()).toEqual(['/api/auth/pin/start', '/api/auth/pin/finish']);
    });
});

describe('a host key never proved here keeps the PIN through a host without MW-PIN-v1', () => {
    it('taken on first use', async () => {
        const key = await hostKey();
        await pairedWith(key);
        expect(idb.record(RECORD).hostKeyProof).toBe('tofu');
        hostWithoutProof(key);
        const resp = await BackendClient.validatePin('424242', 'pc');
        expect(called('/api/auth/validate')).toBe(true);
        expect(resp.mwBind.stored).toBe(true);
        expect(idb.record(RECORD).hostKeyProof).toBe('tofu');
    });

    it('kept by an earlier version, with no proof written: as taken on first use', async () => {
        const key = await hostKey();
        await pairedWith(key);
        delete idb.record(RECORD).hostKeyProof;
        hostWithoutProof(key);
        await BackendClient.validatePin('424242', 'pc');
        expect(called('/api/auth/validate')).toBe(true);
    });

    it("another host's proved pairing changes nothing for this one", async () => {
        const key = await hostKey();
        await pairedWith(key);
        const pending = await makePendingIdentity();
        await commitPairing(pending, await hostKey(), 'OTHER-ID', {
            forHost: 'other',
            hostKeyProof: 'pin-v1',
        });
        expect(idb.record('mw-bind-v1:other').hostKeyProof).toBe('pin-v1');
        hostWithoutProof(key);
        await BackendClient.validatePin('424242', 'pc');
        expect(called('/api/auth/validate')).toBe(true);
    });
});
