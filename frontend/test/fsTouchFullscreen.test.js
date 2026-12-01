/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
/* global document, performance */
import { describe, it, expect, afterEach, vi } from 'vitest';
import { t } from '../js/i18n/i18n.js';
import { layoutTouchPad } from '../js/stream/TouchPadState.js';

// An iPad: iOS, a tablet, no landscape lock.
vi.mock('../js/util/BrowserDetect.js', async (importOriginal) => {
    const real = await importOriginal();
    return { ...real, IS_IOS: true, IS_TABLET: true, IS_MOBILE_OR_TABLET: true };
});

const { StreamView } = await import('../js/ui/StreamView.js');

/**
 * #62, iPad Chrome: the browser gives native fullscreen and takes it back at
 * once. The page stays as it was and says to tap Fullscreen again: the new
 * tap is a new gesture, and that one holds.
 */
function view({ landscape = true } = {}) {
    const root = document.createElement('div');
    root.innerHTML = `
        <div class="stream-header"></div>
        <div class="stream-canvas-area"></div>`;
    document.body.appendChild(root);
    const v = Object.create(StreamView.prototype);
    Object.assign(v, {
        _rootEl: root,
        _cssFullscreen: false,
        _touchFullscreen: false,
        _touchFsEnteredAt: 0,
        _fsExitAsked: false,
        _orientationSettleTimer: null,
        _quitting: false,
        _standby: false,
        _installHintShown: true,
        _hideFsHandle: false,
        _fsHandleEl: null,
        _fsBarTimer: null,
        _fsBarWired: false,
        _mobileFsBtn: null,
        _lastLandscape: true,
        _isDeviceLandscape: () => landscape,
        _showTransientHint: vi.fn(),
        _exitMobileFullscreen: vi.fn(),
        _updateMobileFsButtonVisibility: vi.fn(),
        _scheduleOrientationSync: vi.fn(),
    });
    return v;
}

/** document.fullscreenElement as a browser in fullscreen reports it. */
function inFullscreen() {
    Object.defineProperty(document, 'fullscreenElement', {
        configurable: true,
        get: () => document.documentElement,
    });
    document.exitFullscreen = vi.fn(() => Promise.resolve());
}

describe('a native fullscreen the browser takes back at once, on iOS', () => {
    afterEach(() => {
        vi.restoreAllMocks();
        vi.useRealTimers();
        delete document.fullscreenElement;
        delete document.exitFullscreen;
        document.body.innerHTML = '';
    });

    it('says to tap Fullscreen again, and does not fake a fullscreen', () => {
        const now = vi.spyOn(performance, 'now').mockReturnValue(1000);
        const v = view();
        v._enterTouchFullscreen();
        now.mockReturnValue(1500);
        v._leaveTouchFullscreen();
        expect(v._cssFullscreen).toBe(false);
        expect(v._rootEl.classList.contains('stream-css-fs')).toBe(false);
        expect(v._showTransientHint).toHaveBeenCalledWith(t('stream.fsDroppedHint'), 4000);
    });

    it('says nothing when fullscreen lasted', () => {
        const now = vi.spyOn(performance, 'now').mockReturnValue(1000);
        const v = view();
        v._enterTouchFullscreen();
        now.mockReturnValue(5000);
        v._leaveTouchFullscreen();
        expect(v._showTransientHint).not.toHaveBeenCalled();
    });

    it('says nothing when the page itself left fullscreen', () => {
        const now = vi.spyOn(performance, 'now').mockReturnValue(1000);
        const v = view();
        inFullscreen();
        v._enterTouchFullscreen();
        v._leaveNativeFullscreen();
        expect(document.exitFullscreen).toHaveBeenCalledTimes(1);
        now.mockReturnValue(1200);
        v._leaveTouchFullscreen();
        expect(v._showTransientHint).not.toHaveBeenCalled();
    });

    it('says nothing for a stream that is stopping', () => {
        const now = vi.spyOn(performance, 'now').mockReturnValue(1000);
        const v = view();
        v._enterTouchFullscreen();
        v._quitting = true;
        now.mockReturnValue(1100);
        v._leaveTouchFullscreen();
        expect(v._showTransientHint).not.toHaveBeenCalled();
    });

    it('stays fullscreen when the orientation read at entry says portrait', async () => {
        const v = view({ landscape: false });
        inFullscreen();
        v._holdLandscape();
        await Promise.resolve();
        await Promise.resolve();
        expect(v._exitMobileFullscreen).not.toHaveBeenCalled();
    });

    it('holds back a portrait read in the second after entry, and looks again after', () => {
        vi.useFakeTimers();
        const now = vi.spyOn(performance, 'now').mockReturnValue(1000);
        const v = view({ landscape: false });
        v._enterTouchFullscreen();
        now.mockReturnValue(1200);
        expect(v._syncOrientationState()).toBe(false);
        expect(v._exitMobileFullscreen).not.toHaveBeenCalled();
        expect(v._lastLandscape).toBe(true);
        vi.advanceTimersByTime(900);
        expect(v._scheduleOrientationSync).toHaveBeenCalledTimes(1);
        // Once that second is over, a real turn upright leaves fullscreen.
        now.mockReturnValue(2100);
        expect(v._syncOrientationState()).toBe(true);
        expect(v._exitMobileFullscreen).toHaveBeenCalledTimes(1);
    });
});

