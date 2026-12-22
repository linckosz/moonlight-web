/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, beforeEach } from 'vitest';
import { StreamView } from '../js/ui/StreamView.js';

/** The Statistics button of the stream bar: the stats card shown or hidden. */

const P = StreamView.prototype;

function view(overrides = {}) {
    const root = document.createElement('div');
    root.innerHTML =
        '<div class="stream-header"><button id="btn-stream-quit"></button></div>' +
        '<div class="card" style="display:none"></div>';
    document.body.appendChild(root);
    const v = Object.create(P);
    return Object.assign(v, {
        _rootEl: root,
        _overlayEl: root.querySelector('.card'),
        _playerMode: false,
        _showPerfStats: false,
        _statsClosed: false,
        _firstFrameRendered: true,
        _updateOverlay: vi.fn(),
        _positionStatsOverlay: vi.fn(),
        _touchPadSnapshot: () => null,
        ...overrides,
    });
}
const button = (v) => v._rootEl.querySelector('#btn-stream-stats');
const lit = (v) => button(v).getAttribute('aria-pressed');

beforeEach(() => {
    document.body.innerHTML = '';
});

describe('the Statistics button', () => {
    it('is there once for the owner, and not for a guest', () => {
        const v = view();
        v._mountStatsButton();
        v._mountStatsButton();
        expect(v._rootEl.querySelectorAll('#btn-stream-stats')).toHaveLength(1);
        const guest = view({ _playerMode: true });
        guest._mountStatsButton();
        expect(button(guest)).toBeNull();
    });

    it('shows the card, then hides it, and is lit while it shows', () => {
        const v = view();
        v._mountStatsButton();
        expect(lit(v)).toBe('false');
        button(v).click();
        expect(v._overlayEl.style.display).toBe('');
        expect(lit(v)).toBe('true');
        button(v).click();
        expect(v._overlayEl.style.display).toBe('none');
        expect(lit(v)).toBe('false');
        button(v).click();
        expect(v._overlayEl.style.display).toBe('');
    });

    it('goes out when the card is closed by its own ×', () => {
        const v = view({ _showPerfStats: true });
        v._mountStatsButton();
        expect(lit(v)).toBe('true');
        v._closeOverlayEl(v._overlayEl);
        expect(lit(v)).toBe('false');
    });

    it('keeps the choice when the stream is replaced, shown or hidden', () => {
        const shown = view();
        shown._mountStatsButton();
        button(shown).click();
        const next = view();
        next._mountStatsButton();
        next._adoptOverlayDismissals(shown.captureViewState());
        expect(next._statsShown()).toBe(true);
        expect(lit(next)).toBe('true');

        button(shown).click();
        const last = view({ _showPerfStats: true });
        last._mountStatsButton();
        last._adoptOverlayDismissals(shown.captureViewState());
        expect(last._statsShown()).toBe(false);
        expect(lit(last)).toBe('false');
    });
});
