/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { StreamView } from '../js/ui/StreamView.js';
import { Toast } from '../js/ui/Toast.js';
import {
    canSuspendHost,
    RUN_BOX_MAX,
    SUSPEND_COMMAND,
    suspendThroughRunBox,
} from '../js/ui/suspendHost.js';

/**
 * The Suspend button of the stream bar: the PC suspended through its Run box,
 * then out of the stream with the game left open. Not the Sleep key: Windows
 * ignores an injected one (21/12/2026).
 */

const P = StreamView.prototype;

describe('canSuspendHost: who sees the button', () => {
    const sunshine = { backendType: '', hostOs: 'windows' };

    it('the owner, on a Sunshine host', () => {
        expect(canSuspendHost({ host: sunshine })).toBe(true);
        expect(canSuspendHost({ host: { backendType: 'gamestream', hostOs: 'Windows' } })).toBe(
            true,
        );
    });

    it('also where the host OS is not known', () => {
        expect(canSuspendHost({ host: { backendType: '', hostOs: '' } })).toBe(true);
        expect(canSuspendHost({ host: { backendType: '', hostOs: 'unknown' } })).toBe(true);
    });

    it('not on another OS, nor on another kind of host', () => {
        for (const hostOs of ['linux', 'macos', 'macOS'])
            expect(canSuspendHost({ host: { backendType: '', hostOs } })).toBe(false);
        for (const backendType of ['native', 'wolf', 'multiseat'])
            expect(canSuspendHost({ host: { backendType, hostOs: 'windows' } })).toBe(false);
    });

    it('not for a guest, a TV on plain HTTP, or without a host', () => {
        expect(canSuspendHost({ playerMode: true, host: sunshine })).toBe(false);
        expect(canSuspendHost({ plainHttp: true, host: sunshine })).toBe(false);
        expect(canSuspendHost({ host: null })).toBe(false);
        expect(canSuspendHost()).toBe(false);
    });
});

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
        _quitting: false,
        _manualQuitting: false,
        _takenOver: false,
        _heldPhysKeys: new Map(),
        webrtc: { send: vi.fn() },
        _sendKeyEvent: P._sendKeyEvent,
        _mountSuspendButton: P._mountSuspendButton,
        suspendHost: P.suspendHost,
        sendShortcut: P.sendShortcut,
        _handleManualQuit: vi.fn(),
        ...overrides,
    };
}

const button = () => document.querySelector('#btn-stream-suspend');
const dialogs = () => document.querySelectorAll('.mw-confirm-overlay');
const answer = (what) => document.querySelector(`[data-answer="${what}"]`).click();

beforeEach(() => {
    document.body.innerHTML = '';
});

afterEach(() => {
    vi.useRealTimers();
    vi.restoreAllMocks();
});

describe('the button on the bar', () => {
    it('goes right before Stop, once', () => {
        const v = view();
        v._mountSuspendButton();
        v._mountSuspendButton();
        expect(document.querySelectorAll('#btn-stream-suspend')).toHaveLength(1);
        expect(button().nextElementSibling.id).toBe('btn-stream-quit');
        expect(button().getAttribute('aria-label')).toBeTruthy();
    });

    it('is absent for a guest', () => {
        view({ _playerMode: true })._mountSuspendButton();
        expect(button()).toBeNull();
    });
});

