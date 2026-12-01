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
