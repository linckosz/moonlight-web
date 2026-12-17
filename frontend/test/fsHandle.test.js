/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
/* global document, performance, Event */
import { describe, it, expect, afterEach, vi } from 'vitest';
import { StreamView } from '../js/ui/StreamView.js';
import { gestureRows } from '../js/util/shortcutsHelp.js';
import { t } from '../js/i18n/i18n.js';

/**
 * #62: in CSS fullscreen (iOS) the header is gone. A handle at the top, or a
 * three-finger tap, brings it down for 4 s; a second three-finger tap while it
 * is there opens the keyboard.
 */
function view({ hideHandle = false } = {}) {
    const root = document.createElement('div');
    root.innerHTML = `
        <div class="stream-header"><button id="btn-stream-quit">Stop</button></div>
        <div class="stream-canvas-area"></div>`;
    document.body.appendChild(root);
    const v = Object.create(StreamView.prototype);
    Object.assign(v, {
        _rootEl: root,
        _cssFullscreen: false,
        _quitting: false,
        _installHintShown: true,
        _hideFsHandle: hideHandle,
        _fsHandleEl: null,
        _fsBarTimer: null,
        _fsBarWired: false,
        _kbdVisible: false,
        _mobileFsBtn: null,
        _isDeviceLandscape: () => true,
        _showTransientHint: vi.fn(),
        _toggleVirtualKeyboard: vi.fn(),
    });
    return v;
}

/** A clean three-finger tap, as handleTouchEnd sees its last finger leave. */
function threeFingerTap(v) {
    Object.assign(v, {
        _touchActive: true,
        _touchMaxFingers: 3,
        _touchMoved: false,
        _touchDragging: false,
        _touchStartTime: performance.now(),
        _touchStartX: 10,
        _touchStartY: 10,
        _scrollSamples: [],
        _panSamples: [],
        _touchPadAvailable: () => false,
        _clearLongPress() {},
    });
    const target = document.createElement('div');
    v.handleTouchEnd({
        type: 'touchend',
        target,
        touches: [],
        changedTouches: [{ clientX: 10, clientY: 10 }],
        preventDefault() {},
    });
}

