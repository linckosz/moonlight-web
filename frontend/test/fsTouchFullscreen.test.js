/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
/* global document, performance */
import { describe, it, expect, afterEach, vi } from 'vitest';
import { t } from '../js/i18n/i18n.js';

// An iPad: iOS, a tablet, no landscape lock.
vi.mock('../js/util/BrowserDetect.js', async (importOriginal) => {
    const real = await importOriginal();
    return { ...real, IS_IOS: true, IS_MOBILE_OR_TABLET: true };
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
