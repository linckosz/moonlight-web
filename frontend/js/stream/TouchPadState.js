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
 * TouchPadState — what the on-screen controller is holding, with no DOM: its
 * buttons and sticks as a Gamepad-shaped object GamepadManager reads like any
 * pad (attachVirtual), the maths of its floating sticks, and where its controls
 * sit on a screen of a given size.
 *
 * Fingers are TouchPadView's business; this is told what they do. Nothing here
 * sends: the view asks GamepadManager to read once its touch event is handled,
 * and onLateChange covers what happens with no finger moving (a long press).
 */

/** The name a browser pad would show, and what its key is made from. */
export const TOUCH_PAD_ID = 'MoonlightWeb Touch Controller';

/** W3C standard button indices. */
export const PAD = {
    A: 0,
    B: 1,
    X: 2,
    Y: 3,
    LB: 4,
    RB: 5,
    LT: 6,
    RT: 7,
    VIEW: 8,
    MENU: 9,
    L3: 10,
    R3: 11,
    UP: 12,
    DOWN: 13,
    LEFT: 14,
    RIGHT: 15,
    GUIDE: 16,
};

/**
 * Inside this share of the radius a stick reads centred: a thumb resting on the
 * glass is never perfectly still, and a game would see it walk.
 */
const DEAD_ZONE = 0.08;
/** Menu held this long is the Guide button, and no Start reaches the game. */
const GUIDE_HOLD_MS = 500;
/** A tap on Menu is pressed for this long: a game reads pads, it must see it. */
const START_PULSE_MS = 80;
/** A touch on a stick that ends this soon and this close to where it began is a tap. */
const TAP_MS = 250;
const TAP_MOVE_PX = 16;
/** The second touch of a double tap comes this soon after the first ended. */
const DOUBLE_TAP_MS = 300;

/** Rumble slices: a phone's motor is on or off, so a level is how much of the time it is on. */
const RUMBLE_PERIOD_MS = 50;
const RUMBLE_MIN_ON_MS = 10;

/**
 * The on/off pattern for a motor level over `duration` ms. Full level is one
 * long buzz; anything less, pulses, so a faint engine rumble does not shake the
 * phone like an explosion.
 * @param {number} duration
 * @param {number} level 0..1
 * @returns {number|number[]} what navigator.vibrate takes
 */
export function rumblePattern(duration, level) {
    if (level >= 0.9) return duration;
    const on = Math.max(RUMBLE_MIN_ON_MS, Math.round(RUMBLE_PERIOD_MS * level));
    const off = RUMBLE_PERIOD_MS - on;
    const pattern = [];
    for (let t = 0; t < duration; t += RUMBLE_PERIOD_MS) pattern.push(on, off);
    return pattern;
}

/**
 * Stick position from where the finger is, as new origin and axes. The origin
 * follows a finger past the radius, so coming back moves the stick at once
 * rather than after a dead stretch of travel.
 * @param {{x: number, y: number}} origin
 * @param {number} x
 * @param {number} y
 * @param {number} radius
 * @returns {{ox: number, oy: number, ax: number, ay: number}}
 */
export function stickFromFinger(origin, x, y, radius) {
    let ox = origin.x;
    let oy = origin.y;
    let dx = x - ox;
    let dy = y - oy;
    const dist = Math.hypot(dx, dy);
    if (dist > radius) {
        ox = x - (dx / dist) * radius;
        oy = y - (dy / dist) * radius;
        dx = x - ox;
        dy = y - oy;
    }
    const mag = Math.min(1, dist / radius);
    if (mag < DEAD_ZONE) return { ox, oy, ax: 0, ay: 0 };
    // From the edge of the dead zone, not a jump to 8 % when leaving it.
    const travel = (mag - DEAD_ZONE) / (1 - DEAD_ZONE);
    const length = Math.hypot(dx, dy);
    return { ox, oy, ax: (dx / length) * travel, ay: (dy / length) * travel };
}

export class TouchPadState {
    /**
     * @param {{ vibrate?: ((pattern: number|number[]) => unknown)|null,
     *           onLateChange?: (() => void)|null,
     *           wasd?: boolean,
     *           onKeys?: ((keys: Set<string>) => void)|null,
     *           onCamera?: ((type: 'down'|'tilt'|'up', ax?: number, ay?: number) => void)|null,
     *           keyButtons?: boolean,
     *           onButton?: ((index: number, down: boolean) => void)|null }} [options]
     *   `vibrate` is navigator.vibrate where there is one and the viewer wants
     *   it; without it the pad presents no motors to the host.
     *   `onLateChange` is told of a change no touch event will report.
     *   `wasd`: the left stick holds keys (WASD_KEYS) and `onKeys` is told of
     *   each change of what it holds; the right stick is the camera, and
     *   `onCamera` is told when a finger comes down on it, of each change of its
     *   tilt (-1 to 1 past the dead zone, as an axis), and when it goes. Neither stick moves the pad's axes.
     *   `keyButtons` (the keyboard and mouse profile): no button moves the pad
     *   either; `onButton` is told of each one taken and let go (its first
     *   finger down, its last one up), and Menu is a button like the others,
     *   with no Guide behind a long press.
     */
    constructor({
        vibrate = null,
        onLateChange = null,
        wasd = false,
        onKeys = null,
        onCamera = null,
        keyButtons = false,
        onButton = null,
    } = {}) {
        this._vibrate = vibrate;
        this._onLateChange = onLateChange;
        this._wasd = wasd === true;
        this._onKeys = onKeys;
        this._onCamera = onCamera;
        this._keyButtons = keyButtons === true;
        this._onButton = onButton;
        // In WASD mode, the keys the left stick holds.
        this.keys = new Set();
        // The Gamepad-shaped part, what GamepadManager reads. No browser pad
        // has a negative index.
        this.index = -1;
        this.id = TOUCH_PAD_ID;
        this.mapping = 'standard';
        this.buttons = Array.from({ length: 17 }, () => ({ pressed: false, value: 0 }));
        this.axes = [0, 0, 0, 0];
        this.vibrationActuator = vibrate
            ? {
                  playEffect: (_type, { duration, strongMagnitude, weakMagnitude }) => {
                      this._rumbling = true;
                      vibrate(rumblePattern(duration, Math.max(strongMagnitude, weakMagnitude)));
                  },
                  reset: () => {
                      this._rumbling = false;
                      vibrate(0);
                  },
              }
            : null;
        this._rumbling = false;
        // Button index → fingers holding it: a finger leaving does not let go
        // of a button another one is on.
        this._holds = new Map();
        this._guideTimer = null;
        this._pulseTimer = null;
        this._guideDown = false;
        // Side ('left'/'right') → the stick being held.
        this._sticks = new Map();
        // Side → the tap that may be the first half of a double tap.
        this._lastTap = new Map();
    }

