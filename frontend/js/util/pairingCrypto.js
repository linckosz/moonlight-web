/*
 * MoonlightWeb — browser-based Sunshine/GameStream client.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program. If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * MW-BIND-v1 — the browser half.
 *
 * Signaling will one day be relayed by an introduction server. That server must
 * not be able to swap the DTLS fingerprints, terminate DTLS itself and inject
 * keyboard and mouse events into the host's desktop. So each side signs the
 * fingerprint it commits to, with a key the server has never seen.
 *
 * The private key is generated with `extractable: false`. JavaScript running on
 * this page — including a malicious bootstrap — can ask it for a signature but
 * can never read it out. That does not stop such code from *using* the key while
 * it runs; see §8 of docs/design/pairing-signature.md for what this does and
 * does not cover.
 *
 * The byte layout below must stay identical to backend/src/common/PairingCrypto.cpp.
 */

import { tunnelHostId } from '../net/tunnelBridge.js';

const DB_NAME = 'mw-pairing';
const DB_VERSION = 1;
const STORE = 'keys';

/**
 * The record this browser's pairing with THIS host lives in.
 *
 * One record per host, and working out which host that is depends on how we got
 * here. Reached at the host's own address, the origin already names it, and the
 * bare id below is that record — unchanged, so nobody re-pairs.
 *
 * Through the rendezvous, every host a person owns is reached at the SAME
 * origin, and a single record would hand all of them one key. That is not merely
 * untidy: the host identity stored alongside is trust-on-first-use, so the
 * second machine would present a different host key, be refused as a
 * substitution, and simply stop working. Hence the id in the record name there.
 */
function recordId(forHost) {
    const hostId = forHost || tunnelHostId();
    return hostId ? `mw-bind-v1:${hostId}` : 'mw-bind-v1';
}

const PROTOCOL = 'MW-BIND-v1';

/**
 * The reason a transport reports when the binding fails — the host's signature
 * does not verify, or we could not sign our own half.
 *
 * It ends the launch; it is never a cue to try the next transport. The wss rung
 * carries the stream over the signalling socket itself, with no DTLS and so
 * nothing to bind: falling back to it after a refusal would hand the session to
 * exactly the peer that just failed to prove itself. A check whose failure can be
 * walked around is no check at all.
 */
export const IDENTITY_REFUSED = 'identity_refused';

/**
 * The same refusal, by an offer that names another host identity than the one
 * this browser paired with (offerNamesAnotherHost). The page knows only that
 * the offer claims it, not that the host really changed: it asks for a PIN
 * (see askPinRebind), and nothing is kept or let go on the offer's word.
 */
export const IDENTITY_CHANGED = 'identity_changed';

/**
 * Where the PIN screen a refused identity opened is noted, for this tab: the
 * page goes there once, and the PIN is then proved or not sent at all
 * (BackendClient.validatePin). Cleared by a proved pairing.
 */
const PIN_REBIND_KEY = 'mw_pin_rebind';

/** Notes that the PIN screen is asked for a refused identity. False when it cannot be. */
export function askPinRebind() {
    try {
        sessionStorage.setItem(PIN_REBIND_KEY, '1');
        return true;
    } catch {
        return false;
    }
}

/** Whether this tab was sent to the PIN screen by a refused identity. */
export function pinRebindAsked() {
    try {
        return sessionStorage.getItem(PIN_REBIND_KEY) === '1';
    } catch {
        return false;
    }
}

/** Forgets it: a pairing was proved. */
export function clearPinRebind() {
    try {
        sessionStorage.removeItem(PIN_REBIND_KEY);
    } catch {
        // Nothing to forget where nothing could be kept.
    }
}

/**
 * Was this tab sent to the PIN screen of `hostId` because this browser has a
 * new pairing key? Set by the entry page (bootstrap/v1/boot.js, markKeyRenewed)
 * when the machine refused the session cookie of the old key. Read once: the
 * mark is removed whatever it holds, and only the exact value '1' counts.
 */
export function takeKeyRenewed(hostId) {
    if (!hostId) return false;
    const key = `mw-key-renewed:${hostId}`;
    try {
        const said = sessionStorage.getItem(key) === '1';
        sessionStorage.removeItem(key);
        return said;
    } catch {
        return false;
    }
}

/**
 * The same refusal seen from the other side: the HOST refused our key. It ends
 * the launch for the same reason, and says something else to the person: the
 * host proved nothing wrong about itself, this browser is the one that is not
 * paired with the session it holds.
 */
export const KEY_REFUSED = 'key_refused';

/**
 * The host refused a hello that named no key: this browser could not read its
 * own pairing key (site data blocked or cleared, a private window). Final like
 * KEY_REFUSED; the words tell the person what to allow before pairing again.
 */
export const KEY_UNREADABLE = 'key_unreadable';

/**
 * This browser holds no key of the host's to check its offer with: its stored
 * record lost it, or was made before the host had one. Off the host machine (see
 * mayTakeUncheckedOffer) an offer nobody can check proves nothing, signed or not,
 * so the launch ends here too, and a PIN brings the host's key back.
 */
export const HOST_KEY_MISSING = 'host_key_missing';

/**
 * Why there is no key on this page: it is the first-run wizard, served over
 * plain HTTP on this machine's loopback (server/FirstRunLink.h). That origin is
 * whoever's holds the port at the time, so it keeps nothing: no key is made,
 * read or kept there, and a request that would carry one is not sent at all,
 * never sent without it. The key is made on HTTPS, after the wizard.
 */
