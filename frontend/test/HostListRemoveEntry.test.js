/*
 * MoonlightWeb — frontend TNR. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * A host's menu offers Remove on every remembered machine, and not on this
 * PC's own host: that one is there while the native host is enabled, and the
 * server refuses to remove it.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: { adminLocked: false, getHosts: vi.fn(), getAppList: vi.fn() },
}));
vi.mock('../js/i18n/i18n.js', () => ({ t: (key) => key }));

import { HostListView } from '../js/ui/HostListView.js';
import { Host } from '../js/models/Host.js';
import { BackendClient } from '../js/api/BackendClient.js';

const removeEntry = (view, fields) => {
    const holder = document.createElement('div');
    holder.innerHTML = view.renderCard(new Host({ uuid: 'h1', name: 'One', ...fields }));
    return holder.querySelector('.btn-remove');
};

describe("the Remove entry of a host's menu", () => {
    let view;

    beforeEach(() => {
        BackendClient.adminLocked = false;
        document.body.innerHTML = '<div id="root"></div>';
        view = new HostListView(document.getElementById('root'));
        view.canAdminister = true;
    });

    afterEach(() => {
        view.destroy();
        localStorage.clear();
    });

    it.each([
        ['a Sunshine host', {}],
        ['a managed host', { backendType: 'wolf' }],
    ])('is offered on %s', (_name, fields) => {
        expect(removeEntry(view, fields)).not.toBe(null);
    });

    it("is not offered on this PC's own host", () => {
        expect(removeEntry(view, { backendType: 'native' })).toBe(null);
    });

    it('stays away from a booth', () => {
        BackendClient.adminLocked = true;
        expect(removeEntry(view, {})).toBe(null);
    });
});