    _set(i, down) {
        this.buttons[i].pressed = down;
        this.buttons[i].value = down ? 1 : 0;
    }

    _late() {
        if (this._onLateChange) this._onLateChange();
    }

    /** One finger more on this button. Menu decides what it is when let go, or held. */
    press(i) {
        const holds = this._holds.get(i) || 0;
        this._holds.set(i, holds + 1);
        if (holds > 0) return;
        if (this._keyButtons) {
            if (this._onButton) this._onButton(i, true);
            return;
        }
        if (i !== PAD.MENU) {
            this._set(i, true);
            return;
        }
        this._endPulse();
        this._guideTimer = setTimeout(() => {
            this._guideTimer = null;
            this._guideDown = true;
            this._set(PAD.GUIDE, true);
            this._late();
        }, GUIDE_HOLD_MS);
    }

    /** One finger less on this button. */
    release(i) {
        const holds = this._holds.get(i) || 0;
        if (holds === 0) return;
        if (holds > 1) {
            this._holds.set(i, holds - 1);
            return;
        }
        this._holds.delete(i);
        if (this._keyButtons) {
            if (this._onButton) this._onButton(i, false);
            return;
        }
        if (i !== PAD.MENU) {
            this._set(i, false);
            return;
        }
        if (this._guideTimer !== null) {
            // Let go before the long press: it was Start after all.
            clearTimeout(this._guideTimer);
            this._guideTimer = null;
            this._set(PAD.MENU, true);
            this._pulseTimer = setTimeout(() => {
                this._pulseTimer = null;
                this._set(PAD.MENU, false);
                this._late();
            }, START_PULSE_MS);
        } else if (this._guideDown) {
            this._guideDown = false;
            this._set(PAD.GUIDE, false);
        }
    }

    _endPulse() {
        if (this._pulseTimer === null) return;
        clearTimeout(this._pulseTimer);
        this._pulseTimer = null;
        this._set(PAD.MENU, false);
    }

    _axisBase(side) {
        return side === 'left' ? 0 : 2;
    }

    _clickButton(side) {
        return side === 'left' ? PAD.L3 : PAD.R3;
    }

    /**
     * A finger comes down on a stick's zone, which is where its centre now is.
     * The second touch of a double tap also holds the stick's click for as long
     * as it stays down.
     * @param {'left'|'right'} side
     * @param {number} x
     * @param {number} y
     * @param {number} radius
     * @param {number} [now]
     * @returns {boolean} false if a finger is on this stick already.
     */
    stickDown(side, x, y, radius, now = performance.now()) {
        if (this._sticks.has(side)) return false;
        if (this._wasd) {
            // No click in WASD mode: a tap of the thumb is no L3 or R3 there.
            this._sticks.set(side, { x, y, fingerX: x, fingerY: y, radius, ax: 0, ay: 0 });
            if (side === 'right' && this._onCamera) this._onCamera('down');
            return true;
        }
        const tap = this._lastTap.get(side);
        const clicked =
            !!tap && now - tap.at <= DOUBLE_TAP_MS && Math.hypot(x - tap.x, y - tap.y) <= radius;
        this._lastTap.delete(side);
        if (clicked) this.press(this._clickButton(side));
        this._sticks.set(side, {
            x,
            y,
            startX: x,
            startY: y,
            fingerX: x,
            fingerY: y,
            radius,
            at: now,
            clicked,
            moved: false,
        });
        return true;
    }

    /** @param {'left'|'right'} side @param {number} x @param {number} y */
    stickMove(side, x, y) {
        const stick = this._sticks.get(side);
        if (!stick) return;
        const { ox, oy, ax, ay } = stickFromFinger(stick, x, y, stick.radius);
        stick.x = ox;
        stick.y = oy;
        stick.fingerX = x;
        stick.fingerY = y;
        if (this._wasd) {
            if (side === 'left') this._holdKeys(wasdFromStick(ax, ay));
            else if (this._onCamera && (ax !== stick.ax || ay !== stick.ay)) {
                stick.ax = ax;
                stick.ay = ay;
                this._onCamera('tilt', ax, ay);
            }
            return;
        }
        if (Math.hypot(x - stick.startX, y - stick.startY) > TAP_MOVE_PX) stick.moved = true;
        const base = this._axisBase(side);
        this.axes[base] = ax;
        this.axes[base + 1] = ay;
    }

