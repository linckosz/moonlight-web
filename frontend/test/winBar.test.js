/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
/* global document, window, Event */
import { describe, it, expect, afterEach, vi } from 'vitest';
import { StreamView } from '../js/ui/StreamView.js';

/**
 * #83: with « Hide the header » ticked, out of fullscreen the stream starts
 * without its header, which gives its height back to the picture. The handle
 * at the top brings it down for 4 s, as in fullscreen (#62), unless the
 * settings hide the handle too: the combo then brings it. Left unticked, the
 * header stays above the picture; so it does in a window held upright showing
 * a picture lying down. The handle slides along the top and stays where it
 * was left.
 */
function view({ hideHeader = true, hideHandle = false, picture = [1920, 1080] } = {}) {
    const root = document.createElement('div');
    root.innerHTML = `
        <div class="stream-header"><button id="btn-stream-quit">Stop</button></div>
        <div class="stream-canvas-area"></div>`;
    document.body.appendChild(root);
    const v = Object.create(StreamView.prototype);
    Object.assign(v, {
        _rootEl: root,
        _cssFullscreen: false,
        _touchFullscreen: false,
        _winBar: false,
        _fsHandleSlid: false,
        _quitting: false,
        _installHintShown: true,
        _hideHeader: hideHeader,
        _hideFsHandle: hideHandle,
        _fsHandleEl: null,
        _fsBarTimer: null,
        _fsBarWired: false,
        _kbdVisible: false,
        _mobileFsBtn: null,
        _isDeviceLandscape: () => true,
        _showTransientHint: vi.fn(),
        _updateMobileFsButtonVisibility: () => {},
        _updateGamingOverlay: vi.fn(),
        _positionStatsOverlay: vi.fn(),
        _invalidateMediaRect: vi.fn(),
        _displayEl: () => null,
        _surfaceIntrinsic: () => picture,
    });
    return v;
}

/** The window's shape, as innerWidth/innerHeight report it. */
function windowSize(w, h) {
    vi.spyOn(window, 'innerWidth', 'get').mockReturnValue(w);
    vi.spyOn(window, 'innerHeight', 'get').mockReturnValue(h);
}

/** A pointer event jsdom can dispatch, with the fields the handle reads. */
function pointer(type, clientX) {
    const e = new Event(type, { bubbles: true, cancelable: true });
    Object.assign(e, { pointerId: 1, button: 0, clientX });
    return e;
}

/** A box for an element: jsdom lays nothing out. */
function box(el, left, width, height = 20) {
    el.getBoundingClientRect = () => ({
        left,
        top: 0,
        width,
        height,
        right: left + width,
        bottom: height,
        x: left,
        y: 0,
    });
}

describe('the handle out of fullscreen (#83)', () => {
    afterEach(() => {
        vi.useRealTimers();
        vi.restoreAllMocks();
        try {
            window.localStorage.clear();
        } catch (e) {
            /* no storage */
        }
        document.body.innerHTML = '';
    });

    it('starts with the header put away and a handle that brings it down', () => {
        windowSize(1280, 800);
        const v = view();
        v._syncWinBar();
        expect(v._rootEl.classList.contains('stream-win-bar')).toBe(true);
        const handle = v._rootEl.querySelector('.stream-fs-handle');
        expect(handle).not.toBeNull();
        handle.click();
        expect(v._fsBarShown()).toBe(true);
    });

    it('puts the header away again after 4 s', () => {
        vi.useFakeTimers();
        windowSize(1280, 800);
        const v = view();
        v._syncWinBar();
        v._showFsBar();
        vi.advanceTimersByTime(3900);
        expect(v._fsBarShown()).toBe(true);
        vi.advanceTimersByTime(200);
        expect(v._fsBarShown()).toBe(false);
    });

    for (const hideHandle of [false, true]) {
        it(`keeps the header above the picture when the settings leave it (handle hidden: ${hideHandle})`, () => {
            windowSize(1280, 800);
            const v = view({ hideHeader: false, hideHandle });
            v._syncWinBar();
            expect(v._rootEl.classList.contains('stream-win-bar')).toBe(false);
            expect(v._rootEl.querySelector('.stream-fs-handle')).toBeNull();
            expect(v._fsBarAllowed()).toBe(false);
        });
    }

    it('lets the combo only free the mouse when the header stays above the picture', () => {
        windowSize(1280, 800);
        const v = view({ hideHeader: false });
        v.inputEl = document.createElement('div');
        // jsdom has no pointer lock: the mouse as a locked page holds it.
        Object.defineProperty(document, 'pointerLockElement', {
            value: v.inputEl,
            configurable: true,
        });
        const exit = vi.fn();
        Object.defineProperty(document, 'exitPointerLock', { value: exit, configurable: true });
        try {
            v._syncWinBar();
            v._bringHeaderDown();
            expect(exit).toHaveBeenCalledTimes(1);
            expect(v._fsBarShown()).toBe(false);
        } finally {
            delete document.pointerLockElement;
            delete document.exitPointerLock;
        }
    });

    it('puts the header away with no handle when the settings hide both', () => {
        windowSize(1280, 800);
        const v = view({ hideHandle: true });
        v._syncWinBar();
        expect(v._rootEl.classList.contains('stream-win-bar')).toBe(true);
        expect(v._rootEl.querySelector('.stream-fs-handle')).toBeNull();
        // The combo brings it down.
        v._bringHeaderDown();
        expect(v._fsBarShown()).toBe(true);
    });

    it('keeps the header in a window held upright that shows a picture lying down', () => {
        windowSize(390, 844);
        const v = view({ picture: [1920, 1080] });
        v._syncWinBar();
        expect(v._rootEl.classList.contains('stream-win-bar')).toBe(false);
    });

    it('puts it away in a window held upright that shows a picture standing up', () => {
        windowSize(390, 844);
        const v = view({ picture: [1080, 1920] });
        v._syncWinBar();
        expect(v._rootEl.classList.contains('stream-win-bar')).toBe(true);
    });

    it('takes a picture of unknown size for one lying down', () => {
        windowSize(390, 844);
        const v = view({ picture: [0, 0] });
        v._syncWinBar();
        expect(v._rootEl.classList.contains('stream-win-bar')).toBe(false);
    });

    it('follows the window when it turns', () => {
        windowSize(1280, 800);
        const v = view();
        v._syncWinBar();
        expect(v._winBar).toBe(true);
        vi.restoreAllMocks();
        windowSize(800, 1280);
        v._syncWinBar();
        expect(v._winBar).toBe(false);
        expect(v._rootEl.classList.contains('stream-win-bar')).toBe(false);
    });

    it('lets the header go when the window brings it back while it is down', () => {
        windowSize(1280, 800);
        const v = view();
        v._syncWinBar();
        v._showFsBar();
        vi.restoreAllMocks();
        windowSize(800, 1280);
        v._syncWinBar();
        expect(v._fsBarShown()).toBe(false);
    });

    it('gives way to fullscreen, and comes back when it ends', () => {
        windowSize(1280, 800);
        const v = view();
        v._syncWinBar();
        v._enterCssFallbackFullscreen();
        expect(v._winBar).toBe(false);
        expect(v._rootEl.classList.contains('stream-win-bar')).toBe(false);
        expect(v._fsBarAllowed()).toBe(true);
        v._exitCssFallbackFullscreen();
        expect(v._winBar).toBe(true);
        expect(v._rootEl.classList.contains('stream-win-bar')).toBe(true);
    });

    it('measures the picture again when the header comes or goes', () => {
        windowSize(1280, 800);
        const v = view();
        v._syncWinBar();
        expect(v._invalidateMediaRect).toHaveBeenCalledTimes(1);
        expect(v._updateGamingOverlay).toHaveBeenCalled();
        v._syncWinBar();
        expect(v._invalidateMediaRect).toHaveBeenCalledTimes(1);
    });
});

