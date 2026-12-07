/*
 * MoonlightWeb — browser-based Sunshine/GameStream client.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 */

/**
 * MW-PIN-v1 on the page's side (docs/design/tls-key-proof.md §3): the PIN
 * proved, never sent. SPAKE2, RFC 9382, ciphersuite P256-SHA256-HKDF-HMAC,
 * this page being A (it goes first, uses M) and the host B (uses N). The
 * identities are this browser's pairing key and the host's key, both SPKI DER:
 * the transcript's identities authenticate both keys. A page cannot read the
 * TLS key it was served, so the channel it mixes in is the one the host names.
 *
 * The bytes must stay identical to backend/src/common/PinBinding.cpp.
 *
 * WebCrypto has no point addition, nor a multiplication of a point it did not
 * make, so the group arithmetic is here, on BigInt (Jacobian coordinates,
 * double-and-add). Its time depends on the scalars: x is drawn afresh for each
 * run, and w comes from the PIN, whose timing only a script running in this
 * same page could measure. Hashes, HKDF and HMAC are WebCrypto's.
 */

import { buildSignedMessage } from './pairingCrypto.js';

export const PIN_PROTOCOL = 'MW-PIN-v1';

// ── P-256 ──────────────────────────────────────────────────────────────────

const P = 0xffffffff00000001000000000000000000000000ffffffffffffffffffffffffn;
const N_ORDER = 0xffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551n;
const B = 0x5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604bn;
const GX = 0x6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296n;
const GY = 0x4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5n;

/** The group's order, n. */
export const ORDER = N_ORDER;

// RFC 9382 §6, P-256, compressed SEC1: points nobody knows the discrete log of.
const M_HEX = '02886e2f97ace46e55ba9dd7242579f2993b64e16ef3dcab95afd497333d8fa12f';
const N_HEX = '03d8bbd6c639c62937b04d997f38c3770719c629d7014d49a24b4f98baa1292b49';

const SCALAR_BYTES = 32;
const ELEMENT_BYTES = 65;
const HALF = 16;

/** A point in Jacobian coordinates; z = 0 is the identity. @typedef {{ x: bigint, y: bigint, z: bigint }} Jacobian */

/** @type {Jacobian} */
const INFINITY = Object.freeze({ x: 0n, y: 1n, z: 0n });

/** @param {bigint} a @param {bigint} [m] @returns {bigint} */
function mod(a, m = P) {
    const r = a % m;
    return r < 0n ? r + m : r;
}

/** @param {bigint} base @param {bigint} exp @param {bigint} [m] @returns {bigint} */
function powMod(base, exp, m = P) {
    let result = 1n;
    let b = mod(base, m);
    let e = exp;
    while (e > 0n) {
        if (e & 1n) result = (result * b) % m;
        b = (b * b) % m;
        e >>= 1n;
    }
    return result;
}

/** @param {bigint} a @returns {bigint} */
function invert(a) {
    return powMod(a, P - 2n);
}

/** @param {bigint} x @param {bigint} y */
function onCurve(x, y) {
    return mod(y * y) === mod(x * x * x - 3n * x + B);
}

/** @param {Jacobian} pt */
function isInfinity(pt) {
    return pt.z === 0n;
}

/** @param {bigint} x @param {bigint} y @returns {Jacobian} */
function jacobian(x, y) {
    return { x, y, z: 1n };
}

/** @param {Jacobian} pt @returns {Jacobian} */
function double(pt) {
    if (isInfinity(pt) || pt.y === 0n) return INFINITY;
    const delta = mod(pt.z * pt.z);
    const gamma = mod(pt.y * pt.y);
    const beta = mod(pt.x * gamma);
    const alpha = mod(3n * (pt.x - delta) * (pt.x + delta));
    const x3 = mod(alpha * alpha - 8n * beta);
    const z3 = mod((pt.y + pt.z) * (pt.y + pt.z) - gamma - delta);
    const y3 = mod(alpha * (4n * beta - x3) - 8n * gamma * gamma);
    return { x: x3, y: y3, z: z3 };
}

/** @param {Jacobian} p1 @param {Jacobian} p2 @returns {Jacobian} */
function add(p1, p2) {
    if (isInfinity(p1)) return p2;
    if (isInfinity(p2)) return p1;
    const z1z1 = mod(p1.z * p1.z);
    const z2z2 = mod(p2.z * p2.z);
    const u1 = mod(p1.x * z2z2);
    const u2 = mod(p2.x * z1z1);
    const s1 = mod(p1.y * p2.z * z2z2);
    const s2 = mod(p2.y * p1.z * z1z1);
    if (u1 === u2) return s1 === s2 ? double(p1) : INFINITY;
    const h = mod(u2 - u1);
    const i = mod(4n * h * h);
    const j = mod(h * i);
    const r = mod(2n * (s2 - s1));
    const v = mod(u1 * i);
    const x3 = mod(r * r - j - 2n * v);
    const y3 = mod(r * (v - x3) - 2n * s1 * j);
    const z3 = mod(((p1.z + p2.z) * (p1.z + p2.z) - z1z1 - z2z2) * h);
    return { x: x3, y: y3, z: z3 };
}

