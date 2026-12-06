/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * A browser that refuses to start the stream's <video> until a tap
 * (NotAllowedError, its autoplay rule) on a MediaTrack rung: the next tap,
 * click or key replays it, the startup screen says so, and the no-video
 * watchdog waits with it — for PLAY_WAIT_CAP_MS at most, then the stream goes
 * on as one with no video. The replay's listeners only replay (the gesture
 * goes on to what it was meant for), and none is left once the picture plays,
 * the transport closes (quit, Stop, teardown, relaunch) or the cap is reached.
 * Any other play() failure is left as it was.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { armVideoPlayRetry, armAudioPlayRetry } from '../js/util/audioAutoplay.js';
import { WebRtcMedia } from '../js/api/WebRtcMedia.js';
import { StreamView, PLAY_WAIT_CAP_MS } from '../js/ui/StreamView.js';
import { t } from '../js/i18n/i18n.js';

const LOCALES = join(dirname(fileURLToPath(import.meta.url)), '..', 'locales');
const GESTURES = [
    'pointerdown',
    'mousedown',
    'keydown',
    'touchstart',
    'click',
    'pointerup',
    'touchend',
];

/** The gesture listeners on window that are still there. */
function watchWindow() {
    const live = [];
    const add = window.addEventListener;
    const remove = window.removeEventListener;
    vi.spyOn(window, 'addEventListener').mockImplementation(function (type, fn, opt) {
        if (GESTURES.includes(type)) live.push([type, fn]);
        return add.call(this, type, fn, opt);
    });
    vi.spyOn(window, 'removeEventListener').mockImplementation(function (type, fn, opt) {
        const i = live.findIndex(([ty, f]) => ty === type && f === fn);
        if (i >= 0) live.splice(i, 1);
        return remove.call(this, type, fn, opt);
    });
    return live;
}

function refusal(name) {
    const e = new Error('The play method is not allowed');
    e.name = name;
    return e;
}

class FakeVideo extends EventTarget {
    constructor() {
        super();
        this.paused = true;
        this.srcObject = null;
        this.play = vi.fn(() => Promise.reject(refusal('NotAllowedError')));
    }
    plays() {
        this.play.mockImplementation(() => {
            this.paused = false;
            return Promise.resolve();
        });
    }
}

const flush = () => new Promise((r) => setTimeout(r, 0));

beforeEach(() => {
    for (const m of ['warn', 'log', 'error']) vi.spyOn(console, m).mockImplementation(() => {});
});
afterEach(() => {
    vi.useRealTimers();
    vi.unstubAllGlobals();
    vi.restoreAllMocks();
});

describe('the <video> replay on a gesture', () => {
    it('listens to the end of a tap too, once per element', () => {
        const live = watchWindow();
        const v = new FakeVideo();
        const drop = armVideoPlayRetry(v);
        expect(live.map(([ty]) => ty).sort()).toEqual([...GESTURES].sort());
        expect(armVideoPlayRetry(v)).toBe(drop);
        expect(live.length).toBe(GESTURES.length);
        drop();
        expect(live.length).toBe(0);
    });

    it('replays on the lift of a finger, and is gone once it plays', async () => {
        const live = watchWindow();
        const v = new FakeVideo();
        armVideoPlayRetry(v);
        v.plays();
        window.dispatchEvent(new Event('pointerup'));
        expect(v.play).toHaveBeenCalledOnce();
        await flush();
        expect(live.length).toBe(0);
    });

    it('is gone when the element plays by itself', () => {
        const live = watchWindow();
        const v = new FakeVideo();
        armVideoPlayRetry(v);
        v.dispatchEvent(new Event('playing'));
        expect(live.length).toBe(0);
    });

    it('lets the gesture through to what it was meant for', () => {
        const v = new FakeVideo();
        const drop = armVideoPlayRetry(v);
        const target = document.createElement('div');
        document.body.appendChild(target);
        const reached = vi.fn();
        target.addEventListener('pointerdown', reached);
        const ev = new Event('pointerdown', { bubbles: true, cancelable: true });
        target.dispatchEvent(ev);
        expect(v.play).toHaveBeenCalledOnce();
        expect(reached).toHaveBeenCalledOnce();
        expect(ev.defaultPrevented).toBe(false);
        drop();
        target.remove();
    });

    it("leaves the audio net's gestures as they were", () => {
        const live = watchWindow();
        const drop = armAudioPlayRetry(new FakeVideo());
        expect(live.map(([ty]) => ty).sort()).toEqual(
            ['pointerdown', 'mousedown', 'keydown', 'touchstart', 'click'].sort(),
        );
        drop();
        expect(live.length).toBe(0);
    });
});

class FakePc {
    constructor() {
        this.iceConnectionState = 'new';
    }
    createDataChannel(label) {
        return { label, readyState: 'connecting', close() {} };
    }
    close() {}
}

