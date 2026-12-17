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

import { t } from '../i18n/i18n.js';
import { NativeTouches } from '../stream/TouchInput.js';
import { Icons } from './icons.js';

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
 *
 * The Zoom button in the bar lends the picture back to the viewer's eyes for
 * a while: on, the fingers that start on the picture zoom it here (pinch, 1×
 * to 8×) and move it (two or three fingers), and nothing of them reaches the
 * host. Off, they are the host's touches again, on the picture as it is shown
 * — zoomed or not: _mediaRect() measures the picture with its zoom and pan,
 * so a finger lands on the host where it lands on the picture.
 */
export class StreamViewNativeTouch {
    /**
     * Ready the fingers' bookkeeping. Nothing is listened to here: the overlay's
     * touch handlers ask _touchesBesideNative().
     * @this {StreamViewInstance}
     */
    _bindNativeTouch() {
        this._nativeTouches = new NativeTouches((msg) => this._sendToHost(msg));
        // The fingers that zoom the picture here (the Zoom button), by identifier.
        this._zoomFingers = new Set();
        this._zoomPrev = null;
        this._mountNativeZoomButton();
    }

    /**
     * The bar's Zoom button, with Native touch chosen. Shown while the fingers
     * go to the host: then it is the only way to zoom. Idempotent.
     * @this {StreamViewInstance}
     */
    _mountNativeZoomButton() {
        if (this._nativeTouch !== true || this._nativeZoomBtn || !this._rootEl) return;
        const header = this._rootEl.querySelector('.stream-header');
        if (!header) return;
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.id = 'btn-stream-zoom';
        btn.className = 'btn-stream-kbd btn-stream-zoom';
        btn.innerHTML = Icons.zoom;
        btn.title = t('stream.zoomTouchHint');
        btn.setAttribute('aria-label', t('stream.zoomTouch'));
        btn.addEventListener('click', (e) => {
            e.stopPropagation();
            this._setNativeZoom(!this._nativeZoom);
            // Space in the game would toggle it again.
            btn.blur();
        });
        // Beside the keyboard, before Stop.
        const kbd = header.querySelector(':scope > #btn-stream-keyboard');
        if (kbd) kbd.after(btn);
        else header.insertBefore(btn, header.querySelector(':scope > #btn-stream-quit'));
        this._nativeZoomBtn = btn;
        this._syncNativeZoomButton();
    }

    /**
     * Turn the Zoom button on or off. Off, the picture keeps its zoom: the
     * fingers touch the host on the part of it that is shown.
     * @this {StreamViewInstance}
     * @param {boolean} on
     */
    _setNativeZoom(on) {
        this._nativeZoom = on && this._nativeTouchOn();
        const btn = this._nativeZoomBtn;
        if (btn) {
            btn.classList.toggle('active', this._nativeZoom);
            btn.setAttribute('aria-pressed', String(this._nativeZoom));
        }
    }

    /**
     * Show the button only while the fingers go to the host; hidden, it is off.
     * @this {StreamViewInstance}
     */
    _syncNativeZoomButton() {
        const on = this._nativeTouchOn();
        if (this._nativeZoomBtn) this._nativeZoomBtn.hidden = !on;
        this._setNativeZoom(on && this._nativeZoom === true);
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
        this._syncNativeZoomButton();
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
        const zoom = this._zoomFingers;
        const changed = Array.from(e.changedTouches);
        if (e.type === 'touchstart' && this._nativeTouchOn()) {
            const mine = changed.filter((t) => this._touchOnInputLayer(t));
            if (mine.length) {
                // Touch Screen Mode's rule (#61): a pointer a mouse brought
                // back goes with the next touch.
                if (this._nativeZoom === true) {
                    // The Zoom button is on: these fingers zoom here.
                    for (const t of mine) zoom.add(t.identifier);
                } else {
                    if (this._touchScreenPointer && this._touchScreenPointer.touched()) {
                        this._placeClientCursor();
                    }
                    fingers.down(mine.map((t) => this._nativeTouchSample(t)));
                }
            }
        }
        const held = (/** @type {Touch} */ t) =>
            fingers.owns(t.identifier) || zoom.has(t.identifier);
        const own = changed.filter((t) => fingers.owns(t.identifier));
        const others = changed.filter((t) => !held(t));
        const touches = Array.from(e.touches).filter((t) => !held(t));
        if (own.length) {
            const samples = own.map((t) => this._nativeTouchSample(t));
            if (e.type === 'touchmove') fingers.move(samples);
            else if (e.type === 'touchend') fingers.up(samples);
            else if (e.type === 'touchcancel') fingers.cancel(samples);
        }
        if (changed.some((t) => zoom.has(t.identifier))) {
            if (e.type === 'touchend' || e.type === 'touchcancel') {
                for (const t of changed) zoom.delete(t.identifier);
            }
            this._nativeZoomMove(Array.from(e.touches).filter((t) => zoom.has(t.identifier)));
        }
        if (others.length === 0) {
            e.preventDefault();
            return null;
        }
        if (others.length === changed.length && touches.length === e.touches.length) return e;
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
     * The zooming fingers as they are now: two pinch the picture, 1× to 8×,
     * around the point between them; two or more move it where they go.
     * One finger alone does nothing, and nothing is sent to the host.
     * @this {StreamViewInstance}
     * @param {Touch[]} down the zooming fingers still on the glass
     */
    _nativeZoomMove(down) {
        const count = down.length;
        const prev = this._zoomPrev;
        if (count < 2) {
            this._zoomPrev = null;
            return;
        }
        let cx = 0,
            cy = 0;
        for (const t of down) {
            cx += t.clientX;
            cy += t.clientY;
        }
        cx /= count;
        cy /= count;
        const dist =
            count === 2
                ? Math.hypot(down[0].clientX - down[1].clientX, down[0].clientY - down[1].clientY)
                : 0;
        this._zoomPrev = { count, cx, cy, dist };
        // A finger more or fewer starts the gesture again from here: no jump.
        if (!prev || prev.count !== count) return;
        let zoom = this._zoom;
        let panX = this._panX + (cx - prev.cx);
        let panY = this._panY + (cy - prev.cy);
        if (count === 2 && prev.dist > 0 && dist > 0 && this.canvasArea) {
            zoom = Math.min(8, Math.max(1, this._zoom * (dist / prev.dist)));
            const f = zoom / this._zoom;
            // The point under the fingers stays under them.
            const rect = this.canvasArea.getBoundingClientRect();
            const focalX = cx - (rect.left + rect.width / 2);
            const focalY = cy - (rect.top + rect.height / 2);
            panX = focalX * (1 - f) + f * panX;
            panY = focalY * (1 - f) + f * panY;
        }
        if (zoom <= 1.001) {
            zoom = 1;
            panX = 0;
            panY = 0;
        }
        this._zoom = zoom;
        this._panX = panX;
        this._panY = panY;
        // Clamps the pan, and measures the picture again for the fingers.
        this._applyZoomTransform();
        if (this._outputZoomScale() !== this._lastOutputZoomScale) this._applyOutputSize();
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
