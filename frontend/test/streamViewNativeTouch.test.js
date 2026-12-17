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
