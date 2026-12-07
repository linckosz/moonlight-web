/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Several devices on one stream (issue #68): the host card says how many other
 * devices still stream the host after this one left it, and offers Stop session
 * when the host says this device may end them (others_streaming, stop_offered).
 * Nothing of it on a host that says neither.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { HostListView } from '../js/ui/HostListView.js';
import { Host } from '../js/models/Host.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { t } from '../js/i18n/i18n.js';

const NATIVE = {
    uuid: 'host-1',
    name: 'Desk',
    state: 'online',
    pairState: 'paired',
    currentGameId: 0,
};

describe('the host card, other devices on its stream', () => {
    let view;

    beforeEach(() => {
        localStorage.clear();
        document.body.innerHTML = '<div id="root"></div>';
        vi.spyOn(console, 'error').mockImplementation(() => {});
        vi.spyOn(BackendClient, 'getAppList').mockResolvedValue({ apps: [] });
    });
    afterEach(() => {
        if (view) view.destroy();
        view = null;
        vi.restoreAllMocks();
        document.body.innerHTML = '';
    });

    const mount = (data) => {
        view = new HostListView(document.getElementById('root'));
        view.hosts = [new Host(data)];
        view.renderList();
        return document.querySelector('.host-card');
    };
    const line = (card) => card.querySelector('.host-others-streaming');
    const stopEntry = (card) => card.querySelector('.btn-stop-session');

    it('says nothing, and offers no stop, on a host that says nothing', () => {
        const card = mount(NATIVE);
        expect(line(card)).toBeNull();
        expect(stopEntry(card)).toBeNull();
    });

    it('says one other device, and offers the stop it may make', () => {
        const card = mount({ ...NATIVE, others_streaming: 1, stop_offered: true });
        expect(line(card).textContent).toBe(t('multiSession.otherDeviceWatching'));
        expect(stopEntry(card)).not.toBeNull();
    });

    it('says how many, without the stop it may not make', () => {
        const card = mount({ ...NATIVE, others_streaming: 3, stop_offered: false });
        expect(line(card).textContent).toBe(t('multiSession.otherDevicesWatching', { count: 3 }));
        expect(stopEntry(card)).toBeNull();
    });

    it('takes nothing but a positive whole count', () => {
        for (const others of [0, -2, 1.5, '2', null]) {
            const card = mount({ ...NATIVE, others_streaming: others, stop_offered: true });
            expect(line(card)).toBeNull();
            expect(stopEntry(card)).toBeNull();
            view.destroy();
            view = null;
        }
    });

    it('keeps the stop of a running app, as before', () => {
        const card = mount({ ...NATIVE, currentGameId: 7 });
        expect(stopEntry(card)).not.toBeNull();
        expect(line(card)).toBeNull();
    });

    it('draws the card again when the count changes', () => {
        const before = new Host({ ...NATIVE, others_streaming: 1, stop_offered: true });
        const after = new Host({ ...NATIVE, others_streaming: 2, stop_offered: true });
        view = new HostListView(document.getElementById('root'));
        expect(view._cardFingerprint(before)).not.toBe(view._cardFingerprint(after));
        const gone = new Host({ ...NATIVE, others_streaming: 1, stop_offered: false });
        expect(view._cardFingerprint(before)).not.toBe(view._cardFingerprint(gone));
    });
});