export const PLAIN_LOOPBACK = 'plain_loopback_no_key';

/**
 * Whether this page is plain HTTP on this machine's loopback (localhost,
 * 127.x, [::1]): the first-run wizard's origin. A TV on plain HTTP (issue #42)
 * is on a LAN address, not this, and is left as it is.
 */
export function onPlainLoopback(loc = globalThis.location) {
    if (!loc || loc.protocol !== 'http:') return false;
    const h = String(loc.hostname || '').toLowerCase();
    return (
        h === 'localhost' ||
        h === '[::1]' ||
        h === '::1' ||
        /^127\.\d{1,3}\.\d{1,3}\.\d{1,3}$/.test(h)
    );
}

/** What /api/auth/status last said of this browser: local privilege here. */
let localPrivilegeSaid = false;

/** Records what /api/auth/status says (is_localhost), for mayTakeUncheckedOffer. */
export function noteLocalPrivilege(isLocalhost) {
    localPrivilegeSaid = !!isLocalhost;
}

/** Whether a page's hostname is a private LAN address: an IPv4 or IPv6 literal. */
export function isPrivateLanHostname(hostname) {
    const h = String(hostname || '')
        .replace(/^\[|\]$/g, '')
        .toLowerCase();
    const v4 = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/.exec(h);
    if (v4) {
        const a = Number(v4[1]);
        const b = Number(v4[2]);
        return a === 10 || (a === 172 && b >= 16 && b <= 31) || (a === 192 && b === 168);
    }
    // fc00::/7 (unique local) and fe80::/10 (link-local).
    return /^(f[cd][0-9a-f]{0,2}|fe[89ab][0-9a-f]?):/.test(h);
}

/**
 * Whether this page may take an offer it has no host key to check: on the host
 * machine only, where no relay can sit in front of it. Known by the page's own
 * address (localhost, 127.0.0.1, ::1); on a private LAN address, by the host's
 * word that this browser has local privilege there. Anywhere else a browser
 * without the host's key gets it first: on the LAN by ensurePairingKey, or by
 * the PIN.
 */
export function mayTakeUncheckedOffer(hostname = globalThis.location?.hostname) {
    const h = String(hostname || '').toLowerCase();
    if (h === 'localhost' || h === '127.0.0.1' || h === '::1' || h === '[::1]') return true;
    return localPrivilegeSaid && isPrivateLanHostname(h);
}

/** Whichever way round, the launch ends here: see IDENTITY_REFUSED. */
export function isBindRefusal(reason) {
    return (
        reason === IDENTITY_REFUSED ||
        reason === IDENTITY_CHANGED ||
        reason === KEY_REFUSED ||
        reason === KEY_UNREADABLE ||
        reason === HOST_KEY_MISSING
    );
}

/**
 * Is this signalling-socket close the HOST refusing the binding? The other half
 * of IDENTITY_REFUSED: the host closes with 1008 and this reason when our hello
 * names a key the session is not paired with (or our signature fails). Every
 * WebRTC rung would be refused the same way, and wss would walk around it — so
 * it ends the launch too, as KEY_REFUSED.
 */
export function isBindRefusedClose(evt) {
    return evt?.code === 1008 && evt.reason === 'pairing verification failed';
}

const ALGORITHM = { name: 'ECDSA', namedCurve: 'P-256' };
const SIGN_PARAMS = { name: 'ECDSA', hash: { name: 'SHA-256' } };

// ── Encoding helpers ───────────────────────────────────────────────────────

export function bytesToBase64(bytes) {
    const arr = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
    let binary = '';
    for (let i = 0; i < arr.length; i++) binary += String.fromCharCode(arr[i]);
    return btoa(binary);
}

export function base64ToBytes(b64) {
    const binary = atob(b64);
    const out = new Uint8Array(binary.length);
    for (let i = 0; i < binary.length; i++) out[i] = binary.charCodeAt(i);
    return out;
}

function base64Url(bytes) {
    return bytesToBase64(bytes).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}

/**
 * Length-prefixed concatenation: each field is preceded by its byte length as a
 * 4-byte big-endian integer.
 *
 * Plain concatenation would leave field boundaries ambiguous — ('ab','c') and
 * ('a','bc') would produce the same bytes — and one of these fields is a
 * fingerprint. The backend builds the same framing in
 * PairingCrypto::buildSignedMessage(); the two must not drift apart.
 */
export function buildSignedMessage(fields) {
    const parts = fields.map((f) => (typeof f === 'string' ? new TextEncoder().encode(f) : f));
    let total = 0;
    for (const p of parts) total += 4 + p.length;

    const out = new Uint8Array(total);
    const view = new DataView(out.buffer);
    let offset = 0;
    for (const p of parts) {
        view.setUint32(offset, p.length, false); // big-endian
        offset += 4;
        out.set(p, offset);
        offset += p.length;
    }
    return out;
}

/** The exact bytes the host signs (design §4 step 1). */
function hostDigestInput(hostId, browserKeyId, nonceB, fingerprintHost) {
    return buildSignedMessage([`${PROTOCOL}|host`, hostId, browserKeyId, nonceB, fingerprintHost]);
}

