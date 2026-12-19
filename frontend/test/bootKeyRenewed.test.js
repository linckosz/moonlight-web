/*
 * MoonlightWeb — frontend TNR. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * A browser with a new pairing key, on the entry page (bootstrap/v1/boot.js).
 *
 * The machine refuses, on this channel, the session cookie of the browser's
 * old key (401 session_key_mismatch). The entry page then forgets that session
 * — this host's cookie jar only — and asks for the interface once more without
 * it; the application opens on its PIN screen and says why once. Any other
 * refusal, or the same one twice, is the ordinary failure, with nothing
 * forgotten and no third request.
 */

/* global Response, Request */

import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';
import { webcrypto, createHash } from 'node:crypto';

import { canonicalBytes } from '../../bootstrap/v1/official.js';

const REPO = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
const HOST_ID = 'a'.repeat(26);
const OTHER_ID = 'b'.repeat(26);
const VERSION = '0.4.0';
const MARK = `mw-key-renewed:${HOST_ID}`;

const bytesOf = (text) => new TextEncoder().encode(text);
const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');

const INDEX = readFileSync(join(REPO, 'frontend', 'index.html'), 'utf8')
    .split('__MW_VERSION__')
    .join(VERSION);
const OFFICIAL = {
    '/index.html': INDEX,
    '/js/app.js': 'export const app = 1;\n',
};
const LIST = {
    version: VERSION,
    files: {
        '/index.html': sha(canonicalBytes('/index.html', bytesOf(INDEX))),
        '/js/app.js': sha(bytesOf(OFFICIAL['/js/app.js'])),
    },
};

function memoryCaches() {
    const stores = new Map();
    const store = () => {
        const map = new Map();
        const key = (r) => new URL(typeof r === 'string' ? r : r.url, location.origin).href;
        return {
            map,
            put: async (r, response) =>
                void map.set(key(r), new Uint8Array(await response.arrayBuffer())),
            match: async (r) => (map.has(key(r)) ? new Response(map.get(key(r))) : undefined),
            keys: async () => [...map.keys()].map((u) => new Request(u)),
            delete: async (r) => map.delete(key(r)),
        };
    };
    return {
        open: async (name) => {
            if (!stores.has(name)) stores.set(name, store());
            return stores.get(name);
        },
        delete: async (name) => stores.delete(name),
    };
}

async function digestAtOnce(algorithm, data) {
    if (algorithm !== 'SHA-256' || !ArrayBuffer.isView(data))
        throw new TypeError('SHA-256 of bytes only');
    const bytes = new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
    return new Uint8Array(createHash('sha256').update(bytes).digest()).buffer;
}

function worker() {
    const told = [];
    return {
        told,
        postMessage(message, ports) {
            if (message.type === 'mw-sw-revision') {
                ports[0].postMessage({ revision: 2 });
                return;
            }
            told.push(message.type);
        },
    };
}

/* ── The machine on the other end ───────────────────────────────────────── */

/** How the machine answers a request that carries the old session. */
let refusal;
/** Whether the page still holds the old session. */
let holdsOldSession;
/** Every request, with whether it carried the old session. */
let requests;
let forgotten;
/** The machine refuses even a request without the old session. */
let refuseAlways;

const refused = (body) =>
    new Response(typeof body === 'string' ? body : JSON.stringify(body), {
        status: 401,
        headers: { 'Content-Type': 'application/json' },
    });

vi.mock('../../bootstrap/v1/official.js', async (original) => ({
    ...(await original()),
    interfacePolicy: () => ({ enforce: true, unreleasedAllowed: true }),
}));

vi.mock('../../bootstrap/v1/tunnel.js', async (original) => {
    const real = await original();
    return {
        ...real,
        Tunnel: class {
            constructor() {
                this.firstContact = false;
                this.onstatus = null;
            }
            async connect() {}
            close() {}
            forgetSession() {
                forgotten++;
                holdsOldSession = false;
            }
            async fetch(path) {
                requests.push({ path, cookie: holdsOldSession });
                if ((holdsOldSession || refuseAlways) && refusal) return refusal();
                if (path === '/api/app/manifest') {
                    return new Response(
                        JSON.stringify({
                            version: `${VERSION}-0123456789ab-89abcdef`,
                            files: Object.keys(OFFICIAL),
                        }),
                    );
                }
                return OFFICIAL[path] === undefined
                    ? new Response('', { status: 404 })
                    : new Response(OFFICIAL[path], { headers: { 'Content-Type': 'x/y' } });
            }
        },
        hostIdFromLocation: () => HOST_ID,
        knownInstances: () => [],
        rememberLastHost: () => {},
    };
});

