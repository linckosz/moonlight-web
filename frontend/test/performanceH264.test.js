/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Auto under the Performance preset asks H.264 first, where this browser
 * decodes it by the hardware (03/12/2026): the question asked of the
 * browser, as for AV1 (util/CodecAuto.js h264HardwareHere).
 */
import { describe, it, expect, vi, beforeEach } from 'vitest';
import { h264HardwareHere, resetAv1HardwareHere } from '../js/util/CodecAuto.js';

describe('asking the browser about its H.264 decoder', () => {
    beforeEach(() => resetAv1HardwareHere());

    const decoder = (answer) => ({ isConfigSupported: vi.fn(async () => answer) });
    const capabilities = (answer) => ({ decodingInfo: vi.fn(async () => answer) });

    it('asks Chrome for a hardware H.264 decoder, High profile, and takes its word', async () => {
        const vd = decoder({ supported: true });
        expect(await h264HardwareHere({ decoder: vd })).toBe(true);
        expect(vd.isConfigSupported).toHaveBeenCalledWith(
            expect.objectContaining({
                codec: 'avc1.64002a',
                hardwareAcceleration: 'prefer-hardware',
            }),
        );

        resetAv1HardwareHere();
        expect(await h264HardwareHere({ decoder: decoder({ supported: false }) })).toBe(false);
    });

    it('asks Firefox, and a browser without WebCodecs, whether it is power efficient', async () => {
        const vd = decoder({ supported: true });
        const off = capabilities({ supported: true, powerEfficient: false });
        expect(await h264HardwareHere({ gecko: true, decoder: vd, capabilities: off })).toBe(false);
        expect(vd.isConfigSupported).not.toHaveBeenCalled();
        expect(off.decodingInfo).toHaveBeenCalledWith(
            expect.objectContaining({
                type: 'webrtc',
                video: expect.objectContaining({ contentType: 'video/H264' }),
            }),
        );

        resetAv1HardwareHere();
        const on = capabilities({ supported: true, powerEfficient: true });
        expect(await h264HardwareHere({ decoder: null, capabilities: on })).toBe(true);
    });

    it('takes no answer, an error or a late answer for a no', async () => {
        expect(await h264HardwareHere({ decoder: null, capabilities: null })).toBe(false);

        resetAv1HardwareHere();
        const throwing = {
            isConfigSupported: async () => {
                throw new Error('no');
            },
        };
        expect(await h264HardwareHere({ decoder: throwing })).toBe(false);

        resetAv1HardwareHere();
        const never = { isConfigSupported: () => new Promise(() => {}) };
        expect(await h264HardwareHere({ decoder: never, timeoutMs: 20 })).toBe(false);
    });

    it('asks once per page, apart from the AV1 question', async () => {
        const vd = decoder({ supported: true });
        await h264HardwareHere({ decoder: vd });
        await h264HardwareHere({ decoder: vd });
        expect(vd.isConfigSupported).toHaveBeenCalledTimes(1);
        expect(vd.isConfigSupported.mock.calls[0][0].codec).toBe('avc1.64002a');
    });
});
