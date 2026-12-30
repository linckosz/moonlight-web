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
 * MoonlightWeb — REST API client
 */

import { t } from '../i18n/i18n.js';
import { lineReady, notCarriedSoFar, tunnelHostId } from '../net/tunnelBridge.js';
import { pickToSend } from '../util/encodeGpuPick.js';

/**
 * Ride out a gap instead of asking the host for a keyframe. **The A/B switch.**
 *
 * ── What it changes ─────────────────────────────────────────────────────────
 *
 * Today, any gap in the video stream — a frame dropped by backpressure, an
 * incomplete frame — makes both ends fall back on the same recovery: throw
 * away deltas and demand a fresh keyframe. That freezes the picture until the
 * keyframe arrives, and a keyframe is the largest frame there is, sent at the
 * exact moment the link proved it was struggling.
 *
 * With this on, the MoonlightWeb native host encodes with intra-refresh — every
 * frame carries a moving band of intra blocks — and the browser keeps decoding
 * through the damage. The picture is briefly imperfect where data was lost, and
 * repairs itself within one refresh cycle (~2 s), with no freeze and no spike.
 * On Intel (oneVPL) and NVIDIA (NVENC) the waves are spaced, one every ~8 s,
 * to keep a still screen light on a slow link: the repair can take up to ~10 s
 * there (the gap plus one wave), and the
 * host says so in intra_refresh_frames, which the ride-out watchdog waits for.
 *
 * ── Scope ───────────────────────────────────────────────────────────────────
 *
 * Sent on every launch, but it only ever takes effect on the MoonlightWeb
 * native host, and only if that machine's encoder actually honours the request.
 * A Sunshine, Apollo or Wolf host is completely unaffected: nothing here can
 * change how a remote host's encoder recovers.
 *
 * Never asked for on an Apple platform: VideoToolbox fails on the very delta
 * the bargain sends it (see decoderRidesOutGaps). The host then encodes without
 * a wave and recovers the classic way — deltas dropped while the link is stuck,
 * a keyframe once it drains — which costs that platform one keyframe per stall
 * instead of a decoder error, a new decoder and the same keyframe.
 *
 * ── Why it is a switch and not just a default ───────────────────────────────
 *
 * Because which one looks better is a judgement, not a fact. Frozen-then-clean
 * may beat moving-but-briefly-imperfect for reading text; the reverse is very
 * likely true while playing. Set it to false to get exactly today's behaviour
 * back — no rebuild needed, a page reload is enough.
 */
const RIDE_OUT_LOSS = true;

/**
 * An `Error` decorated with the HTTP context of a failed request. Thrown by
 * every `BackendClient` method; `LoginView`, `PairDialog` and `MoonlightApp`
 * branch on these fields.
 *
 * @typedef {Error & {
 *   statusCode?: number,
 *   responseBody?: any,
 *   aborted?: boolean,
 * }} BackendError
 */

import {
    LAUNCH_LABEL,
    QUIT_TICKET_LABEL,
    base64ToBytes,
    bytesToBase64,
    clearPinRebind,
    commitPairing,
    hostKeyProven,
    isLoopbackPage,
    loadOrCreateIdentity,
    loginIdentity,
    makePendingIdentity,
    pinRebindAsked,
    quitProofFields,
    quitTicketFields,
    rememberHostIdentity,
    signLaunchProof,
    signPairApproval,
    signPairRefusal,
    signShareOwnerProof,
    signStreamProof,
    signBoothProof,
    startProofFields,
    stopProofFields,
} from '../util/pairingCrypto.js';
import {
    PIN_PROTOCOL,
    associatedData,
    finishA,
    lineChannel,
    pinScalar,
    sameBytes,
    shareA,
    tlsChannelOfDigest,
} from '../util/spake2.js';
import {
    CANVAS_TEARING_IS_REAL,
    decoderRidesOutGaps,
    decoderTakesReferenceRepairs,
    mwsrMapWanted,
    resolveTearing,
} from '../util/BrowserDetect.js';
import { currentRefreshMilliHz } from '../util/RefreshRate.js';
import { canCropFrames } from '../stream/FrameCrop.js';
import { STREAM_STATE_TIMEOUT_MS } from '../stream/CrashRelaunch.js';

/**
 * Whether @p err is the host refusing a launch, a Stop or stop-session because
 * this browser is not the one its session was paired with (LaunchGate on the
 * backend): a PIN mends it, nothing else does, and nothing is retried.
 */
export function isLaunchKeyRefusal(err) {
    const code = err?.responseBody?.code;
    return err?.statusCode === 409 && (code === 'key_refused' || code === 'launch_proof_required');
}

/**
 * Refusals the server names with a `code` the page says in the viewer's
 * language rather than the server's English `message`.
 */
const TRANSLATED_ERROR_CODES = Object.freeze({
    host_add_failed: 'hosts.addFailed',
    too_many_attempts: 'hosts.tooManyAttempts',
    restart_too_soon: 'hosts.restartTooSoon',
    pairing_in_progress: 'hosts.pairingInProgress',
});

/** How long the challenge of a launch or a Stop is waited for. */
const LAUNCH_PROOF_TIMEOUT_MS = 10000;

/**
 * A PIN proof (MW-PIN-v1) that did not prove: shaped like the server's
 * refusals, and said to the visitor as a connection that failed, or as @p words.
 */
function pinProofError(code, words = 'login.connectionError') {
    return Object.assign(new Error(t(words)), {
        statusCode: 0,
        responseBody: { error: code },
    });
}

/**
 * The key a login sends and keeps (pairingCrypto.loginIdentity). Through the
 * rendezvous it is the line's own, and a line whose key cannot be read ends
 * the login here, before any request: no other key is sent in its place.
 */
async function loginKey() {
    const identity = await loginIdentity();
    if (!identity && tunnelHostId()) {
        console.warn("[MW-BIND] The line's key cannot be read — nothing was sent");
        throw pinProofError('pin_proof_failed');
    }
    return identity;
}

/** Bytes of a base64 field the server sent, or null for anything that is not one. */
function decodeBase64(text) {
    if (typeof text !== 'string' || text === '') return null;
    try {
        return base64ToBytes(text);
    } catch {
        return null;
    }
}

/** Bytes of a base64url field, unpadded, or null for anything that is not one. */
function decodeBase64Url(text) {
    if (typeof text !== 'string' || !/^[A-Za-z0-9_-]+$/.test(text)) return null;
    const padded = text.replace(/-/g, '+').replace(/_/g, '/');
    return decodeBase64(padded + '='.repeat((4 - (padded.length % 4)) % 4));
}

/**
 * @p body with the stream PIN in it when there is one: a new object, @p body
 * itself never written to.
 * @param {object|undefined} body
 * @param {string|null|undefined} pin
 * @returns {object|undefined}
 */
function withPin(body, pin) {
    if (!pin) return body;
    return { ...(body || {}), pin };
}

export class BackendClient {
    /**
     * Told when a Stop or stop-session was refused for this browser's key
     * (isLaunchKeyRefusal): the page asks for the PIN. A launch's refusal is
     * the launch's own failure, said where it is caught.
     * @type {null | (() => void)}
     */
    static onLaunchKeyRefused = null;
    /**
     * This page's quit tickets, one per stream it runs: what its closing sends
     * to end that stream (quitBeaconBodies). In memory only — never stored,
     * never in a URL.
     * @type {Map<string, {hostId: string, slot: number, streamId: string, ticket: {nonce: string, sig: string} | null}>}
     */
    static _quitTickets = new Map();
    /** Cached promise for the per-run admin key (see _adminKey). */
    static _adminKeyPromise = null;
    /* Set once this document has actually held a session. It gates the reload
       below: "the session went away" is only a story that makes sense if there
       was one to begin with. */
    static _hadSession = false;

    /**
     * The host's admin key, or null when this browser is not entitled to one
     * (a remote session — its admin calls are refused server-side anyway).
     *
     * The backend requires it on every admin write on top of the request coming
     * from the host machine, because the source IP alone is something a
     * malicious page can borrow: it makes the victim's own browser issue the
     * request. A custom header cannot be sent cross-origin without a preflight
     * the backend never answers, so only same-origin code can present it.
     *
     * The key is regenerated whenever the server restarts, hence the refresh.
     */
    static async _adminKey({ refresh = false } = {}) {
        if (refresh) this._adminKeyPromise = null;
        if (!this._adminKeyPromise) {
            this._adminKeyPromise = (async () => {
                // Hard-bounded: every write waits on this, so a backend that
                // accepts the connection and then goes quiet must not freeze the
                // UI. Failing here only costs the header — the request still
                // goes out, and a 403 triggers one refresh + replay below.
                let controller = null;
                let timer = null;
                if (typeof AbortController !== 'undefined') {
                    controller = new AbortController();
                    timer = setTimeout(() => controller.abort(), 3000);
                }
                try {
                    const resp = await fetch('/api/admin/token', {
                        cache: 'no-store',
                        signal: controller ? controller.signal : undefined,
                    });
                    if (!resp.ok) return null;
                    const data = await resp.json();
                    return data.token || null;
                } catch (_) {
                    return null;
                } finally {
                    if (timer) clearTimeout(timer);
                }
            })();
        }
        return this._adminKeyPromise;
    }