describe('the CSS-fullscreen way back to the header', () => {
    afterEach(() => {
        vi.useRealTimers();
        document.body.innerHTML = '';
    });

    it('puts a handle at the top that brings the header down', () => {
        const v = view();
        v._enterCssFallbackFullscreen();
        const handle = v._rootEl.querySelector('.stream-fs-handle');
        expect(handle).not.toBeNull();
        handle.click();
        expect(v._fsBarShown()).toBe(true);
    });

    it('leaves the handle out when the settings hide it', () => {
        const v = view({ hideHandle: true });
        v._enterCssFallbackFullscreen();
        expect(v._rootEl.querySelector('.stream-fs-handle')).toBeNull();
    });

    it('shows the header at the first three-finger tap, the keyboard at the next', () => {
        vi.useFakeTimers();
        const v = view();
        v._enterCssFallbackFullscreen();
        threeFingerTap(v);
        expect(v._fsBarShown()).toBe(true);
        expect(v._toggleVirtualKeyboard).not.toHaveBeenCalled();
        threeFingerTap(v);
        expect(v._toggleVirtualKeyboard).toHaveBeenCalledTimes(1);
    });

    it('opens the keyboard at once out of fullscreen, as before', () => {
        const v = view();
        threeFingerTap(v);
        expect(v._toggleVirtualKeyboard).toHaveBeenCalledTimes(1);
        expect(v._fsBarShown()).toBe(false);
    });

    it('puts the header away after 4 s, and a press in it gives 4 s more', () => {
        vi.useFakeTimers();
        const v = view();
        v._enterCssFallbackFullscreen();
        v._showFsBar();
        vi.advanceTimersByTime(3000);
        v._rootEl.querySelector('.stream-header').dispatchEvent(new Event('pointerdown'));
        vi.advanceTimersByTime(3000);
        expect(v._fsBarShown()).toBe(true);
        vi.advanceTimersByTime(1100);
        expect(v._fsBarShown()).toBe(false);
    });

    it('keeps the header while the keyboard is up', () => {
        vi.useFakeTimers();
        const v = view();
        v._enterCssFallbackFullscreen();
        v._showFsBar();
        v._kbdVisible = true;
        vi.advanceTimersByTime(9000);
        expect(v._fsBarShown()).toBe(true);
        v._kbdVisible = false;
        vi.advanceTimersByTime(4100);
        expect(v._fsBarShown()).toBe(false);
    });

    /** @param {string} type @param {string} pointerType */
    const pointer = (type, pointerType) => Object.assign(new Event(type), { pointerType });

    it('keeps the header while the mouse is over it, and puts it away 4 s after it leaves', () => {
        vi.useFakeTimers();
        const v = view();
        v._enterCssFallbackFullscreen();
        v._showFsBar();
        const header = v._rootEl.querySelector('.stream-header');
        header.dispatchEvent(pointer('pointerenter', 'mouse'));
        vi.advanceTimersByTime(9000);
        expect(v._fsBarShown()).toBe(true);
        header.dispatchEvent(pointer('pointerleave', 'mouse'));
        vi.advanceTimersByTime(3000);
        expect(v._fsBarShown()).toBe(true);
        vi.advanceTimersByTime(1100);
        expect(v._fsBarShown()).toBe(false);
    });

    it('lets a finger on the header hold nothing', () => {
        vi.useFakeTimers();
        const v = view();
        v._enterCssFallbackFullscreen();
        v._showFsBar();
        v._rootEl.querySelector('.stream-header').dispatchEvent(pointer('pointerenter', 'touch'));
        vi.advanceTimersByTime(4100);
        expect(v._fsBarShown()).toBe(false);
    });

    it('lets the header go when fullscreen ends', () => {
        const v = view();
        v._updateMobileFsButtonVisibility = () => {};
        v._enterCssFallbackFullscreen();
        v._showFsBar();
        v._exitCssFallbackFullscreen();
        expect(v._fsBarShown()).toBe(false);
    });

    it('labels the header button as the way out while fullscreen lasts', () => {
        const v = view();
        const btn = document.createElement('button');
        btn.innerHTML = '<span class="fs-label"></span>';
        v._mobileFsBtn = btn;
        v._updateGamingOverlay = () => {};
        v._positionStatsOverlay = () => {};
        v._enterCssFallbackFullscreen();
        expect(btn.querySelector('.fs-label').textContent).toBe(t('stream.exitFullscreen'));
        expect(btn.title).toBe(t('stream.exitFullscreen'));
        v._exitCssFallbackFullscreen();
        expect(btn.querySelector('.fs-label').textContent).toBe(t('stream.fullscreen'));
        expect(btn.title).toBe(t('stream.enterFullscreen'));
    });

    it('names the three-finger tap that brings the controls', () => {
        for (const touchScreen of [false, true]) {
            const row = gestureRows(touchScreen).find((r) => r[0] === 'stream.tcControls');
            expect(row[1]).toBe('stream.tcControlsVal');
        }
    });
});

