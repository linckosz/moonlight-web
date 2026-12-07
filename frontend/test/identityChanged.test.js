/*
 * MoonlightWeb — frontend TNR. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * An offer that does not verify and names another host identity than the
 * paired one (IDENTITY_CHANGED): the launch ends as for any refused identity,
 * and the page goes to the PIN screen once per tab, letting nothing of the
 * pairing go on the offer's word. Any other refusal is said as before. The
 * logs name no host id.
 */

import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { WebRtcDataChannel } from '../js/api/WebRtcDataChannel.js';
import { WebRtcMedia } from '../js/api/WebRtcMedia.js';
import { MoonlightApp } from '../js/app.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { Toast } from '../js/ui/Toast.js';
import { t } from '../js/i18n/i18n.js';
import {
    IDENTITY_CHANGED,
    IDENTITY_REFUSED,
    clearPinRebind,
    isBindRefusal,
    offerNamesAnotherHost,
    pinRebindAsked,
} from '../js/util/pairingCrypto.js';

const FP = Array.from({ length: 32 }, () => 'AB').join(':');
const paired = () => ({
    hostPublicKey: 'AAAA', // no key at all: nothing verifies under it
    hostId: 'host-a',
    keyId: 'k',
    nonceB: new Uint8Array(32),
});
const offer = (over = {}) => ({
    type: 'offer',
    sdp: `v=0\r\na=fingerprint:sha-256 ${FP}\r\n`,
    host_id: 'host-b',
    nonce: 'bm9uY2U=',
    sig: 'c2ln',
    ...over,
});

afterEach(() => {
    vi.restoreAllMocks();
    clearPinRebind();
});

describe('which refused offer names another host', () => {
    it('a whole signed offer with another host id, and nothing less', () => {
        expect(offerNamesAnotherHost(paired(), offer())).toBe(true);
        expect(offerNamesAnotherHost(paired(), offer({ host_id: 'host-a' }))).toBe(false);
        expect(offerNamesAnotherHost(paired(), offer({ host_id: '' }))).toBe(false);
        expect(offerNamesAnotherHost(paired(), offer({ host_id: undefined }))).toBe(false);
        expect(offerNamesAnotherHost(paired(), offer({ sig: undefined }))).toBe(false);
        expect(offerNamesAnotherHost(paired(), offer({ nonce: '' }))).toBe(false);
        expect(offerNamesAnotherHost(paired(), offer({ sdp: 'v=0\r\n' }))).toBe(false);
        expect(
            offerNamesAnotherHost(
                paired(),
                offer({
                    sdp: `v=0\r\na=fingerprint:sha-256 ${FP}\r\na=fingerprint:sha-256 AA\r\n`,
                }),
            ),
        ).toBe(false);
        expect(offerNamesAnotherHost({ ...paired(), hostId: null }, offer())).toBe(false);
        expect(offerNamesAnotherHost(null, offer())).toBe(false);
    });

    it('ends the launch as every refused identity does', () => {
        expect(isBindRefusal(IDENTITY_CHANGED)).toBe(true);
    });
});

describe.each([
    ['WebRtcDataChannel', () => new WebRtcDataChannel('ws://test.invalid')],
    ['WebRtcMedia', () => new WebRtcMedia('ws://test.invalid')],
])('%s — an offer that does not verify', (_name, make) => {
    let errors;
    beforeEach(() => {
        errors = vi.spyOn(console, 'error').mockImplementation(() => {});
    });

    async function refused(msg) {
        const tr = make();
        tr.onError = vi.fn();
        const createPc = vi.spyOn(tr, '_createPeerConnection').mockImplementation(() => {});
        tr._mwBind = paired();
        await tr._handleSdpOffer(msg);
        expect(tr.onError).toHaveBeenCalledTimes(1);
        expect(createPc).not.toHaveBeenCalled();
        expect(tr.pc).toBeNull();
        return tr.onError.mock.calls[0][0].message;
    }

    it('naming another host: IDENTITY_CHANGED, and the log names neither host', async () => {
        expect(await refused(offer())).toBe(IDENTITY_CHANGED);
        const said = errors.mock.calls.flat().join(' ');
        expect(said).not.toContain('host-a');
        expect(said).not.toContain('host-b');
    });

    it.each([
        ['under the paired host id', { host_id: 'host-a' }],
        ['with no host id', { host_id: '' }],
        ['unsigned', { sig: undefined }],
        ['without a nonce', { nonce: undefined }],
        ['without one fingerprint', { sdp: 'v=0\r\n' }],
    ])('%s: IDENTITY_REFUSED, as before', async (_case, over) => {
        expect(await refused(offer(over))).toBe(IDENTITY_REFUSED);
    });
});