/** The exact bytes this browser signs (design §4 step 3). */
function browserDigestInput(hostId, nonceH, fingerprintHost, fingerprintBrowser) {
    return buildSignedMessage([
        `${PROTOCOL}|browser`,
        hostId,
        nonceH,
        fingerprintHost,
        fingerprintBrowser,
    ]);
}

// ── IndexedDB ──────────────────────────────────────────────────────────────

function openDb() {
    return new Promise((resolve, reject) => {
        const req = indexedDB.open(DB_NAME, DB_VERSION);
        req.onupgradeneeded = () => {
            if (!req.result.objectStoreNames.contains(STORE)) req.result.createObjectStore(STORE);
        };
        req.onsuccess = () => resolve(req.result);
        req.onerror = () => reject(req.error);
        // Another tab holds an older version open: this open would wait for it.
        req.onblocked = () => reject(new Error('the pairing key store is blocked'));
    });
}

function dbGet(db, key) {
    return new Promise((resolve, reject) => {
        const req = db.transaction(STORE, 'readonly').objectStore(STORE).get(key);
        req.onsuccess = () => resolve(req.result);
        req.onerror = () => reject(req.error);
    });
}

function dbPut(db, key, value) {
    return new Promise((resolve, reject) => {
        const tx = db.transaction(STORE, 'readwrite');
        tx.objectStore(STORE).put(value, key);
        tx.oncomplete = () => resolve();
        tx.onerror = () => reject(tx.error);
    });
}

// ── The pairing identity ───────────────────────────────────────────────────

/**
 * This browser's pairing identity for the current host, creating the key pair on
 * first use.
 *
 * CryptoKey objects are structured-cloneable, so the non-extractable private key
 * is stored in IndexedDB as-is: it survives reloads without ever existing as
 * bytes this page could read or send anywhere.
 *
 * Returns null when the browser gives us no way to do this safely — no
 * WebCrypto (an insecure origin), or no IndexedDB (private mode in some
 * browsers). Callers must treat null as "cannot bind", never as "binding
 * succeeded trivially".
 *
 * Throws PLAIN_LOOPBACK on the first-run wizard's plain-HTTP origin (see
 * onPlainLoopback): nothing is opened or made there, and every caller that
 * awaits it stops before its request leaves, instead of sending it unsigned.
 *
 * @param {{ forHost?: string }} [options]  another machine's record rather
 *   than the current host's: what a page uses when it speaks to a second
 *   machine over a connection of its own, and must present the key that
 *   machine will later be shown.
 */
export async function loadOrCreateIdentity({ forHost } = {}) {
    if (onPlainLoopback()) throw new Error(PLAIN_LOOPBACK);
    if (!globalThis.crypto?.subtle || !globalThis.indexedDB) {
        console.warn('[MW-BIND] WebCrypto or IndexedDB unavailable — cannot bind this browser');
        return null;
    }

    try {
        const db = await openDb();
        let record = await dbGet(db, recordId(forHost));

        if (!record?.privateKey || !record?.publicKeySpki) {
            const pair = await crypto.subtle.generateKey(ALGORITHM, false, ['sign', 'verify']);
            const spki = new Uint8Array(await crypto.subtle.exportKey('spki', pair.publicKey));
            // `false` above is the whole point: the public half exports, the
            // private half never does.
            record = { privateKey: pair.privateKey, publicKeySpki: spki, hostPublicKey: null };
            await dbPut(db, recordId(forHost), record);
            console.log('[MW-BIND] Generated a new pairing key for this browser');
        }

        const keyIdBytes = new Uint8Array(
            await crypto.subtle.digest('SHA-256', record.publicKeySpki),
        );

        return {
            privateKey: record.privateKey,
            publicKeySpki: record.publicKeySpki,
            publicKeyBase64: bytesToBase64(record.publicKeySpki),
            keyId: base64Url(keyIdBytes),
            hostPublicKey: record.hostPublicKey || null,
            hostId: record.hostId || null,
        };
    } catch (e) {
        console.warn('[MW-BIND] Could not open the pairing key store:', e.message);
        return null;
    }
}

/**
 * Remember the host's public key alongside our own, after pairing.
 *
 * Trust-on-first-use: the first host identity we see for this origin is the one
 * we keep. A *different* one arriving here is refused rather than accepted —
 * that is either a host that regenerated its key, which a pairing that proves
 * the host's key renews (commitPairing), or exactly the substitution this
 * protocol exists to catch. Returns false when the identity was refused.
 *
 * @param {{ forHost?: string }} [options]  see loadOrCreateIdentity.
 */
export async function rememberHostIdentity(hostPublicKeyBase64, hostId, { forHost } = {}) {
    if (onPlainLoopback()) return false;
    if (!hostPublicKeyBase64 || !globalThis.indexedDB) return false;

    try {
        const db = await openDb();
        const record = await dbGet(db, recordId(forHost));
        if (!record) return false;

        if (record.hostPublicKey && record.hostPublicKey !== hostPublicKeyBase64) {
            console.error(
                '[MW-BIND] This host presented a different identity key than the one ' +
                    'this browser paired with — refusing to overwrite it',
            );
            return false;
        }

        // Taken on first use, it proves nothing; the same key again keeps
        // whatever proof it had (hostKeyProof).
        if (!record.hostPublicKey) record.hostKeyProof = 'tofu';
        record.hostPublicKey = hostPublicKeyBase64;
        record.hostId = hostId || record.hostId || null;
        await dbPut(db, recordId(forHost), record);
        return true;
    } catch (e) {
        console.warn('[MW-BIND] Could not store the host identity:', e.message);
        return false;
    }
}

