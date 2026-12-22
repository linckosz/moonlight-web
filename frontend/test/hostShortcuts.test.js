/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { StreamView } from '../js/ui/StreamView.js';
import { Toast } from '../js/ui/Toast.js';
import { canSendShortcuts, hostShortcuts } from '../js/ui/hostShortcuts.js';

/**
 * The Shortcuts button of the stream bar: a list of Windows shortcuts, each
 * sent to the host when pressed.
 */

const P = StreamView.prototype;

function view(overrides = {}) {
    const root = document.createElement('div');
    root.innerHTML = '<div class="stream-header"><button id="btn-stream-quit">Stop</button></div>';
    document.body.appendChild(root);
    return {
        _rootEl: root,
        _playerMode: false,
        _plainHttp: false,
        host: { backendType: '', hostOs: '' },
        connected: true,
        _heldPhysKeys: new Map(),
        webrtc: { send: vi.fn() },
        _refocusCapture: vi.fn(),
        _sendKeyEvent: P._sendKeyEvent,
        _mountShortcutsButton: P._mountShortcutsButton,
        _mountSuspendButton: P._mountSuspendButton,
        _openShortcuts: P._openShortcuts,
        _addCompactActions: P._addCompactActions,
        sendShortcut: P.sendShortcut,
        ...overrides,
    };
}

const button = () => document.querySelector('#btn-stream-shortcuts');
const overlays = () => document.querySelectorAll('.host-shortcuts-overlay');
const entry = (id) => document.querySelector(`[data-shortcut="${id}"]`);
const sent = (v) => v.webrtc.send.mock.calls.map(([m]) => [m.type, m.keyCode]);

beforeEach(() => {
    document.body.innerHTML = '';
});

afterEach(() => {
    vi.restoreAllMocks();
});

describe('canSendShortcuts: who sees the button', () => {
    it('the owner, on Windows or on a host whose OS is not known', () => {
        for (const hostOs of ['windows', 'Windows', '', 'unknown'])
            expect(canSendShortcuts({ host: { backendType: '', hostOs } })).toBe(true);
        expect(canSendShortcuts({ host: { backendType: 'native', hostOs: 'windows' } })).toBe(true);
    });

    it('not on another OS, for a guest, a TV on plain HTTP, or without a host', () => {
        const host = { backendType: '', hostOs: 'windows' };
        expect(canSendShortcuts({ host: { ...host, hostOs: 'linux' } })).toBe(false);
        expect(canSendShortcuts({ host: { ...host, hostOs: 'macOS' } })).toBe(false);
        expect(canSendShortcuts({ host: { ...host, backendType: 'wolf' } })).toBe(false);
        expect(canSendShortcuts({ playerMode: true, host })).toBe(false);
        expect(canSendShortcuts({ plainHttp: true, host })).toBe(false);
        expect(canSendShortcuts()).toBe(false);
    });
});

describe('the list', () => {
    it('has one entry per id, each with keys and a text', () => {
        const all = hostShortcuts();
        expect(new Set(all.map((s) => s.id)).size).toBe(all.length);
        for (const s of all) {
            expect(s.keys.length).toBeGreaterThan(0);
            expect(s.label).toBeTruthy();
            for (const k of s.keys) expect(k.vk).toBeGreaterThan(0);
        }
    });

    it('leaves out what Windows takes from no injected key', () => {
        const combos = hostShortcuts().map((s) => s.keys.map((k) => k.name).join('+'));
        expect(combos).not.toContain('Ctrl+Alt+Del');
        expect(combos).not.toContain('Win+L');
    });
});

