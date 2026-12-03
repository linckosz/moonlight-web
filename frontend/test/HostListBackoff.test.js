/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The host list while the line to the machine is down. Until 03/12/2026 it was
 * asked again 3 s after every attempt, each attempt waited for the service
 * worker's 30 s "did not answer", and each failure wrote one line to the
 * server's client log: about an hour of outage left more than a hundred lines.
 * Pinned down: the next attempt waits longer after each failure (3, 6, 12, 24,
 * then 60 s), the first success brings it back to 3 s, and an outage writes one
 * line when it starts and one when it ends.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: {
        getHosts: vi.fn(),
        getAppList: vi.fn(),
        scanHosts: vi.fn(async () => ({})),
        checkForUpdate: vi.fn(async () => ({})),
    },
}));

import { HostListView, hostPollDelay } from '../js/ui/HostListView.js';
import { BackendClient } from '../js/api/BackendClient.js';

const DESK = { uuid: 'h1', name: 'BENCH-DESK', state: 'online', pairState: 'paired' };

describe('hostPollDelay', () => {
    it('waits 3 s while the machine answers, then 6, 12, 24 and at most 60 s', () => {
        expect([0, 1, 2, 3, 4, 5, 9, 1000].map(hostPollDelay)).toEqual([
            3000, 6000, 12000, 24000, 60000, 60000, 60000, 60000,
        ]);
    });

    it('treats a missing or odd count as no failure', () => {
        expect(hostPollDelay(undefined)).toBe(3000);
        expect(hostPollDelay(-2)).toBe(3000);
    });
});

describe('HostListView, refreshes while the line is down', () => {
    let view;
    let errors;
    let infos;

    beforeEach(() => {
        localStorage.clear();
        vi.clearAllMocks();
        BackendClient.getAppList.mockReturnValue(new Promise(() => {}));
        document.body.innerHTML = '<div id="root"></div>';
        view = new HostListView(document.getElementById('root'));
        // The page the list is drawn into, as start() finds it: without it a
        // successful answer fails to render and reads as one more failure.
        view.renderShell();
        view._active = true;
        errors = vi.spyOn(console, 'error').mockImplementation(() => {});
        infos = vi.spyOn(console, 'info').mockImplementation(() => {});
    });

    afterEach(() => {
        view.destroy();
        vi.restoreAllMocks();
    });

    const failures = () =>
        errors.mock.calls.filter((c) => String(c[0]).includes('Failed to refresh hosts'));
    const recoveries = () =>
        infos.mock.calls.filter((c) => String(c[0]).includes('Host list back after'));

    it('writes one line when the outage starts and one when it ends', async () => {
        BackendClient.getHosts.mockRejectedValue(new Error('Request failed (504)'));
        for (let i = 0; i < 5; i++) await view.refresh();
        expect(failures()).toHaveLength(1);
        expect(recoveries()).toHaveLength(0);
        expect(view._refreshFailures).toBe(5);

        BackendClient.getHosts.mockResolvedValue({ hosts: [DESK] });
        await view.refresh();
        expect(recoveries()).toHaveLength(1);
        expect(String(recoveries()[0][0])).toContain('after 5 failed refresh(es)');
        expect(view._refreshFailures).toBe(0);

        // A second outage is a new one: its own first line.
        BackendClient.getHosts.mockRejectedValue(new Error('Request failed (504)'));
        await view.refresh();
        expect(failures()).toHaveLength(2);
    });

    it('says nothing on a success that follows a success', async () => {
        BackendClient.getHosts.mockResolvedValue({ hosts: [DESK] });
        await view.refresh();
        await view.refresh();
        expect(recoveries()).toHaveLength(0);
        expect(failures()).toHaveLength(0);
    });

    it('spaces the next attempt by the failures so far', async () => {
        vi.useFakeTimers();
        try {
            BackendClient.getHosts.mockRejectedValue(new Error('Request failed (504)'));
            const delays = [];
            const real = view.scheduleNextPoll.bind(view);
            view.scheduleNextPoll = (delay) => {
                delays.push(delay);
                real(delay);
            };
            view.scheduleNextPoll(0);
            for (let i = 0; i < 6; i++) await vi.advanceTimersToNextTimerAsync();
            expect(delays).toEqual([0, 6000, 12000, 24000, 60000, 60000, 60000]);

            BackendClient.getHosts.mockResolvedValue({ hosts: [DESK] });
            await vi.advanceTimersToNextTimerAsync();
            expect(delays[delays.length - 1]).toBe(3000);
        } finally {
            vi.useRealTimers();
        }
    });
});
