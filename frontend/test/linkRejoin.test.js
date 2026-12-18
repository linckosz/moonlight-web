/*
 * MoonlightWeb - TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 - see repository LICENSE.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { MoonlightApp } from '../js/app.js';
import { BackendClient } from '../js/api/BackendClient.js';
import {
    ICE_DISCONNECT_GRACE_MS,
    IceDisconnectGrace,
    REJOIN_BACKOFF_MS,
    REJOIN_HISTORY_MS,
    REJOIN_MAX,
    REJOIN_WINDOW_MS,
    recordRejoin,
    shouldTryRejoin,
    waitToRejoin,
} from '../js/stream/LinkRejoin.js';

/**
 * A stream survives a network cut: the page waits under the veil and takes
 * its stream back once the network answers, instead of ending it.
 */

describe('LinkRejoin: which cuts are waited out', () => {
    it('a stream the host still streams, holds, or cannot be asked about', () => {
        for (const state of ['live', 'dropped', 'unknown'])
            expect(shouldTryRejoin(state, [], 0), state).toBe(true);
        for (const state of ['ended', 'stopped', 'crashed', 'signed_in', '', undefined])
            expect(shouldTryRejoin(state, [], 0), String(state)).toBe(false);
    });

    it('twice in five minutes, a count of its own', () => {
        let history = [];
        for (let i = 0; i < REJOIN_MAX; i++) {
            expect(shouldTryRejoin('live', history, i)).toBe(true);
            history = recordRejoin(history, i);
        }
        expect(shouldTryRejoin('live', history, REJOIN_MAX)).toBe(false);
        expect(shouldTryRejoin('live', history, REJOIN_HISTORY_MS + REJOIN_MAX)).toBe(true);
        expect(recordRejoin(history, REJOIN_HISTORY_MS + 5)).toHaveLength(1);
    });
});

/** A clock the loop's sleep moves forward. */
function fakeClock() {
    let t = 0;
    return {
        now: () => t,
        sleep: vi.fn(async (ms) => {
            t += ms;
        }),
    };
}

describe('LinkRejoin: the wait for the network', () => {
    it('takes the stream back as soon as the host says live or dropped', async () => {
        for (const back of ['live', 'dropped']) {
            const clock = fakeClock();
            const ask = vi
                .fn()
                .mockResolvedValueOnce('unknown')
                .mockRejectedValueOnce(new Error('offline'))
                .mockResolvedValueOnce(back);
            const verdict = await waitToRejoin({ ask, cancelled: () => false, ...clock });
            expect(verdict, back).toBe('rejoin');
            expect(ask).toHaveBeenCalledTimes(3);
            // 1, 2, then 4 s between the questions.
            expect(clock.sleep.mock.calls.map((c) => c[0])).toEqual(REJOIN_BACKOFF_MS);
        }
    });

    it('asks every 4 s at most, and gives up when the window runs out', async () => {
        const clock = fakeClock();
        const ask = vi.fn().mockResolvedValue('unknown');
        const verdict = await waitToRejoin({ ask, cancelled: () => false, ...clock });
        expect(verdict).toBe('timeout');
        expect(clock.now()).toBeLessThanOrEqual(REJOIN_WINDOW_MS);
        const waits = clock.sleep.mock.calls.map((c) => c[0]);
        expect(Math.max(...waits)).toBe(4000);
    });

    it('never takes back a stream the host says is over', async () => {
        for (const over of ['ended', 'stopped', 'crashed', 'signed_in']) {
            const clock = fakeClock();
            const ask = vi.fn().mockResolvedValueOnce('unknown').mockResolvedValueOnce(over);
            expect(await waitToRejoin({ ask, cancelled: () => false, ...clock })).toBe(over);
        }
    });

    it('stops at once when the viewer gives up', async () => {
        const clock = fakeClock();
        let stop = false;
        const ask = vi.fn(async () => {
            stop = true;
            return 'live';
        });
        expect(await waitToRejoin({ ask, cancelled: () => stop, ...clock })).toBe('cancelled');
        expect(await waitToRejoin({ ask, cancelled: () => true, ...clock })).toBe('cancelled');
    });
});

