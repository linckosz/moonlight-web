/*
 * MoonlightWeb — frontend TNR. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The PIN screen the entry page opened for a browser with a new pairing key
 * says so in one fixed line, once; with no mark, or another value, nothing.
 */

import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

const HOST = 'a'.repeat(26);
const MARK = `mw-key-renewed:${HOST}`;

vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: {
        getAuthStatus: vi.fn(),
        validatePin: vi.fn(),
        validateCertificate: vi.fn(async () => ({ status: 'ok' })),
    },
}));
vi.mock('../js/ui/Toast.js', () => ({
    Toast: { success: vi.fn(), error: vi.fn(), warning: vi.fn(), info: vi.fn() },
}));
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key) => key,
}));
vi.mock('../js/net/tunnelBridge.js', () => ({
    tunnelHostId: () => 'a'.repeat(26),
}));

import { LoginView } from '../js/ui/LoginView.js';
import { BackendClient } from '../js/api/BackendClient.js';

describe('the PIN screen and a new pairing key', () => {
    let view;

    const open = async () => {
        document.body.innerHTML = '<div id="host"></div>';
        view = new LoginView(document.getElementById('host'), () => {});
        await view.start();
    };

    beforeEach(() => {
        vi.clearAllMocks();
        sessionStorage.clear();
        BackendClient.getAuthStatus.mockResolvedValue({ authenticated: false, remaining: 3 });
    });
    afterEach(() => {
        view && view.destroy();
        view = null;
    });

    it('says why it is shown, from the fixed text, and only the first time', async () => {
        sessionStorage.setItem(MARK, '1');
        await open();
        expect(document.getElementById('login-key-renewed').textContent).toBe('login.keyRenewed');
        expect(sessionStorage.getItem(MARK)).toBeNull();
        view.destroy();
        await open();
        expect(document.getElementById('login-key-renewed')).toBeNull();
    });

    it('says nothing without the mark, or with another value', async () => {
        await open();
        expect(document.getElementById('login-key-renewed')).toBeNull();
        view.destroy();
        sessionStorage.setItem(MARK, 'login.identityChanged');
        await open();
        expect(document.getElementById('login-key-renewed')).toBeNull();
        expect(sessionStorage.getItem(MARK)).toBeNull();
    });
});
