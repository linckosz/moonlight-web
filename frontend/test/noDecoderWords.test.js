/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The words that end a launch whose every transport failed. A decoder that
 * showed no picture, with no MediaTrack transport tried in this launch: the
 * browser could not decode the video, and the user is told what to change. A
 * MediaTrack transport tried and failed, or any other last failure: the
 * transports' own words.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { MoonlightApp } from '../js/app.js';
import { Toast } from '../js/ui/Toast.js';
import { t } from '../js/i18n/i18n.js';
import { chainEndKey } from '../js/util/NoWebCodecs.js';

const LOCALES = join(dirname(fileURLToPath(import.meta.url)), '..', 'locales');
const DC = ['webrtc-dc-udp', 'webrtc-dc-tcp'];
const MEDIA_FIRST = ['webrtc-media-udp', 'webrtc-media-tcp', 'webrtc-dc-udp', 'webrtc-dc-tcp'];

describe('the words at the end of the chain', () => {
    it("are the decoder's when no MediaTrack transport was tried", () => {
        expect(chainEndKey('decoder_unsupported', DC, 0)).toBe('transport.noDecoder');
        expect(chainEndKey('decoder_unsupported', DC, 1)).toBe('transport.noDecoder');
        expect(chainEndKey('decoder_unsupported', ['wss'], 0)).toBe('transport.noDecoder');
    });

    it("are the transports' when a MediaTrack transport was tried", () => {
        expect(chainEndKey('decoder_unsupported', MEDIA_FIRST, 3)).toBe('transport.allFailed');
        expect(chainEndKey('decoder_unsupported', ['webrtc-dc-udp', 'webrtc-media-tcp'], 1)).toBe(
            'transport.allFailed',
        );
    });

    it("are the transports' for any other last failure", () => {
        for (const reason of ['ICE failed', 'no_video', 'launch_failed', '', undefined])
            expect(chainEndKey(reason, DC, 1), String(reason)).toBe('transport.allFailed');
    });

    it('say what was chosen, in English and in French', () => {
        const read = (loc) =>
            JSON.parse(readFileSync(join(LOCALES, `${loc}.json`), 'utf8')).transport.noDecoder;
        expect(read('en')).toBe(
            'Connection failed — this browser could not decode the video. Choose H.264 in ' +
                'Streaming Settings → Video Codec, or open this page in another browser.',
        );
        expect(read('fr')).toBe(
            "Échec de la connexion — ce navigateur n'a pas pu décoder la vidéo. Choisissez " +
                'H.264 dans Paramètres de streaming → Codec vidéo, ou ouvrez cette page dans un ' +
                'autre navigateur.',
        );
    });
});

const FIELDS = [
    'streamView',
    '_nav',
    '_lastStreamHost',
    '_transportIndex',
    '_transportChain',
    '_launchRetried',
    '_firstTransportRetried',
    '_startupAborted',
    '_standbyView',
    '_climbBack',
    '_viewerOnLan',
    '_udpFailedHere',
];

describe('a launch whose every transport failed', () => {
    let saved;
    let relaunch;
    let ended;

    beforeEach(() => {
        saved = Object.fromEntries(FIELDS.map((f) => [f, MoonlightApp[f]]));
        for (const m of ['warn', 'log', 'error']) vi.spyOn(console, m).mockImplementation(() => {});
        vi.spyOn(Toast, 'error').mockImplementation(() => {});
        vi.spyOn(Toast, 'warning').mockImplementation(() => {});
        relaunch = vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        ended = vi.spyOn(MoonlightApp, '_endAfterFailedLaunch').mockImplementation(() => {});
        Object.assign(MoonlightApp, {
            streamView: { _firstFrameRendered: false, quit: vi.fn(async () => {}) },
            _nav: { ...(MoonlightApp._nav || {}), overlay: 'streaming' },
            _lastStreamHost: { uuid: 'h1' },
            _launchRetried: false,
            _firstTransportRetried: true,
            _startupAborted: false,
            _standbyView: null,
            _climbBack: null,
            _viewerOnLan: true,
            _udpFailedHere: false,
        });
    });

    afterEach(() => {
        vi.restoreAllMocks();
        Object.assign(MoonlightApp, saved);
    });

    it('says the browser could not decode when no MediaTrack transport was left', () => {
        MoonlightApp._transportChain = DC;
        MoonlightApp._transportIndex = 0;
        MoonlightApp._onTransportFailed('decoder_unsupported');
        expect(relaunch).not.toHaveBeenCalled();
        expect(Toast.error).toHaveBeenCalledWith(t('transport.noDecoder'));
        expect(ended).toHaveBeenCalledOnce();
    });

    it("keeps the transports' words after a MediaTrack transport was tried", () => {
        MoonlightApp._transportChain = MEDIA_FIRST;
        MoonlightApp._transportIndex = 3;
        MoonlightApp._onTransportFailed('decoder_unsupported');
        expect(Toast.error).toHaveBeenCalledWith(t('transport.allFailed'));
        expect(ended).toHaveBeenCalledOnce();
    });

    it('goes to the MediaTrack transport where one is left, without ending', () => {
        MoonlightApp._transportChain = ['webrtc-dc-udp', 'webrtc-dc-tcp', 'webrtc-media-udp'];
        MoonlightApp._transportIndex = 0;
        MoonlightApp._onTransportFailed('decoder_unsupported');
        expect(relaunch).toHaveBeenCalledWith(2);
        expect(Toast.error).not.toHaveBeenCalled();
        expect(ended).not.toHaveBeenCalled();
    });
});
