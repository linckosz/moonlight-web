/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * LINKALERT: the admin page says, under the link, when what it knows says
 * the link may not work from outside or from this home network (a PC behind
 * a second router, the provider's NAT, no router forward, UDP blocked). Two
 * words the page already has, put together (util/LinkReach.js); no address.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: { getInternetStatus: vi.fn(), getGamepadDriver: vi.fn(async () => ({})) },
}));
vi.mock('../js/ui/Toast.js', () => ({
    Toast: { success: vi.fn(), error: vi.fn(), warning: vi.fn() },
}));
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key) => 'text:' + key,
}));

import { AdminView } from '../js/ui/AdminView.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { linkReach, linkReachWarns, LINK_REACH_TEXT } from '../js/util/LinkReach.js';

describe('LinkReach — the state from the two words', () => {
    it('follows the shared ports, then the router', () => {
        expect(linkReach('reliable', 'public')).toBe('ok');
        expect(linkReach('reliable', 'unknown')).toBe('ok');
        expect(linkReach('unreachable', 'public')).toBe('unreachable');
        expect(linkReach('unreachable', 'private')).toBe('unreachable');
        expect(linkReach('risky', 'operator')).toBe('operator_nat');
        expect(linkReach('risky', 'private')).toBe('second_router');
        expect(linkReach('risky', 'public')).toBe('outside_only');
        expect(linkReach('risky', 'unknown')).toBe('outside_only');
        expect(linkReach('risky', undefined)).toBe('outside_only');
    });

    it('says nothing when nothing was asked', () => {
        for (const reach of ['unknown', 'lan_only', '', undefined, null, 'other']) {
            expect(linkReach(reach, 'private')).toBe('unknown');
        }
    });

    it('has a text for each state that warns, and none for the others', () => {
        for (const state of ['outside_only', 'second_router', 'operator_nat', 'unreachable']) {
            expect(linkReachWarns(state)).toBe(true);
            expect(LINK_REACH_TEXT[state]).toMatch(/^admin\.linkReach/);
        }
        for (const state of ['ok', 'unknown', 'toString', '']) {
            expect(linkReachWarns(state)).toBe(false);
        }
    });
});

const status = (extra) => ({
    internet_access_enabled: true,
    active: true,
    phase: 'active',
    upnp_enabled: true,
    upnp_available: true,
    public_ip: '203.0.113.7',
    rendezvous: { url: 'https://stream.moonlightweb.top/a1b2c3d4e5f6g7h8j9k0m1n2p3', online: true },
    ...extra,
});

describe('AdminView — the line under the link', () => {
    let view;

    beforeEach(() => {
        document.body.innerHTML = '<div></div>';
        view = new AdminView(document.body.firstElementChild, () => {});
        view._hasAdminAccess = true;
        BackendClient.getInternetStatus.mockReset();
    });

    afterEach(() => view.destroy());

    const show = async (reach, extra) => {
        BackendClient.getInternetStatus.mockResolvedValue(status(extra));
        await view._loadInternetState();
        if (reach !== undefined) view._takeSharedPortsReach({ shared_ports_reach: reach });
        view.render();
        const note = document.querySelector('#rendezvous-note');
        return {
            first: note?.querySelector('p.admin-url-note')?.textContent,
            line: document.querySelector('#link-reach'),
        };
    };

    it('says "from anywhere" when a forward leads back here', async () => {
        const { first, line } = await show('reliable', { router_address_kind: 'public' });
        expect(first).toBe('text:admin.rendezvousReady');
        expect(line).toBeNull();
    });

    it('says nothing more while the shared ports were not asked', async () => {
        for (const reach of [undefined, 'unknown', 'lan_only']) {
            const { first, line } = await show(reach, { router_address_kind: 'private' });
            expect(first).toBe('text:admin.rendezvousReady');
            expect(line).toBeNull();
        }
    });

    it.each([
        ['risky', 'public', 'outside_only', 'admin.linkReachOutsideOnly'],
        ['risky', 'unknown', 'outside_only', 'admin.linkReachOutsideOnly'],
        ['risky', 'private', 'second_router', 'admin.linkReachSecondRouter'],
        ['risky', 'operator', 'operator_nat', 'admin.linkReachOperatorNat'],
        ['unreachable', 'public', 'unreachable', 'admin.linkReachUnreachable'],
    ])('reach %s, router %s: %s', async (reach, kind, state, key) => {
        const { first, line } = await show(reach, { router_address_kind: kind });
        expect(first).toBe('text:admin.rendezvousLeads');
        expect(line).not.toBeNull();
        expect(line.dataset.state).toBe(state);
        expect(line.textContent).toBe('text:' + key);
        // No address of any kind in what is added.
        expect(line.outerHTML).not.toMatch(/\d+\.\d+\.\d+\.\d+/);
    });

    it('keeps the line when the link is down, and says it is down', async () => {
        const { first, line } = await show('risky', {
            router_address_kind: 'private',
            rendezvous: {
                url: 'https://stream.moonlightweb.top/a1b2c3d4e5f6g7h8j9k0m1n2p3',
                online: false,
            },
        });
        expect(first).toBe('text:admin.rendezvousOffline');
        expect(line.dataset.state).toBe('second_router');
    });

    it('takes a router word it does not know as nothing', async () => {
        const { line } = await show('risky', { router_address_kind: 42 });
        expect(view._routerAddressKind).toBe('unknown');
        expect(line.dataset.state).toBe('outside_only');
    });

    it('follows a new verdict without drawing the whole page again', async () => {
        await show('reliable', { router_address_kind: 'public' });
        expect(document.querySelector('#link-reach')).toBeNull();
        view._takeSharedPortsReach({ shared_ports_reach: 'unreachable' });
        view._refreshRouterPortBoxes();
        expect(document.querySelector('#link-reach').dataset.state).toBe('unreachable');
        expect(document.querySelectorAll('#rendezvous-note')).toHaveLength(1);
    });
});