async function start() {
    const sw = worker();
    const registration = { active: sw, update: vi.fn(async () => {}) };
    vi.stubGlobal('navigator', {
        serviceWorker: { register: async () => registration, ready: Promise.resolve(registration) },
    });
    vi.resetModules();
    await import('../../bootstrap/v1/boot.js');
    const spoken = () => sw.told.length > 0 || document.body.dataset.state === 'failed';
    for (let i = 0; i < 1000 && !spoken(); i++) {
        await vi.advanceTimersByTimeAsync(50);
        await new Promise((resolve) => setImmediate(resolve));
    }
    if (!spoken()) throw new Error('the entry page never got to its verdict');
    return { sw };
}

const manifestAsks = () => requests.filter((r) => r.path === '/api/app/manifest');
const failed = () => document.body.dataset.state === 'failed';

beforeEach(() => {
    vi.useFakeTimers({
        toFake: [
            'setTimeout',
            'clearTimeout',
            'setInterval',
            'clearInterval',
            'Date',
            'performance',
        ],
    });
    if (!globalThis.crypto?.subtle) vi.stubGlobal('crypto', webcrypto);
    vi.spyOn(crypto.subtle, 'digest').mockImplementation(digestAtOnce);
    vi.stubGlobal('requestAnimationFrame', () => 0);
    vi.stubGlobal('caches', memoryCaches());
    vi.stubGlobal(
        'fetch',
        vi.fn(async (url) =>
            url === `/v1/interfaces/${VERSION}.json`
                ? new Response(JSON.stringify(LIST), { status: 200 })
                : new Response('', { status: 404 }),
        ),
    );
    localStorage.clear();
    sessionStorage.clear();
    document.body.innerHTML =
        '<h1 id="stage"></h1><button id="reload" hidden></button><p id="detail"></p>' +
        '<div id="bar"></div><p id="status"></p><p id="note"></p>' +
        '<div id="instance-menu" hidden></div>';
    delete document.body.dataset.state;
    refusal = () => refused({ error: 'session_key_mismatch' });
    holdsOldSession = true;
    requests = [];
    forgotten = 0;
    refuseAlways = false;
    vi.spyOn(console, 'warn').mockImplementation(() => {});
    vi.spyOn(console, 'info').mockImplementation(() => {});
    vi.spyOn(console, 'log').mockImplementation(() => {});
    const error = console.error;
    vi.spyOn(console, 'error').mockImplementation((...a) => {
        if (!String(a[0]).includes('Not implemented: navigation')) error(...a);
    });
});

afterEach(() => {
    vi.useRealTimers();
    vi.restoreAllMocks();
    vi.unstubAllGlobals();
});

describe('the session of an old pairing key, refused by the machine', () => {
    it('is forgotten once, and the interface comes without it', async () => {
        const { sw } = await start();
        expect(forgotten).toBe(1);
        expect(manifestAsks()).toEqual([
            { path: '/api/app/manifest', cookie: true },
            { path: '/api/app/manifest', cookie: false },
        ]);
        // Only the first request carried the old session: one refusal per start.
        expect(requests.filter((r) => r.cookie)).toHaveLength(1);
        expect(sw.told).toEqual(['mw-shell-verified']);
        expect(sessionStorage.getItem(MARK)).toBe('1');
    });

    it('ends as before when the machine refuses again, with no third request', async () => {
        refuseAlways = true;
        await start();
        expect(failed()).toBe(true);
        expect(forgotten).toBe(1);
        expect(manifestAsks()).toHaveLength(2);
    });
});

describe('any other refusal', () => {
    for (const [what, answer] of [
        ['another code', () => refused({ error: 'unauthorized' })],
        ['a body that is not JSON', () => refused('session_key_mismatch')],
        ['no body', () => new Response(null, { status: 401 })],
        [
            'the code on a 403',
            () => new Response(JSON.stringify({ error: 'session_key_mismatch' }), { status: 403 }),
        ],
    ]) {
        it(`keeps the session and fails as before: ${what}`, async () => {
            refusal = answer;
            await start();
            expect(failed()).toBe(true);
            expect(forgotten).toBe(0);
            expect(manifestAsks()).toHaveLength(1);
            expect(sessionStorage.getItem(MARK)).toBeNull();
        });
    }
});

describe('a page that holds no session', () => {
    it('is not touched', async () => {
        holdsOldSession = false;
        const { sw } = await start();
        expect(sw.told).toEqual(['mw-shell-verified']);
        expect(forgotten).toBe(0);
        expect(manifestAsks()).toHaveLength(1);
        expect(sessionStorage.getItem(MARK)).toBeNull();
    });
});
