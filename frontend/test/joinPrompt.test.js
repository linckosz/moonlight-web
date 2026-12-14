/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The window a start opens when another device streams the host
 * (multi_session_enabled, issue #68): it offers a Join only where the server
 * said one is offered. A PC with no session gets the window without it.
 */
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

const shown = vi.hoisted(() => []);
vi.mock('../js/ui/MultiSessionJoinDialog.js', () => ({
    showMultiSessionJoinDialog: (o) => {
        shown.push(o);
        return { el: document.createElement('div'), close: () => {} };
    },
}));

import { MoonlightApp } from '../js/app.js';

describe('the join window a start opens', () => {
    let savedList;

    beforeEach(() => {
        shown.length = 0;
        document.body.innerHTML = '';
        savedList = MoonlightApp.hostListView;
        MoonlightApp.hostListView = null;
    });
    afterEach(() => {
        MoonlightApp.hostListView = savedList;
    });

    const offeredFor = (info) => {
        MoonlightApp._showJoinPrompt({ uuid: 'h', name: 'Gaming PC' }, info);
        return shown.at(-1).joinOffered;
    };

    it('offers a Join unless the server said there is none', () => {
        expect(offeredFor({ owner: 'LAPTOP-SAM', app_id: 7, join_offered: false })).toBe(false);
        expect(offeredFor({ owner: 'LAPTOP-SAM', app_id: 7, join_offered: true })).toBe(true);
        // An older server that never says: as before, a Join.
        expect(offeredFor({ owner: 'LAPTOP-SAM', app_id: 7 })).toBe(true);
    });
});

describe('what a join refused for the stream join PIN says', () => {
    it('asks for the PIN in words, never with the server code', async () => {
        const { joinErrorText } = await import('../js/ui/MultiSessionText.js');
        const { t } = await import('../js/i18n/i18n.js');
        const err = Object.assign(new Error('pin_required'), {
            statusCode: 401,
            responseBody: { error: 'pin_required' },
        });
        expect(joinErrorText(err)).toEqual({
            text: t('multiSession.pinRequired'),
            lockoutSeconds: 0,
        });
        expect(joinErrorText(err).text).not.toBe('pin_required');
    });
});