    /** @param {'left'|'right'} side @param {number} [now] */
    stickUp(side, now = performance.now()) {
        const stick = this._sticks.get(side);
        if (!stick) return;
        this._sticks.delete(side);
        if (this._wasd) {
            if (side === 'left') this._holdKeys([]);
            else if (this._onCamera) this._onCamera('up');
            return;
        }
        const base = this._axisBase(side);
        this.axes[base] = 0;
        this.axes[base + 1] = 0;
        if (stick.clicked) {
            this.release(this._clickButton(side));
        } else if (!stick.moved && now - stick.at <= TAP_MS) {
            this._lastTap.set(side, { x: stick.startX, y: stick.startY, at: now });
        }
    }

    /**
     * Where to draw a stick being held, or null. `x`/`y` is its centre, `kx`/`ky`
     * its knob, and the knob is held inside the ring.
     * @param {'left'|'right'} side
     */
    stickView(side) {
        const stick = this._sticks.get(side);
        if (!stick) return null;
        return { x: stick.x, y: stick.y, kx: stick.fingerX, ky: stick.fingerY };
    }

    /**
     * Everything back to rest: the touches were taken away (a notification over
     * the page, a rotation, the keyboard opening) and no end will come for them.
     * Forgets a pending double tap too.
     */
    releaseAll() {
        if (this._wasd) {
            this._holdKeys([]);
            if (this._sticks.has('right') && this._onCamera) this._onCamera('up');
        }
        if (this._keyButtons && this._onButton) {
            for (const i of this._holds.keys()) this._onButton(i, false);
        }
        if (this._guideTimer !== null) clearTimeout(this._guideTimer);
        if (this._pulseTimer !== null) clearTimeout(this._pulseTimer);
        this._guideTimer = null;
        this._pulseTimer = null;
        this._guideDown = false;
        this._holds.clear();
        this._sticks.clear();
        this._lastTap.clear();
        for (const b of this.buttons) {
            b.pressed = false;
            b.value = 0;
        }
        this.axes.fill(0);
    }

    /**
     * WASD mode: the left stick now holds these keys. Told only of a change.
     * @param {string[]} codes
     */
    _holdKeys(codes) {
        if (codes.length === this.keys.size && codes.every((c) => this.keys.has(c))) return;
        this.keys = new Set(codes);
        if (this._onKeys) this._onKeys(this.keys);
    }

    /** A short tick under the finger, unless the game's rumble has the motor. */
    tapHaptic() {
        if (this._vibrate && !this._rumbling) this._vibrate(10);
    }
}

/**
 * The controls a saved layout may name: everything drawn, the two pills, and
 * each stick's resting ring. The button that hides the controller is not one of
 * them: it follows the two pills it sits between.
 */
/**
 * The keys the left stick holds in WASD mode, by direction. They go by their
 * place on the keyboard: on an AZERTY host the one marked W is Z, as a game
 * reads it.
 */
export const WASD_KEYS = { up: 'KeyW', left: 'KeyA', down: 'KeyS', right: 'KeyD' };

/** How far the stick must go before WASD holds a key, as a share of its radius. */
const WASD_THRESHOLD = 0.3;
/**
 * Either side of a line of the cross, this many degrees hold both keys it
 * parts: the stick pushed between W and D walks forward and to the right.
 */
const WASD_DIAGONAL_DEG = 15;

/**
 * The keys a stick position holds in WASD mode: one quarter, or the two either
 * side of a line of the cross, or none near the middle.
 * @param {number} ax -1..1, right positive
 * @param {number} ay -1..1, down positive
 * @returns {string[]} codes from WASD_KEYS
 */
export function wasdFromStick(ax, ay) {
    if (Math.hypot(ax, ay) < WASD_THRESHOLD) return [];
    // 0° to the right, 90° down, as the screen goes.
    const deg = ((Math.atan2(ay, ax) * 180) / Math.PI + 360) % 360;
    const offAxis = Math.abs(((deg - 45 + 360) % 90) - 45);
    const near = (centre) => {
        const d = Math.abs(((deg - centre + 540) % 360) - 180);
        return d < 90;
    };
    const keys = [];
    if (offAxis > 45 - WASD_DIAGONAL_DEG) {
        // Within reach of a line: the two quarters it parts.
        if (near(270)) keys.push(WASD_KEYS.up);
        if (near(180)) keys.push(WASD_KEYS.left);
        if (near(90)) keys.push(WASD_KEYS.down);
        if (near(0)) keys.push(WASD_KEYS.right);
        return keys;
    }
    const quarter = Math.round(deg / 90) % 4;
    return [[WASD_KEYS.right, WASD_KEYS.down, WASD_KEYS.left, WASD_KEYS.up][quarter]];
}

/** Languages whose usual keyboard is AZERTY. */
const AZERTY_LANGUAGES = ['fr', 'fr-fr', 'fr-be', 'fr-lu', 'fr-mc'];

/**
 * The letters the WASD quarters wear: what the viewer's own keyboard has at
 * those places. The browser says it where it can (navigator.keyboard's layout
 * map); elsewhere, a French device is taken for AZERTY (ZQSD) and any other
 * for WASD.
 * @param {{ get: (code: string) => string|undefined }|null} layoutMap
 * @param {string} [language] navigator.language
 * @returns {Record<string, string>} code → letter
 */