    static async _handleError(resp, path = '') {
        let msg = '';
        let body = null;
        try {
            body = await resp.json();
            msg = body.message || body.error || '';
            // Said in the viewer's own language where the server names it.
            const key = body && TRANSLATED_ERROR_CODES[body.code];
            if (key) msg = t(key);
        } catch (_) {
            // Response body is not JSON or empty
        }

        // Force page reload on auth errors — session expired or revoked.
        // Skip auth endpoints (expected to return 401) and use sessionStorage
        // guard to prevent infinite reload loops.
        // Player routes answer 401 for a wrong PIN or a dead link — that is the
        // normal path for a guest who has no session at all, and reloading the
        // page would throw away the join screen instead of showing the error.
        //
        // And only when this document HAS held a session. Reloading is how a
        // running application gets back to the PIN screen after its session is
        // revoked; on the PIN screen itself it achieves nothing and costs a
        // second full load. That is not hypothetical — the login screen called a
        // session-gated endpoint and every first visit reloaded once because of
        // it. Any screen that runs before authentication can trip this, so the
        // condition belongs here rather than in a list of exempt paths.
        //
        // A 401 that explains itself is not a lost session. Some routes answer
        // 401 about the *host* rather than the caller — "no longer paired" is
        // one — and reloading over that throws the page away instead of showing
        // the reason. The session gate always names itself, so trust the name,
        // and keep the bare-401 fallback for an answer that carries no body.
        const isAuthEndpoint =
            path.startsWith('/api/auth/') || path.startsWith('/api/share/player/');
        const isSessionLost = msg === 'authentication_required' || (resp.status === 401 && !msg);
        if (this._hadSession && !isAuthEndpoint && isSessionLost) {
            if (!sessionStorage.getItem('mw_auth_reload')) {
                sessionStorage.setItem('mw_auth_reload', '1');
                console.warn('[MW] Authentication required — reloading page');
                window.location.reload();
                return new Promise(() => {});
            }
            sessionStorage.removeItem('mw_auth_reload');
        }

        const error = /** @type {BackendError} */ (
            new Error(msg || `Request failed (${resp.status})`)
        );
        error.statusCode = resp.status;
        error.responseBody = body;
        throw error;
    }

    /**
     * The body of an answer that said OK. Not JSON means something other than
     * our API answered — a page from a proxy, a server restarting or mid-update,
     * the app shell itself — and the browser's own parse error ("Unexpected
     * token '<'") tells the user nothing, so say it in their words.
     */
    static async _json(resp) {
        try {
            return await resp.json();
        } catch (_) {
            const e = /** @type {BackendError} */ (new Error(t('appError.serverUnreadable')));
            e.statusCode = resp.status;
            throw e;
        }
    }

    static async get(path, { timeoutMs = 0 } = {}) {
        // Without a timeout a GET carries no init at all, as it always has.
        if (!(timeoutMs > 0) || typeof AbortController === 'undefined') {
            const resp = await fetch(path);
            if (!resp.ok) return this._handleError(resp, path);
            return this._json(resp);
        }
        // A request to a server that went away without closing the socket can
        // stay pending for good; the caller would wait on it forever.
        const controller = new AbortController();
        const timer = setTimeout(() => controller.abort(), timeoutMs);
        try {
            const resp = await fetch(path, { signal: controller.signal });
            if (!resp.ok) return this._handleError(resp, path);
            return await this._json(resp);
        } catch (err) {
            if (err && err.name === 'AbortError') {
                const e = /** @type {BackendError} */ (new Error('server_timeout'));
                e.statusCode = 0;
                e.aborted = true;
                throw e;
            }
            throw err;
        } finally {
            clearTimeout(timer);
        }
    }

    static async post(path, body = {}, { timeoutMs = 0, _retried = false } = {}) {
        // Optional client-side timeout: when the backend hangs (crashed/stuck)
        // without closing the socket, abort early so the UI gets fast feedback
        // instead of waiting for the browser/proxy timeout (~30s → 504).
        let controller = null;
        let timer = null;
        if (timeoutMs > 0 && typeof AbortController !== 'undefined') {
            controller = new AbortController();
            timer = setTimeout(() => controller.abort(), timeoutMs);
        }
        try {
            const headers = { 'Content-Type': 'application/json' };
            const adminKey = await this._adminKey();
            if (adminKey) headers['X-MW-Admin-Key'] = adminKey;

            const resp = await fetch(path, {
                method: 'POST',
                headers,
                body: JSON.stringify(body),
                signal: controller ? controller.signal : undefined,
            });
            // A 403 on an admin route means the key we hold is stale (the server
            // restarted and minted a new one). Refresh it and replay once — the
            // request was refused before any handler ran, so replaying is safe.
            if (resp.status === 403 && !_retried) {
                const fresh = await this._adminKey({ refresh: true });
                if (fresh && fresh !== adminKey)
                    return this.post(path, body, { timeoutMs, _retried: true });
            }
            if (!resp.ok) return this._handleError(resp, path);
            return this._json(resp);
        } catch (err) {
            if (err && err.name === 'AbortError') {
                const e = /** @type {BackendError} */ (new Error('server_timeout'));
                e.statusCode = 0;
                e.aborted = true;
                throw e;
            }
            throw err;
        } finally {
            if (timer) clearTimeout(timer);
        }
    }

    static async del(path) {
        /** @type {Record<string, string>} */
        const headers = {};
        const adminKey = await this._adminKey();
        if (adminKey) headers['X-MW-Admin-Key'] = adminKey;

        const resp = await fetch(path, { method: 'DELETE', headers });
        if (!resp.ok) return this._handleError(resp, path);
        return this._json(resp);
    }

    static async getHosts() {
        return this.get('/api/hosts');
    }
    static async scanHosts() {
        return this.post('/api/hosts/scan');
    }
    static async addManualHost(address) {
        return this.post('/api/hosts/manual', { address });
    }
    static async removeHost(uuid) {
        return this.del(`/api/hosts/${uuid}`);
    }
    static async wakeHost(uuid) {
        return this.post(`/api/hosts/${uuid}/wol`);
    }
    /** Give a host a local alias. An empty name clears it — the card then shows
     *  the name the host reports for itself again. Nothing is written host-side. */
    static async renameHost(uuid, name) {
        return this.post(`/api/hosts/${uuid}/name`, { name });
    }
    /** Restart the streaming service the host runs. Only offered where the host
     *  list said `restartSupported`; anywhere else the server answers 501. */
    static async restartHost(uuid) {
        return this.post(`/api/hosts/${uuid}/restart`, {}, { timeoutMs: 30000 });
    }
    static async startPairing(hostId) {
        return this.post(`/api/hosts/${hostId}/pair/start`);
    }
    static async confirmPairing(hostId) {
        return this.post(`/api/hosts/${hostId}/pair`);
    }
    static async getAppList(hostId) {
        return this.get(`/api/hosts/${hostId}/apps`);
    }
    /**
     * The link straight to one app of a host (issue #63): `{ alias }`, the same
     * alias each time the same app is asked for.
     */
    static async createAppLink(hostId, appId) {
        return this.post('/api/app-links', { host_uuid: hostId, app_id: appId });
    }
    /**
     * Where a link straight to an app points: `{ host_uuid, app_id, name,
     * state }`, state being "present", "missing" or "confirm" (then with
     * `candidate: { app_id, name }`, the app that may be it renamed).
     */
    static async getAppLink(alias) {
        return this.get(`/api/app-links/${encodeURIComponent(alias)}`);
    }
    /** The person said yes: the link follows its candidate, @p appId. */
    static async confirmAppLink(alias, appId) {
        return this.post(`/api/app-links/${encodeURIComponent(alias)}/confirm`, { app_id: appId });
    }
    /** Backend types this server can drive, so the UI never hardcodes them. */
    static async getBackendTypes() {
        return this.get('/api/backends');
    }
    /**
     * Declare which backend drives a host, then pair it. Answers only once the
     * pairing has settled, so give it room: the handshake talks to the host.
     *
     * Omit apiToken to keep the stored one — the browser is never sent it back,
     * so this is how the URL gets fixed without retyping the secret.
     */
    static async setHostBackend(hostId, { type, apiUrl, apiToken, pairUser, pairPassword }) {
        const body = { type, apiUrl };
        if (apiToken) body.apiToken = apiToken;
        if (pairUser) body.pairUser = pairUser;
        if (pairPassword) body.pairPassword = pairPassword;
        return this.post(`/api/hosts/${hostId}/backend`, body, { timeoutMs: 90000 });
    }
    static async clearHostBackend(hostId) {
        return this.del(`/api/hosts/${hostId}/backend`);
    }
    /**
     * A host's backend configuration plus what that backend can do
     * (multiUser / provisioning / lobbies). Capabilities are absent on an
     * unmanaged host. Never includes the token.
     */
    static async getHostBackend(hostId) {
        return this.get(`/api/hosts/${hostId}/backend`);
    }
    /**
     * Seats as the host's backend defines them: a Windows account plus its
     * Apollo on MultiSeat, a paired client on Wolf, the host itself on a plain
     * GameStream host.
     */
    static async getHostSeats(hostId) {
        return this.get(`/api/hosts/${hostId}/seats`);
    }
    /** Only meaningful where capabilities.provisioning is true. */
    static async provisionHostSeat(hostId, params) {
        return this.post(`/api/hosts/${hostId}/seats`, params, { timeoutMs: 120000 });
    }
    static async teardownHostSeat(hostId, seatId) {
        return this.del(`/api/hosts/${hostId}/seats/${seatId}`);
    }
    /**
     * Free a seat from whoever owns it, leaving the seat itself intact. For a
     * seat stranded by a device that never came back — ownership is durable on
     * purpose, so nothing else releases it.
     */
    static async releaseHostSeatOwner(hostId, seatId) {
        return this.del(`/api/hosts/${hostId}/seats/${seatId}/owner`);
    }
    /**
     * Per-browser Sunshine client unique ID, persisted in localStorage.
     * Each browser gets its own 16-hex-char ID so Sunshine treats their
     * sessions independently (one browser won't cancel/take over another's).
     */
    static clientUniqueId() {
        let id = localStorage.getItem('mw_client_uniqueid');
        if (!id || !/^[0-9A-F]{16}$/.test(id)) {
            const bytes = new Uint8Array(8);
            crypto.getRandomValues(bytes);
            id = Array.from(bytes, (b) => b.toString(16).padStart(2, '0'))
                .join('')
                .toUpperCase();
            localStorage.setItem('mw_client_uniqueid', id);
        }
        return id;
    }

