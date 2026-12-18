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

/**
 * TouchPadView — the on-screen controller's layer: draws what layoutTouchPad
 * lays out, and turns fingers into what TouchPadState holds.
 *
 * Each finger is followed by its identifier, on one stick or over some buttons.
 * A touch event stays with the element it began on, however far the finger
 * goes, so a finger is hit-tested against the layout itself: that is what lets
 * it slide from A to B, or round the cross through its diagonals.
 *
 * No touch that begins here reaches the stream's trackpad: every event stops at
 * this layer. The rest of the screen is the trackpad's, unless the layer is told
 * to take it too (`ignoreOutside`). The stream still sees those fingers in the
 * touches of its own events, hence withoutOwnFingers.
 */
import {
    PAD,
    TOUCH_PAD_NO_KEY,
    WASD_KEYS,
    buttonsAt,
    layoutOrientation,
    layoutTouchPad,
    stickAt,
    wasdLabels,
} from '../stream/TouchPadState.js';

/** Fingers down, at most this long, that are a tap of the whole hand. */
const FOUR_FINGER_TAP_MS = 600;

/**
 * What each button wears, per pad (TOUCH_PAD_STYLES). The places are an Xbox
 * pad's whatever the style: the bottom face button is A, Cross or B.
 */
const LABELS = {
    xbox: {
        lt: 'LT',
        lb: 'LB',
        rt: 'RT',
        rb: 'RB',
        a: 'A',
        b: 'B',
        x: 'X',
        y: 'Y',
        l3: 'L3',
        r3: 'R3',
        view: '⧉',
        menu: '≡',
    },
    ps: {
        lt: 'L2',
        lb: 'L1',
        rt: 'R2',
        rb: 'R1',
        a: '✕',
        b: '○',
        x: '□',
        y: '△',
        view: '▭',
        menu: '☰',
    },
    switch: {
        lt: 'ZL',
        lb: 'L',
        rt: 'ZR',
        rb: 'R',
        a: 'B',
        b: 'A',
        x: 'Y',
        y: 'X',
        view: '−',
        menu: '+',
    },
};

/**
 * The label of a button for a pad style, an Xbox pad's where the style keeps it.
 * @param {string} style one of TOUCH_PAD_STYLES
 * @param {string} id a control's id
 */
export function touchPadLabel(style, id) {
    const own = LABELS[style] || LABELS.xbox;
    return own[id] || LABELS.xbox[id] || '';
}

/** A mouse with one of its buttons filled: what a button pressing it wears. */
const mouseIcon = (button) => {
    const fill = {
        MouseLeft: '<path d="M12 3.5H11A5.5 5.5 0 0 0 6.5 9v1.5H12z" fill="currentColor"/>',
        MouseRight: '<path d="M12 3.5h1A5.5 5.5 0 0 1 17.5 9v1.5H12z" fill="currentColor"/>',
        MouseMiddle: '<rect x="10.8" y="5.5" width="2.4" height="4" rx="1.2" fill="currentColor"/>',
    }[button];
    return `<svg class="touch-pad-mouse" viewBox="0 0 24 24" fill="none" stroke="currentColor"
        stroke-width="1.6" aria-hidden="true" focusable="false"><rect x="6.5" y="3.5" width="11"
        height="17" rx="5.5"/><path d="M12 3.5v7M6.5 10.5h11"/>${fill}</svg>`;
};

/** Keys whose name is a sign rather than a character. */
const KEY_SIGNS = {
    ArrowUp: '↑',
    ArrowDown: '↓',
    ArrowLeft: '←',
    ArrowRight: '→',
    Space: '␣',
    Enter: '⏎',
    Backspace: '⌫',
    Tab: 'Tab',
    Escape: 'Esc',
    ShiftLeft: '⇧',
    ShiftRight: '⇧',
    ControlLeft: 'Ctrl',
    ControlRight: 'Ctrl',
    AltLeft: 'Alt',
    AltRight: 'Alt',
    MetaLeft: '⌘',
    MetaRight: '⌘',
};