/**
 * A fresh key pair for a pairing about to be proved (a PIN, a certificate, a
 * key), held in memory only: commitPairing() writes it once the host has bound
 * it, and nothing is written otherwise. Every proved pairing sends a key of its
 * own, never one an earlier session held. Not through the rendezvous: there a
 * login registers the line's own key (loginIdentity), since a line keeps the
 * key its hello presented and a new key needs a new line.
 *
 * Returns null where the browser gives no safe way to keep one (see
 * loadOrCreateIdentity); throws PLAIN_LOOPBACK on the first-run wizard's
 * plain-HTTP origin.
 */
export async function makePendingIdentity() {
    if (onPlainLoopback()) throw new Error(PLAIN_LOOPBACK);
    if (!globalThis.crypto?.subtle || !globalThis.indexedDB) return null;
    try {
        const pair = await crypto.subtle.generateKey(ALGORITHM, false, ['sign', 'verify']);
        const spki = new Uint8Array(await crypto.subtle.exportKey('spki', pair.publicKey));
        return {
            privateKey: pair.privateKey,
            publicKeySpki: spki,
            publicKeyBase64: bytesToBase64(spki),
        };
    } catch (e) {
        console.warn('[MW-BIND] Could not make a pairing key:', e.message);
        return null;
    }
}

/**
 * The key a login proves and registers (a PIN, a certificate, a home-screen
 * key). Through the rendezvous, the line's own key: the one the bootstrap's
 * hello presented on this line, kept in the record it shares with this page.
 * The host binds the session to that key, and answers a session bound to any
 * other on this line as another browser's. It is read, never made: a line
 * whose key cannot be read gives null, and the login stops there. Elsewhere,
 * a fresh key (makePendingIdentity).
 */
export async function loginIdentity() {
    if (!tunnelHostId()) return makePendingIdentity();
    if (!globalThis.crypto?.subtle || !globalThis.indexedDB) return null;
    try {
        const db = await openDb();
        const record = await dbGet(db, recordId());
        if (!record?.privateKey || !record?.publicKeySpki) return null;
        return {
            privateKey: record.privateKey,
            publicKeySpki: record.publicKeySpki,
            publicKeyBase64: bytesToBase64(record.publicKeySpki),
        };
    } catch (e) {
        console.warn("[MW-BIND] Could not read the line's key:", e.message);
        return null;
    }
}

/**
 * Whether this page is served from this machine's own loopback name, exactly:
 * "localhost", "127.0.0.1" or "[::1]" (location.hostname keeps the brackets of
 * an IPv6 address). A loopback page is this machine's own; its direct key may
 * renew the host identity.
 */
export function isLoopbackPage(loc = globalThis.location) {
    const name = loc?.hostname;
    return name === 'localhost' || name === '127.0.0.1' || name === '[::1]';
}

/**
 * How the host key a record holds was taken (its `hostKeyProof`): proved by a
 * PIN (MW-PIN-v1), by this machine's own loopback page (K8-A), or on first use,
 * proving nothing. Written by this page only, with the key, never from an
 * answer of the host's. A record without it was kept by an earlier version, on
 * first use: 'tofu'.
 */
const PROVED_HOST_KEY = new Set(['pin-v1', 'loopback']);

/** The stronger of two proofs: a proof of the same host key is never lowered. */
function strongerProof(kept, given) {
    return PROVED_HOST_KEY.has(kept) && !PROVED_HOST_KEY.has(given) ? kept : given;
}

/**
 * Whether this browser holds, for this host, a host key that was proved (see
 * PROVED_HOST_KEY). Such a host has proved PINs here: one that answers it
 * cannot any more is not given a PIN (BackendClient.validatePin). Reads only.
 *
 * @param {{ forHost?: string }} [options]  see loadOrCreateIdentity.
 */
export async function hostKeyProven({ forHost } = {}) {
    if (onPlainLoopback() || !globalThis.indexedDB) return false;
    try {
        const db = await openDb();
        const record = await dbGet(db, recordId(forHost));
        return !!record?.hostPublicKey && PROVED_HOST_KEY.has(record.hostKeyProof);
    } catch {
        return false;
    }
}

/**
 * Keep the identity a proved pairing has just bound: the key pair made for it
 * (makePendingIdentity) and the host's key, as one record in a single write, in
 * place of whatever the record held.
 *
 * Nothing is written when any of them is missing, when the host key is not a
 * P-256 public key, or when it differs from the one the record holds and
 * @p hostKeyProof proves nothing: only a proof that carries the host's key
 * itself may replace one. The proof kept for the same host key is the stronger
 * of the two. Two pages pairing at the same moment: the last write is the one
 * kept.
 *
 * @param {{ forHost?: string, hostKeyProof?: 'pin-v1' | 'loopback' | 'tofu' }} [options]
 *   forHost: see loadOrCreateIdentity. hostKeyProof: how the host key was
 *   taken (PROVED_HOST_KEY), 'tofu' when not said.
 * @returns {Promise<{ stored: boolean, hostKeyChanged: boolean, reason: string }>}
 *   reason, when nothing was written: incomplete, host_key_invalid,
 *   host_key_changed, no_store or store_failed.
 */
