/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect } from 'vitest';
import { StreamView } from '../js/ui/StreamView.js';
import { swapApplies, swapCode, hostKeyEvent } from '../js/util/ShortcutSwap.js';

/**
 * Cmd ↔ Ctrl between a Mac and a PC (pull request #57's idea, one setting).
 * The swap rewrites the keystroke before the stream reads it: the host sees
 * Ctrl where a Mac pressed Cmd, Cmd where a PC pressed Ctrl, and every path
 * behind (held keys, releases, reconciliation) speaks of the host's keys.
 * The stream's own combos, the browser's paste event and the layout's
 * character keep reading the real keystroke.
 */

const VK_C = 0x43;
const VK_CONTROL = 0x11;
const VK_LWIN = 0x5b;

/** Minimal stand-in exposing just what the keyboard path touches. */
function keySink(overrides = {}) {
    const sent = [];
    return {
        sent,
        webrtc: { send: (m) => sent.push(m) },
        host: { hostOs: 'windows' },
        _cmdCtrlSwap: true,
        _heldPhysKeys: new Map(),
        _metaTapCodes: new Set(),
        _appleKeyboard: true,
        _quitting: false,
        _pendingClipboardWrite: null,
        _kbdCapture: null,
        _locksSynced: true,
        _cssFullscreen: false,
        _clipboardEnabled: false,
        _layoutMap: null,
        _gamingMode: false,
        _pendingPasteKey: null,
        _suppressPasteKeyUpCode: null,
        handleKeyDown: StreamView.prototype.handleKeyDown,
        handleKeyUp: StreamView.prototype.handleKeyUp,
        handlePaste: StreamView.prototype.handlePaste,
        _sendKeyEvent: StreamView.prototype._sendKeyEvent,
        _reconcileModifiers: StreamView.prototype._reconcileModifiers,
        _markAltGrCtrl: StreamView.prototype._markAltGrCtrl,
        _forgetHeldKey: StreamView.prototype._forgetHeldKey,
        _holdsThroughStall: StreamView.prototype._holdsThroughStall,
        _releaseKeysHeldUnderMeta: StreamView.prototype._releaseKeysHeldUnderMeta,
        _releaseHeldMeta: StreamView.prototype._releaseHeldMeta,
        _tapCtrlUnderMeta: StreamView.prototype._tapCtrlUnderMeta,
        _releaseAllPhysKeys: StreamView.prototype._releaseAllPhysKeys,
        _metaAloneCode: null,
        _swallowKeyUpCodes: new Set(),
        _heldMouseButtons: new Set(),
        _sendPendingPasteKey: StreamView.prototype._sendPendingPasteKey,
        _sendCopyChord: StreamView.prototype._sendCopyChord,
        ...overrides,
    };
}

/** A KeyboardEvent-shaped plain object (see macMetaKeys.test.js). */
function ev(code, key, mods = {}) {
    return {
        target: {},
        code,
        key,
        keyCode: 0,
        repeat: false,
        timeStamp: 0,
        ctrlKey: false,
        shiftKey: false,
        altKey: false,
        metaKey: false,
        preventDefault() {},
        ...mods,
    };
}

/** A 'paste' event carrying local clipboard text. */
function pasteEv(text) {
    return {
        target: {},
        clipboardData: { getData: () => text },
        preventDefault() {},
    };
}

const keys = (sent) => sent.map((m) => [m.type, m.code, m.keyCode, !!m.ctrlKey, !!m.metaKey]);

describe('swapApplies', () => {
    it('swaps between two OS families only', () => {
        expect(swapApplies(true, true, 'windows')).toBe(true);
        expect(swapApplies(true, true, 'linux')).toBe(true);
        expect(swapApplies(true, false, 'macos')).toBe(true);
        expect(swapApplies(true, false, 'MacOS')).toBe(true);
        expect(swapApplies(true, true, 'macos')).toBe(false);
        expect(swapApplies(true, false, 'windows')).toBe(false);
        expect(swapApplies(true, false, 'linux')).toBe(false);
    });

    it('does nothing when the setting is off', () => {
        expect(swapApplies(false, true, 'windows')).toBe(false);
        expect(swapApplies(false, false, 'macos')).toBe(false);
    });

    it('leaves the keys alone when the host OS is unknown', () => {
        expect(swapApplies(true, true, '')).toBe(false);
        expect(swapApplies(true, true, null)).toBe(false);
        expect(swapApplies(true, false, undefined)).toBe(false);
    });
});