/**
 * What a button wears in the keyboard and mouse profile: its key as the
 * viewer's keyboard prints it (the layout map, else ZQSD's guess for a French
 * device, as WASD's quarters), a sign, or a mouse. `html` is markup of this
 * file's own; `text` goes in as text.
 * @param {string} code a key's place, a mouse button, or TOUCH_PAD_NO_KEY
 * @param {{ get: (code: string) => string|undefined }|null} [layoutMap]
 * @param {string} [language]
 * @returns {{ text?: string, html?: string }}
 */
export function touchPadKeyLabel(code, layoutMap = null, language = '') {
    if (!code || code === TOUCH_PAD_NO_KEY) return { text: '' };
    if (code.startsWith('Mouse')) return { html: mouseIcon(code) };
    if (KEY_SIGNS[code]) return { text: KEY_SIGNS[code] };
    const own = layoutMap && typeof layoutMap.get === 'function' ? layoutMap.get(code) : '';
    if (typeof own === 'string' && own.length === 1 && own.trim())
        return { text: own.toUpperCase() };
    if (/^Key[A-Z]$/.test(code)) {
        // No map: the guess WASD's quarters make, for the four it knows.
        const guess = wasdLabels(null, language)[code];
        if (guess) return { text: guess };
        const azerty = wasdLabels(null, language).KeyW === 'Z';
        const swap = azerty ? { KeyQ: 'A', KeyZ: 'W', KeyM: ',' } : {};
        return { text: swap[code] || code.slice(3) };
    }
    if (/^Digit\d$/.test(code)) return { text: code.slice(5) };
    if (/^Numpad\d$/.test(code)) return { text: code.slice(6) };
    return { text: code };
}

/**
 * The WASD stick's quarters: the key each holds, and its place on the ring.
 * @type {Array<[string, string]>}
 */
const WASD_QUARTERS = [
    [WASD_KEYS.up, 'up'],
    [WASD_KEYS.left, 'left'],
    [WASD_KEYS.down, 'down'],
    [WASD_KEYS.right, 'right'],
];

/**
 * The cross's keys: the button each draws, its place and its arrow.
 * @type {Array<[number, string, string]>}
 */
const DPAD_ARMS = [
    [PAD.UP, 'up', '▲'],
    [PAD.DOWN, 'down', '▼'],
    [PAD.LEFT, 'left', '◀'],
    [PAD.RIGHT, 'right', '▶'],
];

function place(el, x, y, w, h) {
    el.style.left = x + 'px';
    el.style.top = y + 'px';
    el.style.width = w + 'px';
    el.style.height = h + 'px';
}

export class TouchPadView {
    /**
     * @param {HTMLElement} parent the positioned element it covers.
     * @param {import('../stream/TouchPadState.js').TouchPadState} state
     * @param {{ scale?: number, opacity?: number, ignoreOutside?: boolean,
     *           layout?: {preset: string, landscape: object, portrait: object}|null,
     *           style?: string, wasdLabels?: Record<string, string>|null,
     *           keys?: Record<string, string>|null, layoutMap?: any, language?: string,
     *           onChanged?: () => void, onTouch?: () => void,
     *           onFourFingerTap?: () => void, onLaidOut?: () => void }} [options]
     *   `onChanged` is told when a touch event changed what is held, once that
     *   event is fully handled, so a slide from A to B is one state to send.
     *   `onTouch` is told of any finger coming down here.
     *   `onFourFingerTap`: a tap of four fingers, most of them landing here when
     *   the controller covers the screen.
     *   `onLaidOut`: the controls have just moved, and with them toggleRect.
     *   `layout`: this viewer's own arrangement (setLayout); the orientation the
     *   layer has when it is laid out picks which of the two saves applies.
     *   `style`: the pad whose names the buttons wear (TOUCH_PAD_STYLES).
     *   `wasdLabels`: the left stick is drawn as WASD's four quarters, each
     *   wearing its letter (code → letter, wasdLabels()); the right one is the
     *   camera. Null for the pad's own sticks.
     *   `keys`: the keyboard and mouse profile's map (touchPadKeyMap), each
     *   button then wearing its key (touchPadKeyLabel) as `layoutMap` and
     *   `language` print it. Null for the pad's names.
     */
    constructor(parent, state, options = {}) {
        this._parent = parent;
        this._state = state;
        this._scale = options.scale || 1;
        this._opacity = options.opacity === undefined ? 1 : options.opacity;
        this._style = options.style || 'xbox';
        this._wasdLabels = options.wasdLabels || null;
        this._keys = options.keys || null;
        this._layoutMap = options.layoutMap || null;
        this._language = options.language || '';
        // Key code → the quarter that draws it, in WASD mode.
        this._wasdEls = new Map();
        this._ignoreOutside = options.ignoreOutside === true;
        this._layout = options.layout || null;
        this._onChanged = options.onChanged || null;
        this._onTouch = options.onTouch || null;
        this._onFourFingerTap = options.onFourFingerTap || null;
        this._onLaidOut = options.onLaidOut || null;
        // Touch.identifier → { buttons: number[], side: 'left'|'right'|null }
        this._fingers = new Map();
        this._gestureAt = 0;
        this._gestureMax = 0;
        this._controls = [];
        this._toggle = null;
        this._lastLayout = null;
        this._rect = null;
        // What the layout was last made for (see relayout).
        this._laidOutFor = '';
        // Button index → the element that draws it.
        this._buttonEls = new Map();
        this._rings = {};
        this._el = null;
        this._resizeObserver = null;
        this._onEvent = (e) => this._handle(e);
    }

