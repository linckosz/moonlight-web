/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: { getHosts: vi.fn(), getAppList: vi.fn() },
}));

import { HostListView, EMPTY_CTA_GRACE_MS } from '../js/ui/HostListView.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { saveCachedHosts } from '../js/util/hostListCache.js';

const SUN = { uuid: 'h1', name: 'BENCH-DESK', state: 'online', pairState: 'paired' };

// An empty host list is the one place where the answer is not on the page:
// MoonlightWeb streams a machine, it does not make one streamable. So it names
// what is missing and links to Sunshine — a link, never an install.
describe('empty host list — the Sunshine invitation', () => {
    let view;
    let container;

    beforeEach(() => {
        vi.useFakeTimers();
        vi.clearAllMocks();
        BackendClient.getAppList.mockReturnValue(new Promise(() => {}));
        document.body.innerHTML = '<div id="root"></div>';
        container = document.getElementById('root');
        view = new HostListView(container);
        view._active = true;
        view.renderShell();
    });

    afterEach(() => {
        if (view) view.destroy();
        view = null;
        localStorage.clear();
        vi.useRealTimers();
    });

    const cta = () => container.querySelector('.hosts-empty-cta');
    const link = () => container.querySelector('.hosts-empty-cta a');

    it('says nothing before the first answer has come back', () => {
        view.renderList();
        expect(container.querySelector('.hosts-empty')).not.toBe(null);
        expect(cta()).toBe(null);
    });

    it('invites once the list has stayed empty for the whole wait', async () => {
        BackendClient.getHosts.mockResolvedValue({ hosts: [] });
        await view.refresh();
        expect(cta()).toBe(null);
        vi.advanceTimersByTime(EMPTY_CTA_GRACE_MS - 1);
        expect(cta()).toBe(null);
        vi.advanceTimersByTime(1);
        expect(cta()).not.toBe(null);
        expect(link().getAttribute('href')).toBe(
            'https://github.com/LizardByte/Sunshine/releases/latest',
        );
        // Somebody else's site: opened away from this page, and told not to
        // hand it a handle back to us.
        expect(link().getAttribute('target')).toBe('_blank');
        expect(link().getAttribute('rel')).toContain('noopener');
    });

    // An empty answer leaves the fingerprint exactly as it was, so the case
    // that most needs a repaint is the one no change signals.
    it('repaints on the first answer even though nothing changed', async () => {
        BackendClient.getHosts.mockResolvedValue({ hosts: [] });
        const spy = vi.spyOn(view, 'renderList');
        await view.refresh();
        expect(spy).toHaveBeenCalled();
    });

    it('says nothing at all once a host is there', async () => {
        BackendClient.getHosts.mockResolvedValue({
            hosts: [{ uuid: 'h1', name: 'BENCH-DESK', state: 'online', pairState: 'paired' }],
        });
        await view.refresh();
        expect(container.querySelector('.hosts-empty')).toBe(null);
        expect(cta()).toBe(null);
    });

    // The invitation is a link and nothing else: no button that would make this
    // app fetch or run somebody else's installer.
    it('offers no install action of its own', async () => {
        BackendClient.getHosts.mockResolvedValue({ hosts: [] });
        await view.refresh();
        vi.advanceTimersByTime(EMPTY_CTA_GRACE_MS);
        expect(cta().querySelector('button')).toBe(null);
        expect(link().hasAttribute('download')).toBe(false);
    });

    // Right after pairing, the machine's own Sunshine is often not in the first
    // answer: the server is still looking for it on the network. The
    // invitation flashed for a few seconds in front of a host about to appear.
    it('never invites when the host comes in the next answer', async () => {
        BackendClient.getHosts.mockResolvedValueOnce({ hosts: [] });
        await view.refresh();
        vi.advanceTimersByTime(3000);
        expect(cta()).toBe(null);
        BackendClient.getHosts.mockResolvedValueOnce({ hosts: [SUN] });
        await view.refresh();
        expect(container.querySelector('.host-card')).not.toBe(null);
        vi.advanceTimersByTime(EMPTY_CTA_GRACE_MS);
        expect(container.querySelector('.hosts-empty')).toBe(null);
        expect(cta()).toBe(null);
    });

    it('waits again in full once a host has come and gone', async () => {
        BackendClient.getHosts.mockResolvedValueOnce({ hosts: [] });
        await view.refresh();
        vi.advanceTimersByTime(EMPTY_CTA_GRACE_MS - 1000);
        BackendClient.getHosts.mockResolvedValueOnce({ hosts: [SUN] });
        await view.refresh();
        view.hosts = [];
        view.renderList();
        vi.advanceTimersByTime(EMPTY_CTA_GRACE_MS - 1);
        expect(cta()).toBe(null);
        vi.advanceTimersByTime(1);
        expect(cta()).not.toBe(null);
    });

    it('never invites in front of the hosts remembered from the last visit', async () => {
        saveCachedHosts('machine-a', [SUN]);
        view.memoryKey = 'machine-a';
        view._drawRememberedHosts();
        expect(cta()).toBe(null);
        BackendClient.getHosts.mockResolvedValue({ hosts: [SUN] });
        await view.refresh();
        vi.advanceTimersByTime(EMPTY_CTA_GRACE_MS);
        expect(container.querySelector('.host-card')).not.toBe(null);
        expect(cta()).toBe(null);
    });
});