export function wasdLabels(layoutMap, language = '') {
    const azerty = AZERTY_LANGUAGES.includes(String(language).toLowerCase());
    const fallback = azerty
        ? { KeyW: 'Z', KeyA: 'Q', KeyS: 'S', KeyD: 'D' }
        : { KeyW: 'W', KeyA: 'A', KeyS: 'S', KeyD: 'D' };
    /** @type {Record<string, string>} */
    const labels = {};
    for (const code of Object.values(WASD_KEYS)) {
        const own = layoutMap && typeof layoutMap.get === 'function' ? layoutMap.get(code) : '';
        labels[code] =
            typeof own === 'string' && own.length === 1 ? own.toUpperCase() : fallback[code];
    }
    return labels;
}

/**
 * What the controller is to the host: a pad, or a keyboard and a mouse — the
 * left stick then holds WASD, the right one turns the camera, each button
 * sends a key or a mouse button (touchPadKeyMap), and no pad is declared.
 */
export const TOUCH_PAD_PROFILES = ['pad', 'kbm'];

/**
 * The buttons a key can be given, by the name a saved map uses, in the order
 * an editor lists them: the shoulders, the cross, the face, the stick clicks
 * and the two pills.
 * @type {Array<[string, number]>}
 */
export const TOUCH_PAD_KEY_BUTTONS = [
    ['lt', PAD.LT],
    ['lb', PAD.LB],
    ['rb', PAD.RB],
    ['rt', PAD.RT],
    ['up', PAD.UP],
    ['down', PAD.DOWN],
    ['left', PAD.LEFT],
    ['right', PAD.RIGHT],
    ['a', PAD.A],
    ['b', PAD.B],
    ['x', PAD.X],
    ['y', PAD.Y],
    ['l3', PAD.L3],
    ['r3', PAD.R3],
    ['view', PAD.VIEW],
    ['menu', PAD.MENU],
];

/** A button's name in a key map, from its index; '' for one with no key. */
export function touchPadKeyButton(index) {
    const entry = TOUCH_PAD_KEY_BUTTONS.find(([, i]) => i === index);
    return entry ? entry[0] : '';
}

/**
 * The mouse buttons a button can press, as the host numbers them (1-based).
 * Their names sit among the key codes of a map.
 */
export const TOUCH_PAD_MOUSE_BUTTONS = { MouseLeft: 1, MouseMiddle: 2, MouseRight: 3 };

/** A button that sends nothing. */
export const TOUCH_PAD_NO_KEY = 'None';

/**
 * What each button sends in the keyboard and mouse profile until the viewer
 * says otherwise (18/12/2026): the weapons on the shoulders, the arrows on the
 * cross, jump, crouch, reload and use on the face, the two mouse buttons on the
 * stick clicks, Escape and Tab on the pills. Keys go by their place, as WASD's.
 */
export const TOUCH_PAD_DEFAULT_KEYS = Object.freeze({
    lt: 'Digit1',
    lb: 'Digit2',
    rb: 'Digit3',
    rt: 'Digit4',
    up: 'ArrowUp',
    down: 'ArrowDown',
    left: 'ArrowLeft',
    right: 'ArrowRight',
    a: 'Space',
    b: 'KeyC',
    x: 'KeyR',
    y: 'KeyE',
    l3: 'MouseRight',
    r3: 'MouseLeft',
    view: 'Tab',
    menu: 'Escape',
});

/**
 * What an editor offers in its list, in that order: nothing, the mouse, then
 * the keys a touch keyboard lacks first. A key pressed on a real keyboard may
 * be any other place (touchPadKeys keeps it).
 */
export const TOUCH_PAD_KEY_CHOICES = [
    TOUCH_PAD_NO_KEY,
    'MouseLeft',
    'MouseRight',
    'MouseMiddle',
    'Escape',
    'Tab',
    'Space',
    'Enter',
    'Backspace',
    'ShiftLeft',
    'ControlLeft',
    'AltLeft',
    'ArrowUp',
    'ArrowDown',
    'ArrowLeft',
    'ArrowRight',
    ...Array.from({ length: 10 }, (_, i) => 'Digit' + ((i + 1) % 10)),
    ...Array.from({ length: 26 }, (_, i) => 'Key' + String.fromCharCode(65 + i)),
    ...Array.from({ length: 12 }, (_, i) => 'F' + (i + 1)),
];

/** Windows virtual-key codes of the named keys among the choices. */
const NAMED_VK = {
    Escape: 0x1b,
    Tab: 0x09,
    Space: 0x20,
    Enter: 0x0d,
    Backspace: 0x08,
    ShiftLeft: 0x10,
    ControlLeft: 0x11,
    AltLeft: 0x12,
    ArrowLeft: 0x25,
    ArrowUp: 0x26,
    ArrowRight: 0x27,
    ArrowDown: 0x28,
};

/**
 * The Windows virtual-key code of a key the list offers, on a US keyboard, as
 * the stream's own table has it; 0 for any other (a key pressed on a real
 * keyboard: the stream's table answers for it).
 * @param {string} code
 */
export function touchPadKeyVk(code) {
    if (Object.hasOwn(NAMED_VK, code)) return NAMED_VK[code];
    let m = /^Key([A-Z])$/.exec(code);
    if (m) return m[1].charCodeAt(0);
    m = /^Digit(\d)$/.exec(code);
    if (m) return 0x30 + Number(m[1]);
    m = /^F(\d{1,2})$/.exec(code);
    if (m && Number(m[1]) >= 1 && Number(m[1]) <= 24) return 0x6f + Number(m[1]);
    return 0;
}

