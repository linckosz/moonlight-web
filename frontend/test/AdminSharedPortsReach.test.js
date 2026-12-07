/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * How far the shared ports reach, under the box "One shared port for
 * streams": the server's verdict in one line, and a button that asks it
 * again, once a minute at most. Nothing is shown while the shared ports are
 * not in use (the server sends no verdict then), nor while the box is being
 * changed; nothing is asked on the LAN only.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: {
        getAdminSettings: vi.fn(),
        saveAdminSettings: vi.fn(),
        checkSharedPorts: vi.fn(),
        getAuthStatus: vi.fn(),
        getGamepadDriver: vi.fn(async () => ({})),
    },
}));
vi.mock('../js/ui/Toast.js', () => ({
    Toast: { success: vi.fn(), error: vi.fn(), warning: vi.fn(), info: vi.fn() },
}));
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key) => 'text:' + key,
}));

import { AdminView } from '../js/ui/AdminView.js';
import { BackendClient } from '../js/api/BackendClient.js';

const admin = (extra) => ({
    ice_udp_mux: true,
    shared_ports_running: true,
    restart_pending: false,
    ...extra,
});

describe('AdminView — how far the shared ports reach', () => {
    let view;

    beforeEach(() => {
        document.body.innerHTML = '<div></div>';
        view = new AdminView(document.body.firstElementChild, () => {});
        view._hasAdminAccess = true;
        BackendClient.getAdminSettings.mockReset();
        BackendClient.checkSharedPorts.mockReset();
    });

    afterEach(() => {
        view.destroy();
        vi.useRealTimers();
    });

    const show = async (extra) => {
        BackendClient.getAdminSettings.mockResolvedValue(admin(extra));
        await view._loadState();
        view.render();
        view.bindEvents();
        return {
            line: document.querySelector('#shared-ports-reach p'),
            button: document.querySelector('#btn-shared-ports-check'),
        };
    };

    it('shows nothing when the server sends no verdict', async () => {
        await show({});
        expect(document.querySelector('#shared-ports-reach')).toBeNull();
        await show({ shared_ports_running: false, ice_udp_mux: false });
        expect(document.querySelector('#shared-ports-reach')).toBeNull();
    });

    it('says each verdict in its own words', async () => {
        const words = {
            reliable: 'text:admin.sharedPortsReachReliable',
            risky: 'text:admin.sharedPortsReachRisky',
            unreachable: 'text:admin.sharedPortsReachUnreachable',
            unknown: 'text:admin.sharedPortsReachUnknown',
            lan_only: 'text:admin.sharedPortsReachLanOnly',
            // A word this page does not know reads as "not checked yet"
            later: 'text:admin.sharedPortsReachUnknown',
        };
        for (const [verdict, text] of Object.entries(words)) {
            const { line } = await show({ shared_ports_reach: verdict });
            expect(line.textContent).toBe(text);
        }
    });

    it('offers "Check again", but never on the LAN only', async () => {
        const { button } = await show({ shared_ports_reach: 'risky' });
        expect(button.textContent).toBe('text:admin.sharedPortsCheckAgain');
        expect(button.disabled).toBe(false);
        const lan = await show({ shared_ports_reach: 'lan_only' });
        expect(lan.button).toBeNull();
    });

    it('says a question is under way, and reads again until it is answered', async () => {
        vi.useFakeTimers();
        const { line, button } = await show({
            shared_ports_reach: 'unknown',
            shared_ports_reach_checking: true,
        });
        expect(line.textContent).toBe('text:admin.sharedPortsReachChecking');
        expect(button.disabled).toBe(true);
        expect(button.textContent).toBe('text:admin.sharedPortsReachChecking');
        BackendClient.getAdminSettings.mockResolvedValue(
            admin({ shared_ports_reach: 'reliable', shared_ports_reach_next_s: 50 }),
        );
        await vi.advanceTimersByTimeAsync(3000);
        expect(document.querySelector('#shared-ports-reach p').textContent).toBe(
            'text:admin.sharedPortsReachReliable',
        );
        // Once a minute: the button waits for the server's word, then wakes
        expect(document.querySelector('#btn-shared-ports-check').disabled).toBe(true);
        await vi.advanceTimersByTimeAsync(50 * 1000 + 500);
        expect(document.querySelector('#btn-shared-ports-check').disabled).toBe(false);
    });

    it('asks again on a click, and shows what comes back', async () => {
        vi.useFakeTimers();
        const { button } = await show({ shared_ports_reach: 'risky' });
        BackendClient.checkSharedPorts.mockResolvedValue({
            status: 'checking',
            shared_ports_reach: 'risky',
            shared_ports_reach_checking: true,
            shared_ports_reach_next_s: 0,
        });
        button.click();
        await vi.advanceTimersByTimeAsync(0);
        expect(BackendClient.checkSharedPorts).toHaveBeenCalledTimes(1);
        expect(document.querySelector('#shared-ports-reach p').textContent).toBe(
            'text:admin.sharedPortsReachChecking',
        );
        BackendClient.getAdminSettings.mockResolvedValue(
            admin({ shared_ports_reach: 'unreachable', shared_ports_reach_next_s: 57 }),
        );
        await vi.advanceTimersByTimeAsync(3000);
        expect(document.querySelector('#shared-ports-reach p').textContent).toBe(
            'text:admin.sharedPortsReachUnreachable',
        );
    });

    it('reads the server again when the click is refused', async () => {
        const { button } = await show({ shared_ports_reach: 'risky' });
        BackendClient.checkSharedPorts.mockRejectedValue(new Error('too_soon'));
        BackendClient.getAdminSettings.mockResolvedValue(
            admin({ shared_ports_reach: 'risky', shared_ports_reach_next_s: 40 }),
        );
        const quiet = vi.spyOn(console, 'error').mockImplementation(() => {});
        button.click();
        await vi.waitFor(() =>
            expect(document.querySelector('#btn-shared-ports-check').disabled).toBe(true),
        );
        quiet.mockRestore();
    });

    it('is not shown while the box is being changed', async () => {
        const { button } = await show({ shared_ports_reach: 'reliable' });
        expect(button).not.toBeNull();
        const box = document.querySelector('#chk-shared-ports');
        box.checked = false;
        box.dispatchEvent(new Event('change'));
        expect(document.querySelector('#shared-ports-reach')).toBeNull();
        // Cancel: it comes back
        document.querySelector('#btn-shared-ports-cancel').click();
        expect(document.querySelector('#shared-ports-reach p').textContent).toBe(
            'text:admin.sharedPortsReachReliable',
        );
    });

    it('stops reading the server once the page is left', async () => {
        vi.useFakeTimers();
        await show({ shared_ports_reach: 'unknown' });
        const reads = BackendClient.getAdminSettings.mock.calls.length;
        view.destroy();
        await vi.advanceTimersByTimeAsync(10 * 1000);
        expect(BackendClient.getAdminSettings.mock.calls.length).toBe(reads);
    });
});