describe('the page, on IDENTITY_CHANGED', () => {
    const FIELDS = [
        '_nav',
        '_lastStreamHost',
        '_launchRetried',
        '_firstTransportRetried',
        '_startupAborted',
        '_transportChain',
        '_transportIndex',
        '_hostKeyAsked',
        'streamView',
        '_standbyView',
        '_climbBack',
        '_viewerOnLan',
        '_udpFailedHere',
    ];
    let saved;
    let ended;
    let reload;
    let hostMachine;
    let adminLocked;

    beforeEach(() => {
        saved = Object.fromEntries(FIELDS.map((f) => [f, MoonlightApp[f]]));
        adminLocked = BackendClient.adminLocked;
        BackendClient.adminLocked = false;
        for (const m of ['warn', 'log', 'error']) vi.spyOn(console, m).mockImplementation(() => {});
        vi.spyOn(Toast, 'error').mockImplementation(() => ({ dismiss() {} }));
        vi.spyOn(Toast, 'warning').mockImplementation(() => ({ dismiss() {} }));
        ended = vi.spyOn(MoonlightApp, '_endAfterFailedLaunch').mockImplementation(() => {});
        reload = vi.spyOn(MoonlightApp, '_reloadPage').mockImplementation(() => {});
        hostMachine = vi.spyOn(MoonlightApp, '_isHostMachine').mockReturnValue(false);
        vi.spyOn(MoonlightApp, '_relaunchTransport').mockImplementation(() => {});
        Object.assign(MoonlightApp, {
            _nav: { ...(MoonlightApp._nav || {}), overlay: 'streaming' },
            _lastStreamHost: { uuid: 'h1' },
            _launchRetried: false,
            _firstTransportRetried: false,
            _startupAborted: false,
            _transportChain: ['webrtc-dc-udp', 'webrtc-dc-tcp', 'wss'],
            _transportIndex: 0,
            _hostKeyAsked: false,
            streamView: { _firstFrameRendered: false, quit: vi.fn(async () => {}) },
            _standbyView: null,
            _climbBack: null,
            _viewerOnLan: true,
            _udpFailedHere: false,
        });
        clearPinRebind();
        sessionStorage.removeItem('mw_pin_asked');
    });

    afterEach(() => {
        Object.assign(MoonlightApp, saved);
        BackendClient.adminLocked = adminLocked;
        sessionStorage.removeItem('mw_pin_asked');
    });

    it('ends the launch and goes to the PIN screen, keeping the pairing', () => {
        MoonlightApp._onTransportFailed(IDENTITY_CHANGED);
        expect(ended).toHaveBeenCalledOnce();
        expect(pinRebindAsked()).toBe(true);
        expect(sessionStorage.getItem('mw_pin_asked')).toBe('1');
        expect(reload).toHaveBeenCalledOnce();
        expect(Toast.error).not.toHaveBeenCalled();
    });

    it('once per tab: the next one is said, with the PIN at hand', () => {
        MoonlightApp._onTransportFailed(IDENTITY_CHANGED);
        sessionStorage.removeItem('mw_pin_asked'); // the reload took it
        reload.mockClear();
        MoonlightApp._transportIndex = 0;
        MoonlightApp._onTransportFailed(IDENTITY_CHANGED);
        expect(reload).not.toHaveBeenCalled();
        expect(Toast.error).toHaveBeenCalledOnce();
        const [words, options] = Toast.error.mock.calls[0];
        expect(words).toBe(t('login.identityChanged'));
        expect(options.action.label).toBe(t('transport.enterPin'));
    });

    it.each([
        ['on the host machine', () => hostMachine.mockReturnValue(true)],
        ['in a booth', () => (BackendClient.adminLocked = true)],
    ])('%s: no PIN screen, only the words', (_case, arrange) => {
        arrange();
        MoonlightApp._onTransportFailed(IDENTITY_CHANGED);
        expect(ended).toHaveBeenCalledOnce();
        expect(reload).not.toHaveBeenCalled();
        expect(pinRebindAsked()).toBe(false);
        expect(Toast.error).toHaveBeenCalledWith(t('login.identityChanged'), expect.anything());
    });

    it.each([IDENTITY_REFUSED, 'ICE failed'])('%s: no PIN screen', (reason) => {
        MoonlightApp._onTransportFailed(reason);
        expect(reload).not.toHaveBeenCalled();
        expect(pinRebindAsked()).toBe(false);
    });
});