    /**
     * Uniqueid for a dual-stream slot. Slot 0 is the browser's regular ID;
     * slot 1 derives a STABLE second ID (last byte XOR 0xFF) so the standby
     * session coexists with the primary in Sunshine's per-uniqueid keying and
     * survives reloads (a reload can /resume its own standby session).
     * Every other slot — an app slot past the owner's two, where a second
     * device or a second app lands — was launched with the regular ID, and its
     * Stop must carry that one (two devices on one Wolf, 12/11/2026).
     */
    static clientUniqueIdForSlot(slot) {
        const id = this.clientUniqueId();
        if (slot !== 1) return id;
        const last = parseInt(id.slice(14, 16), 16) ^ 0xff;
        return id.slice(0, 14) + last.toString(16).padStart(2, '0').toUpperCase();
    }

    /**
     * A launch, a Stop or stop-session of this browser's, signed by its pairing
     * key over the host's single-use challenge (LaunchGate on the backend), when
     * the host asks for one: {nonce, sig}, or null when it does not (through the
     * tunnel, a session without a key) or there is no key to sign with.
     * @param {string} hostId
     * @param {string[]} fields  what the request does (pairingCrypto's *ProofFields)
     */
    static async _launchProof(hostId, fields) {
        const challenge = await this.post(
            `/api/hosts/${hostId}/launch-proof`,
            {},
            { timeoutMs: LAUNCH_PROOF_TIMEOUT_MS },
        );
        if (!challenge?.required || !challenge.nonce) return null;
        const sig = await signLaunchProof(LAUNCH_LABEL, challenge.host_id, challenge.nonce, fields);
        return sig ? { nonce: challenge.nonce, sig } : null;
    }

    /**
     * Once a stream runs: the ticket its page's closing sends to end it, drawn
     * for that one stream and signed now, since a closing page cannot wait for
     * a challenge. Not awaited: a ticket that does not come leaves the closing
     * without one, and the host keeps the app running, as on a lost beacon.
     */
    static _armQuitTicket(hostId, slot, streamId) {
        const key = `${hostId}|${slot}`;
        this._quitTickets.set(key, { hostId, slot, streamId, ticket: null });
        (async () => {
            const answer = await this.post(
                `/api/hosts/${hostId}/quit-ticket`,
                { session_slot: slot, stream_id: streamId },
                { timeoutMs: LAUNCH_PROOF_TIMEOUT_MS },
            );
            if (!answer?.required || !answer.nonce) return;
            const sig = await signLaunchProof(
                QUIT_TICKET_LABEL,
                answer.host_id,
                answer.nonce,
                quitTicketFields(hostId, slot, streamId),
            );
            const entry = this._quitTickets.get(key);
            // A later launch on this slot drew its own meanwhile.
            if (sig && entry && entry.streamId === streamId)
                entry.ticket = { nonce: answer.nonce, sig };
        })().catch((e) => console.warn('[MW] No quit ticket for this stream:', e?.message));
    }

    /** The tickets of @p hostId's streams this page ended itself: spent. */
    static _forgetQuitTickets(hostId, slot) {
        for (const [key, entry] of this._quitTickets)
            if (entry.hostId === hostId && (!Number.isInteger(slot) || entry.slot === slot))
                this._quitTickets.delete(key);
    }

    /**
     * What a closing page sends to end its streams on @p hostId, one body per
     * beacon: each stream's ticket on its own slot. Without a ticket — the host
     * asked for none, or one did not come — the bare Stop it always sent.
     * @returns {object[]}
     */
    static quitBeaconBodies(hostId) {
        const bodies = [];
        for (const entry of this._quitTickets.values())
            if (entry.hostId === hostId && entry.ticket)
                bodies.push({ session_slot: entry.slot, quit_ticket: entry.ticket });
        return bodies.length ? bodies : [{}];
    }

    /**
     * POST /start. @p extra is what goes with this one request only, never
     * with the settings a stream keeps: `pin`, the stream join PIN the
     * person just typed (four digits), and `sameStream`, a start this page
     * makes again on its own for the stream it had (the server lets it go
     * on the pass the PIN left).
     * @param {string} hostId
     * @param {number} appId
     * @param {object} [streamingSettings]
     * @param {{pin?: string, sameStream?: boolean}} [extra]
     */
    static async launchApp(hostId, appId, streamingSettings = {}, extra = {}) {
        const body = {
            appId,
            client_uniqueid: this.clientUniqueId(),
            ride_out_loss: RIDE_OUT_LOSS && decoderRidesOutGaps(),
            // False only on a device whose decoder fell silent under the
            // encoder's reference repairs (decoderTakesReferenceRepairs).
            ref_invalidation: decoderTakesReferenceRepairs(),
            // The view cuts a decoded frame to the size the host announces
            // (stream/FrameCrop.js): the native host may then pad an AV1
            // frame past the picture instead of shrinking the picture.
            crops_to_frame: canCropFrames(),
            // This screen's measured refresh and whether frames wait for
            // its vsync (tearing off). The native host runs a vsync client
            // at a divisor of its refresh so frames land on its grid — see
            // util/RefreshRate.js. Other hosts ignore both.
            client_refresh_mhz: currentRefreshMilliHz(),
            client_vsync: !resolveTearing(streamingSettings),
            // And whether that tearing is real (Chromium on Windows): the
            // native host then sends every picture for a moment after a
            // press. Other hosts ignore it.
            client_tearing_real: CANVAS_TEARING_IS_REAL,
            // MWSR's sharpness by zone: the native host's frames then
            // carry their grid (stream/MwsrZoneBlock.js). A lab key for
            // now (mwsrMapWanted); other hosts ignore it.
            mwsr_map: mwsrMapWanted(),
            ...streamingSettings,
        };
        // Hiding the header is this browser's own choice: the host never gets it.
        delete body.hide_header;
        // The GPU this browser picked on the card, when the card offers it
        // now (util/encodeGpuPick.js); absent is Auto.
        const encodeGpu = pickToSend(hostId, appId);
        if (encodeGpu) body.encodeGpu = encodeGpu;
        if (extra && typeof extra.pin === 'string' && extra.pin) body.pin = extra.pin;
        if (extra && extra.sameStream === true) body.same_stream = true;
        const proof = await this._launchProof(hostId, startProofFields(hostId, body));
        if (proof) body.launch_proof = proof;
        const result = await this.post(
            `/api/hosts/${hostId}/start`,
            body,
            // Fail fast if the backend hangs/crashes instead of waiting for the
            // browser/proxy ~30s gateway timeout.
            //
            // 25s, not 15s: a launch that lands while a previous stream worker
            // is still tearing down waits on that child (killed after 5s at the
            // latest) and only THEN starts talking to Sunshine, which itself
            // spends ~12s finishing the old app before /resume answers. 15s cut
            // that legitimate sequence off mid-flight — the browser gave up, the
            // backend kept going, and the next attempt hit the very same wall.
            { timeoutMs: 25000 },
        );
        if (
            result?.status === 'streaming' &&
            Number.isInteger(result.slot) &&
            typeof result.stream_id === 'string' &&
            result.stream_id
        )
            this._armQuitTicket(hostId, result.slot, result.stream_id);
        return result;
    }
    /**
     * How the stream this page knows as @p streamId ended, asked once its
     * link went (stream/CrashRelaunch.js): "crashed", "live", "ended",
     * "stopped", "signed_in" (a Windows PC's sign-in screen, signed in
     * through) — and "unknown" for anything else, a late answer included,
     * which ends the stream as it always has.
     * @returns {Promise<string>}
     */
    static async streamState(hostId, streamId) {
        return this._streamState(
            `/api/hosts/${hostId}/stream-state?stream=${encodeURIComponent(streamId)}`,
        );
    }
    /** The same, for a guest: their invitation's cookie names the slot. */
    static async playerStreamState(streamId) {
        return this._streamState(
            `/api/share/player/stream-state?stream=${encodeURIComponent(streamId)}`,
        );
    }
    static async _streamState(path) {
        const controller = typeof AbortController !== 'undefined' ? new AbortController() : null;
        const timer = controller
            ? setTimeout(() => controller.abort(), STREAM_STATE_TIMEOUT_MS)
            : 0;
        try {
            const resp = await fetch(path, {
                cache: 'no-store',
                signal: controller ? controller.signal : undefined,
            });
            if (!resp.ok) return 'unknown';
            const body = await resp.json();
            return typeof body.state === 'string' ? body.state : 'unknown';
        } catch (_) {
            return 'unknown';
        } finally {
            clearTimeout(timer);
        }
    }
    static async quitApp(hostId, extra = {}) {
        // Fail fast if the backend is dead — don't wait 30s for a /quit that'll
        // never arrive while the UI is stuck in the quit animation.
        // extra: dual-stream scoping — { session_slot, client_uniqueid } quits
        // one slot only (the caller passes the slot's own uniqueid).
        const body = { client_uniqueid: this.clientUniqueId(), ...extra };
        const proof = await this._launchProof(hostId, quitProofFields(hostId, body));
        if (proof) body.launch_proof = proof;
        try {
            const answer = await this.post(`/api/hosts/${hostId}/quit`, body, { timeoutMs: 5000 });
            this._forgetQuitTickets(hostId, body.session_slot);
            return answer;
        } catch (e) {
            if (isLaunchKeyRefusal(e)) this.onLaunchKeyRefused?.();
            throw e;
        }
    }

