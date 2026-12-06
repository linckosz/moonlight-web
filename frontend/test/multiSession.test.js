/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Several devices on one stream (multi_session_enabled, issue #68), the page's
 * side. Pinned down: the words of a refused join, of a stream nobody used and
 * of a Stop that only left; the server's video in one line; the join window,
 * which never ends anybody's stream and asks for six digits only when the
 * server asks for its PIN; the join itself, signed and sent to the host's own
 * route; and a joined device's way back to its app list, through the tunnel
 * too.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

// No locale is loaded in the TNR: render the key so the assertions can name it.
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key, params) => (params ? key + ' ' + JSON.stringify(params) : key),
}));
vi.mock('../js/util/pairingCrypto.js', async (importOriginal) => ({
    ...(await importOriginal()),
    signBoothProof: vi.fn(async () => 'SIG'),
}));
const tunnel = vi.hoisted(() => ({ id: null }));
vi.mock('../js/net/tunnelBridge.js', async (importOriginal) => ({
    ...(await importOriginal()),
    tunnelHostId: () => tunnel.id,
}));

import {
    idleEndBody,
    idleMinutes,
    joinErrorText,
    joinedEndToast,
    leftStreamText,
    serverVideoText,
} from '../js/ui/MultiSessionText.js';
import { showMultiSessionJoinDialog } from '../js/ui/MultiSessionJoinDialog.js';
import {
    backToApps,
    guestPageAddress,
    joinedHere,
    rememberJoin,
    takeAppsToast,
} from '../js/util/JoinedSeat.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { signBoothProof } from '../js/util/pairingCrypto.js';

/** A BackendError as BackendClient throws it. */
function refusal(status, body) {
    const e = new Error(body.error);
    e.statusCode = status;
    e.responseBody = body;
    return e;
}

const flush = () => new Promise((r) => setTimeout(r, 0));

describe('what a refused join says', () => {
    it('names the tries left, the wait, and the other refusals', () => {
        expect(joinErrorText(refusal(401, { error: 'pin_invalid', remaining: 2 }))).toEqual({
            text: 'multiSession.wrongPin {"n":2}',
            lockoutSeconds: 0,
        });
        expect(joinErrorText(refusal(401, { error: 'pin_invalid', remaining: 1 })).text).toBe(
            'multiSession.wrongPinOne',
        );
        // The try that shut the window says the wait, not the tries.
        expect(
            joinErrorText(
                refusal(401, { error: 'pin_invalid', remaining: 0, lockout_seconds: 30 }),
            ),
        ).toEqual({ text: 'multiSession.tooManyTries {"s":30}', lockoutSeconds: 30 });
        expect(
            joinErrorText(refusal(429, { error: 'rate_limited', lockout_seconds: 120 })),
        ).toEqual({ text: 'multiSession.tooManyTries {"s":120}', lockoutSeconds: 120 });
        expect(joinErrorText(refusal(503, { error: 'room_full' })).text).toBe(
            'multiSession.roomFull',
        );
        expect(joinErrorText(refusal(409, { error: 'no_stream' })).text).toBe(
            'multiSession.streamEnded',
        );
        for (const code of ['pairing_key_required', 'owner_proof_required', 'owner_proof_refused'])
            expect(joinErrorText(refusal(403, { error: code })).text).toBe(
                'multiSession.needsPairing',
            );
        expect(joinErrorText(new Error('offline')).text).toBe('offline');
        expect(joinErrorText(null).text).toBe('launch.failed');
    });
});

describe('a stream nobody used', () => {
    it('says the minutes, and nothing for any other end', () => {
        const idle = { type: 'session-ended', reason: 'idle', idle_minutes: 30 };
        expect(idleMinutes(idle)).toBe(30);
        expect(idleEndBody(idle)).toBe('multiSession.idleBody {"minutes":30}');
        expect(idleEndBody({ reason: 'idle', idle_minutes: 1 })).toBe('multiSession.idleBodyOne');
        for (const notice of [
            undefined,
            null,
            { type: 'session-ended' },
            { reason: 'idle' },
            { reason: 'idle', idle_minutes: '30' },
            { reason: 'idle', idle_minutes: 0 },
            { reason: 'idle', idle_minutes: 2.5 },
            { reason: 'pin', idle_minutes: 30 },
        ]) {
            expect(idleMinutes(notice)).toBe(0);
            expect(idleEndBody(notice)).toBe('');
        }
    });

    it("tells a joined device which host's stream ended, and why", () => {
        expect(joinedEndToast(undefined, 'Gaming PC')).toBe(
            'multiSession.streamEndedToast {"host":"Gaming PC"}',
        );
        expect(joinedEndToast({ reason: 'idle', idle_minutes: 30 }, 'Gaming PC')).toBe(
            'multiSession.idleToast {"host":"Gaming PC","minutes":30}',
        );
        expect(joinedEndToast({ reason: 'idle', idle_minutes: 1 }, 'Gaming PC')).toBe(
            'multiSession.idleToastOne {"host":"Gaming PC"}',
        );
    });
});

