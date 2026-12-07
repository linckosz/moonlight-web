// Spending the key of a link on a page the host serves itself: a key of this
// browser's own, made for this pairing, goes with it, and the pairing is kept
// once the host has bound it (BackendClient.redeemHostKey). On this machine's
// loopback page, the host's key may be renewed. Through the rendezvous, none
// of it.

import { describe, it, expect, beforeEach, vi } from 'vitest';

vi.mock('../js/util/pairingCrypto.js', async (original) => {
    const real = await original();
    return {
        ...real,
        makePendingIdentity: vi.fn(),
        commitPairing: vi.fn(),
        isLoopbackPage: vi.fn(() => false),
    };
});

import { BackendClient } from '../js/api/BackendClient.js';
import { commitPairing, isLoopbackPage, makePendingIdentity } from '../js/util/pairingCrypto.js';

function jsonResponse(body, { ok = true, status = 200 } = {}) {
    return {
        ok,
        status,
        json: async () => body,
        text: async () => JSON.stringify(body),
    };
}

/** fetch, answering the admin-key probe a write performs and `answer` to the rest. */
function mockFetch(answer) {
    const fetchMock = vi.fn().mockImplementation((path) => {
        if (path === '/api/admin/token') return Promise.resolve(jsonResponse({ token: 'ADMIN' }));
        return Promise.resolve(answer);
    });
    fetchMock.sent = () => {
        const call = fetchMock.mock.calls.find((c) => c[0] === '/api/auth/host-key');
        return call ? JSON.parse(call[1].body) : null;
    };
    vi.stubGlobal('fetch', fetchMock);
    return fetchMock;
}

const pending = {
    publicKeyBase64: 'BROWSER-KEY',
    privateKey: {},
    publicKeySpki: new Uint8Array(1),
};
const bound = {
    status: 'ok',
    pairing_key: 'bound',
    host_public_key: 'HOST-KEY',
    host_id: 'HOST-ID',
};

describe('redeemHostKey on a page the host serves itself', () => {
    beforeEach(() => {
        vi.clearAllMocks();
        isLoopbackPage.mockReturnValue(false);
        commitPairing.mockResolvedValue({ stored: true, hostKeyChanged: false, reason: '' });
        vi.spyOn(console, 'log').mockImplementation(() => {});
        vi.spyOn(console, 'warn').mockImplementation(() => {});
        BackendClient._hadSession = false;
    });

    it('sends a key made for this pairing with the key of the link', async () => {
        makePendingIdentity.mockResolvedValue(pending);
        const fetchMock = mockFetch(jsonResponse({ status: 'ok' }));
        await BackendClient.redeemHostKey('LINK-KEY', { direct: true });
        expect(fetchMock.sent()).toEqual({ key: 'LINK-KEY', public_key: 'BROWSER-KEY' });
        expect(BackendClient._hadSession).toBe(true);
    });

    it('keeps the pairing the host bound, with the host identity it names', async () => {
        makePendingIdentity.mockResolvedValue(pending);
        mockFetch(jsonResponse(bound));
        const resp = await BackendClient.redeemHostKey('LINK-KEY', { direct: true });
        expect(commitPairing).toHaveBeenCalledTimes(1);
        expect(commitPairing).toHaveBeenCalledWith(pending, 'HOST-KEY', 'HOST-ID', {
            hostKeyProof: 'tofu',
        });
        expect(resp.mwBind.stored).toBe(true);
    });

    it("may renew the host's key on this machine's loopback page", async () => {
        isLoopbackPage.mockReturnValue(true);
        makePendingIdentity.mockResolvedValue(pending);
        mockFetch(jsonResponse(bound));
        await BackendClient.redeemHostKey('LINK-KEY', { direct: true });
        expect(commitPairing).toHaveBeenCalledWith(pending, 'HOST-KEY', 'HOST-ID', {
            hostKeyProof: 'loopback',
        });
    });

    it('keeps nothing when the host bound no key', async () => {
        makePendingIdentity.mockResolvedValue(pending);
        mockFetch(jsonResponse({ status: 'ok' }));
        const resp = await BackendClient.redeemHostKey('LINK-KEY', { direct: true });
        expect(commitPairing).not.toHaveBeenCalled();
        expect(resp.mwBind).toEqual({ stored: false, hostKeyChanged: false, reason: 'not_bound' });
    });

    it('sends the key of the link alone from a browser that can hold no key', async () => {
        // No WebCrypto, or no storage for it: the host answers that, not the page.
        makePendingIdentity.mockResolvedValue(null);
        const fetchMock = mockFetch(jsonResponse(bound));
        await BackendClient.redeemHostKey('LINK-KEY', { direct: true });
        expect(fetchMock.sent()).toEqual({ key: 'LINK-KEY' });
        expect(commitPairing).not.toHaveBeenCalled();
    });
});

describe('redeemHostKey through the rendezvous', () => {
    beforeEach(() => {
        vi.clearAllMocks();
    });

    it("sends the key of the link alone: the line's key is the browser's", async () => {
        makePendingIdentity.mockResolvedValue(pending);
        const fetchMock = mockFetch(jsonResponse(bound));
        await BackendClient.redeemHostKey('LINK-KEY');
        expect(fetchMock.sent()).toEqual({ key: 'LINK-KEY' });
        expect(makePendingIdentity).not.toHaveBeenCalled();
        // The page pinned the host as it arrived on the line: nothing is rewritten.
        expect(commitPairing).not.toHaveBeenCalled();
    });
});