describe('the header sliding down and back up', () => {
    afterEach(() => {
        vi.useRealTimers();
        vi.unstubAllGlobals();
        document.body.innerHTML = '';
    });

    /** A CSS-fullscreen view whose header was brought down, then put away. */
    function putAway() {
        const v = view();
        v._updateMobileFsButtonVisibility = () => {};
        v._enterCssFallbackFullscreen();
        v._showFsBar();
        v._hideFsBar();
        return v;
    }

    const sliding = (v) => v._rootEl.classList.contains('stream-fs-bar-out');

    it('goes up at the end of its slide, not at the end of one inside it', () => {
        const v = putAway();
        const header = v._rootEl.querySelector('.stream-header');
        expect(v._fsBarShown()).toBe(false);
        expect(sliding(v)).toBe(true);
        const inner = document.createElement('span');
        header.appendChild(inner);
        inner.dispatchEvent(new Event('animationend', { bubbles: true }));
        expect(sliding(v)).toBe(true);
        header.dispatchEvent(new Event('animationend'));
        expect(sliding(v)).toBe(false);
    });

    it('is gone a little after its slide even if the end is never reported', () => {
        vi.useFakeTimers();
        const v = putAway();
        vi.advanceTimersByTime(299);
        expect(sliding(v)).toBe(true);
        vi.advanceTimersByTime(1);
        expect(sliding(v)).toBe(false);
    });

    it('comes back down at once when called back on its way up', () => {
        vi.useFakeTimers();
        const v = putAway();
        v._showFsBar();
        expect(sliding(v)).toBe(false);
        expect(v._fsBarShown()).toBe(true);
        vi.advanceTimersByTime(300);
        expect(v._fsBarShown()).toBe(true);
    });

    it('is gone at once when fullscreen ends on its way up', () => {
        const v = putAway();
        v._exitCssFallbackFullscreen();
        expect(sliding(v)).toBe(false);
    });

    /** A finger on the header, from (x0, y0) to (x1, y1). */
    function swipe(v, x0, y0, x1, y1) {
        const header = v._rootEl.querySelector('.stream-header');
        const touch = (x, y) => ({ clientX: x, clientY: y });
        header.dispatchEvent(
            Object.assign(new Event('touchstart'), {
                touches: [touch(x0, y0)],
                changedTouches: [touch(x0, y0)],
            }),
        );
        header.dispatchEvent(
            Object.assign(new Event('touchend'), {
                touches: [],
                changedTouches: [touch(x1, y1)],
            }),
        );
    }

    /** A CSS-fullscreen view whose header is down. */
    function down() {
        const v = view();
        v._enterCssFallbackFullscreen();
        v._showFsBar();
        return v;
    }

    it('goes away when a finger slides up on it', () => {
        const v = down();
        swipe(v, 200, 50, 205, 10);
        expect(v._fsBarShown()).toBe(false);
        expect(sliding(v)).toBe(true);
    });

    it('stays for a short slide, or one more sideways than up', () => {
        const v = down();
        swipe(v, 200, 50, 200, 25);
        expect(v._fsBarShown()).toBe(true);
        swipe(v, 200, 50, 260, 10);
        expect(v._fsBarShown()).toBe(true);
    });

    it('stays for a slide up while one of its menus is open', () => {
        const v = down();
        const menu = document.createElement('button');
        menu.setAttribute('aria-expanded', 'true');
        v._rootEl.querySelector('.stream-header').appendChild(menu);
        swipe(v, 200, 50, 200, 0);
        expect(v._fsBarShown()).toBe(true);
    });

    it('does not slide when the user asks for less motion', () => {
        vi.stubGlobal('matchMedia', (q) => ({
            matches: q.includes('prefers-reduced-motion'),
            addEventListener() {},
            removeEventListener() {},
        }));
        const v = putAway();
        expect(v._fsBarShown()).toBe(false);
        expect(sliding(v)).toBe(false);
    });
});