describe('a Stop that only left the stream', () => {
    it('says how many devices the app keeps running for', () => {
        expect(leftStreamText({ status: 'quit', left: true, others_on_stream: 2 })).toBe(
            'multiSession.leftMany {"count":2}',
        );
        expect(leftStreamText({ status: 'quit', left: true, others_on_stream: 1 })).toBe(
            'multiSession.leftOne',
        );
        // A start still under way: the server cannot count it yet.
        expect(leftStreamText({ status: 'quit', left: true })).toBe('multiSession.leftOthers');
        expect(leftStreamText({ status: 'quit', left: true, others_on_stream: 0 })).toBe(
            'multiSession.leftOthers',
        );
    });

    it('says nothing for a Stop that ended the stream', () => {
        for (const answer of [undefined, null, {}, { status: 'quit' }, { left: 'true' }])
            expect(leftStreamText(answer)).toBe('');
    });
});

describe("the server's video in one line", () => {
    it('names the size, the rate, the codec and the bitrate', () => {
        expect(
            serverVideoText({
                video_codec: 'h264',
                stream_height: 1080,
                stream_width: 0,
                stream_fps: 60,
                stream_bitrate_auto: true,
                stream_bitrate: 0,
            }),
        ).toBe('1080p · settings.fpsSuffix {"fps":60} · H.264 · multiSession.bitrateAuto');
        expect(
            serverVideoText({
                video_codec: 'av1',
                stream_height: 1440,
                stream_width: 2560,
                stream_fps: 120,
                stream_bitrate_auto: false,
                stream_bitrate: 40000,
            }),
        ).toBe('2560×1440 · settings.fpsSuffix {"fps":120} · AV1 · 40 settings.bitrateUnit');
        // Whatever else: the server's defaults read as H.264 and its own bitrate.
        expect(serverVideoText({ video_codec: 'pyrowave' })).toBe(
            'H.264 · multiSession.bitrateAuto',
        );
        expect(serverVideoText(null)).toBe('H.264 · multiSession.bitrateAuto');
    });
});

describe('the join window', () => {
    /** @type {{el: HTMLElement, close: () => void} | null} */
    let win = null;
    let onJoin;
    let onCancel;

    const open = (extra = {}) => {
        win = showMultiSessionJoinDialog({
            hostName: 'Gaming PC',
            ownerName: 'LAPTOP-SAM',
            theirApp: 'Elden Ring',
            pinRequired: false,
            onJoin,
            onCancel,
            ...extra,
        });
        return win.el;
    };
    const q = (sel) => /** @type {HTMLElement} */ (document.querySelector(sel));
    const joinBtn = () => /** @type {HTMLButtonElement} */ (q('.ms-join-btn'));
    const type = (value) => {
        const input = /** @type {HTMLInputElement} */ (q('.ms-join .player-pin-input'));
        input.value = value;
        input.dispatchEvent(new Event('input'));
        return input;
    };

    beforeEach(() => {
        document.body.innerHTML = '';
        onJoin = vi.fn().mockResolvedValue(undefined);
        onCancel = vi.fn();
    });
    afterEach(() => {
        win?.close();
        win = null;
        vi.useRealTimers();
    });

    it('names whose stream and what it streams, and offers nothing that ends it', () => {
        const el = open();
        expect(q('.ms-join h3').textContent).toBe('multiSession.inUseTitle {"host":"Gaming PC"}');
        expect(q('.ms-join .pairing-instruction').textContent).toBe(
            'multiSession.inUsePlaying {"owner":"LAPTOP-SAM","app":"Elden Ring"}',
        );
        expect(q('.ms-join .pairing-instruction b').textContent).toBe('Elden Ring');
        // Join and Cancel, nothing else.
        expect([...el.querySelectorAll('button')].map((b) => b.className)).toEqual([
            'btn btn-primary ms-join-btn',
            'btn btn-secondary ms-join-cancel',
        ]);
        expect(el.querySelector('.player-pin-input')).toBeNull();
    });

    it('draws a machine name as text, never as markup', () => {
        open({ ownerName: '<img src=x onerror="alert(1)">', theirApp: '<i>x</i>' });
        expect(document.querySelector('.ms-join img')).toBeNull();
        expect(document.querySelector('.ms-join .pairing-instruction i')).toBeNull();
    });

    it('joins without a PIN where the server asks for none', async () => {
        open();
        expect(joinBtn().disabled).toBe(false);
        joinBtn().click();
        await flush();
        expect(onJoin).toHaveBeenCalledWith('');
        expect(document.querySelector('.ms-join-overlay')).toBeNull();
    });

    it("asks for the server's six digits where it asks for its PIN", async () => {
        open({ pinRequired: true });
        expect(q('.ms-join .pairing-instruction').textContent).toContain('multiSession.inUsePin');
        expect(joinBtn().disabled).toBe(true);
        expect(type('48a19').value).toBe('481 9');
        expect(joinBtn().disabled).toBe(true);
        type('481902');
        expect(joinBtn().disabled).toBe(false);
        joinBtn().click();
        await flush();
        expect(onJoin).toHaveBeenCalledWith('481902');
    });

    it('says what the server refused, and stays shut through a lockout', async () => {
        vi.useFakeTimers();
        onJoin.mockRejectedValueOnce(refusal(429, { error: 'rate_limited', lockout_seconds: 2 }));
        open({ pinRequired: true });
        type('111111');
        joinBtn().click();
        await vi.advanceTimersByTimeAsync(0);
        expect(q('.ms-join-msg').textContent).toBe('multiSession.tooManyTries {"s":2}');
        expect(q('.ms-join-msg').classList.contains('err')).toBe(true);
        expect(joinBtn().disabled).toBe(true);
        expect(/** @type {HTMLInputElement} */ (q('.player-pin-input')).disabled).toBe(true);
        await vi.advanceTimersByTimeAsync(2100);
        expect(joinBtn().disabled).toBe(false);
        expect(q('.ms-join-msg').textContent).toBe('');
    });

    it('opens with a refusal it was handed, and Cancel says so', () => {
        open({ initial: { text: 'multiSession.roomFull', lockoutSeconds: 0 } });
        expect(q('.ms-join-msg').textContent).toBe('multiSession.roomFull');
        q('.ms-join-cancel').click();
        expect(onCancel).toHaveBeenCalledTimes(1);
        expect(document.querySelector('.ms-join-overlay')).toBeNull();
        expect(onJoin).not.toHaveBeenCalled();
    });
});

