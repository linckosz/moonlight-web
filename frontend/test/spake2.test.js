/*
 * MoonlightWeb — frontend TNR. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * MW-PIN-v1 on the page's side (js/util/spake2.js): RFC 9382's vectors byte
 * for byte, the run the host and the Android TV app compute with the same
 * inputs (fixtures/spake2-vectors.json, taken from
 * backend/tests/test_pin_binding.cpp), the elements a peer may send, and the
 * page's BigInt arithmetic held to WebCrypto's own.
 */

import { describe, it, expect, vi, beforeAll } from 'vitest';
import { webcrypto } from 'node:crypto';
import vectors from './fixtures/spake2-vectors.json';
import {
    M_ELEMENT,
    N_ELEMENT,
    ORDER,
    RFC_M_HEX,
    RFC_N_HEX,
    associatedData,
    bigIntToBytes,
    bytesToBigInt,
    decodeElement,
    finishA,
    finishB,
    hexToBytes,
    pinScalar,
    sameBytes,
    scalarMultiply,
    shareA,
    shareB,
    tlsChannelOfDigest,
} from '../js/util/spake2.js';

const P = 0xffffffff00000001000000000000000000000000ffffffffffffffffffffffffn;
const utf8 = (s) => new TextEncoder().encode(s);
const hex = (bytes) => Array.from(bytes, (b) => b.toString(16).padStart(2, '0')).join('');
const b64url = (bytes) =>
    Buffer.from(bytes)
        .toString('base64')
        .replace(/\+/g, '-')
        .replace(/\//g, '_')
        .replace(/=+$/, '');
const fromB64url = (text) => new Uint8Array(Buffer.from(text, 'base64url'));

beforeAll(() => {
    if (!globalThis.crypto?.subtle) vi.stubGlobal('crypto', webcrypto);
});

describe("RFC 9382's vectors, byte for byte", () => {
    it.each(vectors.rfc9382.map((v, i) => [i + 1, v]))('vector %i', async (_i, v) => {
        const w = hexToBytes(v.w);
        const a = shareA(w, hexToBytes(v.x));
        const b = shareB(w, hexToBytes(v.y));
        expect(hex(a.element)).toBe(v.pA);
        expect(hex(b.element)).toBe(v.pB);
        const idA = utf8(v.idA);
        const idB = utf8(v.idB);
        const empty = new Uint8Array(0);
        const keysA = await finishA(w, a, b.element, idA, idB, empty);
        const keysB = await finishB(w, b, a.element, idA, idB, empty);
        for (const keys of [keysA, keysB]) {
            expect(hex(keys.k)).toBe(v.k);
            expect(hex(keys.transcript)).toBe(v.tt);
            expect(hex(keys.ke)).toBe(v.ke);
            expect(hex(keys.ka)).toBe(v.ka);
            expect(hex(keys.kcA)).toBe(v.kcA);
            expect(hex(keys.kcB)).toBe(v.kcB);
            expect(hex(keys.confirmA)).toBe(v.confirmA);
            expect(hex(keys.confirmB)).toBe(v.confirmB);
        }
    });
});

describe('MW-PIN-v1 as the host frames it', () => {
    const run = vectors.knownRun;

    it('w is the framed PIN hashed and reduced', async () => {
        expect(hex(await pinScalar(run.pin))).toBe(run.w);
        expect(hex(await pinScalar('123457'))).not.toBe(run.w);
    });

    it('gives the bytes the host and the TV compute', async () => {
        const w = await pinScalar(run.pin);
        const a = shareA(w, hexToBytes(run.x));
        const b = shareB(w, hexToBytes(run.y));
        expect(hex(a.element)).toBe(run.pA);
        expect(hex(b.element)).toBe(run.pB);
        const aad = associatedData(tlsChannelOfDigest(hexToBytes(run.tlsKeyDigestHex)));
        const keys = await finishA(w, a, b.element, utf8(run.idA), hexToBytes(run.idBHex), aad);
        expect(hex(keys.confirmA)).toBe(run.confirmA);
        expect(hex(keys.confirmB)).toBe(run.confirmB);
    });

    it('frames the channel and the associated data as the host does', () => {
        const sevens = new Uint8Array(32).fill(7);
        expect(hex(tlsChannelOfDigest(sevens))).toBe('00000003746c7300000020' + hex(sevens));
        expect(hex(associatedData(tlsChannelOfDigest(sevens)))).toBe(
            '000000094d572d50494e2d76310000002b' + hex(tlsChannelOfDigest(sevens)),
        );
    });

    it('two runs under one PIN confirm each other; a wrong PIN, a wrong key or channel do not', async () => {
        const host = hexToBytes(vectors.knownRun.idBHex);
        const client = utf8('client key');
        const aad = associatedData(tlsChannelOfDigest(new Uint8Array(32).fill(7)));
        const confirmations = async (typed, shown, hostKey = host, hostAad = aad) => {
            const wa = await pinScalar(typed);
            const wb = await pinScalar(shown);
            const a = shareA(wa);
            const b = shareB(wb);
            const ka = await finishA(wa, a, b.element, client, host, aad);
            const kb = await finishB(wb, b, a.element, client, hostKey, hostAad);
            return [sameBytes(ka.confirmA, kb.confirmA), sameBytes(ka.confirmB, kb.confirmB)];
        };
        expect(await confirmations('424242', '424242')).toEqual([true, true]);
        expect(await confirmations('424242', '424243')).toEqual([false, false]);
        expect(await confirmations('424242', '424242', utf8('another host key'))).toEqual([
            false,
            false,
        ]);
        const otherChannel = associatedData(tlsChannelOfDigest(new Uint8Array(32).fill(8)));
        expect(await confirmations('424242', '424242', host, otherChannel)).toEqual([false, false]);
    });
});

describe('the elements a peer may send', () => {
    const run = vectors.knownRun;
    const good = () => hexToBytes(run.pB);

    it('takes an uncompressed point of the curve', () => {
        expect(decodeElement(good())).not.toBeNull();
    });

    it('refuses a point off the curve', () => {
        const off = good();
        off[64] ^= 1;
        expect(decodeElement(off)).toBeNull();
    });

    it('refuses the identity, a compressed point and other lengths', () => {
        expect(decodeElement(new Uint8Array([0]))).toBeNull();
        expect(decodeElement(new Uint8Array(65))).toBeNull();
        const compressed = new Uint8Array(33);
        compressed.set(good().subarray(0, 33));
        compressed[0] = 0x02;
        expect(decodeElement(compressed)).toBeNull();
        const tagged = good();
        tagged[0] = 0x06;
        expect(decodeElement(tagged)).toBeNull();
        expect(decodeElement(good().subarray(0, 64))).toBeNull();
        expect(decodeElement(null)).toBeNull();
    });

    it('refuses a coordinate of p or above, even one that is p plus a point of the curve', () => {
        const point = good();
        const x = bytesToBigInt(point.subarray(1, 33));
        const y = bytesToBigInt(point.subarray(33));
        if (x + P < 1n << 256n) {
            const wide = new Uint8Array(65);
            wide[0] = 4;
            wide.set(bigIntToBytes(x + P), 1);
            wide.set(bigIntToBytes(y), 33);
            expect(decodeElement(wide)).toBeNull();
        }
        const maxed = new Uint8Array(65).fill(0xff);
        maxed[0] = 4;
        expect(decodeElement(maxed)).toBeNull();
        const atP = new Uint8Array(65);
        atP[0] = 4;
        atP.set(bigIntToBytes(P), 1);
        atP.set(bigIntToBytes(y), 33);
        expect(decodeElement(atP)).toBeNull();
    });

    it('ends the run on such an element, and on a K at the identity', async () => {
        const w = await pinScalar('123456');
        const a = shareA(w);
        const off = good();
        off[64] ^= 1;
        expect(await finishA(w, a, off, utf8('a'), utf8('b'), new Uint8Array(0))).toBeNull();
        // pB = w·N with the right w: K = x·(pB − w·N) is the identity.
        const wN = scalarMultiply(bytesToBigInt(w), N_ELEMENT);
        expect(decodeElement(wN)).not.toBeNull();
        expect(await finishA(w, a, wN, utf8('a'), utf8('b'), new Uint8Array(0))).toBeNull();
        // And the host's side alike, for pA = w·M.
        const b = shareB(w);
        const wM = scalarMultiply(bytesToBigInt(w), M_ELEMENT);
        expect(await finishB(w, b, wM, utf8('a'), utf8('b'), new Uint8Array(0))).toBeNull();
    });
});

describe("the BigInt arithmetic, held to WebCrypto's", () => {
    async function ecdhPair() {
        return webcrypto.subtle.generateKey({ name: 'ECDH', namedCurve: 'P-256' }, true, [
            'deriveBits',
        ]);
    }
    async function rawPublic(key) {
        return new Uint8Array(await webcrypto.subtle.exportKey('raw', key));
    }
    /** WebCrypto's x(k·Q), with k given as a private key whose public half is our k·G. */
    async function webCryptoX(k, qPublic) {
        const kG = scalarMultiply(k);
        const d = await webcrypto.subtle.importKey(
            'jwk',
            {
                kty: 'EC',
                crv: 'P-256',
                d: b64url(bigIntToBytes(k)),
                x: b64url(kG.subarray(1, 33)),
                y: b64url(kG.subarray(33)),
                ext: true,
            },
            { name: 'ECDH', namedCurve: 'P-256' },
            false,
            ['deriveBits'],
        );
        return new Uint8Array(
            await webcrypto.subtle.deriveBits({ name: 'ECDH', public: qPublic }, d, 256),
        );
    }

    it("k·G is WebCrypto's public key for 64 of its private keys", async () => {
        for (let i = 0; i < 64; i++) {
            const pair = await ecdhPair();
            const jwk = await webcrypto.subtle.exportKey('jwk', pair.privateKey);
            const k = bytesToBigInt(fromB64url(jwk.d));
            const kG = scalarMultiply(k);
            expect(b64url(kG.subarray(1, 33))).toBe(jwk.x);
            expect(b64url(kG.subarray(33))).toBe(jwk.y);
        }
    });

    it('x(k·Q) is what ECDH derives, for 64 random pairs', async () => {
        for (let i = 0; i < 64; i++) {
            const q = await ecdhPair();
            const qRaw = await rawPublic(q.publicKey);
            const k =
                (bytesToBigInt(webcrypto.getRandomValues(new Uint8Array(32))) % (ORDER - 1n)) + 1n;
            const ours = scalarMultiply(k, qRaw);
            expect(hex(ours.subarray(1, 33))).toBe(hex(await webCryptoX(k, q.publicKey)));
        }
    });

    it('holds at k = 1, k = n − 1, and for k·G of either parity', async () => {
        const q = await ecdhPair();
        const qRaw = await rawPublic(q.publicKey);
        const parities = new Set();
        const ks = [1n, ORDER - 1n, 2n, 3n, 4n, 5n, 6n, 7n];
        for (const k of ks) {
            const ours = scalarMultiply(k, qRaw);
            expect(hex(ours.subarray(1, 33))).toBe(hex(await webCryptoX(k, q.publicKey)));
            parities.add(scalarMultiply(k)[64] & 1);
        }
        expect(parities).toEqual(new Set([0, 1]));
        // 1·Q is Q, and (n−1)·Q is −Q.
        expect(hex(scalarMultiply(1n, qRaw))).toBe(hex(qRaw));
        const minus = scalarMultiply(ORDER - 1n, qRaw);
        expect(hex(minus.subarray(1, 33))).toBe(hex(qRaw.subarray(1, 33)));
        expect(bytesToBigInt(minus.subarray(33)) + bytesToBigInt(qRaw.subarray(33))).toBe(P);
        // n·Q is the identity: no element.
        expect(scalarMultiply(ORDER, qRaw)).toBeNull();
    });
});

describe('the constants and the comparison', () => {
    it("M and N are the RFC's for P-256, as the host has them", () => {
        // RFC 9382 §6, P-256 (and backend/src/common/PinBinding.cpp, M_HEX, N_HEX).
        expect(RFC_M_HEX).toBe(
            '02886e2f97ace46e55ba9dd7242579f2993b64e16ef3dcab95afd497333d8fa12f',
        );
        expect(RFC_N_HEX).toBe(
            '03d8bbd6c639c62937b04d997f38c3770719c629d7014d49a24b4f98baa1292b49',
        );
        // Decoded on the curve, with the parity their prefix names.
        for (const [compressed, element] of [
            [RFC_M_HEX, M_ELEMENT],
            [RFC_N_HEX, N_ELEMENT],
        ]) {
            expect(decodeElement(element)).not.toBeNull();
            expect(hex(element.subarray(1, 33))).toBe(compressed.slice(2));
            expect(element[64] & 1).toBe(parseInt(compressed.slice(0, 2), 16) & 1);
        }
    });

    it('compares every byte, and never two lengths', () => {
        expect(sameBytes(new Uint8Array([1, 2, 3]), new Uint8Array([1, 2, 3]))).toBe(true);
        expect(sameBytes(new Uint8Array([1, 2, 3]), new Uint8Array([1, 2, 4]))).toBe(false);
        expect(sameBytes(new Uint8Array([1, 2]), new Uint8Array([1, 2, 0]))).toBe(false);
        expect(sameBytes(null, new Uint8Array(0))).toBe(false);
        expect(sameBytes(new Uint8Array(0), new Uint8Array(0))).toBe(true);
    });
});