export async function commitPairing(pending, hostPublicKeyBase64, hostId, options = {}) {
    const { forHost, hostKeyProof = 'tofu' } = options;
    const proof = PROVED_HOST_KEY.has(hostKeyProof) ? hostKeyProof : 'tofu';
    const kept = (reason, hostKeyChanged = false) => ({ stored: false, hostKeyChanged, reason });
    if (onPlainLoopback() || !globalThis.indexedDB) return kept('no_store');
    if (!pending?.privateKey || !pending?.publicKeySpki || !hostPublicKeyBase64 || !hostId) {
        return kept('incomplete');
    }
    try {
        await crypto.subtle.importKey('spki', base64ToBytes(hostPublicKeyBase64), ALGORITHM, true, [
            'verify',
        ]);
    } catch {
        return kept('host_key_invalid');
    }
    try {
        const db = await openDb();
        const id = recordId(forHost);
        const old = await dbGet(db, id);
        const changed = !!old?.hostPublicKey && old.hostPublicKey !== hostPublicKeyBase64;
        if (changed && !PROVED_HOST_KEY.has(proof)) return kept('host_key_changed', true);
        await dbPut(db, id, {
            privateKey: pending.privateKey,
            publicKeySpki: pending.publicKeySpki,
            hostPublicKey: hostPublicKeyBase64,
            hostId,
            hostKeyProof:
                old?.hostPublicKey === hostPublicKeyBase64
                    ? strongerProof(old.hostKeyProof, proof)
                    : proof,
        });
        return { stored: true, hostKeyChanged: changed, reason: '' };
    } catch (e) {
        console.warn('[MW-BIND] Could not store the pairing:', e.message);
        return kept('store_failed');
    }
}

// ── Per-connection operations ──────────────────────────────────────────────

/**
 * Start a connection's MW-BIND-v1 exchange: load this browser's identity and
 * draw the nonce the host's signature will have to cover.
 *
 * Never rejects. Resolves to { identity, why: '' }, or to { identity: null, why }
 * when this browser has no key to announce, why being one word of
 * NO_KEY_REASONS: no WebCrypto or IndexedDB, a store that refused or failed, a
 * store that did not answer within timeoutMs, the first-run wizard's loopback
 * origin, or anything else. The caller then sends noKeyHelloMessage(why).
 */
export async function beginHandshake({ timeoutMs = HANDSHAKE_TIMEOUT_MS } = {}) {
    try {
        if (onPlainLoopback()) return { identity: null, why: 'loopback' };
        if (!globalThis.crypto?.subtle || !globalThis.indexedDB) {
            return { identity: null, why: 'no_crypto' };
        }
        let timer;
        const late = new Promise((resolve) => {
            timer = setTimeout(() => resolve(TIMED_OUT), timeoutMs);
        });
        // A store that answers after the deadline is not waited for, and what
        // it gives then is not used: the hello has gone already.
        const identity = await Promise.race([loadOrCreateIdentity(), late]);
        clearTimeout(timer);
        if (identity === TIMED_OUT) return { identity: null, why: 'timeout' };
        if (!identity) return { identity: null, why: 'store' };
        identity.nonceB = generateNonce();
        return { identity, why: '' };
    } catch (e) {
        return { identity: null, why: e?.message === PLAIN_LOOPBACK ? 'loopback' : 'error' };
    }
}

/** How long the key store may take before the hello says it could not be read. */
export const HANDSHAKE_TIMEOUT_MS = 3000;

const TIMED_OUT = Symbol('timed out');

/**
 * Why this browser has no key to announce, as beginHandshake says it: one word
 * of a fixed list, the only thing the host is told and writes down.
 */
export const NO_KEY_REASONS = Object.freeze(['no_crypto', 'store', 'timeout', 'loopback', 'error']);

/**
 * The hello of a browser that cannot read its pairing key: it names no key, and
 * says why in one word of NO_KEY_REASONS. A session paired with a key refuses it
 * at once (bind_refused, no_key); a session without one takes it like any
 * hello, as it took the silence before.
 */
export function noKeyHelloMessage(why) {
    return {
        type: 'hello',
        protocol: PROTOCOL,
        key_id: '',
        why: NO_KEY_REASONS.includes(why) ? why : 'error',
    };
}

/**
 * What the host's bind_refused message means for the launch: KEY_UNREADABLE
 * when it refused a hello that named no key, KEY_REFUSED for any other code.
 * Read only from the launch's own signalling socket, and only until the
 * exchange is over (see the relays).
 */
export function bindRefusedReason(msg) {
    return msg?.why === 'no_key' ? KEY_UNREADABLE : KEY_REFUSED;
}

/**
 * The hello that opens the exchange (design §4 step 0).
 *
 * The host holds its SDP offer back until this arrives, because its signature
 * covers our nonce — that ordering is what lets us verify the host *before*
 * touching setRemoteDescription.
 */
export function helloMessage(identity) {
    return {
        type: 'hello',
        protocol: PROTOCOL,
        key_id: identity.keyId,
        nonce: bytesToBase64(identity.nonceB),
    };
}

/** A fresh 32-byte nonce. */
export function generateNonce() {
    const bytes = new Uint8Array(32);
    crypto.getRandomValues(bytes);
    return bytes;
}