/** The shape of a key's place (KeyboardEvent.code), or of a mouse button's name. */
const KEY_CODE_RE = /^[A-Z][A-Za-z0-9]{1,23}$/;

/**
 * The viewer's own keys, cleaned: only the buttons whose key differs from
 * TOUCH_PAD_DEFAULT_KEYS, each a key's place, a mouse button or nothing. An
 * unknown button or a value no key has is dropped, and that button keeps its
 * default.
 * @param {any} raw
 * @returns {Record<string, string>}
 */
export function touchPadKeys(raw) {
    /** @type {Record<string, string>} */
    const out = {};
    if (!raw || typeof raw !== 'object') return out;
    for (const [name] of TOUCH_PAD_KEY_BUTTONS) {
        const code = raw[name];
        if (typeof code !== 'string' || !KEY_CODE_RE.test(code)) continue;
        if (code === TOUCH_PAD_DEFAULT_KEYS[name]) continue;
        out[name] = code;
    }
    return out;
}

/**
 * Every button's key: the defaults, with the viewer's own on top.
 * @param {Record<string, string>} [own] as touchPadKeys gives it
 * @returns {Record<string, string>}
 */
export function touchPadKeyMap(own = {}) {
    return { ...TOUCH_PAD_DEFAULT_KEYS, ...touchPadKeys(own) };
}

/** How fast the camera stick turns, as a share of its speed in 0.5.1 (1). */
export const TOUCH_PAD_CAMERA_MIN = 0.25;
export const TOUCH_PAD_CAMERA_MAX = 4;

export const TOUCH_PAD_CONTROLS = [
    'lt',
    'lb',
    'rt',
    'rb',
    'x',
    'y',
    'a',
    'b',
    'dpad',
    'l3',
    'r3',
    'view',
    'menu',
    'stick-left',
    'stick-right',
];

/** What a layout may start from; a viewer's own places are kept on top. */
export const TOUCH_PAD_PRESETS = ['default', 'left', 'compact'];

/**
 * The pads whose names the buttons can wear. Only the labels change: the host
 * is still told of an Xbox pad, and each button stays where an Xbox pad has it,
 * as the protocol sends buttons by place, not by name.
 */
export const TOUCH_PAD_STYLES = ['xbox', 'ps', 'switch'];

/** How small or large a moved control may get, on top of the size setting. */
const OVERRIDE_MIN = 0.8;
const OVERRIDE_MAX = 1.3;

/** Which of the two saved layouts a screen uses. */
export function layoutOrientation(width, height) {
    return height > width ? 'portrait' : 'landscape';
}

/**
 * The saved layout, cleaned: a preset and, per orientation, the controls the
 * viewer moved, as shares of the layer (`{ x, y, s }`, the centre of the drawn
 * control). Nothing a hand-edited or older save holds beyond that survives: an
 * unknown control, a coordinate off the screen or a size no editor offers is
 * dropped, and that control keeps the place the layout gives it.
 * @param {any} raw
 */
export function touchPadLayouts(raw) {
    const source = raw && typeof raw === 'object' ? raw : {};
    const clean = {};
    for (const orientation of ['landscape', 'portrait']) {
        const saved = source[orientation];
        const out = {};
        if (saved && typeof saved === 'object') {
            for (const id of TOUCH_PAD_CONTROLS) {
                const entry = saved[id];
                if (!entry || typeof entry !== 'object') continue;
                const { x, y } = entry;
                if (typeof x !== 'number' || !(x >= 0 && x <= 1)) continue;
                if (typeof y !== 'number' || !(y >= 0 && y <= 1)) continue;
                const s =
                    typeof entry.s === 'number' &&
                    entry.s >= OVERRIDE_MIN &&
                    entry.s <= OVERRIDE_MAX
                        ? entry.s
                        : 1;
                out[id] = { x, y, s };
            }
        }
        clean[orientation] = out;
    }
    return {
        preset: TOUCH_PAD_PRESETS.includes(source.preset) ? source.preset : 'default',
        landscape: clean.landscape,
        portrait: clean.portrait,
    };
}

/**
 * The size and see-through of a controller nobody has set (11/12/2026): a
 * little smaller and lighter than full, so more of the picture shows through.
 * A value already saved is never replaced by these.
 */
export const TOUCH_PAD_DEFAULT_SCALE = 0.85;
export const TOUCH_PAD_DEFAULT_OPACITY = 0.7;

/**
 * The controller's settings as saved (Settings → On-screen controller, per
 * device), with the defaults of a viewer who never opened them.
 * @param {Record<string, any>} [data]
 */
export function touchPadSettings(data = {}) {
    const within = (v, min, max, fallback) =>
        typeof v === 'number' && v >= min && v <= max ? v : fallback;
    return {
        mode: ['always', 'never'].includes(data.touch_pad_mode) ? data.touch_pad_mode : 'auto',
        scale: within(data.touch_pad_scale, 0.8, 1.4, TOUCH_PAD_DEFAULT_SCALE),
        opacity: within(data.touch_pad_opacity, 0.2, 1, TOUCH_PAD_DEFAULT_OPACITY),
        vibrate: data.touch_pad_vibrate !== false,
        outside: data.touch_pad_outside === 'ignore' ? 'ignore' : 'mouse',
        layout: touchPadLayouts(data.touch_pad_layout),
        style: TOUCH_PAD_STYLES.includes(data.touch_pad_style) ? data.touch_pad_style : 'xbox',
        // A device that had chosen WASD (0.5.1's touch_pad_left_stick) chose
        // this profile before it had a name.
        profile: TOUCH_PAD_PROFILES.includes(data.touch_pad_profile)
            ? data.touch_pad_profile
            : data.touch_pad_left_stick === 'wasd'
              ? 'kbm'
              : 'pad',
        keys: touchPadKeys(data.touch_pad_keys),
        camera: within(data.touch_pad_camera, TOUCH_PAD_CAMERA_MIN, TOUCH_PAD_CAMERA_MAX, 1),
    };
}

