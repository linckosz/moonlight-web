/*
 * MoonlightWeb — frontend TNR. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The PIN screen a refused identity opened says why, in one line; a PIN that
 * proves a host key other than the one kept is said once, unless that screen
 * already said it; and a host that cannot prove the PIN here is said as such.
 */

import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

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
    tunnelHostId: () => null,
}));

import { LoginView } from '../js/ui/LoginView.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { Toast } from '../js/ui/Toast.js';
import { askPinRebind, clearPinRebind } from '../js/util/pairingCrypto.js';

describe('the PIN screen and a changed host identity', () => {
    let view;

    const open = async () => {
        document.body.innerHTML = '<div id="host"></div>';
        view = new LoginView(document.getElementById('host'), () => {});
        await view.start();
    };
    const submit = async () => {
        const pin = /** @type {HTMLInputElement} */ (document.getElementById('login-pin-input'));
        pin.value = '424242';
        pin.dispatchEvent(new Event('input'));
        document.getElementById('btn-login-unlock').click();
        await vi.waitFor(() => expect(BackendClient.validatePin).toHaveBeenCalled());
    };
    const proved = (hostKeyChanged) => ({
        status: 'ok',
        mwBind: { stored: true, hostKeyChanged, reason: '' },
    });

    beforeEach(() => {
        vi.clearAllMocks();
        localStorage.clear();
        clearPinRebind();
        BackendClient.getAuthStatus.mockResolvedValue({ authenticated: false, remaining: 3 });
    });
    afterEach(() => {
        view && view.destroy();
        clearPinRebind();
    });

    it('says why it is shown after a refused identity', async () => {
        askPinRebind();
        await open();
        expect(document.getElementById('login-identity-changed').textContent).toBe(
            'login.identityChanged',
        );
    });

    it('says nothing of it otherwise', async () => {
        await open();
        expect(document.getElementById('login-identity-changed')).toBeNull();
    });

    it('says once that a PIN proved another host key than the one kept', async () => {
        BackendClient.validatePin.mockResolvedValue(proved(true));
        await open();
        await submit();
        await vi.waitFor(() => expect(Toast.success).toHaveBeenCalled());
        expect(Toast.warning).toHaveBeenCalledWith('login.hostKeyReplaced');
    });

    it('says it neither after a refused identity nor for the same host key', async () => {
        askPinRebind();
        BackendClient.validatePin.mockResolvedValue(proved(true));
        await open();
        await submit();
        await vi.waitFor(() => expect(Toast.success).toHaveBeenCalled());
        view.destroy();
        clearPinRebind();
        BackendClient.validatePin.mockResolvedValue(proved(false));
        await open();
        await submit();
        await vi.waitFor(() => expect(Toast.success).toHaveBeenCalledTimes(2));
        expect(Toast.warning).not.toHaveBeenCalled();
    });

    it('says that this host cannot prove the PIN here', async () => {
        BackendClient.validatePin.mockRejectedValue(
            Object.assign(new Error('login.proofUnavailable'), {
                statusCode: 0,
                responseBody: { error: 'pin_proof_unavailable' },
            }),
        );
        await open();
        await submit();
        await vi.waitFor(() =>
            expect(document.getElementById('login-error').textContent).toBe(
                'login.proofUnavailable',
            ),
        );
    });
});