    /**
     * Force the host's running app down, whoever started it. The scoped
     * quitApp above needs a live view to name its slot and uniqueid; this is
     * the way out when there is none left.
     */
    /**
     * Which app the host runs right now (`currentGameId`, 0 = none), asked of
     * the host rather than read from the last poll. Asked before a launch on a
     * host whose app outlives the stream: another app running is the viewer's
     * call, and it has to be made before /start takes the host over.
     */
    static async getRunningApp(hostId) {
        // Bounded: the answer only refines a launch, it must never hold one up
        // for the browser's own timeout. Aborted → the caller launches anyway
        // and the server still refuses to join the wrong app.
        const controller = typeof AbortController !== 'undefined' ? new AbortController() : null;
        const timer = controller ? setTimeout(() => controller.abort(), 6000) : null;
        try {
            // This device's own, where each device has a seat (MultiSeat).
            const device = encodeURIComponent(this.clientUniqueId());
            const resp = await fetch(`/api/hosts/${hostId}/running-app?client_uniqueid=${device}`, {
                signal: controller ? controller.signal : undefined,
            });
            if (!resp.ok) return this._handleError(resp, 'running-app');
            return this._json(resp);
        } finally {
            if (timer) clearTimeout(timer);
        }
    }

    static async stopHostSession(hostId) {
        // The device: where each device has its own seat (MultiSeat), Quit is
        // this device's seat's. Ignored by every other host. 40 s: the host
        // answers once the app is gone, after its own exit timeout.
        const body = { client_uniqueid: this.clientUniqueId() };
        const proof = await this._launchProof(hostId, stopProofFields(hostId));
        if (proof) body.launch_proof = proof;
        try {
            const answer = await this.post(`/api/hosts/${hostId}/stop-session`, body, {
                timeoutMs: 40000,
            });
            this._forgetQuitTickets(hostId);
            return answer;
        } catch (e) {
            if (isLaunchKeyRefusal(e)) this.onLaunchKeyRefused?.();
            throw e;
        }
    }

    /**
     * A launch (launchApp), made once more when the line to the machine
     * dropped under it.
     *
     * Through the rendezvous a launch rides the line, and a line can look open
     * and carry nothing: on 15/11/2026 an iPhone back from 35 minutes in the
     * background pressed a card a second after its return, the launch went out
     * on the dead line, failed when the transport gave up on it four seconds
     * later, and the line came back a second after that. The second press
     * worked. That second press is made here, once, on the new line.
     *
     * Only when the line failed to carry one of this launch's own requests:
     * the service worker then answers 502 itself, and the bridge counts the
     * request as not carried (notCarriedSoFar). Anything the host answered — a
     * 409, a key refused, a 403, a quota — is reported as it is and never asked
     * again, even when the line dropped and came back in between: a second
     * refusal would count twice against the lock-out and say something the
     * host never said. Safe whether or not the first /start reached the host:
     * a /start from this device for the same app on the same host takes its
     * own slot back, as a quality switch or a transport fallback does.
     * launchApp is made again from its start, so nothing of the first launch
     * is replayed.
     */
    static async launchAppKeepingLine(hostId, appId, streamingSettings = {}, extra = {}) {
        const launchPaths = `/api/hosts/${hostId}/`;
        const before = notCarriedSoFar('POST', launchPaths);
        try {
            return await this.launchApp(hostId, appId, streamingSettings, extra);
        } catch (e) {
            const notCarried =
                e?.statusCode === 502 && notCarriedSoFar('POST', launchPaths) > before;
            if (!notCarried) throw e;
            console.warn(
                '[MW] The line dropped under the launch — asking once more on the new one',
            );
            await lineReady();
            return this.launchApp(hostId, appId, streamingSettings, extra);
        }
    }

    // ── Session sharing ────────────────────────────────────────────────────
    // Owner side: the rows of the sharing board. Any authenticated user may
    // share; no admin key involved.

    /**
     * The rows of the sharing board for the host it was opened on. Without a
     * host, the one being streamed.
     * @param {string} [hostUuid]
     */
    static async getShareStatus(hostUuid) {
        return this.get(
            hostUuid
                ? `/api/share/status?host=${encodeURIComponent(hostUuid)}`
                : '/api/share/status',
        );
    }
    /**
     * The address a host's guest links carry: `auto`, `lan`, `tailscale` or
     * `iface:<adapter>`, kept per host. Live shares keep their token and PIN.
     * @param {string} hostUuid
     * @param {string} linkAddress
     */
    static async shareLinkAddress(hostUuid, linkAddress) {
        return this.post('/api/share/link-address', {
            host_uuid: hostUuid,
            link_address: linkAddress,
        });
    }
    /**
     * Open a player row: mint a fresh link + PIN, revoking the previous pair.
     * With a stream running the invitation binds to it and `target` is ignored.
     * With nothing running — the board opened from a host's kebab — `target`
     * says which host and app the guest's arrival should start.
     * @param {number} slot
     * @param {{host_uuid?: string, app_id?: number, ttl_secs?: number}} [target]
     * @param {string|null} [pin] the stream PIN, when the server asks it to share
     */
    static async shareActivate(slot, target, pin) {
        console.log(
            "[Share] Whatever opens on this PC's main screen shows on a stream of it, " +
                'to everyone watching',
        );
        return this._sharePostProven('activate', slot, withPin(target, pin));
    }
    /**
     * The link and PIN of a share that is already live, for an owner reopening
     * the board. Answers {available:false} when the backend restarted since:
     * only the digests are persisted.
     * @param {number} slot
     * @param {string|null} [pin] the stream PIN, when the server asks it to share
     */
    static async shareCredentials(slot, pin) {
        return this._sharePostProven('credentials', slot, withPin(undefined, pin));
    }
    /**
     * Move a player's input permissions. Accepted at any time — the backend
     * carries the change down to a running stream rather than freezing it.
     * @param {number} slot
     * @param {object} permissions
     * @param {string|null} [pin] the stream PIN, when the server asks it to share
     */
    static async sharePermissions(slot, permissions, pin) {
        return this._sharePostProven('permissions', slot, withPin(permissions, pin));
    }
    /**
     * The stream PIN, typed before the sharing board opens: resolves when it
     * is the right one (or none is asked), rejects with the server's 401/429.
     * Nothing is handed out: each request of the board asks it again.
     * @param {string} pin
     */
    static async shareCheckPin(pin) {
        return this.post('/api/share/pin-check', { pin });
    }
    /**
     * A board request that hands out a guest's way in — a link and PIN, or the
     * rights they carry — signed by this browser's pairing key over the host's
     * single-use challenge (OwnerProof on the backend). The host asks for it
     * only where its line has not already proved the key: it answers
     * {required:false} through the tunnel, and nothing is signed.
     * @param {'activate'|'credentials'|'permissions'|'ttl'|'deactivate'} action
     * @param {number} slot
     * @param {object} [body]
     */
    static async _sharePostProven(action, slot, body) {
        const payload = { ...(body || {}) };
        const challenge = await this.post('/api/share/owner-proof', {});
        if (challenge?.required && challenge.nonce) {
            const sig = await signShareOwnerProof(challenge.host_id, challenge.nonce, action, slot);
            if (sig) payload.owner_proof = { nonce: challenge.nonce, sig };
        }
        return this.post(`/api/share/slots/${slot}/${action}`, payload);
    }
    /**
     * How long this invitation lives; 0 is unlimited.
     * @param {number} slot
     * @param {number} ttlSecs
     * @param {string|null} [pin] the stream PIN, when the server asks it to share
     */
    static async shareTtl(slot, ttlSecs, pin) {
        return this._sharePostOfRunner('ttl', slot, withPin({ ttl_secs: ttlSecs }, pin));
    }
    /** Label a player row. An empty name restores the default "Player N". */
    static async shareRename(slot, name) {
        return this.post(`/api/share/slots/${slot}/name`, { name });
    }
    /** Revoke a share: link, PIN and any live stream on that slot. */
    static async shareDeactivate(slot) {
        return this._sharePostOfRunner('deactivate', slot);
    }
    /**
     * Delete a share: what STOP does, and the row forgets its name, rights and
     * lifetime, so the next link made on it starts from the defaults.
     */
    static async shareDelete(slot) {
        return this._sharePostOfRunner('deactivate', slot, { forget: true });
    }
    /**
     * A board request that is for whoever runs the stream, where each stream
     * has a PIN of its own: signed there, sent as it is elsewhere.
     * @param {'ttl'|'deactivate'} action
     * @param {number} slot
     * @param {object} [body]
     */
    static async _sharePostOfRunner(action, slot, body) {
        if (this.multiSessionPinPerStream) return this._sharePostProven(action, slot, body);
        const path = `/api/share/slots/${slot}/${action}`;
        return body ? this.post(path, body) : this.post(path);
    }

    // Several devices on one stream (multi_session_enabled, issue #68): a join
    // is signed by this browser's pairing key over the host's single-use
    // challenge, for that one join of that one host's stream — through the
    // tunnel too. The server's own machine has no key and signs nothing.

    /**
     * Join the stream another device is watching on @p hostUuid, with the
     * server's PIN when it asks for one (multiSessionPinRequired).
     * → {status, slot, url} — the guest page to open; the cookie is set.
     * A TV on plain HTTP (@p plainHttpTv) joins by its session alone: it has
     * no key to sign with, and the server keeps its seat's cookie.
     * @param {string} hostUuid
     * @param {number|undefined} appId
     * @param {string} [pin]
     * @param {{plainHttpTv?: boolean}} [opts]
     */
    static async joinStream(hostUuid, appId, pin, opts = {}) {
        const body = {};
        if (appId > 0) body.app_id = appId;
        if (pin) body.pin = pin;
        // The proof's action keeps its historical name (OwnerProof).
        const proof = opts.plainHttpTv ? null : await this._boothProof(hostUuid, 'booth_join');
        if (proof) body.owner_proof = proof;
        return this.post(`/api/hosts/${encodeURIComponent(hostUuid)}/join`, body);
    }

