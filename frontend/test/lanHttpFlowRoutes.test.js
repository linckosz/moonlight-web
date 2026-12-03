/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
/**
 * A TV on plain HTTP (lan_http_clients) reaches only the routes LanHttp.cpp
 * lists in kRoutes: any other answers 404 there, whatever guards it elsewhere.
 * Every request a launch, a Stop and the closing of a host's app make must be
 * one of them, or it dies on the first one that is not (#42: the launch
 * proof).
 *
 * The list is read from the C++ itself, so a request added to these flows, or
 * a route taken off the list, fails here. The two halves are C++ and
 * JavaScript, and nothing else would catch them drifting apart.
 */
import { describe, it, expect, beforeEach, vi } from 'vitest';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';
import { BackendClient } from '../js/api/BackendClient.js';

const REPO = join(dirname(fileURLToPath(import.meta.url)), '..', '..');

/** kRoutes as LanHttp.cpp writes it: [{method, path}]. */
function lanHttpRoutes() {
    const source = readFileSync(join(REPO, 'backend', 'src', 'server', 'LanHttp.cpp'), 'utf8');
    const block = source.match(/const Route kRoutes\[\] = \{([\s\S]*?)\n\};/);
    if (!block) throw new Error('no kRoutes in LanHttp.cpp');
    return [...block[1].matchAll(/\{"([A-Z]+)", "([^"]+)"\}/g)].map((m) => ({
        method: m[1],
        path: m[2],
    }));
}

/** LanHttp's matches(): one "*" for one segment, never empty. */
function matches(pattern, path) {
    const want = pattern.split('/');
    const got = path.split('/');
    if (want.length !== got.length) return false;
    return want.every((w, i) => (w === '*' ? got[i] !== '' : w === got[i]));
}

function jsonResponse(body, status = 200) {
    return {
        ok: status >= 200 && status < 300,
        status,
        json: async () => body,
        text: async () => JSON.stringify(body),
    };
}

/**
 * The server as a TV on plain HTTP finds it: a route off the list answers
 * 404, the proofs answer {required:false} (LaunchGate: a TV signs nothing),
 * a launch starts a worker's stream. Every request is recorded.
 */
function tvServer(routes) {
    const calls = [];
    const fetchMock = vi.fn().mockImplementation((url, init) => {
        const method = init?.method || 'GET';
        const path = String(url).split('?')[0];
        calls.push({ method, path });
        if (!routes.some((r) => r.method === method && matches(r.path, path)))
            return Promise.resolve(jsonResponse({ error: 'Not found' }, 404));
        if (/\/(launch-proof|quit-ticket)$/.test(path))
            return Promise.resolve(jsonResponse({ required: false }));
        if (path.endsWith('/start'))
            return Promise.resolve(jsonResponse({ status: 'streaming', slot: 0, stream_id: 's1' }));
        return Promise.resolve(jsonResponse({ ok: true }));
    });
    vi.stubGlobal('fetch', fetchMock);
    return calls;
}

// The admin key's probe: off the list on purpose (a TV holds no admin key).
// A write goes out without the header when it fails, as it does there.
const isAdminKeyProbe = (c) => c.method === 'GET' && c.path === '/api/admin/token';

describe('a TV on plain HTTP: launch, Stop and stop-session stay on its routes (#42)', () => {
    beforeEach(() => {
        vi.restoreAllMocks();
        localStorage.clear();
        sessionStorage.clear();
        BackendClient._adminKeyPromise = null;
        BackendClient._hadSession = false;
    });

    it('reads the list from LanHttp.cpp', () => {
        const routes = lanHttpRoutes();
        expect(routes).toContainEqual({ method: 'POST', path: '/api/hosts/*/start' });
        expect(routes.length).toBeGreaterThanOrEqual(10);
    });

    it('a launch, its quit ticket, a Stop and stop-session ask nothing off the list', async () => {
        const routes = lanHttpRoutes();
        const calls = tvServer(routes);

        const started = await BackendClient.launchApp('host1', 42, {});
        expect(started.status).toBe('streaming');
        // The quit ticket is asked without being awaited: let it go out.
        await new Promise((resolve) => setTimeout(resolve, 0));
        await BackendClient.quitApp('host1', { session_slot: 0 });
        // "Quit and launch", "Close the app": the host's app, closed.
        await BackendClient.stopHostSession('host1');

        const asked = calls.filter((c) => !isAdminKeyProbe(c));
        const off = asked.filter(
            (c) => !routes.some((r) => r.method === c.method && matches(r.path, c.path)),
        );
        expect(off).toEqual([]);
        // And the flows did go through each of their steps.
        expect(asked.map((c) => `${c.method} ${c.path}`)).toEqual(
            expect.arrayContaining([
                'POST /api/hosts/host1/launch-proof',
                'POST /api/hosts/host1/start',
                'POST /api/hosts/host1/quit-ticket',
                'POST /api/hosts/host1/quit',
                'POST /api/hosts/host1/stop-session',
            ]),
        );
    });
});
