/*
 * MoonlightWeb — does UDP get out of this network?
 * Copyright (C) 2026 Bruno Martin. GPLv3 — see repository LICENSE.
 */

import { defaultIceServers } from './IceServers.js';

/**
 * Ask STUN, briefly, whether this browser can reach the internet over UDP.
 *
 * A network that blocks outgoing UDP (a corporate Wi-Fi, a hotel, a guest
 * network) lets every UDP rung of the transport chain run to its ICE deadline
 * before the chain moves on — about ten seconds each, twenty before a single
 * frame. One STUN binding answers the question in a few hundred milliseconds
 * where UDP works: a server-reflexive candidate is a UDP packet that went out
 * and came back. Nothing within the window is the answer too.
 *
 * The verdict is advice, never a verdict on the session: the backend drops the
 * UDP rungs only for a browser it plans for the internet — on a LAN, STUN may
 * fail (no internet at all) while the host is one UDP hop away.
 *
 * @param {number} [timeoutMs] how long to wait for the first answer
 * @returns {Promise<boolean|null>} true: UDP gets out; false: no STUN answer in
 *   time; null: this browser cannot ask (no WebRTC, or the probe threw).
 */
export async function probeUdp(timeoutMs = 1500) {
    return (await probeWebRtc(timeoutMs)).udp;
}

/**
 * probeUdp's answer, plus what the same gathering says about the browser
 * itself (issue #73). Some browsers ship with WebRTC cut down by their own
 * settings, and no transport of ours can stream through either:
 *
 *  - 'off': no RTCPeerConnection at all (WebRTC turned off);
 *  - 'relay-only': gathering ENDED without a single candidate, not even the
 *    browser's own address. That is a browser told to use relay (TURN)
 *    servers only — hardened Firefox builds set media.peerconnection.ice.
 *    relay_only — and MoonlightWeb streams directly, with no relay. A network
 *    that blocks UDP still yields host candidates, so it is not taken for this.
 *
 * Only an ended gathering counts: a probe cut short by its timer says nothing
 * about the browser.
 *
 * @param {number} [timeoutMs]
 * @returns {Promise<{udp: boolean|null, limit: null|'off'|'relay-only'}>}
 */
export async function probeWebRtc(timeoutMs = 1500) {
    const PC = globalThis.RTCPeerConnection;
    if (typeof PC !== 'function') return { udp: null, limit: 'off' };
    let pc;
    try {
        pc = new PC({ iceServers: defaultIceServers() });
    } catch (_e) {
        return { udp: null, limit: null };
    }
    return new Promise((resolve) => {
        let done = false;
        let seen = 0;
        const finish = (udp, limit = null) => {
            if (done) return;
            done = true;
            clearTimeout(timer);
            try {
                pc.close();
            } catch (_e) {
                /* already closed */
            }
            resolve({ udp, limit });
        };
        const timer = setTimeout(() => finish(false), timeoutMs);
        pc.onicecandidate = (ev) => {
            const c = ev.candidate;
            // A null candidate ends gathering: every server was asked and none
            // answered in time — and with nothing at all, not even a host
            // candidate, the browser itself allows no direct path.
            if (!c) return finish(false, seen === 0 ? 'relay-only' : null);
            seen++;
            const type = c.type || (/ typ (\w+)/.exec(c.candidate || '') || [])[1];
            const udp = (c.protocol || '').toLowerCase() === 'udp' || / udp /i.test(c.candidate);
            if (type === 'srflx' && udp) finish(true);
        };
        try {
            pc.createDataChannel('probe');
            pc.createOffer()
                .then((offer) => pc.setLocalDescription(offer))
                .catch(() => finish(null));
        } catch (_e) {
            finish(null);
        }
    });
}
