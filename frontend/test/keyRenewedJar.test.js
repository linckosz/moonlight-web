/*
 * MoonlightWeb — frontend TNR. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * A browser with a new pairing key, the two halves the entry page relies on:
 * the tunnel forgets the session it holds on ONE host (bootstrap/v1/tunnel.js,
 * forgetSession), so the next request goes without its cookie; and the PIN
 * screen's mark is read once, '1' only (frontend/js/util/pairingCrypto.js,
 * takeKeyRenewed).
 */

import { describe, it, expect, beforeEach, vi } from 'vitest';

vi.mock('../js/net/tunnelBridge.js', () => ({
    tunnelHostId: () => null,
}));

import { takeKeyRenewed } from '../js/util/pairingCrypto.js';

const HOST = 'a'.repeat(26);
const OTHER = 'b'.repeat(26);
const jarKey = (id) => `mw-jar:${id}`;
const kept = JSON.stringify([['mw_session', { value: 'old-token', expires: 4102444800000 }]]);
const tabOnly = JSON.stringify([['mw_tab', { value: 'tab-token', expires: null }]]);

function memoryStorage() {
    const map = new Map();
    return {
        map,
        getItem: (k) => (map.has(k) ? map.get(k) : null),
        setItem: (k, v) => map.set(k, String(v)),
        removeItem: (k) => map.delete(k),
    };
}

describe('the tunnel forgetting its session on one host', () => {
    let Tunnel;
    let local;
    let session;

    beforeEach(async () => {
        local = memoryStorage();
        session = memoryStorage();
        vi.stubGlobal('localStorage', local);
        vi.stubGlobal('sessionStorage', session);
        local.setItem(jarKey(HOST), kept);
        session.setItem(jarKey(HOST), tabOnly);
        local.setItem(jarKey(OTHER), kept);
        session.setItem(jarKey(OTHER), tabOnly);
        local.setItem('mw-something-else', 'kept');
        vi.resetModules();
        ({ Tunnel } = await import('../../bootstrap/v1/tunnel.js'));
    });

    /** The head of the last request frame, as text: where a cookie would be. */
    const lastRequestHead = (sent) => new TextDecoder().decode(sent[sent.length - 1]);

    function openTunnel(hostId) {
        const tunnel = new Tunnel(hostId, 'https://stream.example.top');
        const sent = [];
        tunnel._dc = { readyState: 'open', send: (frame) => sent.push(frame) };
        return { tunnel, sent };
    }

    it('sends the old cookie before, and no cookie after', async () => {
        const { tunnel, sent } = openTunnel(HOST);
        void tunnel.fetch('/api/app/manifest').catch(() => {});
        await Promise.resolve();
        expect(lastRequestHead(sent)).toContain('old-token');

        tunnel.forgetSession();
        void tunnel.fetch('/api/app/manifest').catch(() => {});
        await Promise.resolve();
        const head = lastRequestHead(sent);
        expect(head).not.toContain('old-token');
        expect(head).not.toContain('tab-token');
        expect(head.toLowerCase()).not.toContain('cookie');
    });

    it("empties this host's jar in both stores, and nothing else", () => {
        const { tunnel } = openTunnel(HOST);
        tunnel.forgetSession();
        expect(local.getItem(jarKey(HOST))).toBe('[]');
        expect(session.getItem(jarKey(HOST))).toBe('[]');
        expect(local.getItem(jarKey(OTHER))).toBe(kept);
        expect(session.getItem(jarKey(OTHER))).toBe(tabOnly);
        expect(local.getItem('mw-something-else')).toBe('kept');
        // A later page of the same host starts with no session either.
        expect(openTunnel(HOST).tunnel._cookies.header()).toBeNull();
    });
});

describe("the PIN screen's mark", () => {
    beforeEach(() => {
        vi.unstubAllGlobals();
        sessionStorage.clear();
    });

    it('is read once, for its own host only', () => {
        sessionStorage.setItem(`mw-key-renewed:${HOST}`, '1');
        expect(takeKeyRenewed(OTHER)).toBe(false);
        expect(takeKeyRenewed(HOST)).toBe(true);
        expect(takeKeyRenewed(HOST)).toBe(false);
        expect(sessionStorage.getItem(`mw-key-renewed:${HOST}`)).toBeNull();
    });

    it('counts only the value 1, and removes any other', () => {
        sessionStorage.setItem(`mw-key-renewed:${HOST}`, '<b>yes</b>');
        expect(takeKeyRenewed(HOST)).toBe(false);
        expect(sessionStorage.getItem(`mw-key-renewed:${HOST}`)).toBeNull();
    });

    it('is nothing on a direct connection', () => {
        sessionStorage.setItem('mw-key-renewed:null', '1');
        expect(takeKeyRenewed(null)).toBe(false);
    });
});
