/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { MoonlightApp } from '../js/app.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { StreamView } from '../js/ui/StreamView.js';

/**
 * The guests of a native host share one feed. When a guest whose browser
 * decodes no HEVC joins, the whole feed goes H.264 and the one the others
 * watch ends: each of their pages is told (`feedcodec`) and comes back in
 * H.264 exactly as its own codec fallback would — the app's guest onQuit
 * relaunches on the flag, in the seat it kept. The owner, when it watches the
 * feed, takes the seamless switch instead.
 */
function guest(over = {}) {
    return {
        _playerMode: true,
        videoCodec: 'hevc',
        _codecFallbackRequested: false,
        _codecFallback: null,
        _quitting: false,
        _manualQuitting: false,
        quit: vi.fn(),
        _followFeedCodec: StreamView.prototype._followFeedCodec,
        ...over,
    };
}

const handle = (view, msg) => StreamView.prototype._handleStatsMessage.call(view, msg);

describe('StreamView — the shared feed changing codec', () => {
    it('comes back in H.264, the way a codec fallback does', () => {
        const v = guest();
        handle(v, { type: 'feedcodec', codec: 'h264' });
        expect(v._codecFallbackRequested).toBe(true);
        expect(v._codecFallback).toEqual({ codec: 'h264', hdr: false });
        expect(v.quit).toHaveBeenCalledOnce();
    });

    it('reads Auto as the HEVC it resolved to', () => {
        const v = guest({ videoCodec: 'auto' });
        handle(v, { type: 'feedcodec', codec: 'h264' });
        expect(v.quit).toHaveBeenCalledOnce();
    });

    it('stays put when already in H.264, or already on its way out', () => {
        for (const over of [
            { videoCodec: 'h264' },
            { _codecFallbackRequested: true },
            { _quitting: true },
            // Stop pressed: a fallback flag now would relaunch what was stopped.
            { _manualQuitting: true },
        ]) {
            const v = guest(over);
            handle(v, { type: 'feedcodec', codec: 'h264' });
            expect(v.quit).not.toHaveBeenCalled();
        }
    });

    it('names H.264 only', () => {
        const other = guest();
        handle(other, { type: 'feedcodec', codec: 'av1' });
        expect(other.quit).not.toHaveBeenCalled();
        expect(other._codecFallbackRequested).toBe(false);
    });

    it('switches the owner that watches it with no cut, and leaves any other alone', () => {
        const owner = (over) =>
            guest({ _playerMode: false, _fedLeg: true, onFeedMode: vi.fn(), ...over });
        const on = owner({});
        handle(on, { type: 'feedcodec', codec: 'h264' });
        expect(on.onFeedMode.mock.calls).toEqual([[false, false]]);
        expect(on.quit).not.toHaveBeenCalled();
        expect(on._codecFallbackRequested).toBe(false);
        // On its own encoder, in H.264 already, or on its way out.
        for (const over of [{ _fedLeg: false }, { videoCodec: 'h264' }, { _quitting: true }]) {
            const off = owner(over);
            handle(off, { type: 'feedcodec', codec: 'h264' });
            expect(off.onFeedMode).not.toHaveBeenCalled();
            expect(off.quit).not.toHaveBeenCalled();
        }
    });
});