describe('the button and its window', () => {
    it('sits left of Suspend, once', () => {
        const v = view();
        v._mountShortcutsButton();
        v._mountSuspendButton();
        v._mountShortcutsButton();
        const ids = [...document.querySelectorAll('.stream-header button')].map((b) => b.id);
        expect(ids).toEqual(['btn-stream-shortcuts', 'btn-stream-suspend', 'btn-stream-quit']);
    });

    it('is absent for a guest', () => {
        view({ _playerMode: true })._mountShortcutsButton();
        expect(button()).toBeNull();
    });

    it('opens one window with every shortcut, and takes the keyboard', () => {
        const v = view();
        v._mountShortcutsButton();
        button().click();
        v._openShortcuts();
        expect(overlays()).toHaveLength(1);
        expect(document.querySelectorAll('[data-shortcut]')).toHaveLength(hostShortcuts().length);
        expect(StreamView.isLocalKeyboardTarget(document.activeElement)).toBe(true);
        expect(v.webrtc.send).not.toHaveBeenCalled();
    });

    it('closes on Escape, the backdrop and Close, sending nothing', () => {
        const v = view();
        const ways = [
            () =>
                document.dispatchEvent(
                    new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }),
                ),
            () => overlays()[0].click(),
            () => document.querySelector('[data-close]').click(),
        ];
        for (const close of ways) {
            v._openShortcuts();
            expect(overlays()).toHaveLength(1);
            close();
            expect(overlays()).toHaveLength(0);
        }
        expect(v.webrtc.send).not.toHaveBeenCalled();
        expect(v._refocusCapture).toHaveBeenCalledTimes(3);
    });
});

describe('a compact bar', () => {
    const inWindow = () => document.querySelectorAll('.host-shortcuts-actions [data-bar]');

    it('has Settings and Suspend in the window, which press the ones it hides', () => {
        vi.useFakeTimers();
        const suspendHost = vi.fn();
        const v = view({ suspendHost });
        v._mountSuspendButton();
        v._mountShortcutsButton();
        v._openShortcuts();
        expect(inWindow()).toHaveLength(0);
        document.querySelector('.host-shortcuts-popin [data-close]').click();

        document.querySelector('.stream-header').classList.add('is-compact');
        v._openShortcuts();
        // Settings has no button on this bar: none in the window either.
        expect([...inWindow()].map((b) => b.dataset.bar)).toEqual(['btn-stream-suspend']);
        inWindow()[0].click();
        vi.runAllTimers();
        expect(overlays()).toHaveLength(0);
        expect(suspendHost).toHaveBeenCalledTimes(1);
        vi.useRealTimers();
    });
});

describe('sending', () => {
    it('Alt+Tab: down in order, up in reverse, and the window closes', () => {
        const v = view();
        v._openShortcuts();
        entry('switchWindow').click();
        expect(sent(v)).toEqual([
            ['keydown', 0x12],
            ['keydown', 0x09],
            ['keyup', 0x09],
            ['keyup', 0x12],
        ]);
        expect(overlays()).toHaveLength(0);
    });

    it('no shortcut leaves a key held', () => {
        const v = view();
        for (const { id } of hostShortcuts()) v.sendShortcut(id);
        expect(v._heldPhysKeys.size).toBe(0);
        const calls = sent(v);
        expect(calls.filter(([type]) => type === 'keydown')).toHaveLength(calls.length / 2);
    });

    it('a letter goes as a chord, for the host to find by its character', () => {
        const v = view();
        v.sendShortcut('showDesktop');
        const d = v.webrtc.send.mock.calls.map(([m]) => m).filter((m) => m.keyCode === 0x44);
        expect(d).toHaveLength(2);
        for (const m of d) expect(m).toMatchObject({ chord: true, char: 'd', metaKey: true });
    });

    it('says so, and sends nothing, when the stream is not connected', () => {
        const toast = vi.spyOn(Toast, 'show').mockImplementation(() => {});
        const v = view({ connected: false });
        v.sendShortcut('switchWindow');
        expect(v.webrtc.send).not.toHaveBeenCalled();
        expect(toast).toHaveBeenCalledWith(expect.any(String), 'error');
    });

    it('ignores a name it does not know', () => {
        const v = view();
        v.sendShortcut('nope');
        expect(v.webrtc.send).not.toHaveBeenCalled();
    });
});