describe('WebRtcMedia when the <video> is refused', () => {
    function transport(video) {
        vi.stubGlobal('RTCPeerConnection', FakePc);
        vi.stubGlobal(
            'MediaStream',
            class {
                constructor(tracks) {
                    this.tracks = tracks;
                }
            },
        );
        const w = new WebRtcMedia('wss://host.invalid/ws');
        w._createPeerConnection();
        w.setVideoElement(video);
        w.onVideoBlocked = vi.fn();
        return w;
    }
    const videoTrack = () => ({ track: { kind: 'video', id: 'v1' }, receiver: {} });

    it('arms the replay and tells the view, once per refusal', async () => {
        const live = watchWindow();
        const v = new FakeVideo();
        const w = transport(v);
        w.pc.ontrack(videoTrack());
        await flush();
        expect(w.onVideoBlocked).toHaveBeenCalledOnce();
        expect(live.length).toBe(GESTURES.length);

        w.pc.ontrack(videoTrack());
        await flush();
        expect(w.onVideoBlocked).toHaveBeenCalledTimes(2);
        expect(live.length).toBe(GESTURES.length);
        w.close();
    });

    it('leaves no listener once closed (quit, Stop, teardown, a relaunch)', async () => {
        const live = watchWindow();
        const w = transport(new FakeVideo());
        w.pc.ontrack(videoTrack());
        await flush();
        expect(live.length).toBe(GESTURES.length);
        w.close();
        expect(live.length).toBe(0);
    });

    it('leaves any other failure as it was', async () => {
        const live = watchWindow();
        const v = new FakeVideo();
        v.play.mockImplementation(() => Promise.reject(refusal('AbortError')));
        const w = transport(v);
        w.pc.ontrack(videoTrack());
        await flush();
        expect(w.onVideoBlocked).not.toHaveBeenCalled();
        expect(live.length).toBe(0);
        w.close();
    });
});

describe('StreamView waiting for the tap', () => {
    function view() {
        const w = new WebRtcMedia('wss://host.invalid/ws');
        w.connect = () => {};
        w.setVideoElement(new FakeVideo());
        const v = Object.create(StreamView.prototype);
        Object.assign(v, {
            webrtc: w,
            _transport: 'webrtc-media',
            _transportMode: 'webrtc-media-tcp',
            _nativeAudio: true,
            _everConnected: false,
            _quitting: false,
            _manualQuitting: false,
            _firstFrameRendered: false,
            _connectionFailureReported: false,
            _startupOverlay: document.createElement('div'),
            stats: { decoded: 0 },
            onConnectionFailed: vi.fn(),
        });
        StreamView.prototype.setupWebRtc.call(v);
        return { v, w };
    }
    const hint = (v) => v._startupOverlay.querySelector('.startup-hint');

    beforeEach(() => vi.useFakeTimers());

    it('says it, holds the watchdog, then goes on as with no video at the cap', () => {
        const live = watchWindow();
        const { v, w } = view();
        const failed = v.onConnectionFailed;
        w._videoPlayRefused();
        expect(hint(v).hidden).toBe(false);
        expect(hint(v).textContent).toBe(t('stream.tapToShowPicture'));
        expect(live.length).toBe(GESTURES.length);

        v._armNoVideoWatchdog(); // the channels open meanwhile
        vi.advanceTimersByTime(PLAY_WAIT_CAP_MS - 1);
        expect(failed).not.toHaveBeenCalled();

        vi.advanceTimersByTime(1);
        // The chain is told through a zero timeout, which the fake clock
        // runs 1 ms on when it is set during a tick.
        vi.advanceTimersByTime(1);
        expect(failed).toHaveBeenCalledWith('no_video');
        expect(live.length).toBe(0);
        expect(hint(v).hidden).toBe(true);
    });

    it('waits 60 seconds', () => {
        expect(PLAY_WAIT_CAP_MS).toBe(60000);
    });

    it('ends the wait when the picture comes', () => {
        const { v, w } = view();
        const failed = v.onConnectionFailed;
        w._videoPlayRefused();
        v._firstFrameRendered = true;
        v._endPlayWait();
        expect(hint(v).hidden).toBe(true);
        vi.advanceTimersByTime(PLAY_WAIT_CAP_MS * 2);
        expect(failed).not.toHaveBeenCalled();
        w.close();
    });

    it('ends the wait and its listeners on Stop and teardown', () => {
        const live = watchWindow();
        const { v, w } = view();
        const failed = v.onConnectionFailed;
        w._videoPlayRefused();
        v._manualQuitting = true;
        v._endPlayWait();
        w.close();
        expect(live.length).toBe(0);
        vi.advanceTimersByTime(PLAY_WAIT_CAP_MS * 2);
        expect(failed).not.toHaveBeenCalled();
    });

    it('keeps the usual watchdog when nothing was refused', () => {
        const { v } = view();
        const failed = v.onConnectionFailed;
        v._armNoVideoWatchdog();
        vi.advanceTimersByTime(15000);
        vi.advanceTimersByTime(1);
        expect(failed).toHaveBeenCalledWith('no_video');
        expect(hint(v)).toBe(null);
    });
});

describe('the line that asks for the tap', () => {
    const read = (loc) =>
        JSON.parse(readFileSync(join(LOCALES, `${loc}.json`), 'utf8')).stream.tapToShowPicture;

    it('says what was chosen, in English and in French', () => {
        expect(read('en')).toBe('Tap or click to show the picture.');
        expect(read('fr')).toBe("Touchez ou cliquez pour afficher l'image.");
    });

    it('is there in Turkish and Chinese too', () => {
        expect(read('tr')).toBe('Görüntüyü göstermek için dokunun veya tıklayın.');
        expect(read('zh')).toBe('轻触或点击以显示画面。');
    });
});
