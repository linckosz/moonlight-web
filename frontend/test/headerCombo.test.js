/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, afterEach } from 'vitest';
import { StreamView } from '../js/ui/StreamView.js';

/**
 * Ctrl+Alt+Shift+H (Cmd+Option+Ctrl+H on a Mac client) frees the mouse and
 * brings the header down over the picture. Like every control combo, it
 * never reaches the host as a keystroke. In mouse gaming mode the header's
 * handle says that combo, as a pill; out of it, the handle is the arrow.
 */
function keySink() {
    const sent = [];
    return {
        sent,
        host: null,
        webrtc: { send: (m) => sent.push(m) },
        _heldPhysKeys: new Map(),
        _metaTapCodes: new Set(),
        _swallowKeyUpCodes: new Set(),
        _appleKeyboard: false,
        _quitting: false,
        _kbdCapture: null,
        _locksSynced: true,
        _cssFullscreen: false,
        _clipboardEnabled: false,
        _layoutMap: null,
        _gamingMode: true,
        _pendingPasteKey: null,
        _suppressPasteKeyUpCode: null,
        _bringHeaderDown: vi.fn(),
        handleKeyDown: StreamView.prototype.handleKeyDown,
        _sendKeyEvent: StreamView.prototype._sendKeyEvent,
        _reconcileModifiers: StreamView.prototype._reconcileModifiers,
        _markAltGrCtrl: StreamView.prototype._markAltGrCtrl,
        _forgetHeldKey: StreamView.prototype._forgetHeldKey,
        _holdsThroughStall: StreamView.prototype._holdsThroughStall,
        _releaseKeysHeldUnderMeta: StreamView.prototype._releaseKeysHeldUnderMeta,
        _sendPendingPasteKey: StreamView.prototype._sendPendingPasteKey,
        _syncLockState: () => {},
    };
}

function ev(code, key, mods = {}) {
    return {
        target: {},
        code,
        key,
        keyCode: 0,
        repeat: false,
        ctrlKey: false,
        shiftKey: false,
        altKey: false,
        metaKey: false,
        preventDefault() {},
        ...mods,
    };
}

const winCombo = { ctrlKey: true, altKey: true, shiftKey: true };

describe('the header combo', () => {
    it('brings the header down and sends the host no key at all', () => {
        const v = keySink();
        v.handleKeyDown(ev('KeyH', 'H', winCombo));
        expect(v._bringHeaderDown).toHaveBeenCalledTimes(1);
        expect(v.sent).toEqual([]);
    });

    it('acts once for a held key, and sends nothing for its repeats', () => {
        const v = keySink();
        v.handleKeyDown(ev('KeyH', 'H', winCombo));
        v.handleKeyDown(ev('KeyH', 'H', { ...winCombo, repeat: true }));
        v.handleKeyDown(ev('KeyH', 'H', { ...winCombo, repeat: true }));
        expect(v._bringHeaderDown).toHaveBeenCalledTimes(1);
        expect(v.sent).toEqual([]);
    });

    it('leaves a plain H to the host', () => {
        const v = keySink();
        v.handleKeyDown(ev('KeyH', 'h'));
        expect(v._bringHeaderDown).not.toHaveBeenCalled();
    });
});

describe('bringing the header down', () => {
    afterEach(() => {
        vi.restoreAllMocks();
    });

    it('lets the mouse go and shows the header', () => {
        const input = {};
        Object.defineProperty(document, 'pointerLockElement', {
            configurable: true,
            get: () => input,
        });
        const exit = vi.fn();
        document.exitPointerLock = exit;
        const v = { inputEl: input, _showFsBar: vi.fn() };
        StreamView.prototype._bringHeaderDown.call(v);
        expect(exit).toHaveBeenCalledTimes(1);
        expect(v._showFsBar).toHaveBeenCalledTimes(1);
        delete (/** @type {any} */ (document).pointerLockElement);
    });
});

describe("the header's handle", () => {
    function view(gaming) {
        const handle = document.createElement('button');
        return {
            _fsHandleEl: handle,
            _gamingMode: gaming,
            _placeFsHandle: vi.fn(),
        };
    }

    it('is a pill that says the combo in mouse gaming mode', () => {
        const v = view(true);
        StreamView.prototype._syncFsHandlePill.call(v);
        const h = v._fsHandleEl;
        expect(h.classList.contains('is-pill')).toBe(true);
        expect(h.textContent).toContain('H');
        expect(h.textContent.length).toBeGreaterThan(1);
        expect(h.title).toContain('H');
    });

    it('says the combo in words, on a Mac too', () => {
        const v = view(true);
        StreamView.prototype._syncFsHandlePill.call(v);
        expect(v._fsHandleEl.textContent).toContain('Shift+Ctrl+Alt+H');
        const platform = vi.spyOn(navigator, 'platform', 'get').mockReturnValue('MacIntel');
        StreamView.prototype._syncFsHandlePill.call(v);
        expect(v._fsHandleEl.textContent).toContain('Ctrl+Option+Cmd+H');
        expect(v._fsHandleEl.title).toContain('Ctrl+Option+Cmd+H');
        platform.mockRestore();
    });

    it('is neither arrow nor pill when the settings hide the handle', () => {
        const root = document.createElement('div');
        const area = document.createElement('div');
        area.className = 'stream-canvas-area';
        root.appendChild(area);
        const v = {
            _rootEl: root,
            _hideFsHandle: true,
            _gamingMode: true,
            _fsBarWired: true,
            _fsHandleEl: null,
            _placeFsHandle: vi.fn(),
            _syncFsHandlePill: StreamView.prototype._syncFsHandlePill,
        };
        StreamView.prototype._mountFsHandle.call(v);
        expect(v._fsHandleEl).toBe(null);
        expect(root.querySelector('.stream-fs-handle')).toBe(null);
        // Switching to gaming mode makes none either.
        StreamView.prototype._syncFsHandlePill.call(v);
        expect(root.querySelector('.stream-fs-handle')).toBe(null);
    });

    it('is the arrow again out of gaming mode', () => {
        const v = view(true);
        StreamView.prototype._syncFsHandlePill.call(v);
        v._gamingMode = false;
        StreamView.prototype._syncFsHandlePill.call(v);
        const h = v._fsHandleEl;
        expect(h.classList.contains('is-pill')).toBe(false);
        expect(h.textContent).toBe('');
        expect(h.getAttribute('aria-label')).toContain('H');
    });
});