    /**
     * This browser's key over a fresh challenge, for @p action on
     * @p hostUuid's stream; null where it has no key (the server then says
     * what it needs).
     * @param {string} hostUuid
     * @param {string} action
     * @param {string} [seat] the seat a 'joined_send_away' is signed for
     * @returns {Promise<{nonce: string, sig: string}|null>}
     */
    static async _boothProof(hostUuid, action, seat = '') {
        const challenge = await this.post('/api/share/owner-proof', {});
        if (!challenge?.nonce) return null;
        // Only a send-away names a seat: every other proof is signed as before.
        const sig = seat
            ? await signBoothProof(challenge.host_id, challenge.nonce, action, hostUuid, seat)
            : await signBoothProof(challenge.host_id, challenge.nonce, action, hostUuid);
        return sig ? { nonce: challenge.nonce, sig } : null;
    }

    // Whoever started the stream on a host sets what the devices that join it
    // may do: in a booth the next ones and each one already there; elsewhere
    // each one already there, and sends one away.

    /**
     * The levels on this browser's stream of @p hostUuid.
     * → {booth, default_level, ceiling, seats: [{slot, label, level, entry_level, streaming, plain_http}]}
     * Where each stream has a PIN of its own, any device on the stream is
     * answered: {booth, per_stream, rights}, with {stream, generation,
     * pin_asked, ceiling, default_level, seats} for an owner of the stream,
     * seats being the other devices on it. Never the PIN.
     * @param {string} hostUuid
     * @param {number} [appId] the app this browser streams there, when known
     */
    static async joinedLevels(hostUuid, appId = 0) {
        const path = `/api/hosts/${encodeURIComponent(hostUuid)}/joined`;
        return this.get(appId > 0 ? `${path}?app_id=${appId}` : path);
    }

    // Running a stream that has a PIN of its own. The stream and the device are
    // named by the numbers joinedLevels gave, as strings, and both are signed.

    /**
     * @param {string} path after /api/hosts/:id/
     * @param {{action: string, value?: string, hostUuid: string, stream: string, seat?: string}} act
     * @param {Record<string, unknown>} body
     */
    static async _streamPost(path, act, body) {
        /** @type {Record<string, unknown>} */
        const sent = { ...body, stream: act.stream };
        if (act.seat) sent.seat = act.seat;
        const challenge = await this.post('/api/share/owner-proof', {});
        // None on the host's own PC with no session: it runs what it started.
        const sig = challenge?.nonce
            ? await signStreamProof(challenge.host_id, challenge.nonce, act)
            : null;
        if (sig) sent.owner_proof = { nonce: challenge.nonce, sig };
        return this.post(`/api/hosts/${encodeURIComponent(act.hostUuid)}/${path}`, sent);
    }

    /**
     * The PIN of a stream, read or drawn again. -> {pin, generation}. Nothing
     * here keeps it.
     * @param {string} hostUuid
     * @param {string} stream
     * @param {'read'|'new'} action
     */
    static async streamPin(hostUuid, stream, action) {
        const act = {
            action: action === 'new' ? 'stream_pin_new' : 'stream_pin_read',
            hostUuid,
            stream,
        };
        return this._streamPost('stream-pin', act, { action });
    }

    /**
     * Make the device of @p seat an owner of the stream, or take that back.
     * -> what joinedLevels says.
     * @param {string} hostUuid
     * @param {string} stream
     * @param {{seat: string}} seat
     * @param {boolean} owner
     */
    static async setStreamOwner(hostUuid, stream, seat, owner) {
        const act = {
            action: owner ? 'stream_owner_name' : 'stream_owner_withdraw',
            hostUuid,
            stream,
            seat: seat.seat,
        };
        return this._streamPost('stream-owner', act, { owner });
    }

    /**
     * Stop the stream of the device of @p seat, the one that started it all
     * included: it is off the stream. -> what joinedLevels says.
     * @param {string} hostUuid
     * @param {string} stream
     * @param {{seat: string}} seat
     */
    static async removeFromStream(hostUuid, stream, seat) {
        const act = { action: 'stream_remove', hostUuid, stream, seat: seat.seat };
        return this._streamPost('stream-stop', act, {});
    }

    /**
     * Set the level of the device of @p seat, the one that started the stream
     * included (it holds no seat: slot -1), or with null, of the devices that
     * join next. -> what joinedLevels says.
     * @param {string} hostUuid
     * @param {string} stream
     * @param {string} level viewer, gamer, desktop or full
     * @param {{slot: number, seat: string}|null} seat
     */
    static async setStreamLevel(hostUuid, stream, level, seat) {
        const act = {
            action: 'stream_level',
            value: level,
            hostUuid,
            stream,
            seat: seat ? seat.seat : '',
        };
        let path = 'joined/level';
        if (seat) path = seat.slot >= 0 ? `joined/${seat.slot}/level` : 'stream-level';
        return this._streamPost(path, act, { level });
    }

    /**
     * Set the level of the device on seat @p slot, or, with no slot, of the
     * devices that join next; signed like a join. → what joinedLevels says.
     * @param {string} hostUuid
     * @param {string} level viewer, gamer, desktop or full
     * @param {number|null} [slot]
     */
    static async setJoinedLevel(hostUuid, level, slot = null) {
        /** @type {Record<string, unknown>} */
        const body = { level };
        const proof = await this._boothProof(hostUuid, 'joined_level');
        if (proof) body.owner_proof = proof;
        const base = `/api/hosts/${encodeURIComponent(hostUuid)}/joined`;
        return this.post(Number.isInteger(slot) ? `${base}/${slot}/level` : `${base}/level`, body);
    }

    /**
     * Send the device on seat @p slot away from this browser's stream: its
     * seat ends, and it may not join that stream again. Signed for that seat.
     * → what joinedLevels says.
     * @param {string} hostUuid
     * @param {number} slot
     */
    static async sendJoinedAway(hostUuid, slot) {
        /** @type {Record<string, unknown>} */
        const body = {};
        const proof = await this._boothProof(hostUuid, 'joined_send_away', String(slot));
        if (proof) body.owner_proof = proof;
        const base = `/api/hosts/${encodeURIComponent(hostUuid)}/joined`;
        return this.post(`${base}/${slot}/send-away`, body);
    }

    // Player side: no session cookie, no admin key — the mw_player cookie the
    // PIN buys is the only credential, and it only opens these four.

    static async playerInfo(token) {
        return this.get(`/api/share/player/info?token=${encodeURIComponent(token)}`);
    }
    static async playerPin(token, pin) {
        return this.post('/api/share/player/pin', { token, pin });
    }
    /** @param {number|'auto'} height a rung, or 'auto': the backend works it
     *  out from @p screen (issue #67), and no height is sent.
     *  @param {string} [aspect] "W:H" override; omitted, the backend reuses the
     *  ratio the owner's session settled on for that host.
     *  @param {number} [transportIndex] rung of the transport chain to try; a
     *  later rung replaces the guest's own failed one.
     *  @param {string} [codec] 'h264' after this browser failed to decode the
     *  codec the backend picked; omitted, the backend picks.
     *  @param {boolean} [udpBlocked] this browser's STUN probe got no answer:
     *  the backend skips the UDP rungs for an internet guest.
     *  @param {{screen?: string|null, tv?: boolean, degrade?: number, rejoinOf?: string}} [screen]
     *  for Auto: this screen's "WxH" in device pixels and whether it is a TV's
     *  (guestScreen); for a step of the guest's congestion ladder
     *  (stream/GuestLadder.js), the step its leg relaunches at, 0 to 8; and
     *  after a network cut, the stream this device takes back (rejoinOf).
     *  @param {boolean} [mic] a device that joined the owner's stream asks for
     *  its microphone, as the owner's launch does (`mic_enabled`); the host
     *  ignores it from an invitation's guest. */
    static async playerJoin(
        token,
        height,
        aspect,
        transportIndex = 0,
        codec,
        udpBlocked,
        reconnectOf,
        screen,
        mic,
    ) {
        /** @type {Record<string, unknown>} */
        const body = { token };
        if (height === 'auto') {
            body.auto = true;
            if (screen && typeof screen.screen === 'string') body.screen = screen.screen;
            if (screen && screen.tv === true) body.tv = true;
        } else body.height = height;
        if (aspect) body.aspect = aspect;
        if (transportIndex > 0) body.transport_index = transportIndex;
        if (codec) body.codec = codec;
        if (udpBlocked) body.udp_blocked = true;
        // Back after the worker of that stream crashed (stream/CrashRelaunch.js).
        if (reconnectOf) body.reconnect_of = reconnectOf;
        // Back after a network cut: the stream this device takes back
        // (stream/LinkRejoin.js).
        if (!reconnectOf && screen && typeof screen.rejoinOf === 'string' && screen.rejoinOf)
            body.rejoin_of = screen.rejoinOf;
        // A step of the ladder, on any rung: the backend works the picture out.
        if (screen && Number.isInteger(screen.degrade)) body.degrade = screen.degrade;
        if (mic === true) body.mic = true;
        // As launchApp's: a guest's browser decodes through a gap too, and a
        // native host then gives their stream the owner's refresh wave.
        body.ride_out_loss = RIDE_OUT_LOSS && decoderRidesOutGaps();
        return this.post('/api/share/player/join', body, { timeoutMs: 25000 });
    }
    /**
     * This guest's stream ends. A device that joined gives its seat up with
     * it, unless its page joins again at once (@p comingBack).
     * @param {{comingBack?: boolean}} [opts]
     */
    static async playerLeave(opts = {}) {
        const body = opts.comingBack === true ? { coming_back: true } : {};
        return this.post('/api/share/player/leave', body, { timeoutMs: 5000 });
    }
    /** Who watches the host this guest's invitation leads to: {self, owner,
     *  players: [{slot, name}]} (issue #47). */
    static async playerPresence() {
        return this.get('/api/share/player/presence');
    }