    /** Build the layer, hidden. Idempotent. */
    mount() {
        if (this._el) return;
        const el = document.createElement('div');
        el.className = 'touch-pad';
        if (this._ignoreOutside) el.classList.add('is-ignoring');
        el.setAttribute('aria-hidden', 'true');
        el.hidden = true;
        el.style.setProperty('--touch-pad-opacity', String(this._opacity));
        // What the notch and the home bar take, as the browser reckons it.
        this._insetsProbe = document.createElement('div');
        this._insetsProbe.className = 'touch-pad-insets';
        el.appendChild(this._insetsProbe);
        for (const type of ['touchstart', 'touchmove', 'touchend', 'touchcancel']) {
            el.addEventListener(type, this._onEvent, { passive: false });
        }
        this._el = el;
        this._parent.appendChild(el);
        if (typeof ResizeObserver === 'function') {
            this._resizeObserver = new ResizeObserver(() => this.relayout());
            this._resizeObserver.observe(el);
        }
    }

    /** Take the layer away, with everything it was holding let go. */
    destroy() {
        if (!this._el) return;
        this.releaseAll();
        if (this._resizeObserver) this._resizeObserver.disconnect();
        this._resizeObserver = null;
        this._el.remove();
        this._el = null;
    }

    isVisible() {
        return !!this._el && !this._el.hidden;
    }

    /** Showing lays it out for the screen as it is now; hiding lets go of everything. */
    setVisible(visible) {
        if (!this._el || visible === this.isVisible()) return;
        if (!visible) this.releaseAll();
        this._el.hidden = !visible;
        if (visible) this.relayout();
    }

    /**
     * Where the button that hides the controller goes, in the layer's pixels; null
     * before the layer first has a size.
     */
    toggleRect() {
        return this._toggle;
    }

    /**
     * The layout the controls were last drawn from (`layoutTouchPad`'s result),
     * or null before the layer first had a size. The layout editor reads it to
     * lay its handles over exactly what is on screen.
     */
    lastLayout() {
        return this._lastLayout || null;
    }

    /**
     * Take the viewer's own arrangement, or give the controls back to the
     * layout: the layer lays itself out again at once.
     * @param {{preset: string, landscape: object, portrait: object}|null} layout
     */
    setLayout(layout) {
        this._layout = layout || null;
        this._laidOutFor = '';
        this.relayout();
    }

    /**
     * The size, the opacity and the pad style the viewer is trying, in the
     * layout editor: fractions as in the options, 1 = 100%. Any may be left out.
     * @param {{ scale?: number, opacity?: number, style?: string }} look
     */
    setLook({ scale, opacity, style } = {}) {
        if (style !== undefined && style !== this._style) {
            this._style = style;
            // Only the names change: nothing moves, no finger is let go.
            if (this._el && !this._keys) {
                for (const el of this._el.querySelectorAll('.touch-pad-btn')) {
                    el.textContent = touchPadLabel(style, el.dataset.control);
                }
            }
        }
        if (opacity !== undefined) {
            this._opacity = opacity;
            if (this._el) this._el.style.setProperty('--touch-pad-opacity', String(opacity));
        }
        if (scale !== undefined && scale !== this._scale) {
            this._scale = scale;
            this._laidOutFor = '';
            this.relayout();
        }
    }