describe('the way back to the header in native fullscreen on a touch screen (#62)', () => {
    afterEach(() => {
        vi.useRealTimers();
        document.body.innerHTML = '';
    });

    it('puts the same handle at the top, and it brings the header down', () => {
        const v = view();
        v._enterTouchFullscreen();
        expect(v._rootEl.classList.contains('stream-touch-fs')).toBe(true);
        const handle = v._rootEl.querySelector('.stream-fs-handle');
        expect(handle).not.toBeNull();
        handle.click();
        expect(v._fsBarShown()).toBe(true);
    });

    it('brings the header down at the first three-finger tap', () => {
        vi.useFakeTimers();
        const v = view();
        v._enterTouchFullscreen();
        threeFingerTap(v);
        expect(v._fsBarShown()).toBe(true);
        expect(v._toggleVirtualKeyboard).not.toHaveBeenCalled();
    });

    it('says once where the header went when the settings hide the handle', () => {
        const v = view({ hideHandle: true });
        v._enterTouchFullscreen();
        expect(v._rootEl.querySelector('.stream-fs-handle')).toBeNull();
        expect(v._showTransientHint).toHaveBeenCalledWith(t('stream.fsThreeFingerHint'), 4000);
    });

    it('lets the header and the handle go when fullscreen ends', () => {
        const v = view();
        // A window that keeps its header out of fullscreen (#83, winBar.test.js).
        v._winBarWanted = () => false;
        v._enterTouchFullscreen();
        v._showFsBar();
        v._leaveTouchFullscreen();
        expect(v._rootEl.classList.contains('stream-touch-fs')).toBe(false);
        expect(v._fsBarShown()).toBe(false);
        v._showFsBar();
        expect(v._fsBarShown()).toBe(false);
    });

    it('leaves a standby view alone', () => {
        const v = view();
        v._standby = true;
        v._enterTouchFullscreen();
        expect(v._rootEl.classList.contains('stream-touch-fs')).toBe(false);
    });
});

describe('the header brought down, laid out as out of fullscreen (#62)', () => {
    afterEach(() => {
        vi.useRealTimers();
        vi.restoreAllMocks();
        document.body.innerHTML = '';
    });

    it('lays the header out again when it comes down and when it goes up', () => {
        vi.useFakeTimers();
        const v = view();
        v._updateGamingOverlay = vi.fn();
        v._enterCssFallbackFullscreen();
        v._showFsBar();
        expect(v._updateGamingOverlay).toHaveBeenCalledTimes(1);
        vi.advanceTimersByTime(4100);
        expect(v._fsBarShown()).toBe(false);
        expect(v._updateGamingOverlay).toHaveBeenCalledTimes(2);
    });

    it('counts the button as laid out there, with the volume, but keeps the reminder off it', () => {
        const v = view();
        const fsBtn = document.createElement('button');
        fsBtn.style.display = 'none'; // as fullscreen leaves it inline
        v._rootEl.querySelector('.stream-header').appendChild(fsBtn);
        vi.spyOn(fsBtn, 'getBoundingClientRect').mockReturnValue(
            /** @type {DOMRect} */ ({
                left: 300,
                right: 400,
                top: 4,
                bottom: 34,
                width: 100,
                height: 30,
            }),
        );
        const vol = document.createElement('div');
        vol.hidden = true;
        v._rootEl.querySelector('.stream-header').appendChild(vol);
        const reminder = document.createElement('div');
        reminder.className = 'visible';
        Object.assign(v, {
            _mobileFsBtn: fsBtn,
            _volumeCtl: vol,
            _micBtn: null,
            _gamingOverlay: reminder,
            _fitGamingHelpers: vi.fn(() => 0),
        });
        v._enterCssFallbackFullscreen();
        // Up: the button is not laid out, the volume stays hidden.
        expect(v._positionGamingOverlay()).toBe(false);
        expect(vol.hidden).toBe(true);
        // Down: laid out as out of fullscreen, the reminder not docked.
        v._rootEl.classList.add('stream-fs-bar');
        expect(v._positionGamingOverlay()).toBe(false);
        expect(vol.hidden).toBe(false);
        expect(v._fitGamingHelpers).toHaveBeenCalled();
    });
});