    // Open macOS' Screen Recording privacy pane on the host so the user can
    // grant capture permission — to this app when it hosts the Mac, or to a
    // local Sunshine (localhost + macOS only backend-side).
    static async openScreenRecordingSettings() {
        return this.post('/api/system/open-screen-recording');
    }

    // The other macOS grant: Accessibility, which is what lets the host post
    // keyboard and mouse events. Without it a stream shows and does not answer,
    // and macOS says nothing — so the pane is one click away wherever we can
    // tell it is missing.
    static async openAccessibilitySettings() {
        return this.post('/api/system/open-accessibility');
    }

    // Stop the local Sunshine server on the host (localhost-only backend-side).
    static async stopSunshine() {
        return this.post('/api/system/stop-sunshine');
    }

    // Start the local Sunshine server on the host (localhost-only backend-side).
    static async startSunshine() {
        return this.post('/api/system/start-sunshine');
    }

    // ── Auth API ───────────────────────────────────────────────────────────

    /**
     * Keep what a proved pairing bound (pairingCrypto.commitPairing): the key
     * pair made for it, and the host's key, once the host says it bound that
     * key. A host key other than the one this browser holds is kept only when
     * @p hostKeyProof proves it. What became of the record rides on the answer
     * as `mwBind` ({ stored, hostKeyChanged, reason }) for the page to say; the
     * log says it with a reason, never a key or an id.
     *
     * @param {{ hostKeyProof?: 'pin-v1' | 'loopback' | 'tofu' }} [options]
     */
    static async _keepPairing(pending, resp, options = {}) {
        const { hostKeyProof = 'tofu' } = options;
        if (!pending || !resp || typeof resp !== 'object') return;
        const outcome =
            resp.pairing_key === 'bound' && resp.host_public_key && resp.host_id
                ? await commitPairing(pending, resp.host_public_key, resp.host_id, {
                      hostKeyProof,
                  })
                : { stored: false, hostKeyChanged: false, reason: 'not_bound' };
        if (outcome.stored) {
            console.log(
                `[MW-BIND] pairing record replaced (host key changed: ${outcome.hostKeyChanged ? 'yes' : 'no'})`,
            );
        } else {
            console.warn(`[MW-BIND] pairing record kept (${outcome.reason})`);
        }
        resp.mwBind = outcome;
    }

    /**
     * MW-PIN-v1 (docs/design/tls-key-proof.md §3): SPAKE2 with the host, this
     * browser's new key as A's identity and the host's key as B's, so the
     * transcript's identities authenticate both keys. Null only when the host
     * answers the first round 404 (no such route there); from then on any
     * failure ends the pairing, with nothing kept and no other route tried.
     * The host key kept is the one this transcript holds, never another the
     * answer names. @p leaveOldSession: the PIN screen a refused identity
     * opened (pairingCrypto.askPinRebind); the session this browser held is
     * ended once the host has answered the first round as it should, and not
     * before: an offer's word ends nothing, nor does a host that cannot prove.
     */
    static async _pinProof(pending, pin, machineName, remember, { leaveOldSession = false } = {}) {
        const w = await pinScalar(pin);
        const a = shareA(w);
        if (!a) throw pinProofError('pin_proof_failed');
        let start;
        try {
            start = await this.post('/api/auth/pin/start', {
                protocol: PIN_PROTOCOL,
                public_key: pending.publicKeyBase64,
                pa: bytesToBase64(a.element),
            });
        } catch (e) {
            if (e?.statusCode === 404) return null;
            throw e;
        }
        const hostKey = start?.host_public_key;
        const hostId = start?.host_id;
        const hostSpki = decodeBase64(hostKey);
        const pB = decodeBase64(start?.pb);
        if (!start?.exchange || !hostSpki || !hostId || !pB) {
            throw pinProofError('pin_proof_failed');
        }
        // The channel as the host binds it: a page cannot read the TLS key it
        // was served, so it takes the one the host names; on the line, the
        // host's own key.
        const tlsKey = start.tls_key ? decodeBase64Url(start.tls_key) : null;
        if (start.tls_key && !tlsKey) throw pinProofError('pin_proof_failed');
        const channel = tlsKey ? tlsChannelOfDigest(tlsKey) : await lineChannel(hostSpki);
        const keys = await finishA(
            w,
            a,
            pB,
            pending.publicKeySpki,
            hostSpki,
            associatedData(channel),
        );
        if (!keys) throw pinProofError('pin_proof_failed');
        // The second round sets a session of its own; the old one goes first,
        // its cookie being the one this request still carries.
        if (leaveOldSession) await this.post('/api/auth/logout').catch(() => {});
        const resp = await this.post('/api/auth/pin/finish', {
            exchange: start.exchange,
            confirm: bytesToBase64(keys.confirmA),
            machine_name: machineName,
            remember: remember !== false,
        });
        // The host's confirmation: it knew the PIN, under the key of this
        // transcript. Anything else, and the session it opened is let go.
        const named =
            resp?.pairing_key !== 'bound' ||
            (resp.host_public_key === hostKey && resp.host_id === hostId);
        if (!sameBytes(decodeBase64(resp?.confirm), keys.confirmB) || !named) {
            await this.post('/api/auth/logout').catch(() => {});
            throw pinProofError('pin_proof_failed');
        }
        const proved = { ...resp, host_public_key: hostKey, host_id: hostId };
        await this._keepPairing(pending, proved, { hostKeyProof: 'pin-v1' });
        resp.mwBind = proved.mwBind;
        if (proved.mwBind?.stored) clearPinRebind();
        return resp;
    }

    /** @param {boolean} remember Keep the session across browser restarts (the
     *  default). False asks the server for a session-scoped cookie and a short
     *  server-side lifetime — for a machine the visitor does not own. */
    static async validatePin(pin, machineName, remember = true) {
        const pending = await loginKey();
        // A host that proved its key here, or a refused identity that opened
        // this screen: the PIN is proved, or sent nowhere. A host that proved
        // PINs to this browser and answers it can no more is not given one
        // (a proxy that ends TLS never proved one here, and keeps the PIN). Not
        // on this machine's own loopback page, whose host has no PIN to prove.
        const rebind = pinRebindAsked();
        const provedOnly = !isLoopbackPage() && (rebind || (await hostKeyProven()));
        // The PIN proved rather than sent (MW-PIN-v1), wherever the host offers
        // it: the host's key comes back authenticated by the exchange itself.
        // Only a host that has no such route (404) is given the PIN.
        if (pending && globalThis.crypto?.subtle) {
            const proved = await this._pinProof(pending, pin, machineName, remember, {
                leaveOldSession: rebind,
            });
            if (proved) {
                this._hadSession = true;
                return proved;
            }
        }
        if (provedOnly) {
            console.warn('[MW-BIND] This host cannot prove the PIN here — the PIN was not sent');
            throw pinProofError('pin_proof_unavailable', 'login.proofUnavailable');
        }
        const resp = await this.post('/api/auth/validate', {
            pin,
            machine_name: machineName,
            remember: remember !== false,
            // MW-BIND-v1: pairing with a PIN is the moment this browser's key is
            // registered, a key of its own for this pairing. It is the only path
            // allowed from the internet — the silent one below is restricted to
            // peers that never crossed it.
            public_key: pending?.publicKeyBase64 || undefined,
        });
        await this._keepPairing(pending, resp);
        // Credentials accepted is a session held, and the application carries on
        // from here without asking /api/auth/status again.
        this._hadSession = true;
        return resp;
    }

