/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

// A TV on plain HTTP asks in by the QR code it shows (issue #42). The
// administrator lets it in as before; a paired device that is not the
// administrator lets it in for a few hours, and says so on its button.
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key, vars) => (vars ? `${key}:${JSON.stringify(vars)}` : key),
}));
vi.mock('../js/api/LanHttpApi.js', () => ({
    lanHttpRequest: vi.fn(),
    lanHttpApprove: vi.fn(),
    lanHttpRefuse: vi.fn(),
}));

import {
    notAllowedShortText,
    openTvPairApprove,
    tvPairRequestFromPath,
    untilText,
} from '../js/ui/TvPairApproveDialog.js';
import { lanHttpApprove, lanHttpRefuse, lanHttpRequest } from '../js/api/LanHttpApi.js';

const ID = 'AbCdEfGhIjKlMnOpQrStUv';
const BY_ADMIN = { address: '192.168.1.174', expires_in: 290 };
const SHORT = {
    address: '192.168.1.174',
    expires_in: 290,
    short: true,
    host_id: 'host-key-id',
    ends_in: 8 * 3600,
};

const $ = (sel) => document.querySelector(sel);
const settle = () => new Promise((r) => setTimeout(r, 0));
const refusal = (statusCode, error) =>
    Object.assign(new Error(error), { statusCode, responseBody: { error } });
const type = (text) => {
    const field = $('[data-code]');
    field.value = text;
    field.dispatchEvent(new Event('input'));
};
const hints = () =>
    Array.from(document.querySelectorAll('.pair-approve-hint'), (p) => p.textContent);

beforeEach(() => {
    vi.clearAllMocks();
});

afterEach(() => {
    document.body.innerHTML = '';
});