describe('IceDisconnectGrace: a disconnected link that comes back loses nothing', () => {
    beforeEach(() => vi.useFakeTimers());
    afterEach(() => vi.useRealTimers());

    it('back within the grace: nothing lost', () => {
        const lost = vi.fn();
        const grace = new IceDisconnectGrace(lost);
        grace.update('disconnected');
        expect(grace.waiting).toBe(true);
        vi.advanceTimersByTime(ICE_DISCONNECT_GRACE_MS - 1);
        grace.update('checking');
        grace.update('connected');
        vi.advanceTimersByTime(ICE_DISCONNECT_GRACE_MS * 2);
        expect(lost).not.toHaveBeenCalled();
        expect(grace.waiting).toBe(false);
    });

    it('still disconnected after the grace: lost once', () => {
        const lost = vi.fn();
        const grace = new IceDisconnectGrace(lost);
        grace.update('disconnected');
        grace.update('disconnected');
        vi.advanceTimersByTime(ICE_DISCONNECT_GRACE_MS);
        expect(lost).toHaveBeenCalledTimes(1);
        expect(lost).toHaveBeenCalledWith('disconnected');
        grace.update('failed');
        expect(lost).toHaveBeenCalledTimes(1);
    });

    it('failed is lost at once, and a closing connection loses nothing', () => {
        const lost = vi.fn();
        new IceDisconnectGrace(lost).update('failed');
        expect(lost).toHaveBeenCalledWith('failed');
        const quiet = vi.fn();
        const grace = new IceDisconnectGrace(quiet);
        grace.update('disconnected');
        grace.cancel();
        vi.advanceTimersByTime(ICE_DISCONNECT_GRACE_MS * 2);
        expect(quiet).not.toHaveBeenCalled();
    });
});

describe('BackendClient: the stream a guest takes back is named', () => {
    afterEach(() => vi.restoreAllMocks());

    it('rejoin_of after a cut, reconnect_of after a crash, never both', async () => {
        const post = vi.spyOn(BackendClient, 'post').mockResolvedValue({});
        await BackendClient.playerJoin('tok', 720, undefined, 0, undefined, false, undefined, {
            rejoinOf: 's-cut',
        });
        expect(post.mock.calls[0][1]).toMatchObject({ rejoin_of: 's-cut' });
        expect(post.mock.calls[0][1]).not.toHaveProperty('reconnect_of');
        await BackendClient.playerJoin('tok', 720, undefined, 0, undefined, false, 's-crash', {
            rejoinOf: 's-cut',
        });
        expect(post.mock.calls[1][1]).toMatchObject({ reconnect_of: 's-crash' });
        expect(post.mock.calls[1][1]).not.toHaveProperty('rejoin_of');
    });
});

/** The live view as _onLiveLinkLost sees it. */
function liveView(overrides = {}) {
    return {
        streamId: 'stream-1',
        _quitting: false,
        _manualQuitting: false,
        _takenOver: false,
        _linkLostDefault: vi.fn(),
        captureLastFrameAsync: async () => null,
        ...overrides,
    };
}

const KEYS = [
    'streamView',
    '_lastStreamHost',
    '_transportIndex',
    '_crashRelaunches',
    '_rejoins',
    '_rejoinOf',
    '_reconnectOf',
    '_relaunching',
    '_startupAborted',
];

