/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Admin in Simple and Advanced. Simple hides the rows most owners never
 * touch, whatever they are set to; Advanced is the page as it always was,
 * plus the switch. A link to a hidden row turns the page to
 * Advanced.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: { getGamepadDriver: vi.fn(async () => ({})) },
}));
vi.mock('../js/ui/Toast.js', () => ({
    Toast: { success: vi.fn(), error: vi.fn(), warning: vi.fn(), info: vi.fn() },
}));
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key) => 'text:' + key,
}));
const simpleOff = { v: false };
vi.mock('../js/ui/viewMode.js', async (importOriginal) => {
    const real = await importOriginal();
    return {
        ...real,
        applyViewMode: (...a) => (simpleOff.v ? undefined : real.applyViewMode(...a)),
        mountViewModeSwitch: (...a) => (simpleOff.v ? null : real.mountViewModeSwitch(...a)),
    };
});

import { AdminView } from '../js/ui/AdminView.js';

describe('AdminView: Simple and Advanced', () => {
    let view;
    const q = (sel) => view.container.querySelector(sel);
    const hidden = (el) => !!el.closest('[data-mw-adv]') && !!el.closest('.mw-simple');
    const hiddenSel = (sel) => {
        const el = q(sel);
        expect(el, sel).not.toBeNull();
        return hidden(el);
    };

    const make = () => {
        document.body.innerHTML = '<div></div>';
        view = new AdminView(document.body.firstElementChild, () => {});
        view._hasAdminAccess = true;
        view._vdExclusiveSupported = true;
        view._rdpReturnSupported = true;
        view._videoPipelineSupported = true;
        view._hostAppsSupported = true;
        view._remoteAdminEnabled = false;
        view._viewerMicAllowed = false;
        view._hostLayoutOffered = true;
        view._upnpEnabled = true;
        view._upnpAvailable = false;
        view._publicIp = 'public-ip';
        view._feedback = { available: true };
        view._pairRequestInternet = false;
        view._shortTvApproval = false;
        view._sharedPorts = true;
    };

    beforeEach(() => {
        localStorage.clear();
        simpleOff.v = false;
        make();
    });

    afterEach(() => view.destroy());

    it('opens in Simple, the switch before the close button', () => {
        view.render();
        expect(q('.admin-view').classList.contains('mw-simple')).toBe(true);
        expect(q('.admin-header .view-mode-switch').nextElementSibling.id).toBe('btn-admin-close');
    });

    it('hides the advanced rows in Simple', () => {
        view.render();
        for (const sel of [
            '#chk-cert-auth',
            '#chk-pair-request-internet',
            '#admin-short-tv',
            '#chk-shared-ports',
            '#link-connection-history',
            '#chk-packet-marking',
            '#chk-viewer-mic',
            '#chk-host-layout',
            '#select-transport-mode',
            '#admin-https-port',
            '#chk-rdp-return',
            '#select-video-pipeline',
            '#admin-section-host-apps',
        ]) {
            expect(hiddenSel(sel), sel).toBe(true);
        }
        // Certificate Authentication goes with its title: nothing else in its
        // section.
        expect(hidden(q('#chk-cert-auth').closest('.settings-section'))).toBe(true);
        // The info box's UPnP and public IP lines, and the manual forward.
        const box = q('#admin-section-internet .internet-info-box');
        expect(hidden(box.querySelector('code'))).toBe(true);
        expect(hidden(box.querySelector('.text-success, .text-muted'))).toBe(true);
        expect(hiddenSel('#admin-section-internet > .settings-field.u-pt-3')).toBe(true);
    });

    it('keeps in Simple what an owner uses', () => {
        view.render();
        for (const sel of [
            '#btn-regenerate-pin',
            '#chk-remote-admin',
            '#chk-internet-enable',
            '#admin-section-internet .internet-info-box',
            '#admin-section-sessions',
            '#admin-instance-name',
            '#chk-stream-notifications',
            '#chk-vd-exclusive',
            '#chk-debug-mode',
            '#btn-download-logs',
            '#btn-send-feedback',
        ]) {
            expect(hiddenSel(sel), sel).toBe(false);
        }
    });

    it('hides an advanced row whatever it is set to', () => {
        view._certAuthEnabled = true;
        view._viewerMicAllowed = true;
        view._pairRequestInternet = true;
        view._shortTvApproval = true;
        view._vdExclusive = true;
        view._sharedPorts = false;
        view.render();
        for (const sel of [
            '#chk-cert-auth',
            '#chk-viewer-mic',
            '#chk-pair-request-internet',
            '#admin-short-tv',
            '#chk-shared-ports',
        ]) {
            expect(hiddenSel(sel), sel).toBe(true);
        }
        // Remote administration is a row of Simple, on or off.
        view._remoteAdminEnabled = true;
        view.render();
        expect(hiddenSel('#chk-remote-admin')).toBe(false);
    });

    it('keeps the router port box hidden when it is drawn again alone', () => {
        view.render();
        view._sharedPorts = false;
        view._refreshRouterPortBoxes();
        expect(hiddenSel('#chk-shared-ports')).toBe(true);
    });

    it('draws in Advanced the very page it drew before Simple existed', () => {
        localStorage.setItem('mw_view_mode_admin', 'advanced');
        simpleOff.v = true;
        view.render();
        const before = q('.admin-view').outerHTML;
        view.destroy();

        simpleOff.v = false;
        make();
        view.render();
        const root = q('.admin-view').cloneNode(true);
        root.querySelector('.view-mode-switch').remove();
        for (const el of root.querySelectorAll('[data-mw-adv]')) {
            el.removeAttribute('data-mw-adv');
            el.removeAttribute('data-mw-adv-auto');
        }
        expect(root.outerHTML).toBe(before);
    });

    it('turns to Advanced to bring a hidden row into view', () => {
        view.render();
        const target = q('#admin-section-host-apps');
        target.scrollIntoView = vi.fn();
        view._revealInView(target);
        expect(q('.admin-view').classList.contains('mw-simple')).toBe(false);
        expect(localStorage.getItem('mw_view_mode_admin')).toBe('advanced');
        expect(target.scrollIntoView).toHaveBeenCalled();
        expect(
            q('.view-mode-switch button[data-mode="advanced"]').getAttribute('aria-pressed'),
        ).toBe('true');
    });

    it('stays in Simple to bring a shown section into view', () => {
        view.render();
        const target = q('#admin-section-internet');
        target.scrollIntoView = vi.fn();
        view._revealInView(target);
        expect(q('.admin-view').classList.contains('mw-simple')).toBe(true);
        expect(target.scrollIntoView).toHaveBeenCalled();
    });

    it('has no switch on the page a remote visitor gets', () => {
        view._hasAdminAccess = false;
        view.render();
        expect(q('.view-mode-switch')).toBeNull();
    });
});
