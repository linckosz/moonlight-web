/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

// General → Start at login: saved the moment it changes, the box following the
// server's answer. When the system refuses this user the change, the page says
// what to do about it instead of only that saving failed.
vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: { getAdminSettings: vi.fn(), saveAdminSettings: vi.fn() },
}));
vi.mock('../js/ui/Toast.js', () => ({
    Toast: { success: vi.fn(), error: vi.fn(), warning: vi.fn() },
}));
vi.mock('../js/i18n/i18n.js', async (importOriginal) => ({
    ...(await importOriginal()),
    t: (key) => 'text:' + key,
}));

import { AdminView } from '../js/ui/AdminView.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { Toast } from '../js/ui/Toast.js';

function refusal(status, body) {
    const err = new Error(body.error);
    err.statusCode = status;
    err.responseBody = body;
    return err;
}

describe('AdminView — start at login refused by the system', () => {
    let view;
    let chk;

    beforeEach(() => {
        document.body.innerHTML = '<div></div><input type="checkbox" id="chk">';
        view = new AdminView(document.body.firstElementChild, () => {});
        chk = /** @type {HTMLInputElement} */ (document.getElementById('chk'));
        BackendClient.saveAdminSettings.mockReset();
        Toast.success.mockReset();
        Toast.error.mockReset();
        vi.spyOn(console, 'error').mockImplementation(() => {});
    });

    afterEach(() => {
        view.destroy();
        vi.restoreAllMocks();
    });

    it('says what to do, and the box goes back', async () => {
        chk.checked = false;
        BackendClient.saveAdminSettings.mockRejectedValue(
            refusal(403, { error: 'refused', code: 'autostart_denied' }),
        );
        await view._saveAutostart(chk);
        expect(BackendClient.saveAdminSettings).toHaveBeenCalledWith({ autostart_enabled: false });
        expect(Toast.error).toHaveBeenCalledWith('text:admin.autostartDenied');
        expect(chk.checked).toBe(true);
    });

    it('any other failure still says that saving failed', async () => {
        chk.checked = true;
        BackendClient.saveAdminSettings.mockRejectedValue(refusal(500, { error: 'boom' }));
        await view._saveAutostart(chk);
        expect(Toast.error).toHaveBeenCalledWith('text:admin.saveFailed');
        expect(chk.checked).toBe(false);
    });

    it('a change the system accepts shows what it now holds', async () => {
        chk.checked = false;
        BackendClient.saveAdminSettings.mockResolvedValue({ autostart_enabled: false });
        await view._saveAutostart(chk);
        expect(Toast.success).toHaveBeenCalledWith('text:admin.autostartOff');
        expect(Toast.error).not.toHaveBeenCalled();
        expect(chk.checked).toBe(false);
    });
});
