/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Several devices on one stream (multi_session_enabled, issue #68), in the
 * stream. Pinned down: a stream nobody used says so, to the
 * owner in a notice that stays until OK and to a guest on its end page; a
 * Stop there asks nothing, since it only leaves.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

vi.mock('../js/stream/ultra/UltraPlayer.js', () => ({
    ultraPlayerSupported: () => false,
    presentMode: () => null,
    UltraPlayer: class {},
}));
vi.mock('../js/ui/ShareMenu.js', () => ({
    ShareMenu: class {
        mount() {
            return Promise.resolve(true);
        }
    },
}));
vi.mock('../js/ui/ConfirmDialog.js', async (importOriginal) => ({
    ...(await importOriginal()),
    noticeDialog: vi.fn(async () => {}),
}));
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key, params) => (params ? key + ' ' + JSON.stringify(params) : key),
    getLanguage: () => 'en',
    setLanguage: vi.fn(),
    AVAILABLE_LANGUAGES: [{ code: 'en', label: 'English' }],
}));

import { BackendClient } from '../js/api/BackendClient.js';
import { StreamView } from '../js/ui/StreamView.js';
import { PlayerJoinView } from '../js/ui/PlayerJoinView.js';
import { noticeDialog } from '../js/ui/ConfirmDialog.js';

const IDLE = { type: 'session-ended', reason: 'idle', idle_minutes: 30 };

describe('the end of a stream nobody used', () => {
    beforeEach(() => vi.clearAllMocks());

    /** Just what _handleSessionEnded reads. */
    const stream = (over = {}) => ({
        _playerMode: false,
        _quitting: false,
        _takenOver: false,
        _manualQuitting: false,
        _standby: false,
        _handleCalmExit: vi.fn(),
        _handleForcedExit: vi.fn(),
        ...over,
    });

    it('tells the owner in a notice that stays until OK', () => {
        const v = stream();
        StreamView.prototype._handleSessionEnded.call(v, IDLE);
        expect(v._handleCalmExit).toHaveBeenCalledTimes(1);
        const [title, body, after] = v._handleCalmExit.mock.calls[0];
        expect(title).toBe('multiSession.idleTitle');
        expect(body).toBe('multiSession.idleBody {&quot;minutes&quot;:30}');
        expect(noticeDialog).not.toHaveBeenCalled();
        after();
        expect(noticeDialog).toHaveBeenCalledWith(
            'multiSession.idleTitle',
            'multiSession.idleBody {"minutes":30}',
        );
    });

    it('is the plain end of a stream stopped on the host otherwise', () => {
        const v = stream();
        StreamView.prototype._handleSessionEnded.call(v, { type: 'session-ended' });
        expect(v._handleCalmExit).toHaveBeenCalledWith(
            'stream.stoppedOnHostTitle',
            'stream.stoppedOnHostBody',
        );
    });

    it('tells a guest, and keeps the notice for the page after it', () => {
        const v = stream({ _playerMode: true });
        StreamView.prototype._handleSessionEnded.call(v, IDLE);
        expect(v._sessionEndedByOwner).toBe(true);
        expect(v._sessionEndNotice).toBe(IDLE);
        expect(v._handleForcedExit).toHaveBeenCalledWith(
            'player.endedTitle',
            'multiSession.idleBody {"minutes":30}',
        );
        const plain = stream({ _playerMode: true });
        StreamView.prototype._handleSessionEnded.call(plain, undefined);
        expect(plain._sessionEndNotice).toBeNull();
        expect(plain._handleForcedExit).toHaveBeenCalledWith(
            'player.endedTitle',
            'player.endedBody',
        );
    });

    it("says so on an invited guest's end page", () => {
        const view = Object.create(PlayerJoinView.prototype);
        view._shell = vi.fn();
        PlayerJoinView.prototype.renderEnded.call(view, IDLE);
        expect(view._shell.mock.calls[0][0]).toContain('multiSession.idleBody');
        expect(view._shell.mock.calls[0][0]).not.toContain('player.endedBody');
        PlayerJoinView.prototype.renderEnded.call(view);
        expect(view._shell.mock.calls[1][0]).toContain('player.endedBody');
    });
});

describe('a Stop with several devices on the stream', () => {
    beforeEach(() => vi.useFakeTimers());
    afterEach(() => {
        vi.useRealTimers();
        BackendClient.multiSession = false;
    });

    const stream = () => {
        const root = document.createElement('div');
        return {
            _rootEl: root,
            _quitting: false,
            _takenOver: false,
            _manualQuitting: false,
            hasActiveShare: () => true,
            _askShareExit: vi.fn(),
            _playPowerOff: vi.fn(),
            quit: vi.fn(),
            _quitDone: vi.fn(),
        };
    };

    it('asks nothing: it only leaves, and the app stays for the others', () => {
        BackendClient.multiSession = true;
        const v = stream();
        StreamView.prototype._handleManualQuit.call(v);
        expect(v._askShareExit).not.toHaveBeenCalled();
        expect(v._manualQuitting).toBe(true);
        expect(v._leftByHand).toBe(true);
    });

    it('asks Leave or Stop with guests on it otherwise', () => {
        BackendClient.multiSession = false;
        const v = stream();
        StreamView.prototype._handleManualQuit.call(v);
        expect(v._askShareExit).toHaveBeenCalledTimes(1);
        expect(v._manualQuitting).toBe(false);
    });
});
