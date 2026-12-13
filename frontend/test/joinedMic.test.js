/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The microphone of a device that joined another device's stream
 * (multi_session_enabled, issue #68): its join asks for it as the owner's
 * launch does, from this device's own settings, and its view answers the audio
 * section with it when the host took it. An invitation's guest never asks, and
 * never gets the button, whatever the host's reply says.
 */
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

const built = vi.hoisted(() => []);
vi.mock('../js/ui/StreamView.js', () => ({
    StreamView: class {
        constructor(...args) {
            built.push(args);
        }
    },
}));

import { MoonlightApp } from '../js/app.js';
import { BackendClient } from '../js/api/BackendClient.js';

/** The view's options, as _createStreamView hands them to StreamView. */
const viewOptions = () => built.at(-1).find((a) => a && typeof a === 'object' && 'micQuality' in a);

describe('the view of a device that joined', () => {
    beforeEach(() => {
        built.length = 0;
        vi.spyOn(console, 'log').mockImplementation(() => {});
        vi.spyOn(console, 'info').mockImplementation(() => {});
    });
    afterEach(() => vi.restoreAllMocks());

    const micOf = (result, viewOpts) => {
        MoonlightApp._createStreamView({ videoCodec: 'h264', ...result }, {}, {}, viewOpts);
        return viewOptions().mic;
    };

    it('carries the microphone the host took, for the owner and a joined device only', () => {
        expect(micOf({ mic: true }, {})).toBe(true);
        expect(micOf({ mic: true }, { playerMode: true, joined: true })).toBe(true);
        // An invitation's guest: never, whatever the reply says.
        expect(micOf({ mic: true }, { playerMode: true, joined: false })).toBe(false);
        expect(micOf({ mic: true }, { playerMode: true })).toBe(false);
        // Not taken, or a reply that is not the boolean: none.
        expect(micOf({ mic: false }, { playerMode: true, joined: true })).toBe(false);
        expect(micOf({}, { playerMode: true, joined: true })).toBe(false);
        expect(micOf({ mic: 'true' }, { playerMode: true, joined: true })).toBe(false);
    });
});

describe('the join of a device that joined', () => {
    let hadMediaDevices;
    let savedMediaDevices;

    beforeEach(() => {
        vi.spyOn(console, 'info').mockImplementation(() => {});
        vi.spyOn(MoonlightApp, '_probeUdpCached').mockResolvedValue(true);
        // A browser that can capture: micSupported() reads it.
        hadMediaDevices = Object.prototype.hasOwnProperty.call(navigator, 'mediaDevices');
        savedMediaDevices = navigator.mediaDevices;
        Object.defineProperty(navigator, 'mediaDevices', {
            value: { getUserMedia: () => Promise.resolve(null) },
            configurable: true,
        });
    });
    afterEach(() => {
        if (hadMediaDevices)
            Object.defineProperty(navigator, 'mediaDevices', {
                value: savedMediaDevices,
                configurable: true,
            });
        else delete navigator.mediaDevices;
        vi.restoreAllMocks();
    });

    /** The 9th argument of the join, stopped right after it is sent. */
    const askedMic = async (joined) => {
        const join = vi.spyOn(BackendClient, 'playerJoin').mockRejectedValue(new Error('stop'));
        const leg = {
            token: 'tok',
            joined,
            ladder: { reset: () => {} },
            info: () => ({}),
        };
        await expect(
            MoonlightApp._runGuestLeg(/** @type {any} */ (leg), {
                height: 'auto',
                screen: null,
                tv: false,
                gaming: false,
                touchScreen: false,
                padKey: null,
            }),
        ).rejects.toThrow('stop');
        expect(join).toHaveBeenCalledTimes(1);
        return join.mock.calls[0][8];
    };

    it("asks for the microphone when this device's settings chose one", async () => {
        const settings = { mic_chosen: true, mic_enabled: true };
        expect(await askedMic({ host: {}, app: null, settings })).toBe(true);
    });

    it('asks for none when the settings never chose one, or chose off', async () => {
        expect(await askedMic({ host: {}, app: null, settings: {} })).toBe(false);
        expect(await askedMic({ host: {}, app: null, settings: { mic_enabled: true } })).toBe(
            false,
        );
        expect(
            await askedMic({
                host: {},
                app: null,
                settings: { mic_chosen: true, mic_enabled: false },
            }),
        ).toBe(false);
    });

    it("never asks from an invitation's guest", async () => {
        expect(await askedMic(null)).toBe(false);
    });

    it('asks for none from a browser that cannot capture', async () => {
        Object.defineProperty(navigator, 'mediaDevices', { value: undefined, configurable: true });
        const settings = { mic_chosen: true, mic_enabled: true };
        expect(await askedMic({ host: {}, app: null, settings })).toBe(false);
    });
});