    /**
     * Register this browser's MW-BIND-v1 key on a session created before the
     * mechanism existed, and collect the host's own identity.
     *
     * Trust-on-first-use over the already-authenticated session cookie. The
     * server only accepts it from loopback, the LAN or a mesh VPN; from the
     * internet it answers 403 and the visitor pairs with a PIN instead. Silent
     * and best-effort by design: a browser that cannot bind still streams, it
     * simply does so without the fingerprint binding.
     *
     * @returns the identity, with `sessionKeyRefused` set when the session is
     *          already bound to another browser's key.
     */
    static async ensurePairingKey() {
        const identity = await loadOrCreateIdentity();
        if (!identity) return null;
        if (identity.hostPublicKey) return identity; // already paired with this host

        try {
            const resp = await this.post('/api/auth/pairing-key', {
                public_key: identity.publicKeyBase64,
            });
            if (resp?.host_public_key) {
                await rememberHostIdentity(resp.host_public_key, resp.host_id);
                return loadOrCreateIdentity();
            }
        } catch (e) {
            // All of these are expected states, not failures.
            if (e.statusCode === 401) {
                // No session at all. This is the host machine reaching itself by
                // localhost or a private-IP literal: it gets local privilege
                // without ever logging in, so there is no session to hang a key
                // on. Nothing to protect either — no relay sits between a
                // browser and the machine it is running on.
                console.log('[MW-BIND] Host-machine access, no session — binding not applicable');
            } else if (e.statusCode === 403) {
                console.log('[MW-BIND] Remote peer — pair with a PIN to bind this browser');
            } else if (e.statusCode === 409) {
                // The one answer that is not a shrug: this session is bound to
                // another browser's key, and no stream will start from here.
                console.warn('[MW-BIND] This session belongs to another browser — PIN required');
                return { ...identity, sessionKeyRefused: true };
            } else {
                console.log('[MW-BIND] Silent pairing not available:', e.message);
            }
        }
        return identity;
    }
    static async generatePin() {
        return this.post('/api/admin/pin/generate');
    }
    static async regeneratePin() {
        return this.post('/api/auth/regenerate');
    }
    static async clearPin() {
        return this.post('/api/admin/pin/clear');
    }
    /**
     * The stream join PIN, for this machine's administrator: {enabled, pin},
     * the code only while it is asked. 404 where the server has none to show,
     * 403 for anyone else.
     * @returns {Promise<{enabled: boolean, pin?: string}>}
     */
    static async getJoinPin() {
        return this.get('/api/admin/join-pin');
    }
    /**
     * Ask for the stream join PIN, or stop asking for it. Answers as getJoinPin.
     * @param {boolean} on
     */
    static async setJoinPinEnabled(on) {
        return this.post('/api/admin/join-pin', { enabled: on === true });
    }
    /** A new stream join PIN. Answers as getJoinPin. */
    static async regenerateJoinPin() {
        return this.post('/api/admin/join-pin/regenerate', {});
    }
    static async getAuthStatus() {
        const status = await this.get('/api/auth/status');
        // The one place that can say so. Everything else the application does is
        // downstream of this answer.
        if (status.authenticated || status.is_localhost) this._hadSession = true;
        // Booth mode (--noadmin): the views read it here rather than each asking.
        this.adminLocked = status.admin_locked === true;
        // share_in_booth_mode (issue #40): the booth still offers Share.
        this.boothShare = this.adminLocked && status.booth_share === true;
        // multi_session_enabled (issue #68): a device that opens an app someone
        // else streams joins their stream, with the server's PIN when it asks.
        this.multiSession = status.multi_session === true;
        this.multiSessionPinRequired =
            this.multiSession && status.multi_session_pin_required === true;
        // multi_session_pin_mode "stream": each stream has a PIN of its own,
        // six digits, asked to join it and never to start one.
        this.multiSessionPinPerStream =
            this.multiSession && status.multi_session_pin_per_stream === true;
        return status;
    }
    /** End this browser's own session and clear its cookie. Works from anywhere
     *  (no localhost gate) — it is the visitor's way out of a public machine. */
    static async logout() {
        return this.post('/api/auth/logout');
    }
    /**
     * Spend the host key (`#k=`, from the host machine's own entry points) for
     * a host-machine session.
     *
     * On a page the host serves itself (`direct`), this is also where this
     * browser's MW-BIND-v1 key is registered, as a PIN login registers it: the
     * host binds the session to it, signs the offer of a stream for it, and
     * answers with its own identity, kept here to check that signature
     * against. Through the rendezvous the line's own key is the one, and the
     * page pinned the host as it arrived: nothing to send, nothing to keep.
     */
    static async redeemHostKey(key, { direct = false } = {}) {
        const body = { key };
        const pending = direct ? await makePendingIdentity() : null;
        if (pending?.publicKeyBase64) body.public_key = pending.publicKeyBase64;
        const resp = await this.post('/api/auth/host-key', body);
        this._hadSession = true;
        // A loopback page is this machine's own; its direct key may renew the
        // host identity.
        if (direct) {
            await this._keepPairing(pending, resp, {
                hostKeyProof: isLoopbackPage() ? 'loopback' : 'tofu',
            });
        }
        return resp;
    }
    /**
     * Spend the key a home-screen shortcut opened with (`#k=hs-…`) for a session
     * of its own.
     *
     * The shortcut runs in a storage apart from the browser it was added from, so
     * it arrives with no cookie and no pairing key. The key stands in for the PIN
     * that browser already gave, and — like a PIN login — this is where the
     * shortcut's own MW-BIND-v1 key is registered. The answer may carry a list
     * of machines kept by a version before v0.4.1, for the header's menu; that
     * list is no longer sent.
     */
    static async redeemHomeScreenKey(key, machineName) {
        const pending = await loginKey();
        const resp = await this.post('/api/auth/home-screen', {
            key,
            machine_name: machineName,
            public_key: pending?.publicKeyBase64 || undefined,
        });
        await this._keepPairing(pending, resp);
        this._hadSession = true;
        return resp;
    }

    /**
     * A device's request to pair, from the QR code it shows: its name, and
     * whether it has sent its half of the code yet (`ready`). The
     * administrator's alone; the code itself is never sent.
     */
    static async getPairRequest(id) {
        return this.get(`/api/auth/pair-request/${encodeURIComponent(id)}`);
    }

    /**
     * Let that device in, with the code typed from its screen. The yes is signed
     * with this browser's own pairing key: the host refuses one from a cookie
     * that left the browser it was made in.
     */
    static async approvePairRequest(id, code, hostId) {
        const identity = await loadOrCreateIdentity();
        const sig = identity ? await signPairApproval(identity, hostId, id, code) : null;
        return this.post(`/api/auth/pair-request/${encodeURIComponent(id)}/approve`, {
            code,
            sig: sig || undefined,
        });
    }

    /** Turn that device away, signed as a yes is. */
    static async refusePairRequest(id, hostId) {
        const identity = await loadOrCreateIdentity();
        const sig = identity ? await signPairRefusal(identity, hostId, id) : null;
        return this.post(`/api/auth/pair-request/${encodeURIComponent(id)}/refuse`, {
            sig: sig || undefined,
        });
    }

    /** Spend the remote admin password to give this (already authenticated)
     *  session the same admin access the host machine has — from the LAN, or
     *  from the internet through the rendezvous when the owner allowed it. */
    static async adminUnlock(password) {
        return this.post('/api/auth/admin-unlock', { password });
    }
    /** Change the remote admin password and/or turn remote administration on
     *  and off, from the LAN and from the internet. Body may carry any of
     *  {password, enabled, internet}. */
    static async saveRemoteAdmin(body) {
        return this.post('/api/admin/password', body);
    }

    // ── Certificate Authentication ─────────────────────────────────────────

    /** Download the certificate token as a text file. Returns the raw text content. */
    static async downloadCertificate() {
        const resp = await fetch('/api/admin/certificate/download');
        if (!resp.ok) return this._handleError(resp);
        return resp.text();
    }

    /** Validate a certificate token (alternative to PIN). Sends the raw token content. */
    static async validateCertificate(certificateContent, machineName, remember = true) {
        const pending = await loginKey();
        const resp = await this.post('/api/auth/validate', {
            certificate: certificateContent,
            machine_name: machineName,
            remember: remember !== false,
            public_key: pending?.publicKeyBase64 || undefined,
        });
        await this._keepPairing(pending, resp);
        // Credentials accepted is a session held, and the application carries on
        // from here without asking /api/auth/status again.
        this._hadSession = true;
        return resp;
    }

    /** Regenerate the certificate token (invalidates all existing certificates). */
    static async regenerateCertificate() {
        return this.post('/api/admin/certificate/regenerate');
    }

    // ── Sessions API (admin, localhost only) ──────────────────────────────

    static async getAuthSessions() {
        return this.get('/api/auth/sessions');
    }
    static async revokeSession(token) {
        return this.post('/api/auth/sessions/revoke', { token });
    }
    static async renameSession(token, name) {
        return this.post('/api/auth/sessions/rename', { token, machine_name: name });
    }

    // ── Server Info ──────────────────────────────────────────────────────────

    static async getServerHostname() {
        return this.get('/api/server/hostname');
    }

    /** Ports the server actually listens on: { http_port, https_port }. Public
     *  (no session needed) — the login page uses it to build the https://localhost
     *  URL that lets the host machine re-prove itself. */
    static async getServerStatus() {
        return this.get('/api/server/status');
    }

    /** Check whether a newer MoonlightWeb release is available for this host.
     *  Returns { current, latest, update_available, download_url, release_url,
     *  asset_name, self_update: { supported, method, requires_host_confirmation } }.
     *  Best-effort — resolves null on any failure so callers can stay silent when
     *  offline / rate-limited.
     *
     *  `fresh` asks the host to look at the releases now rather than answer from
     *  its cache, at the moments a user would read the answer (opening Settings
     *  or the app, closing a stream). The host bounds it: at most one look per
     *  few minutes for all clients, none while a stream runs, and an answer
     *  within a few seconds either way. */
    static async checkForUpdate({ fresh = false } = {}) {
        try {
            if (!fresh) return await this.get('/api/update/check');
            return await this.get('/api/update/check?fresh=1', { timeoutMs: 15000 });
        } catch (_) {
            return null;
        }
    }

    /** Ask the host to download and apply the update, unattended. Rejects with
     *  409 when no update is available or one is already running. */
    static async startUpdate() {
        return this.post('/api/update/start');
    }

    /** Progress of the running update: { state, percent, version, error,
     *  requires_host_confirmation }. Stops answering once the installer takes the
     *  server down — that is the expected end of the polling loop. `timeoutMs`
     *  bounds one request, so a server gone without closing the socket ends the
     *  loop too instead of leaving it waiting on a request that never settles. */
    static async getUpdateStatus({ timeoutMs = 0 } = {}) {
        return this.get('/api/update/status', { timeoutMs });
    }

    /** Liveness + version probe, used to detect the host coming back up after an
     *  update. Raw fetch on purpose: the shared error path would reload the page
     *  on the 401/connection failures that are normal while the server restarts. */
    static async probeHealth() {
        return (await this.probeHealthOutcome()).health;
    }

    /** probeHealth with the reason it got nothing: `{ health }` on an answer,
     *  `{ health: null, network: true }` when no HTTP answer came back at all
     *  (server down, or a certificate the browser no longer accepts — the page
     *  cannot tell those apart), `{ health: null, network: false }` on an HTTP
     *  error. Bounded by `timeoutMs`; running out counts as a network failure. */
    static async probeHealthOutcome({ timeoutMs = 5000 } = {}) {
        const controller = typeof AbortController !== 'undefined' ? new AbortController() : null;
        const timer = controller ? setTimeout(() => controller.abort(), timeoutMs) : null;
        let resp;
        try {
            resp = await fetch('/api/health', {
                cache: 'no-store',
                signal: controller ? controller.signal : undefined,
            });
        } catch (_) {
            return { health: null, network: true };
        } finally {
            if (timer) clearTimeout(timer);
        }
        if (!resp.ok) return { health: null, network: false };
        try {
            return { health: await resp.json(), network: false };
        } catch (_) {
            return { health: null, network: false };
        }
    }