    /**
     * The keys the buttons wear, from the layout editor: the profile and the
     * map it is trying (null for the pad's names, and its own sticks). Only
     * the drawing changes: nothing moves, no finger is let go.
     * @param {Record<string, string>|null} keys touchPadKeyMap's
     * @param {Record<string, string>|null} [labels] wasdLabels' for the left stick
     */
    setKeys(keys, labels = null) {
        this._keys = keys || null;
        this._wasdLabels = keys ? labels : null;
        this._laidOutFor = '';
        this.relayout();
    }

    /** Language and layout for the keys' letters, once the browser has said. */
    setLayoutMap(layoutMap) {
        this._layoutMap = layoutMap || null;
        if (!this._el || !this._keys) return;
        for (const el of this._el.querySelectorAll('[data-key-of]')) {
            const own = /** @type {HTMLElement} */ (el);
            this._label(own, own.dataset.keyOf);
        }
    }

    /**
     * Put on `el` what its button wears: its key in the keyboard and mouse
     * profile, its name on the pad otherwise (`fallback`).
     */
    _label(el, name, fallback = '') {
        if (!this._keys) {
            el.textContent = fallback;
            return;
        }
        el.dataset.keyOf = name;
        const label = touchPadKeyLabel(this._keys[name], this._layoutMap, this._language);
        if (label.html) el.innerHTML = label.html;
        else el.textContent = label.text || '';
        el.classList.toggle('is-key-long', !label.html && (label.text || '').length > 2);
        el.classList.toggle('is-key-none', !label.html && !label.text);
    }

    /** Let go of every control: its fingers are forgotten until they come down again. */
    releaseAll() {
        const held = this._fingers.size > 0;
        this._fingers.clear();
        this._state.releaseAll();
        this._render();
        return held;
    }

    /**
     * `e` as the stream's trackpad should see it: without the fingers on this
     * layer among its touches, or two thumbs on the sticks and a third finger
     * on the picture would read as a three-finger gesture.
     * @param {TouchEvent} e
     */
    withoutOwnFingers(e) {
        if (this._fingers.size === 0) return e;
        const touches = Array.from(e.touches).filter((t) => !this._fingers.has(t.identifier));
        return new Proxy(e, {
            get(target, prop) {
                if (prop === 'touches') return touches;
                const value = target[prop];
                return typeof value === 'function' ? value.bind(target) : value;
            },
        });
    }

    /**
     * The screen's safe-area insets, as far as they reach into this layer. They
     * are measured from the edges of the screen, and the layer does not always
     * touch them: upright, the stream's header sits above it, and the notch's
     * inset counted again inside the layer pushed View, the toggle and Menu a
     * notch lower than they need (11/12/2026).
     * @param {{top: number, right: number, bottom: number, left: number}} [rect]
     *        the layer's place on the screen
     */
    _insets(rect) {
        const style = getComputedStyle(this._insetsProbe);
        const px = (v) => parseFloat(v) || 0;
        const env = {
            top: px(style.paddingTop),
            right: px(style.paddingRight),
            bottom: px(style.paddingBottom),
            left: px(style.paddingLeft),
        };
        if (!rect) return env;
        const vw = window.innerWidth || 0;
        const vh = window.innerHeight || 0;
        const within = (inset, gap) => Math.max(0, inset - Math.max(0, gap));
        return {
            top: within(env.top, rect.top),
            right: vw ? within(env.right, vw - rect.right) : env.right,
            bottom: vh ? within(env.bottom, vh - rect.bottom) : env.bottom,
            left: within(env.left, rect.left),
        };
    }