describe("the handle, never on the controller's round button (#62)", () => {
    afterEach(() => {
        vi.restoreAllMocks();
        document.body.innerHTML = '';
    });

    /**
     * A 1024-px-wide area, the handle drawn at the top (44×20 at handleLeft,2:
     * the centre by default), and the controller's round button at `button`,
     * or no controller.
     */
    function onScreen(button, handleLeft = 490) {
        const v = view();
        const area = v._rootEl.querySelector('.stream-canvas-area');
        vi.spyOn(area, 'getBoundingClientRect').mockReturnValue(
            /** @type {DOMRect} */ ({ left: 0, top: 0, width: 1024, height: 768 }),
        );
        if (button) v._touchPadView = { isVisible: () => true, toggleRect: () => button };
        v._enterCssFallbackFullscreen();
        const handle = v._rootEl.querySelector('.stream-fs-handle');
        vi.spyOn(handle, 'getBoundingClientRect').mockReturnValue(
            /** @type {DOMRect} */ ({ left: handleLeft, top: 2, width: 44, height: 20 }),
        );
        v._placeFsHandle();
        return handle;
    }

    /**
     * The same on a phone held sideways, 844×390: the tab drawn at 20 (CSS
     * `.is-phone`), centred, its tap area 64×44 from its own top, at 20. The
     * controller's round button at `button`, its other controls `controls`.
     */
    function onPhone(button, controls = []) {
        const v = view();
        const area = v._rootEl.querySelector('.stream-canvas-area');
        vi.spyOn(area, 'getBoundingClientRect').mockReturnValue(
            /** @type {DOMRect} */ ({ left: 0, top: 0, width: 844, height: 390 }),
        );
        if (button) {
            v._touchPadView = {
                isVisible: () => true,
                toggleRect: () => button,
                lastLayout: () => ({ controls }),
            };
        }
        v._enterCssFallbackFullscreen();
        const handle = v._rootEl.querySelector('.stream-fs-handle');
        vi.spyOn(handle, 'getBoundingClientRect').mockReturnValue(
            /** @type {DOMRect} */ ({ left: 400, top: 20, width: 44, height: 20 }),
        );
        handle.classList.add('is-phone');
        v._placeFsHandle();
        return handle;
    }

    it('is drawn lower only on a phone', () => {
        expect(onScreen(null).classList.contains('is-phone')).toBe(false);
    });

    it('on a phone, keeps its place with no controller', () => {
        const handle = onPhone(null);
        expect(handle.style.top).toBe('');
        expect(handle.style.left).toBe('');
    });

    it('on a phone, keeps its place when the controller is elsewhere', () => {
        const handle = onPhone({ x: 100, y: 23, w: 47, h: 47 }, [
            { x: 300, y: 25, w: 63, h: 34, slack: 5 },
        ]);
        expect(handle.style.top).toBe('');
        expect(handle.style.left).toBe('');
    });

    it('on a phone, its tap area starts at 20: a control above that leaves it alone', () => {
        // A box from 0 to 20, right over the tab: it ends where the tap area starts.
        const handle = onPhone({ x: 100, y: 23, w: 47, h: 47 }, [{ x: 400, y: 0, w: 40, h: 20 }]);
        expect(handle.style.top).toBe('');
        expect(handle.style.left).toBe('');
        // One that reaches 21 does cover it: the tab goes down below it.
        const lower = onPhone({ x: 100, y: 23, w: 47, h: 47 }, [{ x: 400, y: 0, w: 40, h: 21 }]);
        expect(lower.style.top).toBe(`${21 + 6}px`);
    });

    it('on a phone, goes down below the round button, still in the middle', () => {
        // The round button ends at 70: the tap area starts 6 below it.
        const handle = onPhone({ x: 398, y: 23, w: 47, h: 47 });
        expect(handle.style.top).toBe(`${70 + 6}px`);
        expect(handle.style.left).toBe('');
    });

    it('on a phone, counts what a control takes beyond what is drawn', () => {
        // A pill under the tap area, reaching 5 further than drawn.
        const handle = onPhone({ x: 100, y: 23, w: 47, h: 47 }, [
            { x: 380, y: 60, w: 63, h: 34, slack: 5 },
        ]);
        expect(handle.style.top).toBe(`${60 + 34 + 5 + 6}px`);
    });

    it('on a phone, goes on down past a control met on the way', () => {
        // Below the round button it meets a box from 80 to 110: below that too.
        const handle = onPhone({ x: 398, y: 23, w: 47, h: 47 }, [{ x: 400, y: 80, w: 40, h: 30 }]);
        expect(handle.style.top).toBe(`${110 + 6}px`);
        expect(handle.style.left).toBe('');
    });

    it('keeps its place with no controller', () => {
        const handle = onScreen(null);
        expect(handle.style.left).toBe('');
    });

    it('keeps its place when the button is elsewhere', () => {
        const handle = onScreen({ x: 480, y: 60, w: 64, h: 64 });
        expect(handle.style.left).toBe('');
    });

    it('goes beside the button, on its left, when it would cover it', () => {
        const handle = onScreen({ x: 480, y: 0, w: 64, h: 64 });
        expect(handle.style.left).toBe(`${480 - 6 - 22}px`);
    });

    it('goes on its right when there is no room on its left', () => {
        const handle = onScreen({ x: 20, y: 0, w: 64, h: 64 }, 30);
        expect(handle.style.left).toBe(`${20 + 64 + 6 + 22}px`);
    });

    it('is placed again when the controller moves its button', () => {
        const v = view();
        v._enterCssFallbackFullscreen();
        v._placeFsHandle = vi.fn();
        v._touchPadHandle = document.createElement('button');
        v._touchPadPref = () => 1;
        v._placeTouchPadHandle();
        expect(v._placeFsHandle).toHaveBeenCalledTimes(1);
    });
});

