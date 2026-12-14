/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';

// The stream join PIN's block on the admin page (multi_session_enabled): shown
// only where the server answers with it, its code only while it is asked, and
// painted again from what the server answers after every change.
vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: {
        getJoinPin: vi.fn(),
        setJoinPinEnabled: vi.fn(),
        regenerateJoinPin: vi.fn(),
    },
}));
vi.mock('../js/ui/Toast.js', () => ({
    Toast: { success: vi.fn(), error: vi.fn(), warning: vi.fn(), info: vi.fn() },
}));

import { AdminView } from '../js/ui/AdminView.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { Toast } from '../js/ui/Toast.js';
import { t } from '../js/i18n/i18n.js';

const LOCALES = join(dirname(fileURLToPath(import.meta.url)), '..', 'locales');
const LANGS = ['de', 'en', 'fr', 'ja', 'pt', 'ru', 'tr', 'zh'];

describe('AdminView — the stream join PIN', () => {
    let view;
    let lines;

    const block = () => document.querySelector('#admin-join-pin');
    const box = () => document.querySelector('#chk-join-pin');
    const code = () => document.querySelector('#admin-join-pin-code');
    const regen = () => document.querySelector('#btn-join-pin-regenerate');
    const copy = () => document.querySelector('#btn-join-pin-copy');

    const show = async (answer) => {
        if (answer instanceof Error) BackendClient.getJoinPin.mockRejectedValue(answer);
        else BackendClient.getJoinPin.mockResolvedValue(answer);
        await view._loadJoinPin();
        view.container.innerHTML = view._renderJoinPin();
        view._bindJoinPin();
    };
    const said = () => lines.map((a) => a.map((x) => String(x?.stack || x)).join(' ')).join('\n');

    beforeEach(() => {
        document.body.innerHTML = '<div></div>';
        view = new AdminView(document.body, () => {});
        for (const f of Object.values(BackendClient)) f.mockReset();
        for (const f of Object.values(Toast)) f.mockReset();
        lines = [];
        for (const level of ['log', 'info', 'warn', 'error', 'debug'])
            vi.spyOn(console, level).mockImplementation((...a) => lines.push(a));
    });

    afterEach(() => {
        view.destroy();
        vi.restoreAllMocks();
    });

    it.each([
        ['404', Object.assign(new Error('not_found'), { statusCode: 404 })],
        ['403', Object.assign(new Error('forbidden'), { statusCode: 403 })],
        ['a failed request', new TypeError('Failed to fetch')],
        ['an answer it cannot read', { pin: '1234' }],
    ])('shows no block on %s, and says nothing', async (_name, answer) => {
        await show(answer);
        expect(block()).toBeNull();
        expect(Toast.error).not.toHaveBeenCalled();
    });

    it('shows the code and its two buttons while it is asked', async () => {
        await show({ enabled: true, pin: '4821' });
        expect(box().checked).toBe(true);
        expect(code().textContent).toBe('4821');
        expect(regen()).not.toBeNull();
        expect(copy()).not.toBeNull();
        expect(block().textContent).toContain(t('admin.joinPinDesc'));
        expect(block().textContent).toContain(t('admin.joinPinHint'));
        // The code shows once, in its place, and nowhere else.
        expect(block().textContent.split('4821')).toHaveLength(2);
        expect(said()).not.toContain('4821');
        expect(JSON.stringify({ ...localStorage })).not.toContain('4821');
        expect(JSON.stringify({ ...sessionStorage })).not.toContain('4821');
    });

    it('shows no code while it is not asked, whatever the answer holds', async () => {
        await show({ enabled: false, pin: '4821' });
        expect(box().checked).toBe(false);
        expect(code()).toBeNull();
        expect(regen()).toBeNull();
        expect(block().textContent).not.toContain('4821');
    });

    it('shows a code as text, never as markup', async () => {
        await show({ enabled: true, pin: '<img src=x onerror=alert(1)>' });
        expect(code().textContent).toBe('<img src=x onerror=alert(1)>');
        expect(block().querySelector('img')).toBeNull();
    });

    it('sends the switch, and paints the block from the answer', async () => {
        await show({ enabled: false });
        BackendClient.setJoinPinEnabled.mockResolvedValue({ enabled: true, pin: '5150' });
        box().checked = true;
        box().dispatchEvent(new Event('change'));
        await vi.waitFor(() => expect(code()?.textContent).toBe('5150'));
        expect(BackendClient.setJoinPinEnabled).toHaveBeenCalledWith(true);
        expect(box().checked).toBe(true);
        expect(said()).not.toContain('5150');

        BackendClient.setJoinPinEnabled.mockResolvedValue({ enabled: false });
        box().checked = false;
        box().dispatchEvent(new Event('change'));
        await vi.waitFor(() => expect(code()).toBeNull());
        expect(BackendClient.setJoinPinEnabled).toHaveBeenLastCalledWith(false);
        expect(box().checked).toBe(false);
    });

    it('paints the new code Regenerate answers', async () => {
        await show({ enabled: true, pin: '1111' });
        BackendClient.regenerateJoinPin.mockResolvedValue({ enabled: true, pin: '2222' });
        regen().click();
        await vi.waitFor(() => expect(code()?.textContent).toBe('2222'));
        expect(block().textContent).not.toContain('1111');
        expect(said()).not.toContain('2222');
    });

    it('puts the switch back and says so when the server refuses', async () => {
        await show({ enabled: false });
        BackendClient.setJoinPinEnabled.mockRejectedValue(
            Object.assign(new Error('not_saved'), { statusCode: 500 }),
        );
        box().checked = true;
        box().dispatchEvent(new Event('change'));
        await vi.waitFor(() =>
            expect(Toast.error).toHaveBeenCalledWith(t('admin.joinPinNotSaved')),
        );
        expect(box().checked).toBe(false);
        expect(box().disabled).toBe(false);
        expect(code()).toBeNull();
    });

    it('copies the code to the clipboard', async () => {
        const writeText = vi.fn(async () => {});
        Object.defineProperty(navigator, 'clipboard', {
            value: { writeText },
            configurable: true,
        });
        await show({ enabled: true, pin: '3030' });
        copy().click();
        await vi.waitFor(() => expect(writeText).toHaveBeenCalledWith('3030'));
        expect(Toast.success).toHaveBeenCalledWith(t('admin.pinCopied'));
        expect(said()).not.toContain('3030');
    });
});

// No language says the PIN is asked at every start without its caveat.
describe('the stream join PIN in words', () => {
    const admin = (lang) =>
        JSON.parse(readFileSync(join(LOCALES, `${lang}.json`), 'utf8')).admin || {};

    it.each(LANGS)('%s has every text of the block', (lang) => {
        for (const key of [
            'joinPinTitle',
            'joinPinDesc',
            'joinPinAsk',
            'joinPinRegenerate',
            'joinPinHint',
            'joinPinNotSaved',
        ]) {
            expect(typeof admin(lang)[key]).toBe('string');
            expect(admin(lang)[key].trim()).not.toBe('');
        }
    });

    it('says, in English and French, that the same stream shortly after is not asked again', () => {
        expect(admin('en').joinPinDesc).toContain('shortly after');
        expect(admin('fr').joinPinDesc).toContain('peu après');
    });
});
