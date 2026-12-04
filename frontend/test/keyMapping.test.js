/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Keyboard mapping, experimental (util/KeyMapping.js): any physical key sent
 * to the host as another, or not at all, where the host's settings.json says
 * "keyboard_mapping": true. Without a list the stream has no mapper and its
 * keys go as before (every other keyboard test runs that way). The idea, the
 * model and the dialog come from pull request #57.
 */
import { describe, it, expect, vi } from 'vitest';
import { StreamView } from '../js/ui/StreamView.js';
import {
    KeyMapper,
    MAX_MAPPINGS,
    STORAGE_KEY,
    keyMapperFor,
    keyName,
    loadMappings,
    normalizeMappings,
    saveMappings,
    touchesCmdCtrl,
} from '../js/util/KeyMapping.js';

const vk = (code) => StreamView.codeToWindowsVk(code);
const known = (code) => Object.hasOwn(StreamView.WINDOWS_VK_BY_CODE, code);

/** A Storage stand-in. */
function memoryStorage() {
    const data = new Map();
    return {
        getItem: (k) => (data.has(k) ? data.get(k) : null),
        setItem: (k, v) => data.set(k, String(v)),
        data,
    };
}

/** A KeyboardEvent-shaped plain object. */
function ev(type, code, key, mods = {}) {
    return {
        type,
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

/** Minimal stand-in for the keyboard path, as in cmdCtrlSwap.test.js. */
function keySink(mappings, overrides = {}) {
    const sent = [];
    const swap = overrides._cmdCtrlSwap === true;
    return {
        sent,
        webrtc: { send: (m) => sent.push(m) },
        host: { hostOs: 'windows' },
        _cmdCtrlSwap: swap,
        _keyMapper: keyMapperFor({ swap, mappings, vk }),
        _heldPhysKeys: new Map(),
        _metaTapCodes: new Set(),
        _appleKeyboard: false,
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

const keys = (sent) =>
    sent.map((m) => [m.type, m.code, !!m.ctrlKey, !!m.altKey, !!m.metaKey, m.char ?? null]);

describe('the list this browser keeps', () => {
    it('keeps only what the stream can use', () => {
        expect(
            normalizeMappings(
                {
                    mappings: {
                        AltLeft: 'MetaLeft',
                        CapsLock: '',
                        KeyA: 'KeyA',
                        NoSuchKey: 'KeyB',
                        KeyB: 'NoSuchKey',
                        KeyC: 7,
                    },
                },
                known,
            ),
        ).toEqual({ AltLeft: 'MetaLeft', CapsLock: '' });
        expect(normalizeMappings(null)).toEqual({});
        expect(normalizeMappings({ mappings: 'x' })).toEqual({});
    });

    it('holds no more rows than the dialog shows', () => {
        const many = {};
        for (let i = 0; i < MAX_MAPPINGS + 10; i++) many['F' + i] = 'KeyA';
        expect(Object.keys(normalizeMappings({ mappings: many })).length).toBe(MAX_MAPPINGS);
    });

    it('comes back as it was saved, and empty from nothing or from garbage', () => {
        const storage = memoryStorage();
        expect(loadMappings(storage)).toEqual({});
        saveMappings({ AltLeft: 'MetaLeft', MetaLeft: 'AltLeft' }, storage);
        expect(JSON.parse(storage.getItem(STORAGE_KEY))).toEqual({
            mappings: { AltLeft: 'MetaLeft', MetaLeft: 'AltLeft' },
        });
        expect(loadMappings(storage)).toEqual({ AltLeft: 'MetaLeft', MetaLeft: 'AltLeft' });
        storage.setItem(STORAGE_KEY, '{not json');
        expect(loadMappings(storage)).toEqual({});
    });

    it('tells a list that moves Cmd or Ctrl', () => {
        expect(touchesCmdCtrl({ AltLeft: 'MetaLeft' })).toBe(true);
        expect(touchesCmdCtrl({ ControlRight: '' })).toBe(true);
        expect(touchesCmdCtrl({ AltLeft: 'AltRight', CapsLock: 'Escape' })).toBe(false);
        expect(touchesCmdCtrl(null)).toBe(false);
    });

    it('names a key the way the browser would', () => {
        expect(keyName('MetaLeft')).toBe('Meta');
        expect(keyName('ControlRight')).toBe('Control');
        expect(keyName('KeyQ')).toBe('q');
        expect(keyName('Digit7')).toBe('7');
        expect(keyName('Space')).toBe(' ');
        expect(keyName('Escape')).toBe('Escape');
    });
});

describe('the keys the stream knows', () => {
    it('lists every code it has a virtual key for, and reads them unchanged', () => {
        const codes = StreamView.KEY_CODES;
        for (const code of ['KeyA', 'AltLeft', 'MetaLeft', 'ControlLeft', 'Escape', 'F12'])
            expect(codes).toContain(code);
        expect(StreamView.codeToWindowsVk('KeyA')).toBe(0x41);
        expect(StreamView.codeToWindowsVk('Escape')).toBe(0x1b);
        expect(StreamView.codeToWindowsVk('NoSuchKey')).toBe(0);
        // A name every object has is no key.
        expect(StreamView.codeToWindowsVk('toString')).toBe(0);
    });
});

describe('keyMapperFor', () => {
    it('gives no mapper without a list: the keys go as they always did', () => {
        expect(keyMapperFor({ swap: false, mappings: null, vk })).toBeNull();
        expect(keyMapperFor({ swap: true, mappings: {}, vk })).toBeNull();
    });

    it('takes the swap along when the list leaves Cmd and Ctrl alone', () => {
        const m = keyMapperFor({ swap: true, mappings: { CapsLock: 'Escape' }, vk });
        expect(m.hostCode('MetaLeft')).toBe('ControlLeft');
        expect(m.hostCode('ControlLeft')).toBe('MetaLeft');
        expect(m.hostCode('CapsLock')).toBe('Escape');
    });

    it('lets a list that moves Cmd or Ctrl decide for them, without the swap', () => {
        const m = keyMapperFor({
            swap: true,
            mappings: { AltLeft: 'MetaLeft', MetaLeft: 'AltLeft' },
            vk,
        });
        expect(m.hostCode('MetaLeft')).toBe('AltLeft');
        expect(m.hostCode('AltLeft')).toBe('MetaLeft');
        expect(m.hostCode('ControlLeft')).toBe('ControlLeft');
    });
});

describe('KeyMapper.hostEvent', () => {
    it("sends a mapped key under the target's code, name and virtual key", () => {
        const m = new KeyMapper({ AltLeft: 'MetaLeft' }, vk);
        const down = m.hostEvent(ev('keydown', 'AltLeft', 'Alt', { keyCode: 18, altKey: true }));
        expect([down.code, down.key, down.keyCode, down.altKey, down.metaKey]).toEqual([
            'MetaLeft',
            'Meta',
            vk('MetaLeft'),
            false,
            true,
        ]);
        const e = m.hostEvent(ev('keydown', 'KeyE', 'e', { keyCode: 69, altKey: true }));
        expect([e.code, e.key, e.keyCode, e.altKey, e.metaKey]).toEqual([
            'KeyE',
            'e',
            69,
            false,
            true,
        ]);
        const up = m.hostEvent(ev('keyup', 'AltLeft', 'Alt', { keyCode: 18 }));
        expect([up.code, up.metaKey]).toEqual(['MetaLeft', false]);
    });

    it('keeps the other key of a modifier as it is', () => {
        const m = new KeyMapper({ AltLeft: 'MetaLeft' }, vk);
        m.hostEvent(ev('keydown', 'AltRight', 'Alt', { altKey: true }));
        const e = m.hostEvent(ev('keydown', 'KeyE', 'e', { altKey: true }));
        expect([e.altKey, e.metaKey]).toEqual([true, false]);
    });

    it('takes a modifier held from before the focus for its left key', () => {
        const m = new KeyMapper({ AltLeft: 'MetaLeft' }, vk);
        const e = m.hostEvent(ev('keydown', 'KeyE', 'e', { altKey: true }));
        expect([e.altKey, e.metaKey]).toEqual([false, true]);
    });

    it('makes a plain key a modifier when it is sent as one', () => {
        const m = new KeyMapper({ CapsLock: 'ControlLeft' }, vk);
        const caps = m.hostEvent(ev('keydown', 'CapsLock', 'CapsLock'));
        expect([caps.code, caps.key, caps.ctrlKey]).toEqual(['ControlLeft', 'Control', true]);
        const c = m.hostEvent(ev('keydown', 'KeyC', 'c'));
        expect(c.ctrlKey).toBe(true);
        m.hostEvent(ev('keyup', 'CapsLock', 'CapsLock'));
        expect(m.hostEvent(ev('keyup', 'KeyC', 'c')).ctrlKey).toBe(false);
    });

    it('says a key turned off is ignored', () => {
        const m = new KeyMapper({ CapsLock: '' }, vk);
        expect(m.hostEvent(ev('keydown', 'CapsLock', 'CapsLock')).ignored).toBe(true);
        expect(m.hostEvent(ev('keydown', 'KeyA', 'a')).ignored).toBe(false);
    });

    it('answers getModifierState for the host, and leaves the locks to the real event', () => {
        const m = new KeyMapper({ AltLeft: 'MetaLeft' }, vk);
        m.hostEvent(ev('keydown', 'AltLeft', 'Alt', { altKey: true }));
        const view = m.hostEvent(
            ev('keydown', 'KeyE', 'e', {
                altKey: true,
                getModifierState: (name) => name === 'Alt' || name === 'CapsLock',
            }),
        );
        expect(view.getModifierState('Meta')).toBe(true);
        expect(view.getModifierState('Alt')).toBe(false);
        expect(view.getModifierState('CapsLock')).toBe(true);
    });

    it('forgets what it saw held once every key is let go', () => {
        const m = new KeyMapper({ CapsLock: 'ControlLeft' }, vk);
        m.hostEvent(ev('keydown', 'CapsLock', 'CapsLock'));
        m.reset();
        expect(m.hostEvent(ev('keydown', 'KeyC', 'c')).ctrlKey).toBe(false);
    });

    it("goes by position for the viewer's own keys, not for the swap's", () => {
        const m = keyMapperFor({ swap: true, mappings: { AltLeft: 'AltRight' }, vk });
        expect(m.positional(ev('keydown', 'MetaLeft', 'Meta'))).toBe(false);
        expect(m.positional(ev('keydown', 'AltLeft', 'Alt'))).toBe(true);
        m.hostEvent(ev('keydown', 'AltLeft', 'Alt', { altKey: true }));
        expect(m.positional(ev('keydown', 'KeyE', 'é'))).toBe(true);
        m.hostEvent(ev('keyup', 'AltLeft', 'Alt'));
        expect(m.positional(ev('keydown', 'KeyE', 'e'))).toBe(false);
    });
});

describe('the stream with a mapping', () => {
    it("sends a Mac's Option as the host's Windows key, and Option+E as Win+E with no character", () => {
        const v = keySink({ AltLeft: 'MetaLeft' }, { _appleKeyboard: true });
        v.handleKeyDown(ev('keydown', 'AltLeft', 'Alt', { altKey: true }));
        v.handleKeyDown(ev('keydown', 'KeyE', 'é', { altKey: true }));
        v.handleKeyUp(ev('keyup', 'KeyE', 'é', { altKey: true }));
        v.handleKeyUp(ev('keyup', 'AltLeft', 'Alt'));
        expect(keys(v.sent)).toEqual([
            ['keydown', 'MetaLeft', false, false, true, null],
            ['keydown', 'KeyE', false, false, true, null],
            ['keyup', 'KeyE', false, false, true, null],
            ['keyup', 'MetaLeft', false, false, false, null],
        ]);
        expect(v._heldPhysKeys.size).toBe(0);
    });

    it('still types the character of a key nobody mapped', () => {
        const v = keySink({ CapsLock: 'Escape' });
        v.handleKeyDown(ev('keydown', 'KeyE', 'é'));
        expect(v.sent[0].char).toBe('é');
    });

    it('sends nothing for a key turned off, and keeps it from the page', () => {
        const v = keySink({ CapsLock: '' });
        const prevented = vi.fn();
        v.handleKeyDown(ev('keydown', 'CapsLock', 'CapsLock', { preventDefault: prevented }));
        v.handleKeyUp(ev('keyup', 'CapsLock', 'CapsLock', { preventDefault: prevented }));
        expect(v.sent).toEqual([]);
        expect(prevented).toHaveBeenCalledTimes(2);
    });

    it("keeps the stream's own shortcuts on the real keys, mapped or not", () => {
        const toggleMouseMode = vi.fn();
        const v = keySink({ AltLeft: 'MetaLeft', ControlLeft: '' }, { toggleMouseMode });
        v.handleKeyDown(ev('keydown', 'ControlLeft', 'Control', { ctrlKey: true }));
        v.handleKeyDown(ev('keydown', 'AltLeft', 'Alt', { ctrlKey: true, altKey: true }));
        v.handleKeyDown(
            ev('keydown', 'ShiftLeft', 'Shift', { ctrlKey: true, altKey: true, shiftKey: true }),
        );
        v.handleKeyDown(
            ev('keydown', 'KeyM', 'M', { ctrlKey: true, altKey: true, shiftKey: true }),
        );
        expect(toggleMouseMode).toHaveBeenCalledTimes(1);
        expect(v.sent.some((m) => m.code === 'KeyM')).toBe(false);
    });

    it('releases a mapped key under its mapped code when the focus goes', () => {
        const v = keySink({ AltLeft: 'MetaLeft' });
        v.handleKeyDown(ev('keydown', 'AltLeft', 'Alt', { altKey: true }));
        v._releaseAllPhysKeys();
        expect(keys(v.sent).at(-1)).toEqual(['keyup', 'MetaLeft', false, false, false, null]);
        expect(v._keyMapper.held.size).toBe(0);
    });

    it("finds AltGr's Ctrl wherever the mapping sends the left Ctrl", () => {
        const v = keySink({ ControlLeft: 'ControlRight' });
        v.handleKeyDown(ev('keydown', 'ControlLeft', 'Control', { ctrlKey: true, timeStamp: 10 }));
        v.handleKeyDown(
            ev('keydown', 'AltRight', 'AltGraph', {
                ctrlKey: true,
                altKey: true,
                timeStamp: 10,
                getModifierState: (n) => n === 'AltGraph' || n === 'Control' || n === 'Alt',
            }),
        );
        // Not the left Ctrl any more: let go of for good, its release swallowed.
        expect(v.sent.some((m) => m.type === 'keyup' && m.code === 'ControlRight')).toBe(true);
        expect(v._swallowKeyUpCodes.has('ControlRight')).toBe(true);
    });
});