describe('hostKeyEvent', () => {
    it('trades the codes, the key names and the flags of Cmd and Ctrl', () => {
        expect(swapCode('MetaLeft')).toBe('ControlLeft');
        expect(swapCode('ControlRight')).toBe('MetaRight');
        expect(swapCode('KeyC')).toBe('KeyC');

        const cmd = hostKeyEvent(ev('MetaLeft', 'Meta', { keyCode: 91, metaKey: true }));
        expect([cmd.code, cmd.key, cmd.keyCode, cmd.ctrlKey, cmd.metaKey]).toEqual([
            'ControlLeft',
            'Control',
            17,
            true,
            false,
        ]);
        const c = hostKeyEvent(ev('KeyC', 'c', { keyCode: 67, ctrlKey: true, shiftKey: true }));
        expect([c.code, c.key, c.keyCode, c.ctrlKey, c.metaKey, c.shiftKey]).toEqual([
            'KeyC',
            'c',
            67,
            false,
            true,
            true,
        ]);
    });

    it('answers getModifierState with the traded names and hands preventDefault back', () => {
        let prevented = 0;
        const real = ev('KeyA', 'a', {
            getModifierState: (name) => name === 'Meta',
            preventDefault: () => prevented++,
        });
        const view = hostKeyEvent(real);
        expect(view.getModifierState('Control')).toBe(true);
        expect(view.getModifierState('Meta')).toBe(false);
        view.preventDefault();
        expect(prevented).toBe(1);
    });

    it('has no getModifierState when the real event has none', () => {
        expect(hostKeyEvent(ev('KeyA', 'a')).getModifierState).toBeUndefined();
    });
});

describe('a Mac streaming a PC, swap on', () => {
    it("sends Cmd as the host's Ctrl, down and up", () => {
        const v = keySink();
        v.handleKeyDown(ev('MetaLeft', 'Meta', { metaKey: true }));
        v.handleKeyUp(ev('MetaLeft', 'Meta'));
        expect(keys(v.sent)).toEqual([
            ['keydown', 'ControlLeft', VK_CONTROL, true, false],
            ['keyup', 'ControlLeft', VK_CONTROL, false, false],
        ]);
        expect(v._heldPhysKeys.size).toBe(0);
    });

    it("makes Cmd+C the host's Ctrl+C, still as a tap", () => {
        const v = keySink();
        v.handleKeyDown(ev('MetaLeft', 'Meta', { metaKey: true }));
        v.handleKeyDown(ev('KeyC', 'c', { metaKey: true }));
        expect(keys(v.sent)).toEqual([
            ['keydown', 'ControlLeft', VK_CONTROL, true, false],
            ['keydown', 'KeyC', VK_C, true, false],
            ['keyup', 'KeyC', VK_C, true, false],
        ]);
        // macOS keeps the letter's release: the tap left nothing held.
        expect(v._heldPhysKeys.has('KeyC')).toBe(false);
    });

    it('lets Cmd+C through as it is with the shared clipboard: no Win key on the host', () => {
        const v = keySink({ _clipboardEnabled: true });
        v.handleKeyDown(ev('MetaLeft', 'Meta', { metaKey: true }));
        v.handleKeyDown(ev('KeyC', 'c', { metaKey: true }));
        expect(v.sent.some((m) => m.keyCode === VK_LWIN)).toBe(false);
        expect(keys(v.sent).slice(1)).toEqual([
            ['keydown', 'KeyC', VK_C, true, false],
            ['keyup', 'KeyC', VK_C, true, false],
        ]);
    });

    it('pastes with Cmd+V without asking the backend for a Ctrl of its own', () => {
        const v = keySink({ _clipboardEnabled: true });
        v.handleKeyDown(ev('MetaLeft', 'Meta', { metaKey: true }));
        v.handleKeyDown(ev('KeyV', 'v', { metaKey: true }));
        expect(v._pendingPasteKey.injectCtrl).toBe(false);
        clearTimeout(v._pendingPasteKey.timer);

        v.handlePaste(pasteEv('hello'));
        const paste = v.sent.find((m) => m.type === 'clipboardpaste');
        expect(paste).toEqual({ type: 'clipboardpaste', text: 'hello', injectCtrl: false });
        // The host's Ctrl (the Mac's Cmd) stays down, as for a PC's Ctrl+V.
        expect(v._heldPhysKeys.has('ControlLeft')).toBe(true);
        expect(v.sent.some((m) => m.keyCode === VK_LWIN)).toBe(false);
    });

    it("keeps the Mac's Ctrl, alone, from opening the host's Start menu", () => {
        const v = keySink();
        v.handleKeyDown(ev('ControlLeft', 'Control', { ctrlKey: true }));
        v.handleKeyUp(ev('ControlLeft', 'Control'));
        expect(keys(v.sent)).toEqual([
            ['keydown', 'MetaLeft', VK_LWIN, false, true],
            // The Ctrl tap under the Windows key makes it a chord's.
            ['keydown', 'ControlLeft', VK_CONTROL, true, true],
            ['keyup', 'ControlLeft', VK_CONTROL, false, true],
            ['keyup', 'MetaLeft', VK_LWIN, false, false],
        ]);
    });

    it('lets go of a Cmd whose release the OS ate, by its host name', () => {
        const v = keySink();
        v.handleKeyDown(ev('MetaLeft', 'Meta', { metaKey: true }));
        v.sent.length = 0;
        // The next keystroke says Cmd is up: the host's Ctrl goes up first.
        v.handleKeyDown(ev('KeyA', 'a'));
        expect(keys(v.sent)[0]).toEqual(['keyup', 'ControlLeft', VK_CONTROL, false, false]);
        expect(v._heldPhysKeys.has('ControlLeft')).toBe(false);
    });
});