describe('TvPairApproveDialog', () => {
    it('reads the request a TV draws, of 16 to 22 characters', () => {
        expect(tvPairRequestFromPath(`/tv-pair-${ID}`)).toBe(ID);
        expect(tvPairRequestFromPath('/tv-pair-AbCdEfGhIjKlMnOp')).toBe('AbCdEfGhIjKlMnOp');
        expect(tvPairRequestFromPath(`/tv-pair-${ID}A`)).toBeNull();
        expect(tvPairRequestFromPath('/tv-pair-short')).toBeNull();
    });

    it('lets the administrator answer as before', async () => {
        lanHttpRequest.mockResolvedValue(BY_ADMIN);
        lanHttpApprove.mockResolvedValue({ status: 'approved' });
        openTvPairApprove(ID);
        await settle();
        expect(hints()).toEqual(['tvPairing.hint']);
        expect($('[data-approve]').textContent).toBe('devicePairing.approve');
        type('hjds4x');
        $('[data-approve]').click();
        await settle();
        expect(lanHttpApprove).toHaveBeenCalledWith(ID, 'HJDS4X', BY_ADMIN);
        expect($('.pair-approve-body').textContent).toContain('tvPairing.approved');
    });

    it('says for how long a paired device lets the TV in, and signs for it', async () => {
        lanHttpRequest.mockResolvedValue(SHORT);
        lanHttpApprove.mockResolvedValue({ status: 'approved' });
        openTvPairApprove(ID);
        await settle();
        const [first, second] = hints();
        expect(first).toMatch(/^tvPairing\.shortHint:/);
        const vars = JSON.parse(first.slice('tvPairing.shortHint:'.length));
        expect(vars.hours).toBe(8);
        expect(vars.until).toMatch(/\d/);
        expect(second).toBe('tvPairing.shortHintEarlier');
        // The button says until when, as the hint does.
        expect($('[data-approve]').textContent).toBe(
            `tvPairing.shortApprove:${JSON.stringify({ until: vars.until })}`,
        );
        type('HJDS4X');
        $('[data-approve]').click();
        await settle();
        // The request goes along: what the device signs for (host_id).
        expect(lanHttpApprove).toHaveBeenCalledWith(ID, 'HJDS4X', SHORT);
    });

    it('never says less than an hour', async () => {
        lanHttpRequest.mockResolvedValue({ ...SHORT, ends_in: 600 });
        openTvPairApprove(ID);
        await settle();
        const [first] = hints();
        expect(JSON.parse(first.slice('tvPairing.shortHint:'.length)).hours).toBe(1);
    });

    it('shows the end the host gives, never one worked out again (k1)', async () => {
        // The host's end is its device's own, nearer than the setting.
        const endsAt = Math.floor(Date.now() / 1000) + 2 * 3600;
        lanHttpRequest.mockResolvedValue({ ...SHORT, ends_in: 8 * 3600, ends_at: endsAt });
        openTvPairApprove(ID);
        await settle();
        const [first] = hints();
        const vars = JSON.parse(first.slice('tvPairing.shortHint:'.length));
        expect(vars.hours).toBe(2);
        expect(vars.until).toBe(untilText(new Date(endsAt * 1000), new Date()));
    });

    it('says the day too when the end is on another day', () => {
        const now = new Date(2026, 11, 15, 22, 0);
        const tonight = new Date(2026, 11, 15, 23, 30);
        const tomorrow = new Date(2026, 11, 16, 2, 30);
        expect(untilText(tonight, now)).toBe(
            tonight.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' }),
        );
        expect(untilText(tomorrow, now)).toBe(
            `${tomorrow.toLocaleDateString([], { weekday: 'short' })} ${tomorrow.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })}`,
        );
    });

    it('signs a no as it signs a yes', async () => {
        lanHttpRequest.mockResolvedValue(SHORT);
        lanHttpRefuse.mockResolvedValue({ status: 'refused' });
        openTvPairApprove(ID);
        await settle();
        $('[data-refuse]').click();
        await settle();
        expect(lanHttpRefuse).toHaveBeenCalledWith(ID, SHORT);
    });

    it('gives the one sentence when the host says no more', async () => {
        lanHttpRequest.mockRejectedValue(refusal(403, 'not_allowed_short'));
        openTvPairApprove(ID);
        await settle();
        expect($('.pair-approve-body').textContent).toBe('tvPairing.notAllowedShort');
        expect(lanHttpApprove).not.toHaveBeenCalled();
    });

    it("says why this browser's own session may not let the TV in (k2)", async () => {
        const said = {
            setting_off: 'tvPairing.whySettingOff',
            temporary: 'devicePairing.temporary',
            no_key: 'tvPairing.whyNoKey',
            held: 'tvPairing.whyHeld',
            origin: 'tvPairing.whyOrigin',
            booth: 'tvPairing.whyBooth',
            away: 'tvPairing.whyAway',
        };
        for (const [reason, text] of Object.entries(said)) {
            expect(notAllowedShortText(reason)).toBe(text);
            document.body.innerHTML = '';
            const err = refusal(403, 'not_allowed_short');
            err.responseBody.reason = reason;
            lanHttpRequest.mockRejectedValue(err);
            openTvPairApprove(ID);
            await settle();
            expect($('.pair-approve-body').textContent).toBe(text);
        }
        // A code it does not know: the one sentence.
        expect(notAllowedShortText('something_new')).toBe('tvPairing.notAllowedShort');
        expect(notAllowedShortText(undefined)).toBe('tvPairing.notAllowedShort');
        expect(notAllowedShortText({ toString: () => 'booth' })).toBe('tvPairing.notAllowedShort');
    });

    it('tells a device paired before v0.5.0 to pair again, after its answer', async () => {
        lanHttpRequest.mockResolvedValue(SHORT);
        lanHttpApprove.mockRejectedValue(refusal(403, 'reappair_needed'));
        lanHttpRefuse.mockRejectedValue(refusal(403, 'reappair_needed'));
        openTvPairApprove(ID);
        await settle();
        type('HJDS4X');
        $('[data-approve]').click();
        await settle();
        expect($('.pair-approve-body').textContent).toBe('tvPairing.reappairNeeded');

        document.body.innerHTML = '';
        openTvPairApprove(ID);
        await settle();
        $('[data-refuse]').click();
        await settle();
        expect($('.pair-approve-body').textContent).toBe('tvPairing.reappairNeeded');
    });

    it('keeps the question after a wrong code', async () => {
        lanHttpRequest.mockResolvedValue(SHORT);
        lanHttpApprove.mockRejectedValue(refusal(400, 'wrong_code'));
        openTvPairApprove(ID);
        await settle();
        type('HJDS4Y');
        $('[data-approve]').click();
        await settle();
        expect($('[data-error]').hidden).toBe(false);
        expect($('[data-code]').value).toBe('');
        expect($('[data-approve]').textContent).toMatch(/^tvPairing\.shortApprove:\{"until":/);
    });
});