/** @param {Jacobian} pt @returns {Jacobian} */
function negate(pt) {
    return isInfinity(pt) ? pt : { x: pt.x, y: mod(-pt.y), z: pt.z };
}

/** @param {bigint} k @param {Jacobian} pt @returns {Jacobian} */
function multiply(k, pt) {
    const scalar = mod(k, N_ORDER);
    let acc = INFINITY;
    for (let bit = BigInt(scalar.toString(2).length) - 1n; bit >= 0n; bit--) {
        acc = double(acc);
        if ((scalar >> bit) & 1n) acc = add(acc, pt);
    }
    return acc;
}

/**
 * Affine coordinates of @p pt, or null at infinity.
 * @param {Jacobian} pt
 */
function affine(pt) {
    if (isInfinity(pt)) return null;
    const zInv = invert(pt.z);
    const zInv2 = mod(zInv * zInv);
    return { x: mod(pt.x * zInv2), y: mod(pt.y * zInv2 * zInv) };
}

// ── Encodings ──────────────────────────────────────────────────────────────

export function bytesToBigInt(bytes) {
    let v = 0n;
    for (const b of bytes) v = (v << 8n) | BigInt(b);
    return v;
}

export function bigIntToBytes(v, length = SCALAR_BYTES) {
    const out = new Uint8Array(length);
    let rest = v;
    for (let i = length - 1; i >= 0; i--) {
        out[i] = Number(rest & 0xffn);
        rest >>= 8n;
    }
    return out;
}

export function hexToBytes(hex) {
    const out = new Uint8Array(hex.length / 2);
    for (let i = 0; i < out.length; i++) out[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16);
    return out;
}

/** Uncompressed SEC1 of a point other than the identity: 0x04 ‖ x ‖ y. */
function encode(pt) {
    const a = affine(pt);
    if (!a) return null;
    const out = new Uint8Array(ELEMENT_BYTES);
    out[0] = 0x04;
    out.set(bigIntToBytes(a.x), 1);
    out.set(bigIntToBytes(a.y), 1 + SCALAR_BYTES);
    return out;
}

/**
 * A point a peer sent (RFC 9382 §7): uncompressed SEC1 only, both coordinates
 * below p, on the curve. Null for anything else — the run is over.
 */
export function decodeElement(bytes) {
    if (!(bytes instanceof Uint8Array) || bytes.length !== ELEMENT_BYTES || bytes[0] !== 0x04) {
        return null;
    }
    const x = bytesToBigInt(bytes.subarray(1, 1 + SCALAR_BYTES));
    const y = bytesToBigInt(bytes.subarray(1 + SCALAR_BYTES));
    if (x >= P || y >= P || !onCurve(x, y)) return null;
    return jacobian(x, y);
}

/** One of the RFC's compressed constants. */
function decodeCompressed(hex) {
    const bytes = hexToBytes(hex);
    const x = bytesToBigInt(bytes.subarray(1));
    const rhs = mod(x * x * x - 3n * x + B);
    let y = powMod(rhs, (P + 1n) / 4n);
    if (mod(y * y) !== rhs) throw new Error('not a point');
    if ((y & 1n) !== BigInt(bytes[0] & 1)) y = mod(-y);
    return jacobian(x, y);
}

const G = jacobian(GX, GY);
const M = decodeCompressed(M_HEX);
const NPOINT = decodeCompressed(N_HEX);

/** M and N as the RFC prints them, compressed, and as elements (uncompressed). */
export const RFC_M_HEX = M_HEX;
export const RFC_N_HEX = N_HEX;
export const M_ELEMENT = encode(M);
export const N_ELEMENT = encode(NPOINT);

/**
 * k·Q for the tests that hold this arithmetic to WebCrypto's: @p q an
 * uncompressed element, null when it is not one or the product is the
 * identity. Q absent: the base point.
 */
export function scalarMultiply(k, q = null) {
    const point = q ? decodeElement(q) : G;
    if (!point) return null;
    return encode(multiply(k, point));
}

// ── The protocol ───────────────────────────────────────────────────────────

const subtle = () => globalThis.crypto.subtle;

async function sha(name, bytes) {
    return new Uint8Array(await subtle().digest(name, bytes));
}

async function hmac(key, message) {
    const k = await subtle().importKey('raw', key, { name: 'HMAC', hash: 'SHA-256' }, false, [
        'sign',
    ]);
    return new Uint8Array(await subtle().sign('HMAC', k, message));
}

/** HKDF-SHA256 (RFC 5869) with no salt, one block: KcA ‖ KcB. */
async function hkdfOneBlock(ikm, info) {
    const k = await subtle().importKey('raw', ikm, 'HKDF', false, ['deriveBits']);
    const bits = await subtle().deriveBits(
        { name: 'HKDF', hash: 'SHA-256', salt: new Uint8Array(32), info },
        k,
        256,
    );
    return new Uint8Array(bits);
}