describe('a PC streaming a Mac, swap on', () => {
    const pc = () => keySink({ _appleKeyboard: false, host: { hostOs: 'macos' } });

    it("makes Ctrl+C the host's Cmd+C", () => {
        const v = pc();
        v.handleKeyDown(ev('ControlLeft', 'Control', { ctrlKey: true }));
        v.handleKeyDown(ev('KeyC', 'c', { ctrlKey: true }));
        v.handleKeyUp(ev('KeyC', 'c', { ctrlKey: true }));
        v.handleKeyUp(ev('ControlLeft', 'Control'));
        expect(keys(v.sent)).toEqual([
            ['keydown', 'MetaLeft', VK_LWIN, false, true],
            ['keydown', 'KeyC', VK_C, false, true],
            ['keyup', 'KeyC', VK_C, false, true],
            ['keyup', 'MetaLeft', VK_LWIN, false, false],
        ]);
        expect(v._heldPhysKeys.size).toBe(0);
    });

    it("keeps the stream's own combos on the keys really held", () => {
        let quit = 0;
        const v = keySink({
            _appleKeyboard: false,
            host: { hostOs: 'macos' },
            _handleManualQuit: () => quit++,
        });
        v.handleKeyDown(ev('KeyQ', 'q', { ctrlKey: true, altKey: true, shiftKey: true }));
        expect(quit).toBe(1);
        expect(v.sent).toEqual([]);
    });

    it("lets go of an AltGr's Ctrl when the browser says AltGraph alone (Chrome)", () => {
        const v = pc();
        v.handleKeyDown(ev('ControlLeft', 'Control', { ctrlKey: true, timeStamp: 100 }));
        v.handleKeyDown(
            ev('AltRight', 'AltGraph', {
                ctrlKey: true,
                altKey: true,
                timeStamp: 100,
                getModifierState: (name) => name === 'AltGraph',
            }),
        );
        expect(v.sent.some((m) => m.type === 'keyup' && m.code === 'MetaLeft')).toBe(true);
        expect(v._heldPhysKeys.has('MetaLeft')).toBe(false);
    });

    it("lets go of an AltGr's Ctrl for good when Control reads held too", () => {
        const v = pc();
        v.handleKeyDown(ev('ControlLeft', 'Control', { ctrlKey: true, timeStamp: 100 }));
        v.handleKeyDown(
            ev('AltRight', 'AltGraph', {
                ctrlKey: true,
                altKey: true,
                timeStamp: 100,
                getModifierState: (name) => ['AltGraph', 'Control', 'Alt'].includes(name),
            }),
        );
        const release = v.sent.find((m) => m.type === 'keyup' && m.code === 'MetaLeft');
        expect(release).toBeDefined();
        expect(release.altGrCtrl).toBeUndefined();
        expect(v._heldPhysKeys.has('MetaLeft')).toBe(false);

        // The real Ctrl's release, later: already done on the host.
        v.sent.length = 0;
        v.handleKeyUp(ev('ControlLeft', 'Control'));
        expect(v.sent.filter((m) => m.code === 'MetaLeft')).toEqual([]);
    });
});

describe('swap off', () => {
    it("leaves Cmd as the host's Windows key", () => {
        const v = keySink({ _cmdCtrlSwap: false });
        v.handleKeyDown(ev('MetaLeft', 'Meta', { metaKey: true }));
        expect(keys(v.sent)).toEqual([['keydown', 'MetaLeft', VK_LWIN, false, true]]);
    });

    it('still wraps a Cmd+V paste in the backend Ctrl', () => {
        const v = keySink({ _cmdCtrlSwap: false, _clipboardEnabled: true });
        v.handleKeyDown(ev('MetaLeft', 'Meta', { metaKey: true }));
        v.handleKeyDown(ev('KeyV', 'v', { metaKey: true }));
        expect(v._pendingPasteKey.injectCtrl).toBe(true);
        clearTimeout(v._pendingPasteKey.timer);
    });
});