    /** Lay the controls out for the layer's size, and redraw them. */
    relayout() {
        if (!this.isVisible()) return;
        this._rect = this._el.getBoundingClientRect();
        const { width, height } = this._rect;
        if (!width || !height) return;
        const insets = this._insets(this._rect);
        const preset = this._layout ? this._layout.preset : 'default';
        const overrides = this._layout
            ? this._layout[layoutOrientation(width, height)] || null
            : null;
        // Asked more often than anything changes, and a finger may be down.
        const laidOutFor = JSON.stringify([width, height, insets, preset, overrides]);
        if (laidOutFor === this._laidOutFor) return;
        this._laidOutFor = laidOutFor;
        // A rotation under a finger: the controls move, the finger does not.
        this.releaseAll();
        const layout = layoutTouchPad({
            width,
            height,
            scale: this._scale,
            insets,
            preset,
            overrides,
        });
        this._controls = layout.controls;
        this._toggle = layout.toggle;
        this._lastLayout = layout;
        this._draw(layout);
        if (this._onLaidOut) this._onLaidOut();
        if (this._onChanged) this._onChanged();
    }

    _draw(layout) {
        for (const child of Array.from(this._el.children)) {
            if (child !== this._insetsProbe) child.remove();
        }
        this._buttonEls.clear();
        this._wasdEls.clear();
        this._rings = {};
        this._el.style.fontSize = Math.round(layout.d * 0.3) + 'px';
        for (const c of layout.controls) {
            if (c.kind === 'stick') this._drawStick(c, layout);
            else if (c.kind === 'dpad') this._drawDpad(c);
            else this._drawButton(c);
        }
    }

    _drawButton(c) {
        const el = document.createElement('div');
        el.className = 'touch-pad-btn' + (c.r ? ' is-round' : '') + (c.pill ? ' is-pill' : '');
        el.dataset.control = c.id;
        this._label(el, c.id, touchPadLabel(this._style, c.id));
        place(el, c.x, c.y, c.w, c.h);
        this._el.appendChild(el);
        for (const b of c.buttons) this._buttonEls.set(b, el);
    }

    _drawDpad(c) {
        const el = document.createElement('div');
        el.className = 'touch-pad-dpad';
        el.dataset.control = c.id;
        place(el, c.x, c.y, c.w, c.h);
        for (const [button, name, arrow] of DPAD_ARMS) {
            const arm = document.createElement('div');
            arm.className = 'touch-pad-dpad-arm arm-' + name;
            this._label(arm, name, arrow);
            el.appendChild(arm);
            this._buttonEls.set(button, arm);
        }
        this._el.appendChild(el);
    }

    _drawStick(c, layout) {
        // The zone goes under the buttons: it takes what they leave.
        const zone = document.createElement('div');
        zone.className = 'touch-pad-zone';
        zone.dataset.control = c.id;
        place(zone, c.x, c.y, c.w, c.h);
        this._el.insertBefore(zone, this._el.firstChild);
        const size = layout.radius * 2;
        const ring = document.createElement('div');
        ring.className = 'touch-pad-ring';
        place(ring, 0, 0, size, size);
        const inner = document.createElement('div');
        inner.className = 'touch-pad-ring-inner';
        ring.appendChild(inner);
        if (this._wasdLabels && c.side === 'left') this._drawWasd(ring);
        if (this._wasdLabels && c.side === 'right') ring.classList.add('is-camera');
        const knob = document.createElement('div');
        knob.className = 'touch-pad-knob';
        ring.appendChild(knob);
        this._el.appendChild(ring);
        this._rings[c.side] = { ring, knob, control: c, radius: layout.radius };
        this._drawRing(c.side);
    }

    /** The ring as a cross in a circle, a letter in each quarter. */
    _drawWasd(ring) {
        ring.classList.add('is-wasd');
        for (const [code, place] of WASD_QUARTERS) {
            const quarter = document.createElement('div');
            quarter.className = 'touch-pad-wasd-quarter quarter-' + place;
            const letter = document.createElement('span');
            letter.className = 'touch-pad-wasd-letter';
            letter.textContent = this._wasdLabels[code] || '';
            quarter.appendChild(letter);
            ring.appendChild(quarter);
            this._wasdEls.set(code, quarter);
        }
    }

