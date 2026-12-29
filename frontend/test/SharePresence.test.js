/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Who is in a shared session (issue #47). Pinned down: each arrival and each
 * departure is announced once, by name, to everyone else on the stream; the
 * people already there when a stream starts are not; a guest is never told of
 * their own arrival; and both headers name everyone on hover.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: {
        getShareStatus: vi.fn(),
        playerPresence: vi.fn(),
    },
}));
vi.mock('../js/ui/Toast.js', () => ({
    Toast: { info: vi.fn() },
}));
// No locale is loaded in the TNR: render the key so the assertions can name it.
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key, params) => (params ? key + ' ' + JSON.stringify(params) : key),
}));

import {
    GuestPresence,
    TOAST_NAME_MAX,
    announceChanges,
    guestName,
    guestSidePeople,
    ownerSidePeople,
    presenceChanges,
    toastName,
} from '../js/ui/SharePresence.js';
import { ShareMenu } from '../js/ui/ShareMenu.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { Toast } from '../js/ui/Toast.js';

const toasts = () => Toast.info.mock.calls.map((c) => c[0]);

describe('SharePresence, the people of one look', () => {
    it("names a guest as the board does: the owner's label, else Player N", () => {
        expect(guestName({ slot: 3, name: 'Dana' })).toBe('Dana');
        expect(guestName({ slot: 2, name: '' })).toBe('sharing.playerN {"n":1}');
    });

    it('the owner counts the guests streaming, not the links out', () => {
        const people = ownerSidePeople([
            { slot: 2, state: 'binded', streaming: true, name: 'Dana' },
            { slot: 3, state: 'shared', streaming: false },
            { slot: 4, state: 'binded', streaming: true },
        ]);
        expect([...people.values()]).toEqual(['Dana', 'sharing.playerN {"n":3}']);
    });

    it('a guest counts the host when watching, then every guest', () => {
        const people = guestSidePeople({
            self: 3,
            owner: true,
            players: [{ slot: 2, name: 'Dana' }, { slot: 3 }],
        });
        expect([...people.keys()]).toEqual(['owner', 'p2', 'p3']);
        expect(people.get('owner')).toBe('sharing.presenceHost');
    });

    it('tells who came and who went, never the one skipped', () => {
        const before = new Map([
            ['owner', 'Host'],
            ['p2', 'Dana'],
        ]);
        const after = new Map([
            ['p2', 'Dana'],
            ['p3', 'Sam'],
            ['p4', 'Me'],
        ]);
        expect(presenceChanges(before, after, 'p4')).toEqual({ joined: ['Sam'], left: ['Host'] });
    });
});

describe('GuestPresence, a guest’s header', () => {
    let header;
    let quit;

    beforeEach(() => {
        vi.useFakeTimers();
        Toast.info.mockClear();
        header = document.createElement('div');
        quit = document.createElement('button');
        header.appendChild(quit);
        document.body.appendChild(header);
    });

    afterEach(() => {
        vi.useRealTimers();
        header.remove();
    });

    it('shows everyone, this guest marked, and announces only later changes', async () => {
        BackendClient.playerPresence.mockResolvedValueOnce({
            self: 3,
            owner: true,
            players: [{ slot: 2, name: 'Dana' }, { slot: 3 }],
        });
        const p = new GuestPresence(header, quit);
        p.mount();
        await vi.advanceTimersByTimeAsync(0);

        const btn = header.querySelector('.stream-presence');
        expect(btn.nextSibling).toBe(quit);
        expect(btn.hidden).toBe(false);
        expect(btn.querySelector('.stream-presence-count').textContent).toBe('3');
        expect(btn.title.split('\n')).toEqual([
            'sharing.presenceCount {"count":3}',
            'sharing.presenceHost',
            'Dana',
            'sharing.presenceYou {"name":"sharing.playerN {\\"n\\":2}"}',
        ]);
        // Who was there first is the scene, not news.
        expect(Toast.info).not.toHaveBeenCalled();

        BackendClient.playerPresence.mockResolvedValueOnce({
            self: 3,
            owner: false,
            players: [{ slot: 3 }, { slot: 4, name: 'Sam' }],
        });
        await vi.advanceTimersByTimeAsync(5000);
        expect(toasts()).toEqual([
            'sharing.presenceJoined {"name":"Sam"}',
            'sharing.presenceLeft {"name":"sharing.presenceHost"}',
            'sharing.presenceLeft {"name":"Dana"}',
        ]);
        expect(btn.querySelector('.stream-presence-count').textContent).toBe('2');

        p.destroy();
        expect(header.querySelector('.stream-presence')).toBeNull();
    });

    it('stands aside for another People button, its toasts going on', async () => {
        const look = (...slots) => ({
            self: 2,
            owner: true,
            players: slots.map((slot) => ({ slot })),
        });
        const p = new GuestPresence(header, quit);
        const counts = [];
        p.onCount = (n) => counts.push(n);
        expect(p.count).toBe(0);
        BackendClient.playerPresence.mockResolvedValueOnce(look(2));
        p.mount();
        const btn = header.querySelector('.stream-presence');
        // Nothing to show before the first look.
        p.standAside(false);
        expect(btn.hidden).toBe(true);
        await vi.advanceTimersByTimeAsync(0);
        expect(btn.hidden).toBe(false);
        p.standAside(true);
        expect(btn.hidden).toBe(true);
        BackendClient.playerPresence.mockResolvedValueOnce(look(2, 3));
        await vi.advanceTimersByTimeAsync(5000);
        expect(btn.hidden).toBe(true);
        expect(toasts()).toHaveLength(1);
        expect(p.count).toBe(3);
        expect(counts).toEqual([2, 3]);
        p.standAside(false);
        expect(btn.hidden).toBe(false);
        expect(btn.querySelector('.stream-presence-count').textContent).toBe('3');
        p.destroy();
        expect(() => p.standAside(true)).not.toThrow();
    });

    it('keeps the last count through a failed look', async () => {
        BackendClient.playerPresence.mockResolvedValueOnce({
            self: 2,
            owner: true,
            players: [{ slot: 2 }],
        });
        const p = new GuestPresence(header, quit);
        p.mount();
        await vi.advanceTimersByTimeAsync(0);
        BackendClient.playerPresence.mockRejectedValueOnce(new Error('offline'));
        await vi.advanceTimersByTimeAsync(5000);
        expect(header.querySelector('.stream-presence-count').textContent).toBe('2');
        expect(Toast.info).not.toHaveBeenCalled();
        p.destroy();
    });
});