describe('pressing it', () => {
    it('asks first: Cancel sends nothing and stays in the stream', async () => {
        const v = view();
        const done = v.suspendHost();
        expect(v.webrtc.send).not.toHaveBeenCalled();
        answer('no');
        await done;
        expect(v.webrtc.send).not.toHaveBeenCalled();
        expect(v._handleManualQuit).not.toHaveBeenCalled();
    });

    it('takes the keyboard while it asks: nothing typed reaches the host', async () => {
        const v = view();
        const done = v.suspendHost();
        expect(document.activeElement.getAttribute('data-answer')).toBe('no');
        expect(StreamView.isLocalKeyboardTarget(document.activeElement)).toBe(true);
        answer('no');
        await done;
    });

    it('opens Run, types the command, presses Enter, then leaves the game open', async () => {
        vi.useFakeTimers();
        const v = view();
        const order = [];
        v.webrtc.send = vi.fn((m) =>
            order.push(m.type === 'textinput' ? [m.text, m.exact] : [m.type, m.keyCode]),
        );
        v._handleManualQuit = vi.fn(() => order.push('quit'));
        const done = v.suspendHost();
        answer('yes');
        await vi.runAllTimersAsync();
        await done;
        expect(order).toEqual([
            ['keydown', 0x5b],
            ['keydown', 0x52],
            ['keyup', 0x52],
            ['keyup', 0x5b],
            [SUSPEND_COMMAND, true],
            ['keydown', 0x0d],
            ['keyup', 0x0d],
            'quit',
        ]);
        expect(v._handleManualQuit).toHaveBeenCalledWith({ keepHostSession: true });
        // Told to the server with the /quit, which then looks for the host going down.
        expect(v._hostSuspended).toBe(true);
        expect(v._heldPhysKeys.size).toBe(0);
    });

    it('twice opens one dialog and suspends once', async () => {
        vi.useFakeTimers();
        const v = view();
        const both = [v.suspendHost(), v.suspendHost()];
        expect(dialogs()).toHaveLength(1);
        answer('yes');
        await vi.advanceTimersByTimeAsync(100);
        // Pressed again while the command is being typed.
        both.push(v.suspendHost());
        expect(dialogs()).toHaveLength(0);
        await vi.runAllTimersAsync();
        await Promise.all(both);
        expect(v._handleManualQuit).toHaveBeenCalledTimes(1);
    });

    it('stops, without Enter, when the stream drops half-way', async () => {
        vi.useFakeTimers();
        const v = view();
        const done = v.suspendHost();
        answer('yes');
        await vi.advanceTimersByTimeAsync(1100);
        v.connected = false;
        await vi.runAllTimersAsync();
        await done;
        const codes = v.webrtc.send.mock.calls.map(([m]) => m.keyCode);
        expect(codes).not.toContain(0x0d);
        expect(v._hostSuspended).toBeUndefined();
        expect(v._handleManualQuit).not.toHaveBeenCalled();
    });

    it('can be pressed again after Cancel', async () => {
        const v = view();
        const first = v.suspendHost();
        answer('no');
        await first;
        const second = v.suspendHost();
        expect(dialogs()).toHaveLength(1);
        answer('no');
        await second;
    });

    it('says so, and sends nothing, when the stream dropped meanwhile', async () => {
        const toast = vi.spyOn(Toast, 'show').mockImplementation(() => {});
        const v = view();
        const done = v.suspendHost();
        v.connected = false;
        answer('yes');
        await done;
        expect(v.webrtc.send).not.toHaveBeenCalled();
        expect(v._handleManualQuit).not.toHaveBeenCalled();
        expect(toast).toHaveBeenCalledWith(expect.any(String), 'error');
    });

    it('does nothing on a stream already ending', async () => {
        const v = view({ _manualQuitting: true });
        await v.suspendHost();
        expect(dialogs()).toHaveLength(0);
        expect(v.webrtc.send).not.toHaveBeenCalled();
    });
});

describe('what the /quit says', () => {
    const body = (v) => P._quitBody.call({ _sessionSlot: 0, ...v }, { keepHostSession: true });

    it('that the host is going to sleep, after Suspend only', () => {
        expect(body({ _hostSuspended: true })).toEqual({
            session_slot: 0,
            keep_host_session: true,
            suspending: true,
        });
        expect(body({ _slotUniqueId: 'ab' })).toEqual({
            session_slot: 0,
            client_uniqueid: 'ab',
            keep_host_session: true,
        });
    });
});

describe('the command', () => {
    it('fits in the Run box and asks for sleep, not hibernation', () => {
        expect(SUSPEND_COMMAND.length).toBeLessThanOrEqual(RUN_BOX_MAX);
        expect(SUSPEND_COMMAND).toContain("SetSuspendState('Suspend',$false,$false)");
    });

    it('is not sent on a stream that is already gone', async () => {
        const shortcut = vi.fn();
        const text = vi.fn();
        const sent = await suspendThroughRunBox({ shortcut, text, alive: () => false });
        expect(sent).toBe(false);
        expect(shortcut).not.toHaveBeenCalled();
        expect(text).not.toHaveBeenCalled();
    });
});