/**
 * Where the controls sit: on each side the buttons high and outside, the stick
 * low and inside, L3 and R3 in the bottom corners. These are the places and
 * proportions of GeForce NOW's controller, the one players of this kind of
 * stream already have in their thumbs, with the cross and the face buttons drawn
 * a little tighter. Upright, View, the toggle and Menu go to the top of the screen
 * and the rest gathers at the bottom, where the thumbs are. Pure, in the layer's
 * own pixels.
 *
 * A `button` control is a circle (`r`) or a box (`slack` widens what a finger can
 * hit beyond what is drawn); a `dpad` splits a disc of `reach` into eight
 * directions; a `stick` is a zone a floating stick starts in, with the place its
 * ring rests at when no one holds it. `toggle` is where the button that hides the
 * controller goes between View and Menu: it is not one of the pad's controls.
 *
 * `preset` and `overrides` are a viewer's own arrangement (`touchPadLayouts`):
 * the preset moves the whole thing first, then each moved control takes its
 * saved place as a share of the layer. With neither, the layout is exactly the
 * one above, which is what every screen and every setting is measured against.
 *
 * @param {{width: number, height: number, scale?: number,
 *          insets?: {top?: number, right?: number, bottom?: number, left?: number},
 *          preset?: string, overrides?: Record<string, {x: number, y: number, s: number}>|null}} opts
 */
export function layoutTouchPad({
    width: w,
    height: h,
    scale = 1,
    insets = {},
    preset = 'default',
    overrides = null,
}) {
    const short = Math.min(w, h);
    // A button's diameter. Past what fits, the scale gives way, so the two sides
    // never meet on a phone held upright.
    const d = Math.min(Math.max(40, Math.min(66, short * 0.158)) * scale, w / 7, h / 5.5);
    const edge = Math.max(8, d * 0.3);
    const left = Math.max(edge, insets.left || 0);
    const right = Math.max(edge, insets.right || 0);
    const gap = d * 0.15;
    const radius = d * 1.1;
    const restY = h - Math.max(8, d * 0.23, insets.bottom || 0) - radius;
    const toggleSize = Math.max(44, d * 0.76);
    // From the top of the shoulders to the bottom of the A button.
    const buttonsH = d * 4;
    const screenTop = Math.max(8, insets.top || 0);
    // Upright, with the height for it: the buttons right above the sticks.
    const lowered = restY - radius - gap - buttonsH;
    const stacked = h > w && lowered >= screenTop + toggleSize + gap;
    // Otherwise the part of the screen a landscape one has.
    const top = stacked ? lowered : Math.max(8, short * 0.08, insets.top || 0, h - w * 1.1);
    // Columns from each edge: the cross and the face buttons, a sliver apart on
    // their diagonals, and the shoulders in line with them.
    const pitch = d * 0.85;
    const fromLeft = (n) => left + d / 2 + n * pitch;
    const fromRight = (n) => w - right - d / 2 - n * pitch;
    const shouldersY = top + d / 2;
    const clusterY = shouldersY + d * 2.15;
    const controls = [];

    const round = (id, cx, cy, button) =>
        controls.push({
            id,
            kind: 'button',
            x: cx - d / 2,
            y: cy - d / 2,
            w: d,
            h: d,
            cx,
            cy,
            r: d * 0.62,
            buttons: [button],
        });

    round('lt', fromLeft(0), shouldersY, PAD.LT);
    round('lb', fromLeft(2), shouldersY, PAD.LB);
    round('rt', fromRight(0), shouldersY, PAD.RT);
    round('rb', fromRight(2), shouldersY, PAD.RB);

    round('y', fromRight(1), clusterY - pitch, PAD.Y);
    round('x', fromRight(2), clusterY, PAD.X);
    round('b', fromRight(0), clusterY, PAD.B);
    round('a', fromRight(1), clusterY + pitch, PAD.A);

    // The cross answers on a disc, not its box: a corner of the box lies under
    // the ring of the stick, where a thumb means the stick.
    const dpadCx = fromLeft(1);
    const dpadSize = pitch * 2 + d;
    controls.push({
        id: 'dpad',
        kind: 'dpad',
        x: dpadCx - dpadSize / 2,
        y: clusterY - dpadSize / 2,
        w: dpadSize,
        h: dpadSize,
        cx: dpadCx,
        cy: clusterY,
        reach: dpadSize / 2 + d * 0.05,
    });

    const cornerY = h - Math.max(8, d * 0.31, insets.bottom || 0) - d / 2;
    round('l3', fromLeft(0), cornerY, PAD.L3);
    round('r3', fromRight(0), cornerY, PAD.R3);

    // View, the toggle and Menu: at the top of the screen upright, else on top
    // between the shoulders, else below the cross when these leave them no room.
    const pillW = d * 1.03;
    const pillH = Math.max(34, d * 0.51);
    const roomOnTop = w / 2 - d * 1.28 - pillW / 2 >= Math.max(left, right) + pitch * 2 + d + gap;
    let middleY = clusterY + pitch + d / 2 + gap + toggleSize / 2;
    if (stacked) middleY = screenTop + toggleSize / 2;
    else if (roomOnTop) middleY = top + d * 0.25;
    const pill = (id, cx, button) =>
        controls.push({
            id,
            kind: 'button',
            pill: true,
            x: cx - pillW / 2,
            y: middleY - pillH / 2,
            w: pillW,
            h: pillH,
            slack: Math.max(0, (44 - pillH) / 2),
            buttons: [button],
        });
    pill('view', w / 2 - d * 1.28, PAD.VIEW);
    pill('menu', w / 2 + d * 1.28, PAD.MENU);

    // Stick zones: everything of each side that is not a button (hit-tested
    // after them), up to the centre strip, which stays the mouse's.
    const zoneTop = top + d;
    const zoneW = w * 0.42;
    const restInward = Math.min(left + d * 3.24, w / 2 - radius - gap);
    controls.push({
        id: 'stick-left',
        kind: 'stick',
        side: 'left',
        x: 0,
        y: zoneTop,
        w: zoneW,
        h: h - zoneTop,
        radius,
        restX: restInward,
        restY,
    });
    controls.push({
        id: 'stick-right',
        kind: 'stick',
        side: 'right',
        x: w - zoneW,
        y: zoneTop,
        w: zoneW,
        h: h - zoneTop,
        radius,
        restX: w - restInward,
        restY,
    });
    const toggle = {
        x: w / 2 - toggleSize / 2,
        y: middleY - toggleSize / 2,
        w: toggleSize,
        h: toggleSize,
    };
    return {
        d,
        radius,
        // Upright with the buttons right above the sticks: the picture then
        // has the screen above the shoulders to itself (pictureSeat).
        stacked,
        controls,
        toggle: tunedToggle({ controls, toggle, preset, overrides, w, h, d, left, right, insets }),
    };
}

