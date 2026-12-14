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

/** @typedef {import('./StreamView.js').StreamView} StreamViewInstance */

import { NativeTouches } from '../stream/TouchInput.js';

/**
 * Native touch on the picture, for StreamView (issue #70): what
 * stream/TouchInput.js sends, from the touch events of the overlay.
 *
 * Only when the viewer chose it (Settings → Touch input → Native touch), once
 * the relay says the host takes touch (`inputcaps.touch`), and only while this
 * viewer has the mouse. In desktop and gaming mode alike: it was chosen for
 * the apps and games that take touch. Otherwise nothing changes: the fingers
 * go on being Touch Screen Mode's mouse, which the setting turns on as well.
 *
 * When it is on, the fingers that start on the picture's input layer are the
 * host's, taken out of what the gesture handlers see (_touchesBesideNative,
 * after the pen's own filter): no local zoom, scroll or long press, and the
 * taps of three and four fingers go to the host too — the keyboard and the
 * on-screen controller keep their buttons. A finger on a button, on the stats
 * card or on the header is the page's, as before; the on-screen controller's
 * fingers never reach the overlay at all (TouchPadView stops them).
 */
export class StreamViewNativeTouch {
    /**
     * Ready the fingers' bookkeeping. Nothing is listened to here: the overlay's
     * touch handlers ask _touchesBesideNative().
     * @this {StreamViewInstance}
     */
    _bindNativeTouch() {
        this._nativeTouches = new NativeTouches((msg) => this._sendToHost(msg));
    }

    /**
     * Cancel what is down on the host before the view goes.
     * @this {StreamViewInstance}
     */
    _unbindNativeTouch() {
        this._nativeTouchCancel();
    }

    /**
     * Whether a finger put down now goes to the host as a touch.
     * @this {StreamViewInstance}
     */
    _nativeTouchOn() {
        return (
            this._nativeTouch === true &&
            this._touchSupported === true &&
            this._mouseAllowed !== false &&
            !this._quitting
        );
    }

    /**
     * The relay's word on touch (inputcaps). Taken back — the host no longer
     * takes it, or this viewer lost the mouse —, what is down is cancelled.
     * @this {StreamViewInstance}
     * @param {boolean} supported
     */
    _setTouchSupported(supported) {
        // Unset reads as "no": a host without it says nothing new.
        if ((this._touchSupported === true) === supported) return;
        this._touchSupported = supported;
        if (this._nativeTouch === true) {
            console.log(
                supported
                    ? '[StreamView] Native touch: fingers go to the host as touch'
                    : '[StreamView] Native touch: not taken by this host, Touch Screen Mode instead',
            );
        }
        if (!supported) this._nativeTouchCancel();
    }

    /**
     * Cancel every contact down on the host: a hidden tab, a window left, the
     * view stopping. The fingers still on the glass stay ignored until they lift.
     * @this {StreamViewInstance}
     */
    _nativeTouchCancel() {
        if (this._nativeTouches) this._nativeTouches.cancelAll();
    }

    /**
     * `e` as the gesture handlers should see it: without the host's fingers,
     * which are sent from here. Null when the event is theirs alone; the
     * browser's own handling of it is then prevented here, as the gesture
     * handlers would have.
     * @this {StreamViewInstance}
     * @param {TouchEvent} e
     * @returns {TouchEvent | null}
     */
    _touchesBesideNative(e) {
        const fingers = this._nativeTouches;
        if (!fingers) return e;
        const changed = Array.from(e.changedTouches);
        if (e.type === 'touchstart' && this._nativeTouchOn()) {
            const mine = changed.filter((t) => this._touchOnInputLayer(t));
            if (mine.length) {
                // Touch Screen Mode's rule (#61): a pointer a mouse brought
                // back goes with the next touch.
                if (this._touchScreenPointer && this._touchScreenPointer.touched()) {
                    this._placeClientCursor();
                }
                fingers.down(mine.map((t) => this._nativeTouchSample(t)));
            }
        }
        const own = changed.filter((t) => fingers.owns(t.identifier));
        const others = changed.filter((t) => !fingers.owns(t.identifier));
        const touches = Array.from(e.touches).filter((t) => !fingers.owns(t.identifier));
        if (own.length) {
            const samples = own.map((t) => this._nativeTouchSample(t));
            if (e.type === 'touchmove') fingers.move(samples);
            else if (e.type === 'touchend') fingers.up(samples);
            else if (e.type === 'touchcancel') fingers.cancel(samples);
        }
        if (others.length === 0) {
            e.preventDefault();
            return null;
        }
        if (own.length === 0 && touches.length === e.touches.length) return e;
        return new Proxy(e, {
            get(target, prop) {
                if (prop === 'touches') return touches;
                if (prop === 'changedTouches') return others;
                const value = target[prop];
                return typeof value === 'function' ? value.bind(target) : value;
            },
        });
    }

    /**
     * Whether the touch started on the picture's input layer, rather than on
     * a button, the stats card or the header above it.
     * @this {StreamViewInstance}
     * @param {Touch} t
     */
    _touchOnInputLayer(t) {
        const target = /** @type {Node} */ (/** @type {unknown} */ (t.target));
        return !!this.inputEl && !!target && this.inputEl.contains(target);
    }

    /**
     * A touch as stream/TouchInput.js reads it: its place across the picture
     * (0 to 1 over it, outside that over the bars).
     * @this {StreamViewInstance}
     * @param {Touch} t
     */
    _nativeTouchSample(t) {
        const rect = this._mediaRect();
        return {
            identifier: t.identifier,
            x: rect.width > 0 ? (t.clientX - rect.left) / rect.width : -1,
            y: rect.height > 0 ? (t.clientY - rect.top) / rect.height : -1,
            force: t.force,
        };
    }
}
