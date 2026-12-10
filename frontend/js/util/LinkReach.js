/**
 * LinkReach — whether the Internet Access link may not work from outside, or
 * from this home network (LINKALERT, v0.5.1).
 *
 * Two words the admin page already has, put together, and nothing new asked
 * on the network:
 * - how far the shared ports reach (GET /api/admin/settings,
 *   `shared_ports_reach`: the server asks its STUN server through them);
 * - what kind of outside address the router reports for itself over UPnP
 *   (GET /api/internet/status, `router_address_kind`: "public", "private",
 *   "operator" or "unknown"; never the address).
 *
 * The state, one of:
 * - "ok": a router forward leads back here from a public address;
 * - "outside_only": STUN answers, but nothing leads back (UPnP off or not
 *   available, or a router that cannot be asked). Streams from a mobile
 *   network usually work; from the same network usually not (no hairpin);
 * - "second_router": the router this PC talks to has a private outside
 *   address: another router sits in front of it;
 * - "operator_nat": its outside address is in 100.64/10, the provider's NAT;
 * - "unreachable": no answer came back through the shared ports;
 * - "unknown": not asked yet, the shared ports are off, or LAN only. Nothing
 *   is said then.
 */

/** The admin page's text for each state that is worth a line; none for the others. */
export const LINK_REACH_TEXT = Object.freeze({
    outside_only: 'admin.linkReachOutsideOnly',
    second_router: 'admin.linkReachSecondRouter',
    operator_nat: 'admin.linkReachOperatorNat',
    unreachable: 'admin.linkReachUnreachable',
});

/**
 * @param {string} sharedPortsReach "reliable", "risky", "unreachable",
 *     "unknown", "lan_only", or '' when the server does not say.
 * @param {string} routerAddressKind "public", "private", "operator", "unknown".
 * @returns {string} the state (see above).
 */
export function linkReach(sharedPortsReach, routerAddressKind) {
    switch (sharedPortsReach) {
        case 'reliable':
            return 'ok';
        case 'unreachable':
            return 'unreachable';
        case 'risky':
            if (routerAddressKind === 'operator') return 'operator_nat';
            if (routerAddressKind === 'private') return 'second_router';
            return 'outside_only';
        default:
            return 'unknown';
    }
}

/** Whether the state calls for a line (and for the "from anywhere" sentence to go). */
export function linkReachWarns(state) {
    return Object.prototype.hasOwnProperty.call(LINK_REACH_TEXT, state);
}