describe('MoonlightApp: the owner waits out a cut and takes the stream back', () => {
    let saved;
    let relaunch;
    beforeEach(() => {
        saved = Object.fromEntries(KEYS.map((k) => [k, MoonlightApp[k]]));
        document.body.innerHTML = '<div id="app"></div>';
        vi.useFakeTimers();
        vi.spyOn(console, 'warn').mockImplementation(() => {});
        vi.spyOn(console, 'info').mockImplementation(() => {});
        relaunch = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        MoonlightApp._lastStreamHost = { uuid: 'host-1' };
        MoonlightApp._transportIndex = 1;
        MoonlightApp._crashRelaunches = [];
        MoonlightApp._rejoins = [];
        MoonlightApp._rejoinOf = null;
        MoonlightApp._reconnectOf = null;
        MoonlightApp._relaunching = false;
        MoonlightApp._startupAborted = false;
    });
    afterEach(() => {
        vi.useRealTimers();
        vi.restoreAllMocks();
        Object.assign(MoonlightApp, saved);
        document.body.innerHTML = '';
    });

    it('under the veil, then the same transport, naming the stream', async () => {
        vi.spyOn(BackendClient, 'streamState')
            .mockResolvedValueOnce('unknown')
            .mockResolvedValueOnce('unknown')
            .mockResolvedValueOnce('dropped');
        const sv = liveView();
        MoonlightApp.streamView = sv;
        const done = MoonlightApp._onLiveLinkLost(sv);
        await vi.advanceTimersByTimeAsync(1);
        expect(document.querySelector('#stream-relaunch-loader.is-reconnecting')).not.toBe(null);
        await vi.advanceTimersByTimeAsync(REJOIN_WINDOW_MS);
        await done;
        expect(relaunch).toHaveBeenCalledWith(1);
        expect(MoonlightApp._rejoinOf).toBe('stream-1');
        expect(MoonlightApp._reconnectOf).toBe(null);
        expect(sv._linkLostDefault).not.toHaveBeenCalled();
    });

    it('a stream the host ended meanwhile ends as it always did', async () => {
        vi.spyOn(BackendClient, 'streamState')
            .mockResolvedValueOnce('unknown')
            .mockResolvedValueOnce('ended');
        const sv = liveView();
        MoonlightApp.streamView = sv;
        const done = MoonlightApp._onLiveLinkLost(sv);
        await vi.advanceTimersByTimeAsync(REJOIN_WINDOW_MS);
        await done;
        expect(relaunch).not.toHaveBeenCalled();
        expect(sv._linkLostDefault).toHaveBeenCalledTimes(1);
        expect(document.querySelector('#stream-relaunch-loader')).toBe(null);
    });

    it('no network for the whole window: the end it always had', async () => {
        vi.spyOn(BackendClient, 'streamState').mockResolvedValue('unknown');
        const sv = liveView();
        MoonlightApp.streamView = sv;
        const done = MoonlightApp._onLiveLinkLost(sv);
        await vi.advanceTimersByTimeAsync(REJOIN_WINDOW_MS + 5000);
        await done;
        expect(relaunch).not.toHaveBeenCalled();
        expect(sv._linkLostDefault).toHaveBeenCalledTimes(1);
    });

    it('a crash heard meanwhile goes the crash way', async () => {
        vi.spyOn(BackendClient, 'streamState')
            .mockResolvedValueOnce('unknown')
            .mockResolvedValueOnce('crashed');
        const sv = liveView();
        MoonlightApp.streamView = sv;
        const done = MoonlightApp._onLiveLinkLost(sv);
        await vi.advanceTimersByTimeAsync(REJOIN_WINDOW_MS);
        await done;
        expect(relaunch).toHaveBeenCalledWith(1);
        expect(MoonlightApp._reconnectOf).toBe('stream-1');
        expect(MoonlightApp._rejoinOf).toBe(null);
    });

    it('Stop on the veil ends the wait, and nothing is taken back', async () => {
        vi.spyOn(BackendClient, 'streamState').mockResolvedValue('unknown');
        const sv = liveView();
        MoonlightApp.streamView = sv;
        const done = MoonlightApp._onLiveLinkLost(sv);
        await vi.advanceTimersByTimeAsync(1);
        MoonlightApp._startupAborted = true;
        await vi.advanceTimersByTimeAsync(REJOIN_WINDOW_MS);
        await done;
        expect(relaunch).not.toHaveBeenCalled();
        expect(sv._linkLostDefault).not.toHaveBeenCalled();
    });

    it('a third cut in five minutes ends as before', async () => {
        vi.spyOn(BackendClient, 'streamState').mockResolvedValue('live');
        MoonlightApp._rejoins = [Date.now(), Date.now()];
        const sv = liveView();
        MoonlightApp.streamView = sv;
        const done = MoonlightApp._onLiveLinkLost(sv);
        await vi.advanceTimersByTimeAsync(REJOIN_WINDOW_MS);
        await done;
        expect(relaunch).not.toHaveBeenCalled();
        expect(sv._linkLostDefault).toHaveBeenCalledTimes(1);
    });
});