/**
 * Verify the host's signature over its own SDP offer.
 *
 * Must be called BEFORE setRemoteDescription: the guarantee this protocol
 * offers is that when verification fails, no DTLS state was ever created.
 *
 * Returns false on anything unexpected — missing signature, unusable key,
 * mismatched host id. There is no "could not check, assume fine" branch.
 */
export async function verifyHostSignature(identity, message) {
    if (!identity?.hostPublicKey) return false;
    if (!message?.sig || !message?.nonce) {
        console.error('[MW-BIND] The SDP offer carries no signature');
        return false;
    }
    if (identity.hostId && message.host_id && identity.hostId !== message.host_id) {
        console.error('[MW-BIND] The SDP offer claims a different host id than the paired one');
        return false;
    }

    const fingerprint = extractFingerprint(message.sdp);
    if (!fingerprint) {
        console.error('[MW-BIND] The SDP offer does not commit to one sha-256 fingerprint');
        return false;
    }

    try {
        const hostKey = await crypto.subtle.importKey(
            'spki',
            base64ToBytes(identity.hostPublicKey),
            ALGORITHM,
            false,
            ['verify'],
        );
        const signed = hostDigestInput(
            message.host_id || identity.hostId || '',
            identity.keyId,
            identity.nonceB,
            fingerprint,
        );
        return await crypto.subtle.verify(SIGN_PARAMS, hostKey, base64ToBytes(message.sig), signed);
    } catch (e) {
        console.error('[MW-BIND] Host signature verification failed:', e.message);
        return false;
    }
}

/**
 * Whether an offer that did not verify (verifyHostSignature) is a whole signed
 * offer naming another host identity than the paired one: a signature, a nonce,
 * one sha-256 fingerprint and a host id, other than the one this browser keeps.
 * What the page then knows is that claim, nothing more: see IDENTITY_CHANGED.
 */
export function offerNamesAnotherHost(identity, message) {
    const named = typeof message?.host_id === 'string' ? message.host_id : '';
    return (
        !!identity?.hostId &&
        named !== '' &&
        named !== identity.hostId &&
        !!message.sig &&
        !!message.nonce &&
        !!extractFingerprint(message.sdp)
    );
}

/**
 * The exact bytes a sharing-board request is signed over: the backend's
 * OwnerProof::message builds the same, field for field (both pinned to one
 * vector in the TNR). Its own label, so it never stands for a signature of the
 * handshake above.
 */
export function shareOwnerDigestInput(hostId, nonce, action, slot) {
    return buildSignedMessage([`${PROTOCOL}|share-owner`, hostId, nonce, action, String(slot)]);
}

/**
 * Prove a sharing-board request comes from this browser: sign the host's
 * single-use challenge for @p action on @p slot with this browser's pairing key.
 * Returns the base64 signature, or null when there is no key to sign with — the
 * host then refuses the request, as it refuses this browser's streams.
 *
 * @param {string} hostId       the host's identity, as the challenge named it
 * @param {string} nonceBase64  the challenge (POST /api/share/owner-proof)
 * @param {string} action       'activate' | 'credentials' | 'permissions'
 * @param {number} slot
 */
export async function signShareOwnerProof(hostId, nonceBase64, action, slot) {
    const identity = await loadOrCreateIdentity();
    if (!identity) return null;
    try {
        const signed = shareOwnerDigestInput(
            hostId || '',
            base64ToBytes(nonceBase64),
            action,
            slot,
        );
        const sig = await crypto.subtle.sign(SIGN_PARAMS, identity.privateKey, signed);
        return bytesToBase64(new Uint8Array(sig));
    } catch (e) {
        console.error('[MW-BIND] Could not sign the sharing request:', e.message);
        return null;
    }
}

/**
 * The exact bytes a join of another device's stream is signed over
 * (multi_session_enabled, issue #68): the backend's OwnerProof::boothMessage
 * builds the same, field for field (both pinned to one vector in the TNR). A
 * label of its own, kept from its first use, and the stream's host in place of
 * a row: a board's signature never stands for one of these. Sending a device
 * away also signs its @p seat, last; no other action names one.
 */
export function boothDigestInput(hostId, nonce, action, hostUuid, seat = '') {
    const fields = [`${PROTOCOL}|booth`, hostId, nonce, action, hostUuid];
    if (seat) fields.push(seat);
    return buildSignedMessage(fields);
}

/**
 * Prove a join of another device's stream comes from this browser: sign the
 * host's single-use challenge for @p action on @p hostUuid's stream with this
 * browser's pairing key. Returns the base64 signature, or null when there is
 * no key to sign with — the server then refuses the join.
 *
 * @param {string} hostId       the host's identity, as the challenge named it
 * @param {string} nonceBase64  the challenge (POST /api/share/owner-proof)
 * @param {string} action       'booth_join', the join's historical name
 * @param {string} hostUuid     the host whose stream it is about
 * @param {string} [seat]       the seat a 'joined_send_away' is for
 */
export async function signBoothProof(hostId, nonceBase64, action, hostUuid, seat = '') {
    const identity = await loadOrCreateIdentity();
    if (!identity) return null;
    try {
        const signed = boothDigestInput(
            hostId || '',
            base64ToBytes(nonceBase64),
            action,
            hostUuid || '',
            seat,
        );
        const sig = await crypto.subtle.sign(SIGN_PARAMS, identity.privateKey, signed);
        return bytesToBase64(new Uint8Array(sig));
    } catch (e) {
        console.error('[MW-BIND] Could not sign the join:', e.message);
        return null;
    }
}

