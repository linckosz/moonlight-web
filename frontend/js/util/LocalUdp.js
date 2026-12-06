/*
 * MoonlightWeb — browser-based Sunshine/GameStream client.
 * Copyright (C) 2026 Bruno Martin <brunoocto@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program. If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * A "-udp" rung pairs a UDP candidate of the browser's with one of the
 * host's. Some browsers signal none: no host candidate (a privacy setting),
 * and no server-reflexive one where the host gives no STUN server (its plan
 * for a browser on its own network). Such a rung can never connect: it ends
 * when that is known, instead of waiting out its whole ICE time.
 *
 * Counted per RTCPeerConnection, from what that connection signals, and
 * judged once, when its gathering ends. Nothing here is ever logged but the
 * count: no address, no candidate line.
 */

/** The failure reason of a "-udp" rung ended this way (app.js, StreamView.js). */
export const NO_LOCAL_UDP = 'no_local_udp';

/**
 * The failure reason of a rung whose connection signalled no candidate at all:
 * no host one, no reflexive one, TCP included. No rung of this launch can
 * pair; a "-udp" rung ends with it too, since it has no UDP one either.
 */
export const NO_LOCAL_CANDIDATE = 'no_local_candidate';

/**
 * A candidate this browser signals that can carry UDP: host (an mDNS name
 * counts), server-reflexive or peer-reflexive. A relay never does here: the
 * transports drop it, there is no TURN server.
 *
 * Read from the candidate's own protocol and type where the browser fills
 * them in, from its candidate line otherwise. A line that says something and
 * cannot be read either way counts: a rung is never ended on a candidate
 * this page failed to read. An empty line (end of a section's candidates)
 * does not.
 *
 * @param {RTCIceCandidate|{candidate?: string, protocol?: string, type?: string}|string|null|undefined} candidate
 * @returns {boolean}
 */
export function isLocalUdp(candidate) {
    const obj = candidate && typeof candidate === 'object' ? candidate : null;
    const protocol = obj && typeof obj.protocol === 'string' ? obj.protocol.toLowerCase() : '';
    const type = obj && typeof obj.type === 'string' ? obj.type.toLowerCase() : '';
    if (protocol && type) return protocol === 'udp' && type !== 'relay';
    const line = (
        typeof candidate === 'string' ? candidate : String((obj && obj.candidate) || '')
    ).trim();
    // candidate:<foundation> <component> <transport> <priority> <address> <port> typ <type> …
    const m = /^(?:a=)?candidate:\S+ \d+ (\S+) \d+ \S+ \d+ typ (\S+)/i.exec(line);
    if (m) return m[1].toLowerCase() === 'udp' && m[2].toLowerCase() !== 'relay';
    return line !== '';
}

/**
 * A candidate this browser signals, of any protocol, that could pair: every
 * one but a relay. Read the way isLocalUdp reads it: a line that says
 * something and cannot be read counts, an empty line does not.
 *
 * @param {RTCIceCandidate|{candidate?: string, type?: string}|string|null|undefined} candidate
 * @returns {boolean}
 */
export function isLocalCandidate(candidate) {
    const obj = candidate && typeof candidate === 'object' ? candidate : null;
    const type = obj && typeof obj.type === 'string' ? obj.type.toLowerCase() : '';
    if (type) return type !== 'relay';
    const line = (
        typeof candidate === 'string' ? candidate : String((obj && obj.candidate) || '')
    ).trim();
    const m = /^(?:a=)?candidate:\S+ \d+ \S+ \d+ \S+ \d+ typ (\S+)/i.exec(line);
    if (m) return m[1].toLowerCase() !== 'relay';
    return line !== '';
}

/**
 * The candidates one RTCPeerConnection signals, until its gathering ends:
 * those that carry UDP (count), and all of them (any).
 */
export class LocalUdpCount {
    constructor() {
        this.count = 0;
        this.any = 0;
        this.ended = false;
    }

    /**
     * One onicecandidate event's candidate. null is the end of gathering; an
     * empty candidate line (end of one section's candidates) is not.
     * @returns {boolean} true the one time gathering ends here.
     */
    see(candidate) {
        if (this.ended) return false;
        if (candidate === null || candidate === undefined) return this.end();
        if (isLocalUdp(candidate)) this.count++;
        if (isLocalCandidate(candidate)) this.any++;
        return false;
    }

    /**
     * Gathering ended (the null candidate, or iceGatheringState "complete").
     * @returns {boolean} true the first time only.
     */
    end() {
        if (this.ended) return false;
        this.ended = true;
        return true;
    }
}

/**
 * Whether the rung ends once its gathering ended: a "-udp" rung, ICE not
 * connected, and not one UDP candidate of the browser's own.
 *
 * @param {{mode?: string, connected?: boolean, count?: number}} at
 * @returns {boolean}
 */
export function endsForNoLocalUdp({ mode, connected, count }) {
    return /-udp$/.test(String(mode || '')) && connected !== true && count === 0;
}

/**
 * Whether the rung ends once its gathering ended because this browser
 * signalled no candidate at all: any rung but wss, ICE not connected, and a
 * count of none that the transport did give (an unknown count never ends it).
 *
 * @param {{mode?: string, connected?: boolean, any?: number}} at
 * @returns {boolean}
 */
export function endsForNoLocalCandidate({ mode, connected, any }) {
    return /-(udp|tcp)$/.test(String(mode || '')) && connected !== true && any === 0;
}