/**
 * Free space kept between the picture and the shoulders: small, so the picture
 * sits as low as it can without touching them, clear of the row on top.
 */
export const PICTURE_ABOVE_SHOULDERS = 6;

/**
 * Where the picture goes on a phone held upright with the controller on
 * screen: right above the shoulders (LT, LB, RB, RT), not in the middle of the
 * screen where the controller covers half of it. Returned as the padding that
 * shrinks the area to exactly the picture's box, so whatever measures the
 * picture from its element follows. Null when the picture keeps the middle:
 * the controller not upright, or no picture yet.
 *
 * @param {{layout: {stacked?: boolean, controls: Array<{id: string, y: number}>}|null,
 *          width: number, height: number, pictureWidth: number, pictureHeight: number,
 *          gap?: number}} opts
 * @returns {{top: number, bottom: number}|null}
 */
export function pictureSeat({
    layout,
    width,
    height,
    pictureWidth,
    pictureHeight,
    gap = PICTURE_ABOVE_SHOULDERS,
}) {
    if (!layout || !layout.stacked) return null;
    if (!(width > 0 && height > 0 && pictureWidth > 0 && pictureHeight > 0)) return null;
    const shoulders = layout.controls.filter((c) => ['lt', 'lb', 'rt', 'rb'].includes(c.id));
    if (shoulders.length === 0) return null;
    // Moved by the viewer or not, the highest of them is the floor.
    const floor = Math.min(...shoulders.map((c) => c.y)) - gap;
    const shown = pictureHeight * Math.min(width / pictureWidth, height / pictureHeight);
    const top = Math.max(0, Math.floor(floor - shown));
    const bottom = Math.max(0, Math.ceil(height - floor));
    return top + bottom < height ? { top, bottom } : null;
}

/** The centre a control is drawn around, whichever way it was built. */
function centreOf(c) {
    return {
        x: c.cx !== undefined ? c.cx : c.x + c.w / 2,
        y: c.cy !== undefined ? c.cy : c.y + c.h / 2,
    };
}

/** A value kept between two bounds, which may have crossed on a narrow screen. */
function clampTo(v, min, max) {
    return min > max ? (min + max) / 2 : Math.min(max, Math.max(min, v));
}

/**
 * The toggle between View and Menu, moved with them; and before that, the
 * preset and the viewer's own places applied to the controls.
 *
 * With no preset and nothing moved, this returns `toggle` untouched: the
 * default layout is the one everything else is measured against.
 */
function tunedToggle({ controls, toggle, preset, overrides, w, h, d, left, right, insets }) {
    const moved = preset !== 'default' || (overrides && Object.keys(overrides).length > 0);
    if (!moved) return toggle;
    if (preset !== 'default') applyPreset(controls, preset, w, h);
    if (overrides) {
        applyOverrides(controls, overrides, {
            w,
            h,
            d,
            left,
            right,
            top: Math.max(8, insets.top || 0),
            bottom: Math.max(8, insets.bottom || 0),
        });
    }
    const view = controls.find((c) => c.id === 'view');
    const menu = controls.find((c) => c.id === 'menu');
    if (!view || !menu) return toggle;
    const size = toggle.w;
    const mid = (centreOf(view).x + centreOf(menu).x) / 2;
    return {
        x: clampTo(mid - size / 2, 0, w - size),
        y: clampTo(centreOf(view).y - size / 2, 0, h - size),
        w: size,
        h: toggle.h,
    };
}

/**
 * A preset's own arrangement, applied to the layout as built. `left` mirrors
 * everything a right-handed thumb reaches for; `compact` pulls the whole
 * arrangement a little inward and shrinks what it draws, for hands that cannot
 * reach the edges.
 *
 * A stick's zone goes with its ring in `left` (#65): the left stick is then
 * driven from the right of the screen, beside the cross, as on a pad held the
 * other way round. A zone left behind put each ring over the other stick's
 * zone, and a ring dragged in the editor jumped back across the screen.
 * `compact` keeps the zones where they are and only moves the rings' rest.
 */