/**
 * The exact bytes a request of whoever runs a stream with a PIN of its own is
 * signed over (issue #68): the backend's OwnerProof::streamMessage builds the
 * same, field for field (both pinned to one vector in the TNR). A label of its
 * own, and every field always there, an empty one too: what is done, its value
 * (a level), the host, the stream's number and the device's.
 * @param {string} hostId
 * @param {Uint8Array} nonce
 * @param {{action: string, value?: string, hostUuid: string, stream: string, seat?: string}} act
 */
export function streamDigestInput(hostId, nonce, act) {
    return buildSignedMessage([
        `${PROTOCOL}|stream`,
        hostId,
        nonce,
        act.action,
        act.value || '',
        act.hostUuid,
        act.stream,
        act.seat || '',
    ]);
}

/**
 * Prove such a request comes from this browser: sign the host's single-use
 * challenge for that one thing on that one stream with this browser's pairing
 * key. Returns the base64 signature, or null when there is no key to sign with.
 *
 * @param {string} hostId       the host's identity, as the challenge named it
 * @param {string} nonceBase64  the challenge (POST /api/share/owner-proof)
 * @param {{action: string, value?: string, hostUuid: string, stream: string, seat?: string}} act
 */
export async function signStreamProof(hostId, nonceBase64, act) {
    const identity = await loadOrCreateIdentity();
    if (!identity) return null;
    try {
        const signed = streamDigestInput(hostId || '', base64ToBytes(nonceBase64), act);
        const sig = await crypto.subtle.sign(SIGN_PARAMS, identity.privateKey, signed);
        return bytesToBase64(new Uint8Array(sig));
    } catch (e) {
        console.error('[MW-BIND] Could not sign the stream request:', e.message);
        return null;
    }
}

/** The labels a launch's, a Stop's and a quit ticket's signatures are made under. */
export const LAUNCH_LABEL = `${PROTOCOL}|launch`;
export const QUIT_TICKET_LABEL = `${PROTOCOL}|quit`;

/** A slot as the host reads it from a request's body: -1 when it names none. */
function namedSlot(body) {
    const slot = body?.session_slot;
    return Number.isInteger(slot) ? slot : -1;
}

/**
 * What a request that starts or ends a stream signs after the label, the host's
 * identity and the nonce: the backend's LaunchGate::startFields, quitFields and
 * stopFields build the same, field for field (both pinned to one vector in the
 * TNR). Read from the very body the request sends.
 */
export function startProofFields(hostUuid, body) {
    const appId = Number.isInteger(body?.appId) ? body.appId : 0;
    return [
        'start',
        hostUuid,
        String(appId),
        body?.standby === true ? '1' : '0',
        String(namedSlot(body)),
    ];
}
export function quitProofFields(hostUuid, body) {
    return ['quit', hostUuid, String(namedSlot(body))];
}
export function stopProofFields(hostUuid) {
    return ['stop', hostUuid];
}
/** And what a quit ticket signs: LaunchGate::ticketFields. */
export function quitTicketFields(hostUuid, slot, streamId) {
    return [hostUuid, String(slot), streamId];
}

/** The exact bytes signed under @p label, for @p hostId, over @p nonce and @p fields. */
export function launchDigestInput(label, hostId, nonce, fields) {
    return buildSignedMessage([label, hostId, nonce, ...fields]);
}

/**
 * Prove a request that starts or ends a stream comes from this browser: sign
 * the host's single-use challenge, under @p label, over @p fields. Returns the
 * base64 signature, or null when there is no key to sign with — the host then
 * refuses the request, as it refuses this browser's streams.
 *
 * @param {string} label        LAUNCH_LABEL or QUIT_TICKET_LABEL
 * @param {string} hostId       the host's identity, as the challenge named it
 * @param {string} nonceBase64  the challenge (POST /api/hosts/:id/launch-proof
 *                              or /quit-ticket)
 * @param {string[]} fields
 */
export async function signLaunchProof(label, hostId, nonceBase64, fields) {
    const identity = await loadOrCreateIdentity();
    if (!identity) return null;
    try {
        const signed = launchDigestInput(label, hostId || '', base64ToBytes(nonceBase64), fields);
        const sig = await crypto.subtle.sign(SIGN_PARAMS, identity.privateKey, signed);
        return bytesToBase64(new Uint8Array(sig));
    } catch (e) {
        console.error('[MW-BIND] Could not sign the launch request:', e.message);
        return null;
    }
}

/** Sign our answer's fingerprint. Returns the base64 signature, or null. */
export async function signAnswer(identity, hostId, nonceHBase64, fingerprintHost, answerSdp) {
    const fingerprintBrowser = extractFingerprint(answerSdp);
    if (!fingerprintBrowser) {
        console.error('[MW-BIND] Our own SDP answer has no single sha-256 fingerprint');
        return null;
    }

    try {
        const signed = browserDigestInput(
            hostId,
            base64ToBytes(nonceHBase64),
            fingerprintHost,
            fingerprintBrowser,
        );
        const sig = await crypto.subtle.sign(SIGN_PARAMS, identity.privateKey, signed);
        return bytesToBase64(new Uint8Array(sig));
    } catch (e) {
        console.error('[MW-BIND] Could not sign the SDP answer:', e.message);
        return null;
    }
}