describe("the handle on an iPad, between iPadOS's dots and the controller (#62)", () => {
    afterEach(() => {
        document.body.innerHTML = '';
    });

    it('sits 29 px from the top of the page, with the controller or not', () => {
        for (const pad of [null, { isVisible: () => true, toggleRect: () => null }]) {
            const v = view();
            v._touchPadView = pad;
            v._enterCssFallbackFullscreen();
            expect(v._rootEl.querySelector('.stream-fs-handle').style.top).toBe('29px');
            document.body.innerHTML = '';
        }
    });

    // An iPad (1024×768: the button ~53 px down), and the
    // 11-inch and 12.9-inch iPads held sideways.
    for (const [width, height] of [
        [1024, 768],
        [1180, 820],
        [1366, 1024],
    ]) {
        it(`stays above the controller's round button on a ${width}×${height} iPad`, () => {
            const layout = layoutTouchPad({
                width,
                height,
                insets: { top: 20, bottom: 20, left: 0, right: 0 },
            });
            const button = layout.toggle;
            const v = view();
            v._touchPadView = { isVisible: () => true, toggleRect: () => button };
            const area = v._rootEl.querySelector('.stream-canvas-area');
            vi.spyOn(area, 'getBoundingClientRect').mockReturnValue(
                /** @type {DOMRect} */ ({ left: 0, top: 0, width, height }),
            );
            v._enterCssFallbackFullscreen();
            const handle = v._rootEl.querySelector('.stream-fs-handle');
            // Where the CSS then draws it: 44×20, centred, 29 px down.
            vi.spyOn(handle, 'getBoundingClientRect').mockReturnValue(
                /** @type {DOMRect} */ ({ left: width / 2 - 22, top: 29, width: 44, height: 20 }),
            );
            v._placeFsHandle();
            // At least 3 px clear of the button's top.
            expect(parseFloat(handle.style.top) + 20).toBeLessThanOrEqual(button.y - 3);
            // No overlap left to dodge: it stays centred.
            expect(handle.style.left).toBe('');
        });
    }
});

describe('the soft keyboard and fullscreen on iOS (#62)', () => {
    afterEach(() => {
        vi.restoreAllMocks();
        delete document.documentElement.requestFullscreen;
        document.body.innerHTML = '';
    });

    it('puts the keyboard away before asking, and says to try again when refused', async () => {
        const v = view();
        v._kbdVisible = true;
        v._hideVirtualKeyboard = vi.fn();
        document.documentElement.requestFullscreen = vi.fn(() => Promise.reject(new Error('no')));
        v._requestFullscreen();
        expect(v._hideVirtualKeyboard).toHaveBeenCalledTimes(1);
        expect(v._hideVirtualKeyboard.mock.invocationCallOrder[0]).toBeLessThan(
            document.documentElement.requestFullscreen.mock.invocationCallOrder[0],
        );
        await Promise.resolve();
        await Promise.resolve();
        expect(v._showTransientHint).toHaveBeenCalledWith(t('stream.fsRefusedHint'), 4000);
        expect(v._cssFullscreen).toBe(false);
    });

    it('lets the keyboard go on a turn', () => {
        const v = view({ landscape: false });
        v._kbdVisible = true;
        v._hideVirtualKeyboard = vi.fn();
        expect(v._syncOrientationState()).toBe(true);
        expect(v._hideVirtualKeyboard).toHaveBeenCalledTimes(1);
    });
});

describe('the keyboard button in native fullscreen on iOS (#62)', () => {
    afterEach(() => {
        vi.restoreAllMocks();
        delete document.fullscreenElement;
        delete document.exitFullscreen;
        document.body.innerHTML = '';
    });

    it('only leaves fullscreen: no focus, so the button stays dark', () => {
        const v = view();
        Object.defineProperty(document, 'fullscreenElement', {
            configurable: true,
            get: () => document.documentElement,
        });
        document.exitFullscreen = vi.fn(() => Promise.resolve());
        v._enterTouchFullscreen();
        v._kbdCapture = document.createElement('textarea');
        document.body.appendChild(v._kbdCapture);
        v._mouseAllowed = true;
        v._resetKbdCapture = () => {};
        const focus = vi.spyOn(v._kbdCapture, 'focus');
        v._showVirtualKeyboard();
        expect(document.exitFullscreen).toHaveBeenCalledTimes(1);
        expect(v._fsExitAsked).toBe(true);
        expect(focus).not.toHaveBeenCalled();
        // The page's own exit: no "the browser left" word when it ends.
        v._leaveTouchFullscreen();
        expect(v._showTransientHint).not.toHaveBeenCalled();
    });

    it('opens the keyboard out of fullscreen as before', () => {
        const v = view();
        v._kbdCapture = document.createElement('textarea');
        document.body.appendChild(v._kbdCapture);
        v._mouseAllowed = true;
        v._resetKbdCapture = () => {};
        const focus = vi.spyOn(v._kbdCapture, 'focus');
        v._showVirtualKeyboard();
        expect(focus).toHaveBeenCalledTimes(1);
    });
});