function applyPreset(controls, preset, w, h) {
    if (preset === 'left') {
        for (const c of controls) {
            const centre = centreOf(c);
            const x = w - centre.x;
            if (c.kind === 'stick') c.restX = w - c.restX;
            c.x = x - c.w / 2;
            if (c.cx !== undefined) c.cx = x;
        }
    } else if (preset === 'compact') {
        const inward = (v, size) => size / 2 + (v - size / 2) * 0.88;
        for (const c of controls) {
            if (c.kind === 'stick') {
                c.restX = inward(c.restX, w);
                c.restY = inward(c.restY, h);
                continue;
            }
            const centre = centreOf(c);
            const reach = c.kind === 'dpad' ? c.reach - c.w / 2 : 0;
            const nw = c.w * 0.9;
            const nh = c.h * 0.9;
            const cx = inward(centre.x, w);
            const cy = inward(centre.y, h);
            c.w = nw;
            c.h = nh;
            c.x = cx - nw / 2;
            c.y = cy - nh / 2;
            if (c.cx !== undefined) {
                c.cx = cx;
                c.cy = cy;
            }
            if (c.kind === 'dpad') c.reach = nw / 2 + reach * 0.9;
        }
    }
}

/**
 * What the viewer moved: each control's centre as shares of the layer, and how
 * much bigger or smaller it was made. Everything stays where a thumb can reach
 * and where the safe areas leave room; a stick's ring stays inside its own zone,
 * or a thumb resting on it would be over the picture instead.
 */
function applyOverrides(controls, overrides, { w, h, d, left, right, top, bottom }) {
    for (const c of controls) {
        const o = overrides[c.id];
        if (!o) continue;
        const size = o.s;
        if (c.kind === 'stick') {
            c.restX = clampTo(
                o.x * w,
                Math.max(c.x + c.radius, left + c.radius),
                Math.min(c.x + c.w - c.radius, w - right - c.radius),
            );
            c.restY = clampTo(
                o.y * h,
                Math.max(c.y + c.radius, top + c.radius),
                Math.min(c.y + c.h - c.radius, h - bottom - c.radius),
            );
            continue;
        }
        const nw = c.w * size;
        const nh = c.h * size;
        const cx = clampTo(o.x * w, left + nw / 2, w - right - nw / 2);
        const cy = clampTo(o.y * h, top + nh / 2, h - bottom - nh / 2);
        c.w = nw;
        c.h = nh;
        c.x = cx - nw / 2;
        c.y = cy - nh / 2;
        if (c.kind === 'dpad') {
            c.cx = cx;
            c.cy = cy;
            // The cross answers a little past what it draws, as it always did.
            c.reach = nw / 2 + d * 0.05 * size;
        } else {
            if (c.cx !== undefined) {
                c.cx = cx;
                c.cy = cy;
            }
            // A round key's reach and a pill's slack follow what is drawn.
            if (c.r) c.r = nw * 0.62;
            if (c.pill) c.slack = Math.max(0, (44 - nh) / 2);
        }
    }
}

/** The buttons a dpad means under a finger, diagonals included. */
function dpadButtons(c, x, y) {
    const dx = x - c.cx;
    const dy = y - c.cy;
    // The middle says nothing: a thumb resting there presses no direction.
    if (Math.hypot(dx, dy) < c.w * 0.12) return [];
    const octant = Math.round(Math.atan2(dy, dx) / (Math.PI / 4));
    return {
        0: [PAD.RIGHT],
        1: [PAD.RIGHT, PAD.DOWN],
        2: [PAD.DOWN],
        3: [PAD.DOWN, PAD.LEFT],
        4: [PAD.LEFT],
        '-4': [PAD.LEFT],
        '-3': [PAD.LEFT, PAD.UP],
        '-2': [PAD.UP],
        '-1': [PAD.UP, PAD.RIGHT],
    }[octant];
}

function inBox(c, x, y) {
    const slack = c.slack || 0;
    return x >= c.x && x <= c.x + c.w && y >= c.y - slack && y <= c.y + c.h + slack;
}

/**
 * The buttons under a point: the nearest round one in reach, or the box or
 * cross the point is in. `[]` over the cross's dead middle, null elsewhere.
 * @param {Array<any>} controls
 * @param {number} x
 * @param {number} y
 * @returns {number[]|null}
 */
export function buttonsAt(controls, x, y) {
    let nearest = null;
    let best = Infinity;
    for (const c of controls) {
        if (c.kind !== 'button') continue;
        if (c.r) {
            const dist = Math.hypot(x - c.cx, y - c.cy);
            if (dist <= c.r && dist < best) {
                best = dist;
                nearest = c;
            }
        } else if (inBox(c, x, y)) {
            return c.buttons;
        }
    }
    if (nearest) return nearest.buttons;
    for (const c of controls) {
        if (c.kind === 'dpad' && Math.hypot(x - c.cx, y - c.cy) <= c.reach) {
            return dpadButtons(c, x, y);
        }
    }
    return null;
}

/**
 * The stick zone under a point, or null. Asked after buttonsAt: a finger coming
 * down on a button is a button, and only a touch starts a stick, never a slide.
 * @param {Array<any>} controls
 * @param {number} x
 * @param {number} y
 */
export function stickAt(controls, x, y) {
    for (const c of controls) {
        if (c.kind === 'stick' && inBox(c, x, y)) return c;
    }
    return null;
}