describe('the join', () => {
    afterEach(() => vi.restoreAllMocks());

    it("goes to the host's own route, signed by this browser's key", async () => {
        const post = vi
            .spyOn(BackendClient, 'post')
            .mockImplementation(async (path) =>
                path === '/api/share/owner-proof'
                    ? { nonce: 'N', host_id: 'HID' }
                    : { status: 'ok', slot: 8, url: '/p/tok' },
            );
        const answer = await BackendClient.joinStream('host-A', 7, '481902');
        expect(answer.url).toBe('/p/tok');
        expect(signBoothProof).toHaveBeenCalledWith('HID', 'N', 'booth_join', 'host-A');
        expect(post).toHaveBeenLastCalledWith('/api/hosts/host-A/join', {
            app_id: 7,
            pin: '481902',
            owner_proof: { nonce: 'N', sig: 'SIG' },
        });
    });

    it('sends no PIN and no app it was not given', async () => {
        const post = vi
            .spyOn(BackendClient, 'post')
            .mockImplementation(async (path) =>
                path === '/api/share/owner-proof' ? {} : { status: 'ok' },
            );
        await BackendClient.joinStream('host-A', 0, '');
        expect(post).toHaveBeenLastCalledWith('/api/hosts/host-A/join', {});
    });
});

describe("a joined device's way back", () => {
    let assign;
    beforeEach(() => {
        sessionStorage.clear();
        tunnel.id = null;
        assign = vi.fn();
        vi.stubGlobal('location', { assign, pathname: '/p/tok' });
    });
    afterEach(() => vi.unstubAllGlobals());

    it('knows its own guest page, and no other', () => {
        rememberJoin('/p/tok', 'Gaming PC');
        expect(joinedHere('tok')).toEqual({ token: 'tok', host: 'Gaming PC' });
        expect(joinedHere('other')).toBeNull();
        expect(joinedHere('')).toBeNull();
        // Nothing remembered for anything but a guest page.
        sessionStorage.clear();
        rememberJoin('https://elsewhere/p/tok', 'X');
        expect(joinedHere('tok')).toBeNull();
    });

    it('goes back to the app list once, with what it has to say', () => {
        rememberJoin('/p/tok', 'Gaming PC');
        backToApps('multiSession.streamEndedToast');
        expect(assign).toHaveBeenCalledWith('/');
        expect(joinedHere('tok')).toBeNull();
        expect(takeAppsToast()).toBe('multiSession.streamEndedToast');
        expect(takeAppsToast()).toBe('');
    });

    it('says nothing after its own Leave', () => {
        rememberJoin('/p/tok', 'Gaming PC');
        sessionStorage.setItem('mw-joined-seat-toast', 'stale');
        backToApps();
        expect(takeAppsToast()).toBe('');
    });

    it("goes through the introduction server's address on a tunnel", () => {
        expect(guestPageAddress('/p/tok')).toBe('/p/tok');
        tunnel.id = 'abc123';
        expect(guestPageAddress('/p/t%2Bk')).toBe('/abc123#t=t%2Bk');
        rememberJoin('/p/tok', 'Gaming PC');
        backToApps('x');
        expect(assign).toHaveBeenCalledWith('/abc123');
    });
});