describe('sliding the handle along the top (#83)', () => {
    afterEach(() => {
        vi.restoreAllMocks();
        try {
            window.localStorage.clear();
        } catch (e) {
            /* no storage */
        }
        document.body.innerHTML = '';
    });

    function slidable() {
        windowSize(1280, 800);
        const v = view();
        v._syncWinBar();
        const handle = v._rootEl.querySelector('.stream-fs-handle');
        const area = v._rootEl.querySelector('.stream-canvas-area');
        box(area, 0, 1000, 600);
        box(handle, 478, 44);
        handle.setPointerCapture = () => {};
        return { v, handle, area };
    }

    it('slides with the pointer and stays where it was left', () => {
        const { v, handle } = slidable();
        handle.dispatchEvent(pointer('pointerdown', 500));
        handle.dispatchEvent(pointer('pointermove', 700));
        expect(handle.style.left).toBe('700px');
        box(handle, 678, 44);
        handle.dispatchEvent(pointer('pointerup', 700));
        expect(window.localStorage.getItem('mw.fsHandleX')).toBe('0.7');
        // The click that ends the slide does not bring the header down.
        handle.click();
        expect(v._fsBarShown()).toBe(false);
        // The next tap does.
        handle.click();
        expect(v._fsBarShown()).toBe(true);
    });

    it('takes a small wobble for a tap', () => {
        const { v, handle } = slidable();
        handle.dispatchEvent(pointer('pointerdown', 500));
        handle.dispatchEvent(pointer('pointermove', 503));
        handle.dispatchEvent(pointer('pointerup', 503));
        expect(handle.style.left).toBe('');
        expect(window.localStorage.getItem('mw.fsHandleX')).toBeNull();
        handle.click();
        expect(v._fsBarShown()).toBe(true);
    });

    it('never leaves the picture area', () => {
        const { handle } = slidable();
        handle.dispatchEvent(pointer('pointerdown', 500));
        handle.dispatchEvent(pointer('pointermove', 5000));
        expect(handle.style.left).toBe('978px');
        handle.dispatchEvent(pointer('pointermove', -5000));
        expect(handle.style.left).toBe('22px');
    });

    it('comes back where it was left, inside the area', () => {
        const { v, handle } = slidable();
        window.localStorage.setItem('mw.fsHandleX', '0.25');
        v._placeFsHandle();
        expect(handle.style.left).toBe('250px');
        window.localStorage.setItem('mw.fsHandleX', '1');
        v._placeFsHandle();
        expect(handle.style.left).toBe('978px');
    });

    it('goes back to the centre for a stored place it cannot read', () => {
        const { v, handle } = slidable();
        for (const bad of ['-0.5', '3', 'abc', '']) {
            window.localStorage.setItem('mw.fsHandleX', bad);
            v._placeFsHandle();
            expect(handle.style.left).toBe('');
        }
    });
});
