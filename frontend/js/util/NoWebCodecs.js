/**
 * NoWebCodecs — a browser without WebCodecs streams over its own WebRTC video.
 *
 * The DataChannel and WebSocket transports hand every frame to the page's
 * VideoDecoder. A browser that has none (WebCodecs turned off, as a hardened
 * Firefox does with dom.media.webcodecs.enabled) has no decoder on those
 * transports, so no picture can be shown there. The MediaTrack transport puts
 * the picture in a <video> element, decoded by the browser's own WebRTC stack,
 * which carries H.264 only.
 *
 * Such a browser asks the host for exactly that in its /start request: the
 * webrtc-media-udp transport first (the host keeps its -tcp sibling second and
 * the rest behind), in H.264, without HDR or 4:4:4. A codec chosen by hand is
 * not kept: without a VideoDecoder no other codec could show a picture. The TV
 * on plain HTTP is left alone: it already asks H.264 and its host keeps only
 * these transports for it. So is a browser without RTCPeerConnection: its own
 * WebRTC video is not there either, and the probe of issue #73 says WebRTC is
 * off ahead of /start.
 */

/** The transport asked for: the literal, nothing else. */
export const NO_WEBCODECS_TRANSPORT = 'webrtc-media-udp';

/**
 * The words that end a launch whose every transport failed. The decoder's
 * ('transport.noDecoder') when the last failure is a decoder that showed no
 * picture (decoder_unsupported) and no MediaTrack transport was tried in this
 * launch: the chain walks forward and never skips one, so those at or below
 * the current index were tried. The transports' ('transport.allFailed')
 * otherwise: a MediaTrack transport that failed is a matter of the path.
 * For any other last failure, a launch where every rung that failed signalled
 * no candidate of the browser's own ends on 'transport.noCandidate': a browser
 * setting, not the path.
 * @param {string} reason the last failure
 * @param {string[]} chain the transports of this launch
 * @param {number} cur the index of the transport that failed last
 * @param {{noCandidate?: boolean}} [launch] what this launch learnt
 * @returns {'transport.noDecoder'|'transport.noCandidate'|'transport.allFailed'}
 */
export function chainEndKey(reason, chain, cur, launch = {}) {
    if (reason !== 'decoder_unsupported') {
        return launch && launch.noCandidate === true
            ? 'transport.noCandidate'
            : 'transport.allFailed';
    }
    const tried = (chain || []).slice(0, Math.max(0, cur) + 1);
    return tried.some((m) => String(m).startsWith('webrtc-media'))
        ? 'transport.allFailed'
        : 'transport.noDecoder';
}

/**
 * Whether this page has a VideoDecoder to give frames to.
 * @param {any} [scope] where VideoDecoder would be (tests pass their own)
 * @returns {boolean}
 */
export function hasVideoDecoder(scope = globalThis) {
    return typeof (scope && scope.VideoDecoder) !== 'undefined';
}

/**
 * Whether this page has WebRTC at all, the road of its own video.
 * @param {any} [scope] where RTCPeerConnection would be (tests pass their own)
 * @returns {boolean}
 */
export function hasWebRtc(scope = globalThis) {
    return typeof (scope && scope.RTCPeerConnection) !== 'undefined';
}

/**
 * @typedef {{hasVideoDecoder: boolean, hasWebRtc: boolean, plainHttpTv?: boolean}} Where
 */

/**
 * Whether this launch goes to the browser's own WebRTC video: no VideoDecoder,
 * WebRTC there, and not the TV on plain HTTP.
 * @param {Where} where
 * @returns {boolean}
 */
export function wantsOwnVideo({ hasVideoDecoder, hasWebRtc, plainHttpTv = false }) {
    return !hasVideoDecoder && hasWebRtc && !plainHttpTv;
}

/**
 * The launch settings of a browser without WebCodecs. A copy: the input is
 * never touched. When wantsOwnVideo() says no, the copy is the same as the
 * input.
 * @param {Object} settings the streaming settings about to be sent to /start
 * @param {Where} where
 * @returns {Object}
 */
export function launchWithoutWebCodecs(settings, where) {
    const out = { ...settings };
    if (!wantsOwnVideo(where)) return out;
    out.video_codec = 'h264';
    out.hdr_enabled = false;
    out.chroma_444_enabled = false;
    out.transport_mode = NO_WEBCODECS_TRANSPORT;
    return out;
}
