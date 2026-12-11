/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
/* global document */
import { describe, it, expect, afterEach } from 'vitest';
import { StreamView } from '../js/ui/StreamView.js';

/**
 * A finger on the stream's header, or on the tab that brings it down, is the
 * page's: neither a tap nor a slide on them reaches the host, in either touch
 * model. The same finger on the picture still does.
 */

const P = StreamView.prototype;

function view(touchScreen) {
    const sent = [];
    const buttons = [];
    return {
        sent,
        buttons,
        _touchScreen: touchScreen,
        _tvCursor: false,
        _scrollSamples: [],
        _panSamples: [],
        _touchLongPressMs: 500,
        _touchTapThreshold: 15,
        _touchTapTimeThreshold: 300,
        _touchActive: false,
        webrtc: { send: (m) => sent.push(m) },
        _mediaRect: () => ({ left: 0, top: 0, width: 1280, height: 720 }),
        _clientCursorPlacedAt() {},
        _stopScrollMomentum() {},
        _stopPanMomentum() {},
        _startScrollMomentum() {},
        _sendMouseButton: (b, down) => buttons.push([b, down]),
        handleTouchStart: P.handleTouchStart,
        handleTouchEnd: P.handleTouchEnd,
        handleTouchMove: P.handleTouchMove,
        _emitScroll: P._emitScroll,
        _curScrollScale: P._curScrollScale,
        _touchScrollScale: 1,
        _scrollScale: 1,
        _zoom: 1,
        _sendAbsTouch: P._sendAbsTouch,
        _tvTapOffPicture: P._tvTapOffPicture,
        _clearLongPress: P._clearLongPress,
    };
}

/** A touch event on `target`; `stopped` counts its preventDefault calls. */
function touch(type, target, x, y, down) {
    const t = { clientX: x, clientY: y };
    const e = {
        type,
        target,
        touches: down ? [t] : [],
        changedTouches: [t],
        stopped: 0,
        preventDefault() {
            e.stopped++;
        },
    };
    return e;
}

/** A finger from (x, y0) to (x, y1) on `target`, in a few steps. */
function slide(v, target, x, y0, y1) {
    v.handleTouchStart(touch('touchstart', target, x, y0, true));
    for (const y of [y0 + (y1 - y0) / 3, y0 + (2 * (y1 - y0)) / 3, y1]) {
        v.handleTouchMove(touch('touchmove', target, x, y, true));
    }
    return touch('touchend', target, x, y1, false);
}

function page() {
    document.body.innerHTML = `
        <div class="stream-header">
            <span class="name">Host</span>
            <input class="volume" type="range">
        </div>
        <div class="picture"></div>
        <button class="stream-fs-handle"></button>`;
    const q = (s) => /** @type {HTMLElement} */ (document.querySelector(s));
    return {
        header: q('.stream-header'),
        name: q('.name'),
        volume: q('.volume'),
        picture: q('.picture'),
        handle: q('.stream-fs-handle'),
    };
}

afterEach(() => {
    document.body.innerHTML = '';
});

describe('a finger on the header never reaches the host', () => {
    for (const touchScreen of [false, true]) {
        const model = touchScreen ? 'touch screen' : 'trackpad';

        it(`${model}: a tap on its back or its text sends nothing`, () => {
            const el = page();
            for (const target of [el.header, el.name]) {
                const v = view(touchScreen);
                v.handleTouchStart(touch('touchstart', target, 400, 30, true));
                v.handleTouchEnd(touch('touchend', target, 400, 30, false));
                expect(v.sent).toEqual([]);
                expect(v.buttons).toEqual([]);
                expect(v._touchActive).toBe(false);
            }
        });

        it(`${model}: a slide up on it sends nothing, its end either`, () => {
            const el = page();
            const v = view(touchScreen);
            const end = slide(v, el.name, 400, 50, 5);
            v.handleTouchEnd(end);
            expect(v.sent).toEqual([]);
            expect(v.buttons).toEqual([]);
            expect(v._touchActive).toBe(false);
            // The page's own click is left alone at the end.
            expect(end.stopped).toBe(0);
        });

        it(`${model}: a tap or a slide on the tab sends nothing`, () => {
            const el = page();
            const v = view(touchScreen);
            v.handleTouchStart(touch('touchstart', el.handle, 400, 30, true));
            v.handleTouchEnd(touch('touchend', el.handle, 400, 30, false));
            v.handleTouchEnd(slide(v, el.handle, 400, 40, 5));
            expect(v.sent).toEqual([]);
            expect(v.buttons).toEqual([]);
        });

        it(`${model}: the same tap on the picture still reaches the host`, () => {
            const el = page();
            const v = view(touchScreen);
            v.handleTouchStart(touch('touchstart', el.picture, 400, 300, true));
            v.handleTouchEnd(touch('touchend', el.picture, 400, 300, false));
            expect(v.sent.length + v.buttons.length).toBeGreaterThan(0);
        });
    }

    it('keeps the page still under a finger on its back, not on its volume', () => {
        const el = page();
        const v = view(false);
        const onBack = touch('touchmove', el.header, 400, 20, true);
        v.handleTouchMove(onBack);
        expect(onBack.stopped).toBe(1);
        const onVolume = touch('touchmove', el.volume, 400, 20, true);
        v.handleTouchMove(onVolume);
        expect(onVolume.stopped).toBe(0);
    });
});
