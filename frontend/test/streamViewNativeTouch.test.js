/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Native touch on the picture (issue #70): which fingers go to the host, which
 * stay the gestures', when they are cancelled, and the heartbeat they hold open.
 */
import { describe, it, expect, beforeEach, afterEach } from 'vitest';
import { StreamViewNativeTouch } from '../js/ui/StreamViewNativeTouch.js';
import { StreamView } from '../js/ui/StreamView.js';

function touchEvent(type, changed, touches = changed) {
    const e = new Event(type, { bubbles: true, cancelable: true });
    return Object.assign(e, { changedTouches: changed, touches });
}

/** A finger at (x, y) on a 200×100 picture at the top left of the page. */
const finger = (identifier, target, x = 100, y = 50, extra = {}) => ({
    identifier,
    target,
    clientX: x,
    clientY: y,
    force: 0,
    ...extra,
});

describe('native touch on the picture', () => {
    let view;
    let sent;
    let layer;
    let button;

    beforeEach(() => {
        layer = document.createElement('div');
        button = document.createElement('button');
        document.body.append(layer, button);
        sent = [];
        view = Object.create(StreamViewNativeTouch.prototype);
        Object.assign(view, {
            inputEl: layer,
            _nativeTouch: true,
            _touchSupported: false,
            _mouseAllowed: true,
            _quitting: false,
            _touchScreenPointer: null,
            _mediaRect: () => ({ left: 0, top: 0, width: 200, height: 100 }),
            _sendToHost: (m) => sent.push(m),
        });
        view._bindNativeTouch();
    });

    afterEach(() => {
        layer.remove();
        button.remove();
    });

    it('leaves every finger to the gestures until the host says it takes touch', () => {
        const e = touchEvent('touchstart', [finger(1, layer)]);
        expect(view._touchesBesideNative(e)).toBe(e);
        expect(sent).toEqual([]);
    });

    it('plays a saved Native touch as Touch Screen Mode on a host that takes no touch', () => {
        view._setTouchSupported(false);
        expect(view._nativeTouchOn()).toBe(false);
        const e = touchEvent('touchstart', [finger(1, layer)]);
        expect(view._touchesBesideNative(e)).toBe(e);
        expect(sent).toEqual([]);
    });

    it('leaves them to the gestures when the viewer did not choose it', () => {
        view._nativeTouch = false;
        view._setTouchSupported(true);
        const e = touchEvent('touchstart', [finger(1, layer)]);
        expect(view._touchesBesideNative(e)).toBe(e);
        expect(sent).toEqual([]);
    });

    it('sends a finger on the picture from down to up, and hides it from the gestures', () => {
        view._setTouchSupported(true);
        const start = touchEvent('touchstart', [finger(7, layer, 50, 25)]);
        expect(view._touchesBesideNative(start)).toBeNull();
        expect(start.defaultPrevented).toBe(true);
        expect(sent[0]).toEqual({
            type: 'touch',
            event: 'down',
            points: [{ id: 0, x: 0.25, y: 0.25 }],
        });
        const move = touchEvent('touchmove', [finger(7, layer, 100, 50)]);
        expect(view._touchesBesideNative(move)).toBeNull();
        expect(sent[1]).toMatchObject({ event: 'move', points: [{ id: 0, x: 0.5, y: 0.5 }] });
        const end = touchEvent('touchend', [finger(7, layer, 100, 50)], []);
        expect(view._touchesBesideNative(end)).toBeNull();
        expect(sent[2]).toMatchObject({ event: 'up', points: [{ id: 0 }] });
        expect(view._nativeTouches.anyDown).toBe(false);
    });

    it('passes the touch pressure the browser measured', () => {
        view._setTouchSupported(true);
        view._touchesBesideNative(
            touchEvent('touchstart', [finger(1, layer, 100, 50, { force: 0.5 })]),
        );
        expect(sent[0].points[0].p).toBe(0.5);
    });

    it('leaves a finger on a button to the page', () => {
        view._setTouchSupported(true);
        const e = touchEvent('touchstart', [finger(1, button)]);
        expect(view._touchesBesideNative(e)).toBe(e);
        expect(sent).toEqual([]);
    });

    it('gives the gestures what is beside the host’s fingers', () => {
        view._setTouchSupported(true);
        const host = finger(1, layer);
        view._touchesBesideNative(touchEvent('touchstart', [host]));
        const onButton = finger(2, button);
        const seen = view._touchesBesideNative(
            touchEvent('touchstart', [onButton], [host, onButton]),
        );
        expect(seen).not.toBeNull();
        expect(Array.from(seen.changedTouches)).toEqual([onButton]);
        expect(Array.from(seen.touches)).toEqual([onButton]);
        expect(seen.type).toBe('touchstart');
    });

    it('sends three and four fingers as they are: the host’s gestures, not the page’s', () => {
        view._setTouchSupported(true);
        const four = [1, 2, 3, 4].map((id) => finger(id, layer, 20 * id, 50));
        expect(view._touchesBesideNative(touchEvent('touchstart', four))).toBeNull();
        expect(sent[0].points.map((p) => p.id)).toEqual([0, 1, 2, 3]);
        expect(view._touchesBesideNative(touchEvent('touchend', four, []))).toBeNull();
        expect(sent[1]).toMatchObject({ event: 'up' });
    });

    it('ignores a finger put down over the bars, without handing it to the gestures', () => {
        view._setTouchSupported(true);
        const bar = finger(1, layer, 100, 140);
        expect(view._touchesBesideNative(touchEvent('touchstart', [bar]))).toBeNull();
        expect(view._touchesBesideNative(touchEvent('touchmove', [bar]))).toBeNull();
        expect(view._touchesBesideNative(touchEvent('touchend', [bar], []))).toBeNull();
        expect(sent).toEqual([]);
    });

    it('cancels what the browser cancels', () => {
        view._setTouchSupported(true);
        view._touchesBesideNative(touchEvent('touchstart', [finger(1, layer), finger(2, layer)]));
        view._touchesBesideNative(
            touchEvent('touchcancel', [finger(2, layer)], [finger(1, layer)]),
        );
        expect(sent[1]).toEqual({ type: 'touch', event: 'cancel', points: [{ id: 1 }] });
    });

    it('cancels everything when the host stops taking touch, and the fingers stay out', () => {
        view._setTouchSupported(true);
        const f = finger(1, layer);
        view._touchesBesideNative(touchEvent('touchstart', [f]));
        view._setTouchSupported(false);
        expect(sent[1]).toEqual({ type: 'touch', event: 'cancel', points: [{ id: 0 }] });
        // Still on the glass: neither sent nor turned into a gesture halfway.
        expect(view._touchesBesideNative(touchEvent('touchmove', [f]))).toBeNull();
        expect(view._touchesBesideNative(touchEvent('touchend', [f], []))).toBeNull();
        expect(sent.length).toBe(2);
        // Lifted: the next finger is the gestures', the host taking no touch.
        const next = touchEvent('touchstart', [finger(1, layer)]);
        expect(view._touchesBesideNative(next)).toBe(next);
    });

    it('cancels everything on the page’s own cancel (hidden tab, window left, stop)', () => {
        view._setTouchSupported(true);
        view._touchesBesideNative(touchEvent('touchstart', [finger(1, layer)]));
        view._nativeTouchCancel();
        expect(sent[1]).toMatchObject({ event: 'cancel', points: [{ id: 0 }] });
        view._unbindNativeTouch();
        expect(sent.length).toBe(2);
    });

    it('takes no new finger from a viewer without the mouse, nor while quitting', () => {
        view._setTouchSupported(true);
        view._mouseAllowed = false;
        const a = touchEvent('touchstart', [finger(1, layer)]);
        expect(view._touchesBesideNative(a)).toBe(a);
        view._mouseAllowed = true;
        view._quitting = true;
        const b = touchEvent('touchstart', [finger(2, layer)]);
        expect(view._touchesBesideNative(b)).toBe(b);
        expect(sent).toEqual([]);
    });

    it('leaves a finger already down to the gestures when native touch comes on', () => {
        const early = finger(1, layer);
        const start = touchEvent('touchstart', [early]);
        expect(view._touchesBesideNative(start)).toBe(start);
        view._setTouchSupported(true);
        const move = touchEvent('touchmove', [early]);
        expect(view._touchesBesideNative(move)).toBe(move);
        expect(sent).toEqual([]);
    });
});

describe('the held-input heartbeat with a native finger down', () => {
    it('beats while a finger is down, closes once after', () => {
        const beats = [];
        const v = {
            _heldPhysKeys: new Map(),
            _heldMouseButtons: new Set(),
            _gamepadManager: null,
            _gamingMode: false,
            _lastBeatHadState: false,
            _penStroke: null,
            _nativeTouches: { anyDown: true },
            _sendInputState: StreamView.prototype._sendInputState,
            _sendToHost: (m) => beats.push(m),
        };
        v._sendInputState();
        v._sendInputState();
        expect(beats.length).toBe(2);
        v._nativeTouches.anyDown = false;
        v._sendInputState();
        v._sendInputState();
        expect(beats.length).toBe(3);
        expect(beats[2]).toMatchObject({ type: 'inputstate', keys: [], buttons: 0 });
    });
});

describe('the Zoom button of native touch', () => {
    let view;
    let sent;
    let root;
    let layer;
    let transforms;

    beforeEach(() => {
        root = document.createElement('div');
        root.innerHTML =
            '<div class="stream-header"><button id="btn-stream-keyboard"></button>' +
            '<button id="btn-stream-quit"></button></div><div class="layer"></div>';
        document.body.append(root);
        layer = root.querySelector('.layer');
        sent = [];
        transforms = 0;
        const area = document.createElement('div');
        area.getBoundingClientRect = () => ({ left: 0, top: 0, width: 200, height: 100 });
        view = Object.create(StreamViewNativeTouch.prototype);
        Object.assign(view, {
            _rootEl: root,
            inputEl: layer,
            canvasArea: area,
            _nativeTouch: true,
            _touchSupported: false,
            _mouseAllowed: true,
            _quitting: false,
            _touchScreenPointer: null,
            _zoom: 1,
            _panX: 0,
            _panY: 0,
            _lastOutputZoomScale: 1,
            _outputZoomScale: () => 1,
            _applyOutputSize: () => {},
            _applyZoomTransform: () => transforms++,
            _mediaRect: () => ({ left: 0, top: 0, width: 200, height: 100 }),
            _sendToHost: (m) => sent.push(m),
        });
        view._bindNativeTouch();
    });

    afterEach(() => root.remove());

    const btn = () => root.querySelector('#btn-stream-zoom');

    it('sits beside the keyboard, shown only while the fingers go to the host', () => {
        expect(btn()).not.toBeNull();
        expect(btn().previousElementSibling.id).toBe('btn-stream-keyboard');
        expect(btn().hidden).toBe(true);
        view._setTouchSupported(true);
        expect(btn().hidden).toBe(false);
        expect(btn().getAttribute('aria-pressed')).toBe('false');
    });

    it('is not there when Native touch was not chosen', () => {
        root.querySelector('#btn-stream-zoom').remove();
        view._nativeZoomBtn = null;
        view._nativeTouch = false;
        view._mountNativeZoomButton();
        expect(btn()).toBeNull();
    });

    it('turns on and off with a press', () => {
        view._setTouchSupported(true);
        btn().click();
        expect(view._nativeZoom).toBe(true);
        expect(btn().classList.contains('active')).toBe(true);
        expect(btn().getAttribute('aria-pressed')).toBe('true');
        btn().click();
        expect(view._nativeZoom).toBe(false);
        expect(btn().classList.contains('active')).toBe(false);
    });

    it('goes off and away when the host stops taking touch or the mouse is taken', () => {
        view._setTouchSupported(true);
        btn().click();
        view._mouseAllowed = false;
        view._syncNativeZoomButton();
        expect(btn().hidden).toBe(true);
        expect(view._nativeZoom).toBe(false);
        view._mouseAllowed = true;
        view._syncNativeZoomButton();
        btn().click();
        view._setTouchSupported(false);
        expect(btn().hidden).toBe(true);
        expect(view._nativeZoom).toBe(false);
    });

    it('on: a pinch zooms the picture here, and nothing reaches the host or the gestures', () => {
        view._setTouchSupported(true);
        btn().click();
        const a = finger(1, layer, 80, 50);
        const b = finger(2, layer, 120, 50);
        const start = touchEvent('touchstart', [a, b]);
        expect(view._touchesBesideNative(start)).toBeNull();
        expect(start.defaultPrevented).toBe(true);
        // The fingers spread from 40 px to 80 px around the middle: twice as big.
        const a2 = finger(1, layer, 60, 50);
        const b2 = finger(2, layer, 140, 50);
        expect(view._touchesBesideNative(touchEvent('touchmove', [a2, b2]))).toBeNull();
        expect(view._zoom).toBeCloseTo(2);
        expect(view._panX).toBeCloseTo(0);
        expect(transforms).toBe(1);
        expect(view._touchesBesideNative(touchEvent('touchend', [a2, b2], []))).toBeNull();
        expect(sent).toEqual([]);
    });

    it('on: one, two or three fingers move the picture', () => {
        view._setTouchSupported(true);
        btn().click();
        view._zoom = 2;
        const one = finger(1, layer, 50, 50);
        view._touchesBesideNative(touchEvent('touchstart', [one]));
        view._touchesBesideNative(touchEvent('touchmove', [finger(1, layer, 90, 50)]));
        expect(view._panX).toBe(40);
        view._touchesBesideNative(touchEvent('touchend', [finger(1, layer, 90, 50)], []));
        view._panX = 0;
        const three = [1, 2, 3].map((id) => finger(id, layer, 40 * id, 50));
        view._touchesBesideNative(touchEvent('touchstart', three.slice(1), three));
        const moved = three.map((f) => ({ ...f, clientX: f.clientX - 30, clientY: 40 }));
        view._touchesBesideNative(touchEvent('touchmove', moved));
        expect(view._panX).toBe(-30);
        expect(view._panY).toBe(-10);
        expect(view._zoom).toBe(2);
        expect(sent).toEqual([]);
    });

    it('on: a pinch back under 1× sets the picture straight', () => {
        view._setTouchSupported(true);
        btn().click();
        Object.assign(view, { _zoom: 1.5, _panX: 20, _panY: 10 });
        const a = finger(1, layer, 60, 50);
        const b = finger(2, layer, 140, 50);
        view._touchesBesideNative(touchEvent('touchstart', [a, b]));
        view._touchesBesideNative(
            touchEvent('touchmove', [finger(1, layer, 90, 50), finger(2, layer, 110, 50)]),
        );
        expect(view._zoom).toBe(1);
        expect(view._panX).toBe(0);
        expect(view._panY).toBe(0);
    });

    it('off again: the fingers are the host’s touches on the picture as it is shown', () => {
        view._setTouchSupported(true);
        btn().click();
        btn().click();
        // Zoomed 2× around the middle: the picture overflows the 200×100 area.
        view._mediaRect = () => ({ left: -100, top: -50, width: 400, height: 200 });
        view._touchesBesideNative(touchEvent('touchstart', [finger(1, layer, 0, 0)]));
        expect(sent[0]).toEqual({
            type: 'touch',
            event: 'down',
            points: [{ id: 0, x: 0.25, y: 0.25 }],
        });
    });

    it('keeps a finger the host has until it lifts, when the button comes on', () => {
        view._setTouchSupported(true);
        const f = finger(1, layer, 100, 50);
        view._touchesBesideNative(touchEvent('touchstart', [f]));
        btn().click();
        view._touchesBesideNative(touchEvent('touchmove', [finger(1, layer, 50, 25)]));
        expect(sent[1]).toMatchObject({ event: 'move', points: [{ id: 0, x: 0.25, y: 0.25 }] });
        expect(view._zoom).toBe(1);
    });
});

describe('the picture measured with its zoom, for the host’s touches', () => {
    it('maps a point of the screen to where it lies on the zoomed picture', () => {
        // A 1920×1080 picture shown 2× in a 400×225 area, moved 50 px right:
        // the browser measures the scaled box.
        const el = {
            getBoundingClientRect: () => ({ left: -150, top: -112.5, width: 800, height: 450 }),
        };
        const rect = StreamView.prototype._computeMediaRect(el, 1920, 1080);
        const x = (200 - rect.left) / rect.width;
        const y = (112.5 - rect.top) / rect.height;
        // The middle of the area shows the picture 50 px (zoomed) left of its own middle.
        expect(x).toBeCloseTo(350 / 800);
        expect(y).toBeCloseTo(0.5);
    });
});