describe('the seat of a guest that quits', () => {
    afterEach(() => vi.restoreAllMocks());

    const quitting = async (over) => {
        const v = {
            _codecFallbackRequested: false,
            _codecFallback: null,
            _seatKept: false,
            ...over,
        };
        await StreamView.prototype._giveSeatBack.call(v);
        return v;
    };

    it('is kept for the join that follows in H.264', async () => {
        const leave = vi.spyOn(BackendClient, 'playerLeave').mockResolvedValue({});
        const v = await quitting({
            _codecFallbackRequested: true,
            _codecFallback: { codec: 'h264', hdr: false },
        });
        expect(leave.mock.calls).toEqual([[{ comingBack: true }]]);
        expect(v._seatKept).toBe(true);
    });

    it('is given back by any other quit, a leave that fails included', async () => {
        vi.spyOn(console, 'warn').mockImplementation(() => {});
        const leave = vi.spyOn(BackendClient, 'playerLeave').mockRejectedValue(new Error('gone'));
        expect((await quitting({}))._seatKept).toBe(false);
        expect((await quitting({ _codecFallbackRequested: true }))._seatKept).toBe(false);
        expect(leave.mock.calls).toEqual([[{ comingBack: false }], [{ comingBack: false }]]);
    });

    it('is waited for before the page is handed back, and so before any join', async () => {
        const done = [];
        let answer;
        vi.spyOn(BackendClient, 'playerLeave').mockImplementation(
            () => new Promise((resolve) => (answer = resolve)),
        );
        const v = {
            _codecFallbackRequested: true,
            _codecFallback: { codec: 'h264', hdr: false },
            _quitTeardown: async function () {
                await this._giveSeatBack();
                done.push('left');
            },
            _giveSeatBack: StreamView.prototype._giveSeatBack,
            _quitDone: () => done.push('handed back'),
        };
        const quit = StreamView.prototype.quit.call(v);
        await new Promise((r) => setTimeout(r, 0));
        expect(done).toEqual([]);
        answer({});
        await quit;
        expect(done).toEqual(['left', 'handed back']);
    });
});

describe("the app, on that guest's quit", () => {
    let saved;
    beforeEach(() => {
        saved = MoonlightApp.streamView;
        document.body.innerHTML = '<div id="app"></div>';
        vi.spyOn(console, 'warn').mockImplementation(() => {});
        vi.spyOn(console, 'error').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_probeUdpCached').mockResolvedValue(true);
        vi.spyOn(MoonlightApp, '_createStreamView').mockImplementation(() => ({ quit: vi.fn() }));
    });
    afterEach(() => {
        MoonlightApp.streamView = saved;
        vi.restoreAllMocks();
    });

    /** A guest's stream on; its view then quits as @p over says. */
    const quits = async (codec, over, onJoin) => {
        const leave = vi.spyOn(BackendClient, 'playerLeave').mockResolvedValue({});
        vi.spyOn(BackendClient, 'playerJoin').mockResolvedValue({ slot: 8, transport_index: 1 });
        const leg = {
            token: 'tok',
            joined: null,
            ladder: { reset: vi.fn(), adopt: vi.fn(), usable: false },
            info: () => ({ machine_name: 'PC' }),
            onJoin: vi.fn(onJoin),
            refresh: vi.fn(),
            renderEnded: vi.fn(),
        };
        const args = { height: 'auto', screen: null, tv: false };
        await MoonlightApp._runGuestLeg(/** @type {any} */ (leg), args, 1, codec);
        const view = MoonlightApp.streamView;
        Object.assign(view, over);
        view.onQuit();
        await new Promise((r) => setTimeout(r, 0));
        return { leg, leave, args };
    };
    const BACK = {
        _seatKept: true,
        _codecFallbackRequested: true,
        _codecFallback: { codec: 'h264', hdr: false },
    };

    it('joins again on the same transport, its seat kept', async () => {
        const { leg, leave, args } = await quits(undefined, BACK, async () => {});
        expect(leg.onJoin.mock.calls).toEqual([[args, 1, 'h264']]);
        expect(leave).not.toHaveBeenCalled();
        expect(leg.refresh).not.toHaveBeenCalled();
    });

    it('gives the seat back when that join fails, or does not come', async () => {
        const failed = await quits(undefined, BACK, async () => {
            throw new Error('refused');
        });
        expect(failed.leave).toHaveBeenCalledTimes(1);
        expect(failed.leg.refresh).toHaveBeenCalledTimes(1);
        failed.leave.mockClear();
        const none = await quits('h264', BACK, async () => {});
        expect(none.leg.onJoin).not.toHaveBeenCalled();
        expect(none.leave).toHaveBeenCalledTimes(1);
        expect(none.leg.refresh).toHaveBeenCalledTimes(1);
    });

    it('leaves the seat alone on a plain quit, which gave it back itself', async () => {
        const { leg, leave } = await quits(undefined, {}, async () => {});
        expect(leave).not.toHaveBeenCalled();
        expect(leg.refresh).toHaveBeenCalledTimes(1);
    });
});