describe('the way back to the header in native fullscreen on a computer', () => {
    /** document.fullscreenElement as a browser in fullscreen reports it, or not. */
    function fullscreen(on) {
        Object.defineProperty(document, 'fullscreenElement', {
            configurable: true,
            get: () => (on ? document.documentElement : null),
        });
    }

    afterEach(() => {
        delete document.fullscreenElement;
        vi.useRealTimers();
        document.body.innerHTML = '';
    });

    it('puts the handle at the top, and it brings the header down', () => {
        const v = view();
        fullscreen(true);
        v._syncDeskFullscreen();
        expect(v._rootEl.classList.contains('stream-desk-fs')).toBe(true);
        const handle = v._rootEl.querySelector('.stream-fs-handle');
        expect(handle).not.toBeNull();
        handle.click();
        expect(v._fsBarShown()).toBe(true);
    });

    it('says the combo on the handle in mouse gaming mode, and the combo brings the header down', () => {
        const v = view();
        v._gamingMode = true;
        fullscreen(true);
        v._syncDeskFullscreen();
        const handle = v._rootEl.querySelector('.stream-fs-handle');
        expect(handle.classList.contains('is-pill')).toBe(true);
        expect(handle.textContent).toContain('H');
        v._bringHeaderDown();
        expect(v._fsBarShown()).toBe(true);
    });

    it('lets the header and the handle go when fullscreen ends', () => {
        const v = view();
        v._winBarWanted = () => false;
        fullscreen(true);
        v._syncDeskFullscreen();
        v._showFsBar();
        fullscreen(false);
        v._syncDeskFullscreen();
        expect(v._rootEl.classList.contains('stream-desk-fs')).toBe(false);
        expect(v._fsBarShown()).toBe(false);
        v._showFsBar();
        expect(v._fsBarShown()).toBe(false);
    });

    it('does nothing out of fullscreen', () => {
        const v = view();
        fullscreen(false);
        v._syncDeskFullscreen();
        expect(v._rootEl.classList.contains('stream-desk-fs')).toBe(false);
        expect(v._rootEl.querySelector('.stream-fs-handle')).toBeNull();
    });
});