function concat(...parts) {
    let total = 0;
    for (const p of parts) total += p.length;
    const out = new Uint8Array(total);
    let at = 0;
    for (const p of parts) {
        out.set(p, at);
        at += p.length;
    }
    return out;
}

/** RFC 9382's len(x) ‖ x: eight bytes, little-endian. */
function field(bytes) {
    const length = new Uint8Array(8);
    new DataView(length.buffer).setBigUint64(0, BigInt(bytes.length), true);
    return concat(length, bytes);
}

function utf8(text) {
    return new TextEncoder().encode(text);
}

/**
 * w for @p pin: SHA-512 of the framed PIN, reduced modulo n, 32 bytes
 * big-endian (PinBinding::pinScalar).
 */
export async function pinScalar(pin) {
    const digest = await sha('SHA-512', buildSignedMessage([`${PIN_PROTOCOL}|w`, utf8(pin)]));
    return bigIntToBytes(mod(bytesToBigInt(digest), N_ORDER));
}

/** The channel of a direct TLS connection, by the SHA-256 of its key. */
export function tlsChannelOfDigest(digest) {
    return buildSignedMessage(['tls', digest]);
}

/** The channel of a rendezvous line: the SHA-256 of the host's key. */
export async function lineChannel(hostSpki) {
    return buildSignedMessage(['line', await sha('SHA-256', hostSpki)]);
}

/** RFC 9382 §4's associated data: the protocol, then the channel. */
export function associatedData(channel) {
    return buildSignedMessage([PIN_PROTOCOL, channel]);
}

function randomScalar() {
    for (;;) {
        const k = bytesToBigInt(globalThis.crypto.getRandomValues(new Uint8Array(SCALAR_BYTES)));
        if (k > 0n && k < N_ORDER) return k;
    }
}

/** scalar·P + w·Q: a party's share, Q being M for A and N for B. */
function makeShare(w, given, constant) {
    const scalar = given ? bytesToBigInt(given) : randomScalar();
    if (scalar <= 0n || scalar >= N_ORDER) return null;
    const element = encode(add(multiply(scalar, G), multiply(bytesToBigInt(w), constant)));
    return element ? { scalar, element } : null;
}

/** K = scalar·(peer − w·Q), or null for a peer element that is none, or K at the identity. */
function sharedElement(w, scalar, peer, constant) {
    const theirs = decodeElement(peer);
    if (!theirs || w.length !== SCALAR_BYTES) return null;
    const blinded = mod(scalar * bytesToBigInt(w), N_ORDER);
    return encode(add(multiply(scalar, theirs), negate(multiply(blinded, constant))));
}

/** What a finished run gives both parties alike (RFC 9382 §4). */
async function keysOf(idA, idB, pA, pB, k, w, aad) {
    const transcript = concat(field(idA), field(idB), field(pA), field(pB), field(k), field(w));
    const hash = await sha('SHA-256', transcript);
    const ka = hash.slice(HALF);
    const kc = await hkdfOneBlock(ka, concat(utf8('ConfirmationKeys'), aad));
    const kcA = kc.slice(0, HALF);
    const kcB = kc.slice(HALF);
    return {
        transcript,
        k,
        ke: hash.slice(0, HALF),
        ka,
        kcA,
        kcB,
        confirmA: await hmac(kcA, transcript),
        confirmB: await hmac(kcB, transcript),
    };
}

/**
 * A's share: pA = x·P + w·M, x uniform in [1, n) unless given (the RFC's
 * vectors). Null when it falls on the identity.
 */
export function shareA(w, x = null) {
    return makeShare(w, x, M);
}

/** B's share, pB = y·P + w·N: the host's half, for the tests that run both ends. */
export function shareB(w, y = null) {
    return makeShare(w, y, NPOINT);
}

/**
 * A's keys once pB is in: K = x·(pB − w·N), and from the transcript Ke, Ka,
 * KcA, KcB and both confirmations (RFC 9382 §4). Null for a pB that is no
 * element (decodeElement), or a K at the identity: the run is over.
 */
export async function finishA(w, share, pB, idA, idB, aad) {
    if (!share) return null;
    const k = sharedElement(w, share.scalar, pB, NPOINT);
    return k ? keysOf(idA, idB, share.element, pB, k, w, aad) : null;
}

/** B's keys once pA is in: the host's half, for the tests that run both ends. */
export async function finishB(w, share, pA, idA, idB, aad) {
    if (!share) return null;
    const k = sharedElement(w, share.scalar, pA, M);
    return k ? keysOf(idA, idB, pA, share.element, k, w, aad) : null;
}

/** Equal bytes, compared over the whole length. Different lengths never are. */
export function sameBytes(a, b) {
    if (!(a instanceof Uint8Array) || !(b instanceof Uint8Array) || a.length !== b.length) {
        return false;
    }
    let diff = 0;
    for (let i = 0; i < a.length; i++) diff |= a[i] ^ b[i];
    return diff === 0;
}
