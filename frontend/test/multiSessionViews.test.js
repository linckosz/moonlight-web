/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Several devices on one stream (multi_session_enabled, issue #68), in the
 * stream and in Settings. Pinned down: a stream nobody used says so, to the
 * owner in a notice that stays until OK and to a guest on its end page; a
 * Stop there asks nothing, since it only leaves; and Settings keeps this
 * device's own video choices on screen, greyed, says what the server streams,
 * and leaves live only what a device may lower.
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
import { SettingsView } from '../js/ui/SettingsView.js';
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

describe('Settings while several devices share the stream', () => {
    /** The fields _lockToServerVideo reaches, as render() draws them. */
    const page = () => {
        const root = document.createElement('div');
        root.innerHTML = `
            <div class="settings-section">
                <button class="settings-preset-btn" data-preset="performance">P</button>
                <div class="settings-field"><select id="settings-stream-height"><option value="1440" selected>1440p</option></select>
                    <input id="settings-custom-width"><input id="settings-custom-height"></div>
                <div class="settings-field"><select id="settings-stream-aspect"></select></div>
                <div class="settings-field"><select id="settings-stream-fps"></select></div>
                <div class="settings-field"><input type="checkbox" id="settings-hdr" checked></div>
                <div class="settings-field"><input type="range" id="settings-stream-bitrate">
                    <button id="settings-bitrate-back-to-auto"></button></div>
            </div>
            <div class="settings-section">
                <div class="settings-field"><select id="settings-video-codec">
                    <option value="auto">Auto</option><option value="h264">H.264</option>
                    <option value="hevc" selected>HEVC</option><option value="av1">AV1</option>
                    <option value="pyrowave">PyroWave</option></select></div>
                <div class="settings-field"><input type="checkbox" id="settings-chroma-444"></div>
                <div class="settings-field"><input type="checkbox" id="settings-mute-host" checked></div>
                <div class="settings-field"><input type="checkbox" id="settings-mic"></div>
                <div class="settings-field"><select id="settings-audio-source"></select></div>
            </div>`;
        return root;
    };
    const lock = (video) => {
        const container = page();
        SettingsView.prototype._lockToServerVideo.call({ container, _multiSessionVideo: video });
        return container;
    };
    const q = (root, sel) => /** @type {HTMLInputElement} */ (root.querySelector(sel));
    const VIDEO = {
        video_codec: 'hevc',
        stream_height: 1080,
        stream_width: 0,
        stream_fps: 60,
        stream_bitrate_auto: true,
        stream_bitrate: 0,
        hdr_enabled: true,
        chroma_444_enabled: false,
        mute_host_audio: true,
    };

    it('greys what the server sets, keeping this device’s own choice on screen', () => {
        const root = lock(VIDEO);
        for (const sel of [
            '#settings-stream-height',
            '#settings-custom-width',
            '#settings-stream-aspect',
            '#settings-stream-fps',
            '#settings-stream-bitrate',
            '#settings-bitrate-back-to-auto',
            '#settings-mute-host',
            '#settings-audio-source',
            '.settings-preset-btn',
        ]) {
            expect(q(root, sel).disabled, sel).toBe(true);
            expect(
                q(root, sel)
                    .closest('.settings-field')
                    ?.classList.contains('settings-field-locked') ?? true,
            ).toBe(true);
        }
        // This device's own choice, still there.
        expect(q(root, '#settings-stream-height').value).toBe('1440');
        expect(q(root, '#settings-mute-host').checked).toBe(true);
        // What it does not touch.
        expect(q(root, '#settings-mic').disabled).toBe(false);
        const note = root.querySelector('.settings-note-ms-video');
        expect(note.textContent).toBe(
            'multiSession.videoNote ' +
                JSON.stringify({
                    video: '1080p · settings.fpsSuffix {"fps":60} · HEVC · multiSession.bitrateAuto',
                }),
        );
    });

    it('leaves live what a device may lower, and only that', () => {
        const root = lock(VIDEO);
        // HDR streamed: this device may turn it off. 4:4:4 not: off for all.
        expect(q(root, '#settings-hdr').disabled).toBe(false);
        expect(
            q(root, '#settings-hdr').closest('.settings-field').querySelector('.settings-note-ms')
                .textContent,
        ).toBe('multiSession.onlyOff');
        expect(q(root, '#settings-chroma-444').disabled).toBe(true);
        // The codec: the server's or simpler, never above it nor PyroWave.
        const codec = q(root, '#settings-video-codec');
        expect(codec.disabled).toBe(false);
        const off = [...codec.querySelectorAll('option')]
            .filter((o) => o.disabled)
            .map((o) => o.value);
        expect(off).toEqual(['av1', 'pyrowave']);
        expect(codec.closest('.settings-field').textContent).toContain(
            'multiSession.codecDown {"codec":"HEVC"}',
        );
    });

    it('locks nothing while the key is off, and says nothing', () => {
        const root = lock(null);
        expect(root.querySelector('[disabled]')).toBeNull();
        expect(root.querySelector('.settings-note-ms, .settings-note-ms-video')).toBeNull();
    });

    it('says it once, however often it is drawn', () => {
        const container = page();
        const v = { container, _multiSessionVideo: VIDEO };
        SettingsView.prototype._lockToServerVideo.call(v);
        SettingsView.prototype._lockToServerVideo.call(v);
        expect(container.querySelectorAll('.settings-note-ms-video').length).toBe(1);
        expect(container.querySelectorAll('.settings-note-ms').length).toBe(4);
    });
});
