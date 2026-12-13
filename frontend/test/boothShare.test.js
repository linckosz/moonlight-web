/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, beforeEach } from 'vitest';

vi.mock('../js/ui/ShareMenu.js', () => ({
    ShareMenu: class {
        mount() {
            return Promise.resolve(true);
        }
    },
}));

import { BackendClient } from '../js/api/BackendClient.js';
import { StreamView } from '../js/ui/StreamView.js';

/**
 * Booth mode (--noadmin) and Share (issue #40).
 *
 * A booth lets no guest in, so the stream offers no Share — unless the owner
 * set share_in_booth_mode, which the server reports as booth_share. Outside
 * booth mode the field means nothing and Share is there as before.
 */

function authStatus(body) {
    vi.stubGlobal(
        'fetch',
        vi.fn().mockResolvedValue({
            ok: true,
            status: 200,
            json: async () => body,
            text: async () => JSON.stringify(body),
        }),
    );
    return BackendClient.getAuthStatus();
}

/** Just what _mountShareMenu reads: a header and the Quit button beside it. */
function view() {
    const root = document.createElement('div');
    root.innerHTML = '<div class="stream-header"><button id="btn-stream-quit"></button></div>';
    return {
        _playerMode: false,
        _shareMenu: null,
        _rootEl: root,
        host: { supportsLobbies: false },
    };
}

const mount = (v) => StreamView.prototype._mountShareMenu.call(v);

describe('booth mode and Share', () => {
    beforeEach(() => {
        BackendClient._hadSession = false;
    });

    it('reads booth_share only under admin_locked', async () => {
        await authStatus({ authenticated: true, admin_locked: true });
        expect(BackendClient.boothShare).toBe(false);
        await authStatus({ authenticated: true, admin_locked: true, booth_share: false });
        expect(BackendClient.boothShare).toBe(false);
        await authStatus({ authenticated: true, admin_locked: true, booth_share: true });
        expect(BackendClient.boothShare).toBe(true);
        await authStatus({ authenticated: true, admin_locked: false, booth_share: true });
        expect(BackendClient.boothShare).toBe(false);
    });

    it('a booth offers no Share by default', async () => {
        await authStatus({ authenticated: true, admin_locked: true });
        const v = view();
        mount(v);
        expect(v._shareMenu).toBeNull();
    });

    it('a booth with share_in_booth_mode offers Share', async () => {
        await authStatus({ authenticated: true, admin_locked: true, booth_share: true });
        const v = view();
        mount(v);
        expect(v._shareMenu).not.toBeNull();
    });

    it('outside booth mode, Share is there as before', async () => {
        await authStatus({ authenticated: true, admin_locked: false });
        const v = view();
        mount(v);
        expect(v._shareMenu).not.toBeNull();
    });

    // multi_session_enabled (issue #68): read from the status, in admin mode and
    // under --noadmin alike, and the PIN only ever as whether one is asked.
    it('reads multi_session and whether joining asks for the PIN', async () => {
        for (const adminLocked of [false, true]) {
            await authStatus({
                authenticated: true,
                admin_locked: adminLocked,
                multi_session: true,
                multi_session_pin_required: true,
            });
            expect(BackendClient.multiSession).toBe(true);
            expect(BackendClient.multiSessionPinRequired).toBe(true);
        }
        await authStatus({ authenticated: true, multi_session: true });
        expect(BackendClient.multiSession).toBe(true);
        expect(BackendClient.multiSessionPinRequired).toBe(false);
        // The key off: no PIN, whatever else the status says.
        await authStatus({ authenticated: true, multi_session_pin_required: true });
        expect(BackendClient.multiSession).toBe(false);
        expect(BackendClient.multiSessionPinRequired).toBe(false);
    });

    it('a stream with several devices offers Share as any other, booth mode or not', async () => {
        await authStatus({ authenticated: true, multi_session: true });
        const v = view();
        mount(v);
        expect(v._shareMenu).not.toBeNull();
        await authStatus({ authenticated: true, admin_locked: true, multi_session: true });
        const booth = view();
        mount(booth);
        expect(booth._shareMenu).toBeNull();
    });

    // A device that joined shares the host it joined at the full level only:
    // below it the host refuses it the board. An invitation's guest never.
    it('a joined device at the full level offers Share, below it and a guest do not', async () => {
        await authStatus({ authenticated: true, multi_session: true });
        const joined = (gamepad, mouse) => ({
            ...view(),
            _playerMode: true,
            _joined: true,
            _guestUi: false,
            _gamepadAllowed: gamepad,
            _mouseAllowed: mouse,
        });
        const full = joined(true, true);
        mount(full);
        expect(full._shareMenu).not.toBeNull();
        for (const [gamepad, mouse] of [
            [true, false],
            [false, true],
            [false, false],
        ]) {
            const below = joined(gamepad, mouse);
            mount(below);
            expect(below._shareMenu).toBeNull();
        }
        const guest = {
            ...view(),
            _playerMode: true,
            _joined: false,
            _guestUi: true,
            _gamepadAllowed: true,
            _mouseAllowed: true,
        };
        mount(guest);
        expect(guest._shareMenu).toBeNull();
    });

    // In a booth everything is set before anyone comes: a device that joined
    // offers no Share at any level, share_in_booth_mode or not. Its owner does.
    it('a device that joined a booth offers no Share, even at the full level', async () => {
        for (const boothShare of [false, true]) {
            await authStatus({
                authenticated: true,
                admin_locked: true,
                booth_share: boothShare,
                multi_session: true,
            });
            const joined = {
                ...view(),
                _playerMode: true,
                _joined: true,
                _guestUi: false,
                _gamepadAllowed: true,
                _mouseAllowed: true,
            };
            mount(joined);
            expect(joined._shareMenu).toBeNull();
        }
        const owner = view();
        mount(owner);
        expect(owner._shareMenu).not.toBeNull();
    });

    // A machine's name in an exit notice comes from somebody else's device:
    // whatever it says is drawn as text.
    it("draws a forced exit's words as text, never as markup", () => {
        vi.useFakeTimers();
        const root = document.createElement('div');
        const v = {
            _rootEl: root,
            _quitting: false,
            _takenOver: false,
            connected: true,
            _playPowerOff() {},
            quit() {},
        };
        StreamView.prototype._handleForcedExit.call(
            v,
            'T<i>x</i>',
            '<img src=x onerror="alert(1)">',
        );
        const el = root.querySelector('.stream-takeover-overlay');
        expect(el.querySelector('img')).toBe(null);
        expect(el.querySelector('i')).toBe(null);
        expect(el.querySelector('.takeover-sub').textContent).toBe(
            '<img src=x onerror="alert(1)">',
        );
        expect(el.querySelector('.takeover-title').textContent).toBe('T<i>x</i>');
        expect(el.querySelector('.takeover-title').getAttribute('data-text')).toBe('T<i>x</i>');
        vi.useRealTimers();
    });
});
