/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * No router answered UPnP (its UPnP is off, or there is none). The page says
 * what that changes and names the one port to forward by hand, the first of
 * the stream block. Not while the router is still looked for, and not when
 * the owner turned UPnP off.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: { getInternetStatus: vi.fn(), getGamepadDriver: vi.fn(async () => ({})) },
}));
vi.mock('../js/ui/Toast.js', () => ({
    Toast: { success: vi.fn(), error: vi.fn(), warning: vi.fn() },
}));
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key, params) => 'text:' + key + (params ? ' ' + JSON.stringify(params) : ''),
}));

import { AdminView } from '../js/ui/AdminView.js';
import { BackendClient } from '../js/api/BackendClient.js';

const status = (extra) => ({
    internet_access_enabled: true,
    active: true,
    phase: 'active',
    upnp_enabled: true,
    upnp_available: false,
    media_port_first: 48550,
    media_port_last: 48561,
    rendezvous: { url: 'https://stream.moonlightweb.top/a1b2c3d4e5f6g7h8j9k0m1n2p3', online: true },
    ...extra,
});

describe('AdminView — no router answered UPnP', () => {
    let view;

    beforeEach(() => {
        document.body.innerHTML = '<div></div>';
        view = new AdminView(document.body.firstElementChild, () => {});
        view._hasAdminAccess = true;
        BackendClient.getInternetStatus.mockReset();
    });

    afterEach(() => view.destroy());

    const show = async (extra) => {
        BackendClient.getInternetStatus.mockResolvedValue(status(extra));
        await view._loadInternetState();
        view.render();
        return document.querySelector('#internet-upnp-no-router');
    };

    it('shows the line, with the first port of the stream block', async () => {
        const note = await show({ upnp_no_router: true });
        expect(note).not.toBeNull();
        expect(note.textContent).toBe('text:admin.upnpNoRouter {"port":48550}');
        expect(note.closest('.internet-info-box')).not.toBeNull();
        expect(document.querySelector('.internet-info-error')).toBeNull();
    });

    it('is not shown while the router is looked for, or when one answered', async () => {
        for (const extra of [{}, { upnp_no_router: false }, { upnp_available: true }]) {
            expect(await show(extra)).toBeNull();
        }
    });

    it('is not shown when the owner turned UPnP off', async () => {
        expect(await show({ upnp_no_router: true, upnp_enabled: false })).toBeNull();
    });
});