describe("ShareMenu, the owner's header", () => {
    beforeEach(() => {
        vi.useFakeTimers();
        Toast.info.mockClear();
    });
    afterEach(() => vi.useRealTimers());

    it('names the guests on hover and announces each arrival and departure', async () => {
        const header = document.createElement('div');
        const quit = document.createElement('button');
        header.appendChild(quit);
        BackendClient.getShareStatus.mockResolvedValueOnce({
            slots: [{ slot: 2, state: 'binded', streaming: true, name: 'Dana' }],
        });
        const menu = new ShareMenu(header, quit, { uuid: 'h' });
        await menu.mount();
        const btn = header.querySelector('.share-btn');
        expect(btn.title.split('\n')).toEqual([
            'sharing.presenceCount {"count":2}',
            'sharing.presenceYouHost',
            'Dana',
        ]);
        expect(Toast.info).not.toHaveBeenCalled();

        BackendClient.getShareStatus.mockResolvedValueOnce({
            slots: [
                { slot: 2, state: 'binded', streaming: false, name: 'Dana' },
                { slot: 3, state: 'binded', streaming: true },
            ],
        });
        await menu.refresh();
        expect(toasts()).toEqual([
            'sharing.presenceJoined {"name":"sharing.playerN {\\"n\\":2}"}',
            'sharing.presenceLeft {"name":"Dana"}',
        ]);

        BackendClient.getShareStatus.mockResolvedValueOnce({ slots: [] });
        await menu.refresh();
        expect(btn.title).toBe('');
        menu.destroy();
    });

    it('leaves the arrival of a joined device to the People window, only while it is on', async () => {
        const header = document.createElement('div');
        const quit = document.createElement('button');
        header.appendChild(quit);
        BackendClient.getShareStatus.mockResolvedValueOnce({ slots: [] });
        const menu = new ShareMenu(header, quit, { uuid: 'h' });
        await menu.mount();
        let peopleOn = false;
        menu.joinedAnnounced = () => peopleOn;

        // No People window: the board still says a joined device came.
        BackendClient.getShareStatus.mockResolvedValueOnce({
            slots: [{ slot: 9, state: 'binded', streaming: true, name: 'TV', joined: true }],
        });
        await menu.refresh();
        expect(toasts()).toEqual(['sharing.presenceJoined {"name":"TV"}']);

        // With it: one toast for each arrival, the People window's; a link
        // guest's arrival and a joined device's departure stay the board's.
        Toast.info.mockClear();
        peopleOn = true;
        BackendClient.getShareStatus.mockResolvedValueOnce({
            slots: [
                { slot: 2, state: 'binded', streaming: true, name: 'Quilla' },
                { slot: 10, state: 'binded', streaming: true, name: 'Tab', joined: true },
            ],
        });
        await menu.refresh();
        expect(toasts()).toEqual([
            'sharing.presenceJoined {"name":"Quilla"}',
            'sharing.presenceLeft {"name":"TV"}',
        ]);
        menu.destroy();
    });
});

describe('a name in a toast', () => {
    it('keeps no control or direction mark, and is cut short past its length', () => {
        expect(toastName('Qui\u202e\u2066lla\u0007\n')).toBe('Quilla');
        expect(toastName('  Quilla  ')).toBe('Quilla');
        expect(toastName(undefined)).toBe('');
        const long = 'x'.repeat(TOAST_NAME_MAX + 5);
        expect(toastName(long)).toBe(`${'x'.repeat(TOAST_NAME_MAX)}\u2026`);
        expect(toastName('x'.repeat(TOAST_NAME_MAX))).toBe('x'.repeat(TOAST_NAME_MAX));
    });

    it('is the one each toast shows', () => {
        Toast.info.mockClear();
        announceChanges({ joined: ['A\u202eB'], left: ['C\u0000'] });
        expect(toasts()).toEqual([
            'sharing.presenceJoined {"name":"AB"}',
            'sharing.presenceLeft {"name":"C"}',
        ]);
    });
});