    // ── Admin Settings ───────────────────────────────────────────────────────────

    static async getAdminSettings() {
        return this.get('/api/admin/settings');
    }
    static async saveAdminSettings(settings) {
        return this.post('/api/admin/settings', settings);
    }
    /**
     * "Check again" under "One shared port for streams": the server asks once
     * more how far the shared ports reach (once a minute at most; a 429
     * until then). Answers with the same fields as getAdminSettings().
     */
    static async checkSharedPorts() {
        return this.post('/api/admin/shared-ports/check');
    }

    // ── Connection history (Admin → Active Sessions) ─────────────────────────

    /**
     * The connection history (issue #42): one CSV line per stream of the last
     * 90 days. Asked with a POST so that the admin key goes with it: the route
     * answers the administrator alone.
     * @returns {Promise<Blob>}
     */
    static async downloadConnectionHistory() {
        const path = '/api/admin/connection-history';
        /** @type {Record<string, string>} */
        const headers = { 'Content-Type': 'application/json' };
        const adminKey = await this._adminKey();
        if (adminKey) headers['X-MW-Admin-Key'] = adminKey;
        const resp = await fetch(path, { method: 'POST', headers, body: '{}', cache: 'no-store' });
        if (!resp.ok) return this._handleError(resp, path);
        return resp.blob();
    }

    // ── Logs archive (Admin → Advanced) ─────────────────────────────────────────

    /** Start building the .zip; answers with its progress. 409 while one runs. */
    static async startLogArchive() {
        return this.post('/api/logs/archive');
    }
    static async getLogArchiveStatus() {
        return this.get('/api/logs/archive');
    }
    /**
     * The finished .zip, read as it arrives so the page can show how far it is.
     * @param {(received: number, total: number) => void} onProgress
     * @returns {Promise<Blob>}
     */
    static async downloadLogArchive(onProgress) {
        const path = '/api/logs/archive/download';
        const resp = await fetch(path, { cache: 'no-store' });
        if (!resp.ok) return this._handleError(resp, path);
        const total = Number(resp.headers.get('Content-Length')) || 0;
        // No length (a proxy that re-chunks it) or no stream: all at once.
        if (!total || !resp.body) return resp.blob();
        const reader = resp.body.getReader();
        /** @type {Uint8Array[]} */
        const parts = [];
        let received = 0;
        for (;;) {
            const { done, value } = await reader.read();
            if (done) break;
            parts.push(value);
            received += value.length;
            onProgress(received, total);
        }
        return new Blob(parts, { type: 'application/zip' });
    }

    // ── Feedback (Admin → Feedback) ─────────────────────────────────────────────

    /**
     * Whether this server can send feedback, its bound on the message and what
     * the "Include version" box would attach. Owner only; an older server has
     * no such route (404).
     * @returns {Promise<{available: boolean, max_message: number, attachment: {version?: string, edition?: string, os?: string}}>}
     */
    static async getFeedbackStatus() {
        return this.get('/api/feedback');
    }
    /**
     * Send it. The server waits at least 5 s on the relay's challenge before it
     * posts, then up to 15 s on each request: a minute covers it.
     * @param {{message: string, email: string, include_version: boolean, website: string}} body
     */
    static async sendFeedback(body) {
        return this.post('/api/feedback', body, { timeoutMs: 60000 });
    }

    // ── Streaming Settings ───────────────────────────────────────────────────────

    static async getStreamingSettings() {
        return this.get('/api/settings/streaming');
    }
    /**
     * The app whose sound a running stream carries under "Stream audio from":
     * `{app: "huntgame.exe" | "", supported: boolean}`.
     */
    static async getAudioFocused() {
        return this.get('/api/audio/focused');
    }
    /**
     * The apps with sound on the host, to pick one from under "Stream audio
     * from": `{apps: [{exe: "chrome.exe", name: "Google Chrome"}], supported: boolean}`.
     */
    static async getAudioApps() {
        return this.get('/api/audio/apps');
    }
    static async saveStreamingSettings(settings) {
        return this.post('/api/settings/streaming', settings);
    }

    // ── The native host's apps (host administrator only) ─────────────────────
    // Each answer is the whole section's state: {supported, max, screen, apps,
    // detected}.

    static async getHostApps() {
        return this.get('/api/host-apps');
    }
    /** @param {{id?: string, name: string, command: string}[]} apps the whole list */
    static async saveHostApps(apps) {
        return this.post('/api/host-apps', { apps });
    }
    /** @param {string} source a launcher found on this PC whose card was removed */
    static async restoreHostApp(source) {
        return this.post('/api/host-apps/restore', { source });
    }
    /**
     * @param {string} id
     * @param {string} png the image, a PNG in base64
     */
    static async setHostAppImage(id, png) {
        return this.post(`/api/host-apps/${encodeURIComponent(id)}/image`, { png });
    }
    /** @param {string} id */
    static async removeHostAppImage(id) {
        return this.del(`/api/host-apps/${encodeURIComponent(id)}/image`);
    }

    // ── First-run setup wizard (localhost only) ──────────────────────────────

    static async getSetupStatus() {
        return this.get('/api/setup/status');
    }
    static async applySetup(options) {
        // No client timeout: a Sunshine DMG download + install can take minutes.
        return this.post('/api/setup/apply', options, { timeoutMs: 0 });
    }
    // Are these the credentials of the Sunshine already installed here? Answers
    // { ok, reason: 'unauthorized' | 'unreachable' | 'missing' }.
    static async checkSunshineCredentials(username, password) {
        return this.post('/api/setup/sunshine-check', { username, password }, { timeoutMs: 20000 });
    }

    // ── Statistics reporting ─────────────────────────────────────────────────────

    /**
     * {enabled, writable, available}.
     *
     * `available` is false on a build with no reporting credentials — it sends
     * nothing whatever the switch says, so it gets a statement rather than a
     * control. `writable` is true only for the host machine's own browser: the
     * answer speaks for the machine, and a guest does not give it.
     *
     * Not a consent. Nothing here identifies anyone, so what this backs is the
     * disclosure and the means to refuse. See setMetricsConsent below for the
     * machinery kept for the day something does need asking.
     */
    static async getMetricsReporting() {
        return this.get('/api/metrics/reporting');
    }
    /**
     * Turn both censuses on or off. Takes effect immediately — no restart, and
     * nothing else about the app changes either way. Host-local only: 403 for
     * anyone else.
     * @param {boolean} enabled
     */
    static async setMetricsReporting(enabled) {
        return this.post('/api/metrics/reporting', { enabled });
    }

    // ── Statistics consent (GDPR) — dormant ──────────────────────────────────────
    //
    // Nothing calls these two. They are the consent path, kept working end to
    // end for the day a field needs a real answer before it may travel.

    /**
     * {decision: ''|'granted'|'denied', version, reporting, available}.
     * Host-local only: 403 for anyone else, since it is a decision about what
     * this machine sends. Read by nothing today — the switch decides.
     */
    static async getMetricsConsent() {
        return this.get('/api/metrics/consent');
    }
    /**
     * Record the answer, with the exact wording that was on screen so the
     * stored record says what was agreed to. Takes effect immediately — no
     * restart, and nothing else about the app changes either way.
     * @param {boolean} granted
     * @param {string} message the displayed text, verbatim
     * @param {'banner'|'admin'} source where it was answered
     */
    static async setMetricsConsent(granted, message, source) {
        return this.post('/api/metrics/consent', { granted, message, source });
    }

    // ── Virtual display (headless native host) ───────────────────────────────────

    /**
     * "MoonlightWeb Virtual Display" on the server's machine: {supported,
     * installed, enabled, active, can_manage, method, name, job}. Nothing
     * here adds or removes it — the installer does — and opening its card
     * on the hosts page is what turns it on.
     */
    static async getVirtualDisplay() {
        return this.get('/api/native/virtual-display');
    }

    // ── Virtual gamepad driver (ViGEmBus) ────────────────────────────────────────

    /**
     * {supported, installed, offer_install, can_install, download_url}.
     *
     * `offer_install` is the server's verdict on whether THIS caller may be
     * shown the install button, decided from the socket peer — never from the
     * page's own URL, which a tunnel forges. Take it as given.
     */
    static async getGamepadDriver() {
        return this.get('/api/system/gamepad-driver');
    }
    /**
     * Download and install ViGEmBus on the host machine. Deliberately without a
     * client timeout: it downloads a driver bundle and runs a Windows installer,
     * which takes as long as it takes.
     *
     * {status: 'installed' | 'restart_required' | 'failed', installed, error?}.
     */
    static async installGamepadDriver() {
        return this.post('/api/system/gamepad-driver/install');
    }

    /**
     * Whether this machine can stream itself, and on what.
     *
     * `{available, reason, remote_session, user_present?, user?, capture?,
     * displays?: [{id, label, detail, gpu, encoder, codecs, hdr_active, …}]}`.
     * Availability and the enum reason come to any caller; the machine detail
     * (display names, GPU, encoder) only to one on the host itself — the server
     * decides that from the socket peer, so take the shape it sends as given.
     *
     * `remote_session` true means the engine runs in the console session (this
     * process is a service): `user_present` false with it is "nobody logged in
     * yet", not "unsupported".
     */
    static async getNativeStatus() {
        return this.get('/api/native/status');
    }

    // ── Internet Access (PowerDNS) ───────────────────────────────────────────────────────

    static async getInternetStatus() {
        return this.get('/api/internet/status');
    }
    static async enableInternet(options) {
        return this.post('/api/internet/enable', options);
    }
    static async disableInternet() {
        return this.post('/api/internet/disable');
    }
    static async refreshInternet() {
        return this.post('/api/internet/refresh');
    }
}