/**
 * The bytes this page signs to let a device in by its QR code (MW-PAIR-v1,
 * PhonePairing::approveMessage in backend/src/server/PhonePairing.h): the code
 * typed from the device's screen, for that request on that host. Same framing as
 * MW-BIND, under a label of its own. The host's tests and this page's share a
 * vector for it.
 */
export function pairApprovalMessage(hostId, requestId, code) {
    return buildSignedMessage(['MW-PAIR-v1|approve', hostId || '', requestId, code]);
}

/**
 * Sign this page's yes to a device that asks in by its QR code: see
 * pairApprovalMessage. The host checks it against the key of this browser's
 * session, so a cookie copied out of this browser cannot let anyone in. It is
 * made for the host this identity paired with, the one @p hostId names only when
 * the identity remembers none. Returns the base64 signature, or null.
 */
export async function signPairApproval(identity, hostId, requestId, code) {
    try {
        const signed = pairApprovalMessage(identity.hostId || hostId, requestId, code);
        const sig = await crypto.subtle.sign(SIGN_PARAMS, identity.privateKey, signed);
        return bytesToBase64(new Uint8Array(sig));
    } catch (e) {
        console.error('[MW-PAIR] Could not sign the approval:', e.message);
        return null;
    }
}

/**
 * The bytes this page signs to turn a device away (PhonePairing::refuseMessage):
 * the approval's framing, for that request on that host, without a code.
 */
export function pairRefusalMessage(hostId, requestId) {
    return buildSignedMessage(['MW-PAIR-v1|refuse', hostId || '', requestId]);
}

/**
 * Sign this page's no to a device that asks in by its QR code, as a yes is
 * signed (signPairApproval). Returns the base64 signature, or null.
 */
export async function signPairRefusal(identity, hostId, requestId) {
    try {
        const signed = pairRefusalMessage(identity.hostId || hostId, requestId);
        const sig = await crypto.subtle.sign(SIGN_PARAMS, identity.privateKey, signed);
        return bytesToBase64(new Uint8Array(sig));
    } catch (e) {
        console.error('[MW-PAIR] Could not sign the refusal:', e.message);
        return null;
    }
}

/**
 * The bytes this page signs to let a TV on plain HTTP in for a short while
 * (issue #42, LanHttpPairing::approveMessage in backend/src/server/LanHttpPairing.h):
 * the code exactly as sent, for that request on that host. Same framing, under
 * a label of its own, so that no signature of MW-PAIR-v1 stands for it.
 */
export function tvApprovalMessage(hostId, requestId, code) {
    return buildSignedMessage(['MW-LANTV-v1|approve', hostId || '', requestId, code]);
}

/** The bytes this page signs to turn such a TV away (LanHttpPairing::refuseMessage). */
export function tvRefusalMessage(hostId, requestId) {
    return buildSignedMessage(['MW-LANTV-v1|refuse', hostId || '', requestId]);
}

/**
 * Sign this page's yes to a TV let in for a short while: see
 * tvApprovalMessage. The host checks it against the key of this browser's
 * session, so a cookie copied out of this browser cannot let a TV in. Returns
 * the base64 signature, or null.
 */
export async function signTvApproval(identity, hostId, requestId, code) {
    try {
        const signed = tvApprovalMessage(identity.hostId || hostId, requestId, code);
        const sig = await crypto.subtle.sign(SIGN_PARAMS, identity.privateKey, signed);
        return bytesToBase64(new Uint8Array(sig));
    } catch (e) {
        console.error('[MW-LANTV] Could not sign the approval:', e.message);
        return null;
    }
}

/** Sign this page's no to such a TV, as a yes is signed. Returns base64, or null. */
export async function signTvRefusal(identity, hostId, requestId) {
    try {
        const signed = tvRefusalMessage(identity.hostId || hostId, requestId);
        const sig = await crypto.subtle.sign(SIGN_PARAMS, identity.privateKey, signed);
        return bytesToBase64(new Uint8Array(sig));
    } catch (e) {
        console.error('[MW-LANTV] Could not sign the refusal:', e.message);
        return null;
    }
}

/**
 * The single sha-256 fingerprint an SDP commits to, uppercase hex with colons,
 * or null.
 *
 * Null whenever the SDP does not commit to exactly one: no fingerprint line, a
 * hash other than sha-256, a malformed value, or two lines that disagree. That
 * last case is the one worth spelling out — an SDP may repeat the same
 * fingerprint per m-line, but two *different* values would let whoever reads it
 * pick which one to trust, including an attacker who added the second.
 *
 * Mirrors backend/src/streaming/SdpFingerprint.cpp.
 */
export function extractFingerprint(sdp) {
    if (!sdp) return null;
    let found = null;

    for (const rawLine of sdp.split(/[\r\n]+/)) {
        const line = rawLine.trim();
        if (!line.toLowerCase().startsWith('a=fingerprint:')) continue;

        const body = line.slice('a=fingerprint:'.length).trim();
        const sep = body.indexOf(' ');
        if (sep <= 0) return null;

        if (body.slice(0, sep).toLowerCase() !== 'sha-256') return null;

        const value = body
            .slice(sep + 1)
            .trim()
            .toUpperCase();
        if (!/^([0-9A-F]{2}:){31}[0-9A-F]{2}$/.test(value)) return null;

        if (found === null) found = value;
        else if (found !== value) return null;
    }
    return found;
}