    _drawRing(side) {
        const r = this._rings[side];
        if (!r) return;
        const view = this._state.stickView(side);
        const x = view ? view.x : r.control.restX;
        const y = view ? view.y : r.control.restY;
        r.ring.style.transform = `translate(${x - r.radius}px, ${y - r.radius}px)`;
        r.ring.classList.toggle('is-held', !!view);
        const kx = view ? view.kx - x : 0;
        const ky = view ? view.ky - y : 0;
        r.knob.style.transform = `translate(calc(-50% + ${kx}px), calc(-50% + ${ky}px))`;
    }

    /** Draw what the fingers are holding. */
    _render() {
        if (!this._el) return;
        const held = new Set();
        for (const finger of this._fingers.values()) {
            for (const b of finger.buttons) held.add(b);
        }
        for (const [button, el] of this._buttonEls) {
            el.classList.toggle('is-down', held.has(button));
        }
        for (const [code, el] of this._wasdEls) {
            el.classList.toggle('is-down', this._state.keys.has(code));
        }
        for (const side of Object.keys(this._rings)) this._drawRing(side);
    }

    /** Fingers whose end never came (a system gesture took them): let go of them now. */
    _forgetLost(touches) {
        const alive = new Set(Array.from(touches).map((t) => t.identifier));
        for (const id of Array.from(this._fingers.keys())) {
            if (!alive.has(id)) this._lift(id);
        }
    }

    _lift(id) {
        const finger = this._fingers.get(id);
        if (!finger) return;
        this._fingers.delete(id);
        if (finger.side) this._state.stickUp(finger.side);
        for (const b of finger.buttons) this._state.release(b);
    }

    /** Move this finger's hold onto `buttons`; true if it pressed anything new. */
    _holdButtons(finger, buttons) {
        let pressed = false;
        for (const b of buttons) {
            if (!finger.buttons.includes(b)) {
                this._state.press(b);
                pressed = true;
            }
        }
        for (const b of finger.buttons) {
            if (!buttons.includes(b)) this._state.release(b);
        }
        finger.buttons = buttons;
        return pressed;
    }

    _down(touch, x, y) {
        const finger = { buttons: [], side: null };
        this._fingers.set(touch.identifier, finger);
        const buttons = buttonsAt(this._controls, x, y);
        if (buttons) {
            if (this._holdButtons(finger, buttons)) this._state.tapHaptic();
            return;
        }
        const zone = stickAt(this._controls, x, y);
        if (zone && this._state.stickDown(zone.side, x, y, zone.radius)) {
            finger.side = zone.side;
            this._state.tapHaptic();
        }
    }

    _move(touch, x, y) {
        const finger = this._fingers.get(touch.identifier);
        if (!finger) return;
        if (finger.side) {
            this._state.stickMove(finger.side, x, y);
            return;
        }
        // Over buttons, or on its way to some. Never onto a stick: sliding off a
        // button into the zone around it must not grab one.
        const buttons = buttonsAt(this._controls, x, y) || [];
        if (this._holdButtons(finger, buttons)) this._state.tapHaptic();
    }

    _handle(e) {
        e.preventDefault();
        e.stopPropagation();
        // A page moved by the OS (iOS's viewport) moves the layer with no resize.
        if (e.type === 'touchstart') this._rect = this._el.getBoundingClientRect();
        if (!this._rect) return;
        const local = (t) => [t.clientX - this._rect.left, t.clientY - this._rect.top];
        const changed = Array.from(e.changedTouches);
        const now = performance.now();
        if (e.type === 'touchstart') {
            this._forgetLost(e.touches);
            if (this._fingers.size === 0) {
                this._gestureAt = now;
                this._gestureMax = 0;
            }
            for (const t of changed) this._down(t, ...local(t));
            this._gestureMax = Math.max(this._gestureMax, this._fingers.size);
            if (this._onTouch) this._onTouch();
        } else if (e.type === 'touchmove') {
            for (const t of changed) this._move(t, ...local(t));
        } else {
            for (const t of changed) this._lift(t.identifier);
            this._forgetLost(e.touches);
            if (
                e.type === 'touchend' &&
                this._fingers.size === 0 &&
                this._gestureMax >= 4 &&
                now - this._gestureAt < FOUR_FINGER_TAP_MS &&
                this._onFourFingerTap
            ) {
                this._gestureMax = 0;
                this._onFourFingerTap();
            }
        }
        this._render();
        if (this._onChanged) this._onChanged();
    }
}
