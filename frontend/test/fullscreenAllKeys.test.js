/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, beforeEach, afterEach } from 'vitest';
import { StreamView } from '../js/ui/StreamView.js';

/**
 * Every key to the host in fullscreen, desktop mode included (issue #80:
 * Win+D, Win+E, Alt+Tab, Win+arrows). Without the option only gaming mode with
 * the mouse captured takes every key; plain fullscreen keeps Escape alone.
 */

let fullscreen = null;
let calls;

beforeEach(() => {
    calls = [];
    fullscreen = null;
    Object.defineProperty(document, 'fullscreenElement', {
        configurable: true,
        get: () => fullscreen,
    });
    Object.defineProperty(navigator, 'keyboard', {
        configurable: true,
        value: {
            lock: (keys) => {
                calls.push(['lock', keys === undefined ? 'all' : keys]);
                return Promise.resolve();
            },
            unlock: () => calls.push(['unlock']),
        },
    });
});

afterEach(() => {
    delete document.fullscreenElement;
    delete navigator.keyboard;
});

function view(overrides = {}) {
    return {
        _gamingMode: false,
        _mouseFocused: false,
        _keyboardLocked: false,
        _fullscreenAllKeys: false,
        _syncKeyboardLock: StreamView.prototype._syncKeyboardLock,
        ...overrides,
    };
}

describe('the keyboard lock in fullscreen', () => {
    it('keeps Escape alone in desktop mode without the option', () => {
        fullscreen = {};
        const v = view();
        v._syncKeyboardLock();
        expect(calls).toEqual([['lock', ['Escape']]]);
        expect(v._keyboardLocked).toBe(true);
    });

    it('takes every key in desktop mode with the option', () => {
        fullscreen = {};
        const v = view({ _fullscreenAllKeys: true });
        v._syncKeyboardLock();
        expect(calls).toEqual([['lock', 'all']]);
        expect(v._keyboardLocked).toBe(true);
    });

    it('still takes every key in gaming mode with the mouse captured', () => {
        fullscreen = {};
        const v = view({ _gamingMode: true, _mouseFocused: true });
        v._syncKeyboardLock();
        expect(calls).toEqual([['lock', 'all']]);
    });

    it('lets every key go once out of fullscreen, option or not', () => {
        const v = view({ _fullscreenAllKeys: true, _keyboardLocked: true });
        v._syncKeyboardLock();
        expect(calls).toEqual([['unlock']]);
        expect(v._keyboardLocked).toBe(false);
    });
});
