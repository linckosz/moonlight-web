import { StreamViewKeyboard } from '../ui/StreamViewKeyboard.js';
import { StreamViewTouch } from '../ui/StreamViewTouch.js';
import { StreamViewTouchPad } from '../ui/StreamViewTouchPad.js';
import { StreamViewPen } from '../ui/StreamViewPen.js';
import { StreamViewNativeTouch } from '../ui/StreamViewNativeTouch.js';
import { StreamViewFullscreen } from '../ui/StreamViewFullscreen.js';
import { PenStroke } from '../stream/PenInput.js';

/**
 * `StreamView` is assembled at runtime: the bottom of StreamView.js copies the
 * keyboard, touch and fullscreen prototypes onto `StreamView.prototype`. The
 * mixin methods declare `@this {StreamView}`, so this merge is what closes the
 * loop in both directions — it tells the checker the instance really does carry
 * that surface.
 *
 * State owned by a mixin is declared here too: it is only ever assigned from a
 * mixin method, whose `this` is a StreamView, so there is no assignment for the
 * checker to infer the property from.
 */
declare module '../ui/StreamView.js' {
    interface StreamView
        extends
            StreamViewKeyboard,
            StreamViewTouch,
            StreamViewTouchPad,
            StreamViewPen,
            StreamViewNativeTouch,
            StreamViewFullscreen {
        /**
         * Latched toolbar modifiers on the mobile soft keyboard. The index
         * signature is load-bearing: `_setMod`/`_resetMods` address entries
         * through `Object.keys()`.
         */
        _heldMods: {
            ctrl?: boolean;
            shift?: boolean;
            alt?: boolean;
            meta?: boolean;
            [name: string]: boolean;
        };

        /** Fired once when the first decoded frame reaches the canvas. */
        onFirstFrame: (() => void) | null;
        /** Fired when the user initiates a quit, before teardown starts. */
        onQuitStart: (() => void) | null;
        /** Fired on every individual congestion hint (IDR/PLI/drops). */
        onCongestionSignal: (() => void) | null;
        /** The on-screen controller: its parts, and what the viewer last decided. */
        _touchPadBtn: HTMLElement | null;
        _touchPadHandle: HTMLElement | null;
        _touchPadState: any;
        _touchPadView: any;
        _touchPadShown: boolean;
        _touchPadYields: boolean;
        _touchPadStarted: boolean;
        _touchPadStartQueued: boolean;
        _touchPadCarry: { plugged: boolean; shown: boolean; yields: boolean } | null;
        _touchPadKbdTimer: ReturnType<typeof setTimeout> | null;
        /** Keyboard and mouse profile: plugged in, with no pad declared to the host. */
        _touchPadKbmPlugged: boolean;
        /** Keyboard and mouse profile: what each button sends (touchPadKeyMap). */
        _touchPadKeyMap: Record<string, string> | null;
        /** Keyboard and mouse profile: the keys the left stick holds. */
        _touchPadWasdHeld: Set<string> | null;
        /** Keyboard and mouse profile: holds on each key and mouse button. */
        _touchPadKeyHolds: Map<string, number> | null;
        _touchPadMouseHolds: Map<number, number> | null;
        /** Keyboard and mouse profile: the camera stick's tilt while it moves the mouse. */
        _touchPadTrackTilt: {
            ax: number;
            ay: number;
            at: number;
            carryX: number;
            carryY: number;
        } | null;
        _touchPadTrackFrame: number;
        _stopTouchWatch: (() => void) | null;
        /** Suppress the one-shot gesture-hint slide on the next activation. */
        _suppressShortcutsSlide: boolean;
        /** The pen (StreamViewPen.js): the relay's word, the stroke, its touches. */
        _penSupported: boolean;
        _penStroke: PenStroke | null;
        _penTouchIds: Set<number> | null;
        _penPoint: { x: number; y: number; t: number } | null;
        _penRawMs: number;
        _lastPointerType: string;
        _onPenPointer: ((e: PointerEvent) => void) | null;
        _onPenRaw: ((e: PointerEvent) => void) | null;
    }
}
