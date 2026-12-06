/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * A browser without WebCodecs (a hardened Firefox turns them off) has no
 * decoder for the DataChannel and WebSocket transports. Its launch asks for its
 * own WebRTC video instead: webrtc-media-udp, in H.264, without HDR or 4:4:4.
 * A browser with a VideoDecoder sends its usual request, and so do a browser
 * without WebRTC (issue #73 covers it) and the TV on plain HTTP. And the
 * decoder that cannot be made says so to the transport chain, without throwing.
 */
import { describe, it, expect, vi, afterEach } from 'vitest';
import {
    NO_WEBCODECS_TRANSPORT,
    hasVideoDecoder,
    hasWebRtc,
    launchWithoutWebCodecs,
    wantsOwnVideo,
} from '../js/util/NoWebCodecs.js';
import { StreamView } from '../js/ui/StreamView.js';

const ASKED = {
    video_codec: 'hevc',
    hdr_enabled: true,
    chroma_444_enabled: true,
    stream_fps: 60,
    udp_blocked: true,
};

describe('the launch of a browser without WebCodecs', () => {
    it('reads the page as it is', () => {
        expect(hasVideoDecoder({ VideoDecoder: class {} })).toBe(true);
        expect(hasVideoDecoder({})).toBe(false);
        expect(hasWebRtc({ RTCPeerConnection: class {} })).toBe(true);
        expect(hasWebRtc({ RTCPeerConnection: undefined })).toBe(false);
    });

    it('goes to its own WebRTC video only without a decoder, with WebRTC, and not as the TV', () => {
        expect(wantsOwnVideo({ hasVideoDecoder: false, hasWebRtc: true })).toBe(true);
        expect(wantsOwnVideo({ hasVideoDecoder: true, hasWebRtc: true })).toBe(false);
        expect(wantsOwnVideo({ hasVideoDecoder: false, hasWebRtc: false })).toBe(false);
        expect(wantsOwnVideo({ hasVideoDecoder: false, hasWebRtc: true, plainHttpTv: true })).toBe(
            false,
        );
    });

    it('asks H.264 on webrtc-media-udp, without HDR or 4:4:4, and keeps the rest', () => {
        const input = { ...ASKED };
        const out = launchWithoutWebCodecs(input, { hasVideoDecoder: false, hasWebRtc: true });
        expect(out).toEqual({
            ...ASKED,
            video_codec: 'h264',
            hdr_enabled: false,
            chroma_444_enabled: false,
            transport_mode: 'webrtc-media-udp',
        });
        expect(NO_WEBCODECS_TRANSPORT).toBe('webrtc-media-udp');
        // A copy: what was passed in is as it was
        expect(input).toEqual(ASKED);
        expect(out).not.toBe(input);
    });

    it('changes nothing elsewhere', () => {
        for (const where of [
            { hasVideoDecoder: true, hasWebRtc: true },
            { hasVideoDecoder: false, hasWebRtc: false },
            { hasVideoDecoder: false, hasWebRtc: true, plainHttpTv: true },
        ]) {
            const out = launchWithoutWebCodecs(ASKED, where);
            expect(out, JSON.stringify(where)).toEqual(ASKED);
            expect('transport_mode' in out).toBe(false);
        }
    });
});

describe('StreamView — no VideoDecoder to make', () => {
    const P = StreamView.prototype;

    afterEach(() => {
        vi.unstubAllGlobals();
        vi.restoreAllMocks();
    });

    function view(over = {}) {
        return {
            decoder: null,
            decoderConfigured: true,
            decoderConfiguring: true,
            _quitting: false,
            nalParser: { isReady: () => true, codec: 'h264' },
            setStatus: vi.fn(),
            quit: vi.fn(),
            _reportConnectionFailed: vi.fn(() => true),
            ...over,
        };
    }

    it('hands decoder_unsupported to the chain once, and throws nothing', () => {
        vi.stubGlobal('VideoDecoder', undefined);
        vi.spyOn(console, 'error').mockImplementation(() => {});
        const v = view();
        expect(() => P.setupDecoder.call(v)).not.toThrow();
        expect(v._reportConnectionFailed).toHaveBeenCalledOnce();
        expect(v._reportConnectionFailed).toHaveBeenCalledWith('decoder_unsupported');
        expect(v.decoder).toBe(null);
        expect(v.decoderConfigured).toBe(false);
        expect(v.quit).not.toHaveBeenCalled();
        // The keyframe that follows finds no decoder to configure, and says nothing
        expect(() => P.configureDecoder.call(v)).not.toThrow();
        expect(v.decoderConfiguring).toBe(false);
    });

    it('ends the stream with the words it already had when nobody takes it', () => {
        vi.stubGlobal('VideoDecoder', undefined);
        vi.spyOn(console, 'error').mockImplementation(() => {});
        const v = view({ _reportConnectionFailed: vi.fn(() => false) });
        P.setupDecoder.call(v);
        expect(v.setStatus).toHaveBeenCalledWith('error', 'Codec not supported by browser');
        expect(v.quit).toHaveBeenCalledOnce();
    });

    it('makes the decoder where there is one', () => {
        const made = [];
        vi.stubGlobal(
            'VideoDecoder',
            class {
                constructor(init) {
                    this.state = 'unconfigured';
                    made.push(init);
                }
            },
        );
        vi.spyOn(console, 'log').mockImplementation(() => {});
        const v = view();
        P.setupDecoder.call(v);
        expect(made).toHaveLength(1);
        expect(v.decoder).not.toBe(null);
        expect(v._reportConnectionFailed).not.toHaveBeenCalled();
    });
});
