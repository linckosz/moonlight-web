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
 * MoonlightWeb — Server Settings
 *
 * Server administration functions (localhost only):
 *   - Internet Access consent (legacy instances keep their DNS sub-domain and
 *     its propagation check until the announced shutdown, January 2027)
 *   - HTTPS port configuration
 *   - Transport mode
 *   - Access PIN display with copy-to-clipboard
 *   - Active sessions table with geo-location and revoke
 *
 * All settings stored server-side. Unsaved changes are discarded on close.
 */
import { BackendClient } from '../api/BackendClient.js';
import { Toast } from './Toast.js';
import { t, getLanguage } from '../i18n/i18n.js';
import { escapeHtml } from '../util/escapeHtml.js';
import { refreshClientLog } from '../util/ClientLog.js';
import { GamepadDriverNotice } from './GamepadDriverNotice.js';
import { showFeedbackDialog } from './FeedbackDialog.js';
import {
    ADVANCED,
    applyViewMode,
    hiddenBySimple,
    mountViewModeSwitch,
    readViewMode,
    writeViewMode,
} from './viewMode.js';

/** A line of the Internet section's info box, found by what it holds. */
function internetInfoLine(root, test) {
    const box = root.querySelector('#admin-section-internet .internet-info-box');
    return box ? [...box.querySelectorAll(':scope > p')].find(test) || null : null;
}
import { titleVersionHtml } from './titleVersion.js';
import { linkReach, linkReachWarns, LINK_REACH_TEXT } from '../util/LinkReach.js';

/**
 * The server's stream join PIN answer, {enabled, pin}, as the admin block
 * shows it: the code only while it is asked, and none where each stream has a
 * PIN of its own (per_stream); null for anything else.
 * @param {any} answer
 * @returns {{enabled: boolean, perStream: boolean, pin: string}|null}
 */
function joinPinState(answer) {
    if (!answer || typeof answer.enabled !== 'boolean') return null;
    const perStream = answer.per_stream === true;
    const pin = answer.enabled && !perStream && typeof answer.pin === 'string' ? answer.pin : '';
    return { enabled: answer.enabled, perStream, pin };
}

export class AdminView {
    // Backend statusJson "phase" values that mean activation is still running.
    static IN_PROGRESS_PHASES = [
        'starting',
        'detecting_ip',
        'registering_dns',
        'checking_dns',
        'issuing_certificate',
        'configuring_ports',
    ];

    // Shown while the router keeps a port forward this install made under an
    // address this PC no longer has, and will not let it be removed from here
    // (router_stale_removal_refused). A fixed text, in English only: nothing a
    // router answered is ever shown, and no address.
    static STALE_FORWARD_NOTICE =
        'A port forward to an old address of this PC could not be removed: remove it in your box.';

    // Shown while the router keeps a TCP 443 forward this install made and
    // will not let it be removed from here, under this PC's address or an old
    // one (router443_stale_removal_refused). A fixed text, in English only:
    // nothing a router answered is ever shown, and no address.
    static TCP443_STUCK_NOTICE =
        'A TCP 443 port forward to this PC could not be removed: remove it in your box.';

    // Shown while the list of router ports in server.json
    // (router_ports_allowed) is refused: nothing is asked of the box until it is
    // mended. A fixed text, in English only; the rule it breaks is in the log.
    static PORT_LIST_REFUSED_NOTICE =
        'The router port list in server.json (router_ports_allowed) is refused, so nothing is asked of your box: the server log says why.';

    // Mirrors AuthManager::MIN_ADMIN_PASSWORD_LEN — checked here only to fail
    // fast; the backend refuses anything shorter regardless.
    static MIN_ADMIN_PASSWORD_LEN = 8;

    constructor(container, onClose, options) {
        this.container = container;
        this.onClose = onClose || (() => {});
        this._options = options || {};
        // "One shared port for streams" ticked or unticked and not applied yet:
        // the value asked for, null when nothing waits for Apply. Held by this
        // view only, so leaving or reloading the page drops it.
        this._sharedPortsAsk = null;
        // How far the shared ports reach from outside, as the server judged it
        // (network/SharedPortsCheck): '' while they are not in use, or for a
        // view that is not the admin's; whether a question is under way; how
        // many seconds until the page may ask again; and the timer that reads
        // the server again meanwhile.
        this._sharedPortsReach = '';
        this._sharedPortsChecking = false;
        this._sharedPortsNextS = 0;
        this._sharedPortsReachTimer = null;
        this._sharedPortsReachReads = 0;

        // True when the backend grants this browser admin access: it runs on the
        // host machine (loopback peer OR a host-key session over the public
        // domain), or it is a LAN machine that unlocked with the admin password.
        this._hasAdminAccess = false;
        // Narrower: this browser really is the host machine.
        this._isRealHostMachine = false;
        // A LAN machine without admin access that may unlock it with the
        // password — the view renders the prompt instead of the "host only"
        // notice. Set for exactly the clients /api/auth/admin-unlock accepts.
        this._adminUnlockAvailable = false;
        // Admin view of the same setting: whether the LAN may unlock at all, and
        // whether a password has been set for it. There is no built-in default,
        // so until one is set the door is advertised but opens for nobody.
        this._remoteAdminEnabled = true;
        this._adminPasswordSet = false;
        // Whether the password is also accepted from the internet, through the
        // rendezvous. Off by default: the LAN's door does not turn into the
        // internet's unless the owner asks for exactly that.
        this._remoteAdminInternet = false;
        // Whether a device may also ask to pair by its QR code from outside the
        // LAN. Off by default; either way it gets in only with the code it shows.
        this._pairRequestInternet = false;
        // Whether a paired device may let a TV on plain HTTP in for a short
        // while, and for how many hours (issue #42). On, 8 h, by default.
        this._shortTvApproval = true;
        this._shortTvHours = 8;

        // Server settings state
        this._httpsPort = 443;
        this._httpPort = 80;
        // Router-side HTTPS port a user-owned domain is forwarded to. Nothing
        // maps it for them, so it equals the local port.
        this._externalHttpsPort = 443;

        // Internet Access state
        this._internetEnabled = false;
        // A domain the user configured themselves, or empty — the normal case,
        // since enabling only authorizes the per-session router mapping and the
        // rendezvous line.
        this._domain = '';
        // Version of the stored consent record (0 = none, 1 = DNS-era wording).
        // The backend holds phase "consent_required" until a version-2 consent
        // is recorded, so the checkbox must re-ask with the current text.
        this._consentVersion = 0;
        this._publicIp = '';
        this._localIp = '';
        // Every IPv4 the backend can be reached on, best (default-route) first.
        this._localIps = [];
        // The plain HTTP link of each TV listed in lan_http_clients (issue #42):
        // this machine's address on that TV's subnet. [{client, url}]
        this._tvLinks = [];
        this._uniqueId = '';
        this._transportMode = 'auto';
        this._availableTransports = [];
        this._upnpAvailable = false;
        this._behindAnotherNat = false; // the router's own address is not the public one
        this._routerAddressKind = 'unknown'; // a word for it (LinkReach.js), never the address
        // Off in server.json: the router is never asked, which is not the
        // same thing as a router that did not answer.
        this._upnpEnabled = true;
        this._upnpNoRouter = false;
        this._customDomain = false;
        this._mediaPortFirst = 48550;
        this._mediaPortLast = 48573;
        this._active = false; // the manager is running (IP detected, router asked)
        this._rendezvousUrl = ''; // address this install is reached at, once claimed
        this._rendezvousOnline = false; // the held line is actually up
        this._rendezvousError = ''; // why the client stopped trying, if it did
        this._lastError = '';
        // The router keeps a 443 forward this install made, and will not let
        // it be removed from here (TCP443_STUCK_NOTICE).
        this._router443StaleRefused = false;
        // The same of any other forward (STALE_FORWARD_NOTICE).
        this._routerStaleRefused = false;
        // The list of router ports is refused (PORT_LIST_REFUSED_NOTICE).
        this._portListRefused = false;

        // Activation loader: live step reported by the backend (statusJson.phase).
        this._activating = false;
        this._phase = '';
        this._phasePollTimer = null;
        // Waiting for the rendezvous address, which is claimed AFTER the enable
        // call answers (see _awaitRendezvousUrl).
        this._rdvPollTimer = null;
        this._awaitingRdv = false;

        // Auth / PIN state (default "------" = no valid PIN, 6 digits)
        this._pin = '------';
        this._pinConsumed = false; // true when PIN was used by remote client
        // The stream join PIN (multi_session_enabled) as the server shows it,
        // {enabled, pin}; null: the server shows none here, and no block.
        this._joinPin = null;
        this._activeSessions = 0;
        this._sessions = [];
        this._sessionsRendered = ''; // signature of the rows currently on screen
        this._certAuthEnabled = false;
        // Desktop notification when someone starts/stops streaming this screen
        // through the native host. Server-side setting: the tray obeys it, and
        // the tray may live in another process.
        this._streamNotifications = true;
        // Network priority: the stream's packets ask the Wi-Fi for its video
        // queue (AF41). On unless the admin unticks it for the house's sake.
        this._packetMarking = true;
        // Whether this host takes a viewer's microphone (issue #69). On unless
        // the admin unticks it; null while an older server names no such key.
        this._viewerMicAllowed = null;
        // The other screens off while a stream runs on the virtual display
        // (issue #39). Offered on Windows once the display is installed.
        this._vdExclusiveSupported = false;
        this._vdExclusive = false;
        this._rdpReturnSupported = false;
        this._rdpReturn = true;
        // This PC's keyboard layout for the touch keyboard's text (issue #44).
        // Offered when the server reads a layout here and a host runs here.
        this._hostLayoutOffered = false;
        this._hostLayoutDetected = '';
        this._hostLayout = false;
        // Start at login. Offered only where the server says it can do it (a
        // desktop session, never a service), and ticked from what the OS
        // actually holds — the installer or the tray may have set it.
        this._autostartSupported = false;
        this._autostartEnabled = false;
        // The name this install shows in the header of every browser paired with
        // it — and in the switcher those browsers use to reach the others.
        // Empty means "whatever this PC is called", which is the default and,
        // for most people, the permanent answer.
        this._instanceName = '';
        this._defaultInstanceName = '';
        this._instanceNameMax = 32;
        // The picture chain of a native session (Advanced): what is stored,
        // whether this machine has a choice to make at all — a Windows GPU
        // whose encoder has a D3D12 route, a Linux GPU (VA-API or Vulkan) —
        // and this OS's values. The section is hidden where there is none.
        this._videoPipeline = 'auto';
        this._videoPipelineSupported = false;
        this._videoPipelineValues = ['auto', 'd3d11', 'd3d12'];
        // Apps on this PC (the native host's apps): the list the server keeps,
        // where they open, the launchers found on this PC, and whether this
        // machine streams at all — the section is hidden where it does not.
        /** @type {{id: string, app_id: number, name: string, command: string, source?: string, image?: string}[]} */
        this._hostApps = [];
        this._hostAppsSupported = false;
        this._hostAppsMax = 16;
        this._hostAppsScreen = 'primary';
        /** @type {{source: string, name: string, listed: boolean, dismissed: boolean}[]} */
        this._hostAppsDetected = [];
        // Diagnostics (Advanced): debug mode in force, and whether --debug
        // holds it on for this run — the box then cannot turn it off. The logs
        // archive, while it is being built.
        this._debugMode = false;
        this._debugModeCli = false;
        this._logsBusy = false;
        // Feedback: what GET /api/feedback answered, or null for no section.
        /** @type {{available: boolean, max_message: number, attachment: {version?: string, edition?: string, os?: string}}|null} */
        this._feedback = null;

        // Dirty tracking: snapshot of values at load time
        this._cleanState = {};
        this._dirty = false;

        // Sessions polling
        this._sessionsPollTimer = null;
        // Pagination for sessions table
        this._sessionPage = 0;
        this._sessionsPerPage = 5;
        // Column sort for the sessions table. Empty key = backend order, which
        // puts the streaming sessions first; clicking a header takes over.
        this._sessionSortKey = '';
        this._sessionSortDir = 'asc';
    }

    async start() {
        // Have the host look at the releases now, unseen: this page shows no
        // update, but Settings and the Hosts banner, likely the next stop, then
        // read a fresh answer from the host's cache. Not awaited; the host bounds
        // how often the look really happens.
        BackendClient.checkForUpdate({ fresh: true });
        // Host check first: the whole admin page is host-machine-only. A remote
        // (authenticated) session gets a notice instead of the sections — and
        // none of the host-only requests below (they would just 403).
        await this._loadAuthStatus();
        if (!this._isLocalhost()) {
            this.render();
            this.bindEvents();
            return;
        }
        await this._loadState();
        await this._loadJoinPin();
        await this._loadStreamingState();
        await this._loadHostApps();
        await this._loadInternetState();
        await this._loadSessions();
        this.render();
        this.bindEvents();
        // Provisioning may have started Internet Access before the page opened;
        // keep the loader live until the backend reaches a terminal phase.
        if (this._activating) this._startPhasePolling();
        this._startSessionsPolling();
        // Deep links: the hosts-page banner asks for the INTERNET section (the
        // user lands directly on the enable checkbox), the tray's
        // "Streaming (n)" entry for the SESSIONS table (who is watching).
        const anchors = {
            internet: '#admin-section-internet',
            sessions: '#admin-section-sessions',
        };
        const anchor = anchors[this._options.scrollTo];
        // Instant, and twice.
        //
        // Instant because a smooth scroll is an animation, and an animation is
        // exactly what a browser declines to run in a tab that is not in front
        // — which is the normal case here: the page is being opened FROM
        // somewhere else (the tray, a banner), so it is still arriving. The
        // smooth version silently did nothing at all and left the reader at the
        // top of a long page, one scroll away from the thing they clicked for.
        //
        // Twice because the overlay is still settling when start() returns: it
        // is mounted, then painted, and only then is its panel the thing that
        // scrolls. The second attempt lands on a laid-out page; when the first
        // already worked it re-aims at the same place and nothing moves.
        if (anchor) {
            const scroll = () => {
                const section = this.container.querySelector(anchor);
                if (section) this._revealInView(section);
            };
            requestAnimationFrame(scroll);
            setTimeout(scroll, 250);
        }
    }

    async _loadState() {
        // Feedback asked beside the settings, not after them. No section when
        // the server cannot send it (a LAN-only build) or does not know the
        // route (an older server). Whatever goes wrong asking leaves the
        // section out and never the settings: even a call that throws.
        const feedback = Promise.resolve()
            .then(() => BackendClient.getFeedbackStatus())
            .then(
                (f) => {
                    this._feedback = f && f.available === true ? f : null;
                },
                () => {
                    this._feedback = null;
                },
            );
        try {
            const admin = await BackendClient.getAdminSettings();
            this._httpsPort = admin.https_port || 443;
            this._httpPort = admin.http_port || 80;
            this._certAuthEnabled = admin.cert_auth_enabled || false;
            this._pairRequestInternet = admin.pair_request_internet === true;
            this._shortTvApproval = admin.lan_http_short_approval !== false;
            this._shortTvHours = [2, 4, 8, 12].includes(admin.lan_http_short_hours)
                ? admin.lan_http_short_hours
                : 8;
            this._streamNotifications = admin.stream_notifications !== false;
            this._packetMarking = admin.packet_marking !== false;
            this._vdExclusiveSupported = admin.virtual_display_exclusive_supported === true;
            this._vdExclusive = admin.virtual_display_exclusive === true;
            this._rdpReturnSupported = admin.remote_desktop_return_supported === true;
            this._rdpReturn = admin.remote_desktop_return !== false;
            this._hostLayoutOffered = admin.keyboard_host_layout_offered === true;
            this._hostLayoutDetected = admin.keyboard_host_layout_detected || '';
            this._hostLayout = admin.keyboard_host_layout === true;
            this._autostartSupported = admin.autostart_supported === true;
            this._autostartEnabled = admin.autostart_enabled === true;
            // The box of the router's ports: what the file asks. It is applied
            // by a restart of the server (restart_pending while it waits for
            // the streams).
            this._sharedPorts = admin.ice_udp_mux !== false;
            this._sharedPortsRestartPending = admin.restart_pending === true;
            this._takeSharedPortsReach(admin);
            // Two values, not one: what was chosen (often nothing) and what the
            // PC is called. The field shows the first and offers the second as
            // its placeholder, so an empty box reads as "this machine's own
            // name" rather than as a missing setting.
            this._instanceName = admin.instance_name || '';
            this._defaultInstanceName = admin.default_instance_name || '';
            this._instanceNameMax = admin.instance_name_max || 32;
            this._debugMode = admin.debug_mode === true;
            this._debugModeCli = admin.debug_mode_cli === true;
            // How long a remembered device stays signed in (issue #60), and the
            // value the owner acknowledged. Whole numbers only: anything else
            // reads as the default, so an older server shows no warning.
            const whole = (v, fallback) => (Number.isInteger(v) ? v : fallback);
            this._rememberMeDaysDefault = whole(admin.remember_me_days_default, 90);
            this._rememberMeDays = whole(admin.remember_me_days, this._rememberMeDaysDefault);
            this._rememberMeDaysAck = whole(admin.remember_me_days_acknowledged, 0);
        } catch (err) {
            console.warn('[Admin] Failed to load server settings:', err);
        }
        await feedback;
    }

    async _loadStreamingState() {
        try {
            const settings = await BackendClient.getStreamingSettings();
            this._videoPipeline = settings.native_video_pipeline || 'auto';
            this._videoPipelineSupported = settings.native_video_pipeline_supported === true;
            if (typeof settings.viewer_mic_allowed === 'boolean') {
                this._viewerMicAllowed = settings.viewer_mic_allowed;
            }
            // An older server names no values: Windows', the only ones it had.
            if (Array.isArray(settings.native_video_pipeline_options)) {
                this._videoPipelineValues = settings.native_video_pipeline_options;
            }
        } catch (err) {
            console.warn('[Admin] Failed to load streaming settings:', err);
        }
    }

    async _loadHostApps() {
        try {
            this._applyHostAppsState(await BackendClient.getHostApps());
        } catch (err) {
            // An older server has no such route: the section stays hidden.
            console.warn('[Admin] Failed to load the apps on this PC:', err);
        }
    }

    async _loadInternetState() {
        try {
            const status = await BackendClient.getInternetStatus();
            this._internetEnabled = status.internet_access_enabled || false;
            this._domain = status.domain || '';
            this._externalHttpsPort = status.external_https_port || this._httpsPort;
            this._publicIp = status.public_ip || '';
            this._localIp = status.local_ip || '';
            this._localIps =
                status.local_ips && status.local_ips.length
                    ? status.local_ips
                    : this._localIp
                      ? [this._localIp]
                      : [];
            this._tvLinks = Array.isArray(status.lan_http_links)
                ? status.lan_http_links.filter((l) => l && l.url && l.client)
                : [];
            this._uniqueId = status.unique_id || '';
            this._consentVersion = status.consent_version || 0;
            this._transportMode = status.transport_mode || 'auto';
            this._availableTransports = status.available_transports || [];
            this._upnpAvailable = status.upnp_available || false;
            // CGNAT or another router in front: shown as a notice, and never a
            // reason to untick the box below (last_error is).
            this._behindAnotherNat = status.behind_another_nat === true;
            this._routerAddressKind =
                typeof status.router_address_kind === 'string'
                    ? status.router_address_kind
                    : 'unknown';
            this._upnpEnabled = status.upnp_enabled !== false;
            // No router answered UPnP at all (not "still looking").
            this._upnpNoRouter = status.upnp_no_router === true;
            this._customDomain = status.custom_domain === true;
            this._mediaPortFirst = status.media_port_first || this._mediaPortFirst;
            this._mediaPortLast = status.media_port_last || this._mediaPortLast;
            this._active = status.active || false;
            // The address this install is reached at. It exists nowhere but
            // here: no record is published any more, so this page is where its
            // owner learns it. `online` is a separate answer from having a URL —
            // the line is held, not published, and while it is down the address
            // is right and answers to nobody.
            this._rendezvousUrl = status.rendezvous?.url || '';
            this._rendezvousOnline = status.rendezvous?.online === true;
            // Set only when the client gave up — the server refused this
            // build's protocol revision. Without it "offline" reads as "it
            // will come back", and here it will not until an update.
            this._rendezvousError = status.rendezvous?.error || '';
            this._phase = status.phase || '';
            // The backend refuses to open anything until the user agrees to the
            // current consent wording (the stored record described the retired
            // DNS mechanism). Uncheck the box so re-ticking it records a fresh,
            // accurate consent.
            if (this._phase === 'consent_required') {
                this._internetEnabled = false;
            }
            // Show the activation checklist whenever the backend is mid-activation,
            // even when it was triggered by first-run provisioning (not the toggle).
            this._activating = AdminView.IN_PROGRESS_PHASES.includes(this._phase);
            // A yes or a no from the server, sent to the admin alone; the words
            // are this page's own (see the notice in render()).
            this._router443StaleRefused = status.router443_stale_removal_refused === true;
            this._routerStaleRefused = status.router_stale_removal_refused === true;
            this._portListRefused = status.router_ports_allowed_refused === true;
            this._lastError = status.last_error || '';
            // Auto-uncheck the toggle when the backend reports an error: an error
            // means the feature is not operational, so the checkbox must not look
            // enabled. start() clears stale errors, so last_error is current.
            if (this._lastError) {
                this._internetEnabled = false;
            }
            // Do NOT overwrite _httpsPort from internet status: the authoritative
            // source is /api/admin/settings (_loadState()). InternetAccessManager
            // may hold a stale port if setPorts() was not called after a backend
            // changeHttpsPort().
        } catch (err) {
            console.warn('[Admin] Failed to load internet status:', err);
        }
    }

    async _loadAuthStatus() {
        try {
            const status = await BackendClient.getAuthStatus();
            this._hasAdminAccess = !!status.is_localhost;
            this._isRealHostMachine = !!status.is_host_machine;
            this._adminUnlockAvailable = !!status.admin_unlock_available;
            if (status.remote_admin_enabled !== undefined) {
                this._remoteAdminEnabled = !!status.remote_admin_enabled;
                this._adminPasswordSet = !!status.admin_password_set;
                this._remoteAdminInternet = !!status.remote_admin_internet;
            }
            if (status.pin) {
                this._pin = status.pin;
            }
            if (status.pin_consumed !== undefined) {
                this._pinConsumed = status.pin_consumed;
            }
            if (status.active_sessions !== undefined) {
                this._activeSessions = status.active_sessions;
            }
        } catch (err) {
            console.warn('[Admin] Failed to load auth status:', err);
        }
    }

    /**
     * The stream join PIN (multi_session_enabled), as the server shows it to
     * this machine's administrator. Anything but that answer (404 where there
     * is none to show, 403, an error): no block, and nothing said.
     */
    async _loadJoinPin() {
        try {
            this._joinPin = joinPinState(await BackendClient.getJoinPin());
        } catch (_) {
            this._joinPin = null;
        }
    }

    /** The stream join PIN's block, or '' when the server shows none. */
    _renderJoinPin() {
        const jp = this._joinPin;
        if (!jp) return '';
        return `
                    <div class="settings-section" id="admin-join-pin">
                        <h3 class="settings-section-title">${this.esc(t('admin.joinPinTitle'))}</h3>
                        <div class="settings-field u-pt-0">
                            <p class="setting-desc">${this.esc(jp.perStream ? t('admin.joinPinDescPerStream') : t('admin.joinPinDesc'))}</p>
                            <label class="settings-checkbox-label">
                                <input type="checkbox" id="chk-join-pin"
                                       ${jp.enabled ? 'checked' : ''} />
                                <span class="settings-checkbox-text">${this.esc(t('admin.joinPinAsk'))}</span>
                            </label>
                            ${
                                jp.enabled && !jp.perStream
                                    ? `
                            <div class="pin-display-area">
                                <span class="pin-display" id="admin-join-pin-code">${this.esc(jp.pin)}</span>
                                <button class="btn btn-secondary" id="btn-join-pin-regenerate">
                                    ${this.esc(t('admin.joinPinRegenerate'))}
                                </button>
                                <button class="btn btn-secondary" id="btn-join-pin-copy">
                                    ${this.esc(t('common.copy'))}
                                </button>
                            </div>`
                                    : ''
                            }
                            <p class="settings-hint">${this.esc(jp.perStream ? t('admin.joinPinHintPerStream') : t('admin.joinPinHint'))}</p>
                        </div>
                    </div>`;
    }

    /** The block painted again from @p answer, the server's {enabled, pin}. */
    _repaintJoinPin(answer) {
        this._joinPin = joinPinState(answer);
        const block = this.container.querySelector('#admin-join-pin');
        if (!block) return;
        const tmp = document.createElement('div');
        tmp.innerHTML = this._renderJoinPin();
        const fresh = tmp.firstElementChild;
        if (fresh) block.replaceWith(fresh);
        else block.remove();
        this._bindJoinPin();
    }

    /** The stream join PIN block's switch and buttons. */
    _bindJoinPin() {
        const chk = this.container.querySelector('#chk-join-pin');
        if (chk) {
            chk.addEventListener('change', async () => {
                const want = chk.checked;
                chk.disabled = true;
                try {
                    this._repaintJoinPin(await BackendClient.setJoinPinEnabled(want));
                } catch (err) {
                    console.warn('[Admin] Stream join PIN not changed:', err && err.message);
                    chk.checked = !want;
                    chk.disabled = false;
                    Toast.error(t('admin.joinPinNotSaved'));
                }
            });
        }
        const regen = this.container.querySelector('#btn-join-pin-regenerate');
        if (regen) {
            regen.addEventListener('click', async () => {
                regen.disabled = true;
                try {
                    this._repaintJoinPin(await BackendClient.regenerateJoinPin());
                } catch (err) {
                    console.warn('[Admin] Stream join PIN not regenerated:', err && err.message);
                    regen.disabled = false;
                    Toast.error(t('admin.joinPinNotSaved'));
                }
            });
        }
        const copy = this.container.querySelector('#btn-join-pin-copy');
        if (copy) {
            copy.addEventListener('click', async () => {
                const code = this._joinPin && this._joinPin.pin;
                if (!code) return;
                try {
                    await navigator.clipboard.writeText(code);
                    Toast.success(t('admin.pinCopied'));
                    copy.textContent = t('common.copied');
                    setTimeout(() => {
                        copy.textContent = t('common.copy');
                    }, 2000);
                } catch (err) {
                    console.warn('[Admin] Clipboard write failed:', err && err.message);
                    const shown = this.container.querySelector('#admin-join-pin-code');
                    if (shown) {
                        const range = document.createRange();
                        range.selectNodeContents(shown);
                        const sel = window.getSelection();
                        sel.removeAllRanges();
                        sel.addRange(range);
                        Toast.info(t('admin.pinSelected'));
                    }
                }
            });
        }
    }

    // Spend the remote admin password. On success the session itself gains
    // admin access, so the whole page (nav buttons, cached admin key, the
    // sections themselves) is rebuilt from a reload rather than patched — this
    // runs once per device, and a stale cached key would just 403.
    async _unlockAdmin() {
        const input = this.container.querySelector('#admin-unlock-input');
        const btn = this.container.querySelector('#btn-admin-unlock');
        const password = input ? input.value : '';
        if (!password) {
            Toast.warning(t('admin.unlockEmpty'));
            return;
        }
        if (btn) {
            btn.disabled = true;
            btn.classList.add('btn-loading');
        }
        try {
            await BackendClient.adminUnlock(password);
            Toast.success(t('admin.unlockOk'));
            setTimeout(() => window.location.reload(), 400);
        } catch (err) {
            const body = (err && err.responseBody) || {};
            if (body.lockout_seconds > 0) {
                Toast.error(t('admin.unlockLockout', { seconds: body.lockout_seconds }));
            } else {
                Toast.error(t('admin.unlockFailed'));
            }
            if (input) {
                input.value = '';
                input.focus();
            }
        } finally {
            const b = this.container.querySelector('#btn-admin-unlock');
            if (b) {
                b.disabled = false;
                b.classList.remove('btn-loading');
            }
        }
    }

    // Replace the remote admin password. Every machine that unlocked with the
    // previous one loses its access — that is the reset: change the password
    // and the old holders are out.
    async _saveAdminPassword(password) {
        if (password.length < AdminView.MIN_ADMIN_PASSWORD_LEN) {
            Toast.warning(
                t('admin.remoteAdminTooShort', { count: AdminView.MIN_ADMIN_PASSWORD_LEN }),
            );
            return;
        }
        await this._postRemoteAdmin({ password }, t('admin.remoteAdminSaved'));
    }

    // Forget the password: the door stays advertised but opens for nobody, and
    // every machine that unlocked with it loses its access.
    async _clearAdminPassword() {
        if (!confirm(t('admin.remoteAdminConfirmRemove'))) return;
        await this._postRemoteAdmin({ clear: true }, t('admin.remoteAdminRemoved'));
    }

    // Open or close the LAN door entirely. Closing it revokes every unlock.
    async _toggleRemoteAdmin(enabled) {
        await this._postRemoteAdmin(
            { enabled },
            enabled ? t('admin.remoteAdminOn') : t('admin.remoteAdminOff'),
        );
    }

    // Open or close the internet side of the same door. Closing it revokes
    // every unlock too: the host does not record which ones the internet bought.
    async _toggleRemoteAdminInternet(internet) {
        await this._postRemoteAdmin(
            { internet },
            internet ? t('admin.remoteAdminInternetOn') : t('admin.remoteAdminInternetOff'),
        );
    }

    // Take QR code pairing requests from outside the LAN too, or stop taking
    // them. Saved on the spot through the admin settings; the box shows what
    // the server kept, and goes back where it was when the save fails.
    async _togglePairRequestInternet(enabled) {
        try {
            const res = await BackendClient.saveAdminSettings({ pair_request_internet: enabled });
            this._pairRequestInternet = res?.pair_request_internet === true;
            Toast.success(
                this._pairRequestInternet
                    ? t('admin.pairRequestInternetOn')
                    : t('admin.pairRequestInternetOff'),
            );
        } catch (err) {
            console.error('[Admin] Failed to save the QR code requests setting:', err);
            Toast.error(t('admin.saveFailed', { message: err.message }));
        }
        const box = this.container.querySelector('#chk-pair-request-internet');
        if (box) box.checked = this._pairRequestInternet;
    }

    async _postRemoteAdmin(body, successMessage) {
        try {
            const result = await BackendClient.saveRemoteAdmin(body);
            this._remoteAdminEnabled = !!result.remote_admin_enabled;
            this._adminPasswordSet = !!result.admin_password_set;
            this._remoteAdminInternet = !!result.remote_admin_internet;
            Toast.success(successMessage);
            // A remote admin who just closed a door may have closed it on
            // itself: the LAN's, or the internet's, which revokes every unlock.
            // Reload rather than leave an admin page whose every button 403s.
            const closedOnItself =
                !this._remoteAdminEnabled ||
                !this._adminPasswordSet ||
                (body.internet === false && !this._remoteAdminInternet);
            if (closedOnItself && !this._isRealHostMachine) {
                setTimeout(() => window.location.reload(), 600);
                return;
            }
        } catch (err) {
            console.error('[Admin] Failed to save the remote admin settings:', err);
            Toast.error(t('admin.remoteAdminSaveFailed', { message: err.message }));
            // Re-render anyway: the checkbox may be showing a state the backend
            // refused, and the truth is in the fields above.
        }
        this.render();
        this.bindEvents();
    }

    async _loadSessions() {
        try {
            const result = await BackendClient.getAuthSessions();
            // The browser reading this page is not a device to administer: its
            // row offers a Revoke button that logs the reader out and, on the
            // host machine, takes the admin access being used to click with it.
            // The backend refuses that revocation anyway — don't offer it.
            const sessions = (result.sessions || []).filter((s) => !s.current);
            // Streaming sessions float to the top so they're immediately visible.
            // Array.sort is stable, so the backend's newest-first order survives.
            sessions.sort((a, b) => (b.streaming ? 1 : 0) - (a.streaming ? 1 : 0));
            this._sessions = sessions;
            // Count what the table shows, so the header and the rows agree.
            this._activeSessions = this._sessions.length;
        } catch (err) {
            console.warn('[Admin] Failed to load sessions:', err);
            // Server is dead — no streaming sessions can be alive. Clear the
            // flag on all known sessions so the UI doesn't show stale badges.
            this._sessions.forEach((s) => (s.streaming = false));
        }
    }

    /**
     * Everything the sessions table draws, in one comparable string. The poll
     * re-renders every 3s and a re-render replaces the rows wholesale — do that
     * when nothing changed and the Revoke button under the pointer is destroyed
     * and rebuilt for no reason. Worse, when something *did* change the rows
     * move, which is how a click meant for one device revoked another.
     */
    _sessionsSignature() {
        return JSON.stringify(
            this._sessions.map((s) => [
                s.token,
                s.machine_name,
                s.ip,
                s.location,
                s.city,
                s.country,
                s.created_at,
                !!s.streaming,
                !!s.lan_http,
                !!s.approver_bound,
                s.ends_at || 0,
                s.approved_by_name || '',
            ]),
        );
    }

    destroy() {
        this._stopSessionsPolling();
        this._stopPhasePolling();
        this._stopRendezvousPolling();
        this._stopSharedPortsReachTimer();
    }

    // --- Sessions Polling ---

    _startSessionsPolling() {
        this._stopSessionsPolling();
        // Poll every 3 seconds to pick up new sessions (e.g. remote PIN validation)
        // and GeoIP data updates. Quick enough to feel instant on the admin page
        this._sessionsPollTimer = setInterval(async () => {
            // Refresh PIN: autoRegeneratePin() fires after each successful
            // PIN validation, so the displayed PIN may be stale.
            await this._loadAuthStatus();
            await this._loadSessions();
            const sessionsDisplay = this.container.querySelector('#admin-sessions-table');
            // Don't clobber an in-progress rename: skip the re-render while a
            // session name cell has focus.
            const editing = this.container.querySelector('.session-name-edit:focus');
            // Nor rebuild identical rows: the table is a click target, and every
            // rebuild is a chance for the row under the pointer to change.
            const signature = this._sessionsSignature();
            if (sessionsDisplay && !editing && signature !== this._sessionsRendered) {
                this._renderSessionsTable();
            }
            // Keep the session count header in the Active Sessions section in sync
            this._activeSessions = this._sessions.length;
            const sessionCount = this.container.querySelector('#admin-session-count');
            if (sessionCount) {
                sessionCount.textContent =
                    this._activeSessions > 0
                        ? t('admin.sessionCount', { count: this._activeSessions })
                        : t('admin.noActiveSessions');
            }
            // Update the PIN display. If the PIN was consumed (auto-regenerated
            // after remote validation), show "--------" to force the admin to
            // explicitly generate a fresh PIN.
            const pinDisplay = this.container.querySelector('#admin-pin-display');
            if (pinDisplay) {
                const displayValue = this._formatPin(this._pinConsumed ? '------' : this._pin);
                if (pinDisplay.textContent.trim() !== displayValue) {
                    pinDisplay.textContent = displayValue;
                    pinDisplay.classList.toggle('pin-consumed', this._pinConsumed);

                    // Update the consumed hint (show/hide)
                    const hintArea = this.container.querySelector('.pin-consumed-hint');
                    if (this._pinConsumed && !hintArea) {
                        // PIN became consumed while view was open — insert hint
                        const hint = document.createElement('p');
                        hint.className = 'settings-hint pin-consumed-hint';
                        hint.textContent = t('admin.pinConsumedHint');
                        // Append to the PIN field so it lands after .pin-display-area,
                        // matching the static render layout.
                        const field = pinDisplay.closest('.settings-field');
                        if (field) field.appendChild(hint);
                    } else if (!this._pinConsumed && hintArea) {
                        hintArea.remove();
                    }

                    if (this._pinConsumed) {
                        console.log('[Admin] PIN consumed by remote user — showing "--------"');
                    }
                }
            }
        }, 5000);
    }

    _stopSessionsPolling() {
        if (this._sessionsPollTimer) {
            clearInterval(this._sessionsPollTimer);
            this._sessionsPollTimer = null;
        }
    }

    // --- Dirty tracking ---

    _markClean() {
        const portInput = this.container.querySelector('#admin-https-port');
        this._cleanState = {
            httpsPort: portInput ? parseInt(portInput.value, 10) : this._httpsPort,
        };
        this._dirty = false;
        this._updateSaveButton();
    }

    _onFieldChange() {
        const portInput = this.container.querySelector('#admin-https-port');
        if (!portInput) return;

        const currentPort = parseInt(portInput.value, 10);
        this._dirty = currentPort !== this._cleanState.httpsPort;
        this._updateSaveButton();
    }

    _updateSaveButton() {
        const saveBtn = this.container.querySelector('#btn-admin-save');
        if (saveBtn) {
            saveBtn.disabled = !this._dirty;
        }
    }

    // --- Rendering ---

    _buildDomainUrl() {
        if (!this._domain) return '';
        const prefix = 'https://' + this._domain;
        // Use the external (router-side) port: a second instance behind the same
        // NAT is reachable from the internet on a fallback port, not 443.
        const port = this._externalHttpsPort || this._httpsPort;
        if (port !== 443) {
            return prefix + ':' + port;
        }
        return prefix;
    }

    // "One shared port for streams" (server.json ice_udp_mux), read-only for
    // a view that may not write it. It is applied by a restart of the server,
    // so ticking it only asks, just under the box: Apply writes it, Cancel puts
    // the box back. TCP 443 has no box: the server asks for it when a browser
    // needs it.
    _renderRouterPortBoxes() {
        const disabled = this._isLocalhost() ? '' : 'disabled';
        const asking = this._sharedPortsAsk !== null;
        const sharedShown = asking ? this._sharedPortsAsk : this._sharedPorts;
        return `
                    <div class="settings-field" id="router-port-boxes">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="chk-shared-ports" ${disabled}
                                   ${sharedShown ? 'checked' : ''} />
                            <span class="settings-checkbox-text">${t('admin.sharedPortsBox')}</span>
                        </label>
                        ${
                            asking
                                ? `
                        <div class="settings-confirm" id="shared-ports-confirm">
                            <p class="settings-hint">${t('admin.sharedPortsConfirm')}</p>
                            <div class="settings-confirm-actions">
                                <button type="button" class="btn btn-small" id="btn-shared-ports-apply">${t('admin.sharedPortsApply')}</button>
                                <button type="button" class="btn btn-secondary btn-small" id="btn-shared-ports-cancel">${t('admin.sharedPortsCancel')}</button>
                            </div>
                        </div>`
                                : ''
                        }
                        ${
                            this._sharedPortsRestartPending
                                ? `<p class="settings-hint" id="shared-ports-waiting">${t('admin.sharedPortsRestartWaiting')}</p>`
                                : ''
                        }
                        ${this._renderSharedPortsReach()}
                    </div>`;
    }

    // How far the shared ports reach from outside, under the box, while they
    // are in use and the box is not being changed: one line, and a button that
    // asks the server again, once a minute at most. On the LAN only there is
    // nothing to ask.
    _renderSharedPortsReach() {
        if (!this._sharedPortsReach || this._sharedPortsAsk !== null) return '';
        const texts = {
            unknown: 'admin.sharedPortsReachUnknown',
            reliable: 'admin.sharedPortsReachReliable',
            risky: 'admin.sharedPortsReachRisky',
            unreachable: 'admin.sharedPortsReachUnreachable',
            lan_only: 'admin.sharedPortsReachLanOnly',
        };
        const checking = this._sharedPortsChecking;
        const line = checking
            ? t('admin.sharedPortsReachChecking')
            : t(texts[this._sharedPortsReach] || texts.unknown);
        const lanOnly = this._sharedPortsReach === 'lan_only';
        const waiting = checking || this._sharedPortsNextS > 0 || !this._isLocalhost();
        return `
                        <div class="settings-field" id="shared-ports-reach">
                            <p class="settings-hint">${line}</p>
                            ${
                                lanOnly
                                    ? ''
                                    : `<button type="button" class="btn btn-secondary btn-small" id="btn-shared-ports-check" ${waiting ? 'disabled' : ''}>${t(checking ? 'admin.sharedPortsReachChecking' : 'admin.sharedPortsCheckAgain')}</button>`
                            }
                        </div>`;
    }

    // What the server says of the shared ports' reach (GET /api/admin/settings
    // or the answer to "Check again"). While a question is under way, or none
    // was asked yet (it is, a little after the server starts), the page reads
    // again a few times; after one, the button wakes when a minute has passed.
    _takeSharedPortsReach(reply) {
        this._sharedPortsReach =
            typeof reply?.shared_ports_reach === 'string' ? reply.shared_ports_reach : '';
        this._sharedPortsChecking = reply?.shared_ports_reach_checking === true;
        this._sharedPortsNextS = Number.isInteger(reply?.shared_ports_reach_next_s)
            ? Math.max(0, reply.shared_ports_reach_next_s)
            : 0;
        this._followSharedPortsReach();
    }

    _followSharedPortsReach() {
        this._stopSharedPortsReachTimer();
        if (!this._sharedPortsReach) return;
        const pending = this._sharedPortsChecking || this._sharedPortsReach === 'unknown';
        if (pending && this._sharedPortsReachReads < 10) {
            ++this._sharedPortsReachReads;
            this._sharedPortsReachTimer = setTimeout(() => this._readSharedPortsReach(), 3000);
        } else if (!pending && this._sharedPortsNextS > 0) {
            this._sharedPortsReachTimer = setTimeout(
                () => {
                    this._sharedPortsNextS = 0;
                    this._refreshRouterPortBoxes();
                },
                this._sharedPortsNextS * 1000 + 500,
            );
        }
        if (!pending) this._sharedPortsReachReads = 0;
    }

    async _readSharedPortsReach() {
        this._sharedPortsReachTimer = null;
        try {
            this._takeSharedPortsReach(await BackendClient.getAdminSettings());
            this._refreshRouterPortBoxes();
        } catch (err) {
            console.error('[Admin] Failed to read how far the shared ports reach:', err);
        }
    }

    _stopSharedPortsReachTimer() {
        if (this._sharedPortsReachTimer) {
            clearTimeout(this._sharedPortsReachTimer);
            this._sharedPortsReachTimer = null;
        }
    }

    // Draws the router port boxes again, and only them: whatever else the
    // page holds unsaved (a name or a port being typed) stays as it is.
    _refreshRouterPortBoxes() {
        const zone = this.container.querySelector('#router-port-boxes');
        if (!zone) {
            this.render();
            this.bindEvents();
            return;
        }
        zone.outerHTML = this._renderRouterPortBoxes();
        this._bindRouterPortBoxes();
        // A new verdict on the shared ports can change what is said under the link.
        const note = this.container.querySelector('#rendezvous-note');
        if (note) note.outerHTML = this._renderRendezvousNote();
        this._applyViewMode();
    }

    // The line under the link (LINKALERT): whether the line to the rendezvous
    // is up, and, when what the page knows says the link may not work from
    // outside or from this home network, one more line saying so. The "from
    // anywhere" sentence is not said then (LinkReach.js). The line needs the
    // shared ports' verdict, which only the admin on this machine gets.
    _renderRendezvousNote() {
        const state = linkReach(this._sharedPortsReach, this._routerAddressKind);
        const warns = linkReachWarns(state);
        const status = this._rendezvousError
            ? `<span class="text-danger">${t('admin.rendezvousHalted', {
                  reason: this.esc(this._rendezvousError),
              })}</span>`
            : !this._rendezvousOnline
              ? t('admin.rendezvousOffline')
              : t(warns ? 'admin.rendezvousLeads' : 'admin.rendezvousReady');
        return `
                                <div id="rendezvous-note">
                                    <p class="admin-url-note">${status}</p>
                                    ${
                                        warns
                                            ? `<p class="admin-url-note" id="link-reach" data-state="${state}">${t(LINK_REACH_TEXT[state])}</p>`
                                            : ''
                                    }
                                </div>`;
    }

    _bindRouterPortBoxes() {
        const checkAgain = this.container.querySelector('#btn-shared-ports-check');
        if (checkAgain) {
            checkAgain.addEventListener('click', async () => {
                checkAgain.disabled = true;
                try {
                    this._takeSharedPortsReach(await BackendClient.checkSharedPorts());
                } catch (err) {
                    // Too soon, or the shared ports went: what the server says
                    // then is read again
                    console.error('[Admin] Failed to check the shared ports:', err);
                    await this._readSharedPortsReach();
                    return;
                }
                this._refreshRouterPortBoxes();
            });
        }
        const sharedChk = this.container.querySelector('#chk-shared-ports');
        if (sharedChk) {
            // Ticking only asks: nothing is written before Apply.
            sharedChk.addEventListener('change', () => {
                const on = sharedChk.checked;
                this._sharedPortsAsk = on === this._sharedPorts ? null : on;
                this._refreshRouterPortBoxes();
            });
        }
        const sharedCancel = this.container.querySelector('#btn-shared-ports-cancel');
        if (sharedCancel) {
            sharedCancel.addEventListener('click', () => {
                this._sharedPortsAsk = null;
                this._refreshRouterPortBoxes();
            });
        }
        const sharedApply = this.container.querySelector('#btn-shared-ports-apply');
        if (sharedApply) {
            sharedApply.addEventListener('click', async () => {
                const on = this._sharedPortsAsk;
                if (on === null) return;
                sharedApply.disabled = true;
                try {
                    const reply = await BackendClient.saveAdminSettings({ ice_udp_mux: on });
                    this._sharedPorts = on;
                    this._sharedPortsAsk = null;
                    this._sharedPortsRestartPending = reply?.restart === 'after_streams';
                    if (reply?.restart === 'now') {
                        Toast.info(t('admin.sharedPortsRestarting'));
                        this._reconnectAfterRestart();
                        return;
                    }
                    this._refreshRouterPortBoxes();
                } catch (err) {
                    console.error('[Admin] Failed to save the shared ports box:', err);
                    Toast.error(t('admin.saveFailed', { message: err.message }));
                    sharedApply.disabled = false; // the question stays open
                }
            });
        }
    }

    // After a restart the server asked for itself: the page waits for it to
    // answer again, then loads what the new process says.
    async _reconnectAfterRestart() {
        // The old process answers a little longer (its exit is delayed): wait
        // for it to go first, then for the new one.
        await new Promise((resolve) => setTimeout(resolve, 1500));
        for (let tries = 0; tries < 60; ++tries) {
            try {
                await BackendClient.getAuthStatus();
                await this._loadState();
                this.render();
                this.bindEvents();
                return;
            } catch {
                await new Promise((resolve) => setTimeout(resolve, 1000));
            }
        }
    }

    _isLocalhost() {
        // The host's word (/api/auth/status), never this page's address: true
        // for the host machine's own browser, whichever address it came by, and
        // for a LAN machine that unlocked admin access with the remote admin
        // password; false for everyone in booth mode (--noadmin). Named for
        // what it gates (admin), not for where we are.
        return !!this._hasAdminAccess;
    }

    /**
     * The warning above everything else when remembered devices stay signed in
     * longer than the default (remember_me_days in server.json, issue #60):
     * a device lost or stolen keeps its access that long. Only the button
     * closes it, and only for the value it was shown with: change the value,
     * and it is back. Built from whole numbers and translations alone.
     */
    _rememberMeRiskHtml() {
        const days = this._rememberMeDays;
        const fallback = this._rememberMeDaysDefault;
        if (!this._isLocalhost() || !Number.isInteger(days) || !Number.isInteger(fallback))
            return '';
        if (days <= fallback || this._rememberMeDaysAck === days) return '';
        const lang = getLanguage();
        const shown = days.toLocaleString(lang);
        const years = days % 365 === 0 ? days / 365 : 0;
        const titleKey =
            years === 1
                ? 'admin.rememberMeRiskTitleYear'
                : years > 1
                  ? 'admin.rememberMeRiskTitleYears'
                  : 'admin.rememberMeRiskTitle';
        return `
                <div class="remember-me-risk" id="admin-remember-me-risk" role="alert">
                    <span class="remember-me-risk-label">${t('admin.rememberMeRiskLabel')}</span>
                    <h3 class="remember-me-risk-title">${t(titleKey, { days: shown, years })}</h3>
                    <p>${t('admin.rememberMeRiskBody', { days: shown })}</p>
                    <p>${t('admin.rememberMeRiskSource', { default: fallback.toLocaleString(lang) })}</p>
                    <div class="remember-me-risk-actions">
                        <button class="btn remember-me-risk-ack" id="btn-remember-me-ack">
                            ${t('admin.rememberMeRiskAck')}
                        </button>
                        <span class="remember-me-risk-note">${t('admin.rememberMeRiskNote')}</span>
                    </div>
                </div>`;
    }

    /** "I acknowledge the risk": for the value in force, and only that one. */
    _bindRememberMeRisk() {
        const ackBtn = this.container.querySelector('#btn-remember-me-ack');
        if (!ackBtn) return;
        ackBtn.addEventListener('click', async () => {
            ackBtn.disabled = true;
            const days = this._rememberMeDays;
            try {
                await BackendClient.saveAdminSettings({ remember_me_days_acknowledged: days });
                this._rememberMeDaysAck = days;
                this.container.querySelector('#admin-remember-me-risk')?.remove();
            } catch (err) {
                console.warn('[Admin] Failed to acknowledge remember_me_days:', err);
                Toast.error(t('admin.rememberMeRiskAckFailed'));
                ackBtn.disabled = false;
            }
        });
    }

    _buildLocalUrl(ip = this._getLocalIpForDisplay()) {
        if (!ip) return '';
        const port = this._httpsPort !== 443 ? ':' + this._httpsPort : '';
        return 'https://' + ip + port;
    }

    _getLocalIpForDisplay() {
        return this._localIp || '';
    }

    render() {
        // Admins only: remote sessions must not see the server administration
        // sections. A LAN machine holding the admin password gets the unlock
        // prompt; everyone else gets a notice.
        if (!this._isLocalhost()) {
            this.container.innerHTML = `
                <div class="admin-view" id="view-admin">
                    <div class="admin-header">
                        <h2>${t('admin.title')}${titleVersionHtml()}</h2>
                        <button class="view-close-btn" id="btn-admin-close"
                                title="${this.esc(t('common.close'))}">&times;</button>
                    </div>
                    ${
                        this._adminUnlockAvailable
                            ? `
                    <div class="settings-section">
                        <h3 class="settings-section-title">${t('admin.unlockTitle')}</h3>
                        <div class="settings-field u-pt-0">
                            <p class="setting-desc">${t('admin.unlockDesc')}</p>
                            <input type="password" class="settings-input" id="admin-unlock-input"
                                   autocomplete="current-password"
                                   placeholder="${this.esc(t('admin.unlockPlaceholder'))}" />
                            <button class="btn btn-neutral u-mt-2" id="btn-admin-unlock">
                                ${t('admin.unlockAction')}
                            </button>
                            <p class="settings-hint u-mt-2">${t('admin.unlockDefaultHint')}</p>
                        </div>
                    </div>
                    `
                            : `<p class="setting-desc">${t('admin.hostOnly')}</p>`
                    }
                </div>
            `;
            return;
        }

        this._sessionPage = 0;
        const transportLabels = {
            'webrtc-media-udp': 'WebRTC MediaTrack (UDP)',
            'webrtc-dc-udp': 'WebRTC DataChannel (UDP)',
            'webrtc-media-tcp': 'WebRTC MediaTrack (TCP)',
            'webrtc-dc-tcp': 'WebRTC DataChannel (TCP)',
            wss: 'WSS (WebSocket Secure)',
        };
        // wss carries video over the very TLS connection that served the page,
        // so it only runs for a browser opened on the host's LAN IP directly —
        // through the rendezvous the backend takes it out of the chain even when
        // it is selected here. The server omits it from available_transports
        // outside debug builds; when it does appear, the label says what it
        // needs rather than letting the choice look unconditional.
        // A mode already in server.json that the server no longer offers (wss
        // outside a debug build, or a hand-written value) is listed anyway:
        // dropping it would leave the select showing "auto" while the saved
        // setting says otherwise, and the next save would silently change it.
        // transport_mode "all" is the auto chain with wss offered too: while wss
        // is on the list, the Auto entry saves "all" so the list survives a save.
        const offered = this._availableTransports.slice();
        const autoValue = offered.includes('wss') ? 'all' : 'auto';
        if (this._transportMode === 'all' || this._transportMode === 'auto') {
            this._transportMode = autoValue;
        } else if (!offered.includes(this._transportMode)) {
            offered.push(this._transportMode);
        }
        const transportOptions = [
            { value: autoValue, label: t('admin.transportAuto') },
            ...offered.map((mode) => ({
                value: mode,
                label:
                    mode === 'wss'
                        ? `${transportLabels[mode] || mode} — ${t('admin.transportLanIpOnly')}`
                        : transportLabels[mode] || mode,
            })),
        ];

        const domainUrl = this._buildDomainUrl();
        // Only a legacy instance (or a custom domain) has a public URL to show;
        // a fresh install's Internet link opens no web port and names nothing.
        // A fresh install is reached through the rendezvous server, and that
        // address is published nowhere — this row is where its owner learns it.
        const showRendezvous = !!this._rendezvousUrl;
        // The sub-domain is shown only while there is nothing better.
        //
        // It used to appear alongside the rendezvous link on a legacy instance,
        // on the reasoning that the sunset notice below promised a replacement
        // and this was it. Wrong call: two live addresses for one machine is an
        // invitation to hand out the one that stops renewing in January 2027 — and it is
        // the one that puts a home IP address in public DNS and the machine's
        // existence in Certificate Transparency. Once the replacement is here,
        // it IS the address; the notice below explains what happened to the old
        // one, which keeps working meanwhile for anyone who bookmarked it.
        const showDomain = !!this._domain && !showRendezvous;

        this.container.innerHTML = `
            <div class="admin-view" id="view-admin">
                <div class="admin-header">
                    <h2>${t('admin.title')}${titleVersionHtml()}</h2>
                    <button class="view-close-btn" id="btn-admin-close"
                            title="${this.esc(t('admin.closeDiscard'))}">&times;</button>
                </div>

                ${this._rememberMeRiskHtml()}

                <!-- PIN (localhost only) -->
                ${
                    this._isLocalhost()
                        ? `
                    <div class="settings-section">
                        <h3 class="settings-section-title">${t('admin.accessPin')}</h3>
                        <div class="settings-field u-pt-0">
                            <p class="setting-desc">
                                ${t('admin.accessPinDesc')}
                            </p>
                            <div class="pin-display-area">
                                <span class="pin-display ${this._pinConsumed ? 'pin-consumed' : ''}"
                                      id="admin-pin-display">
                                    ${this.esc(this._formatPin(this._pinConsumed ? '------' : this._pin))}
                                </span>
                                <button class="btn btn-secondary" id="btn-regenerate-pin">
                                    ${t('common.generate')}
                                </button>
                                <button class="btn btn-secondary" id="btn-copy-pin"
                                        title="${this.esc(t('admin.copyPinTitle'))}">
                                    ${t('common.copy')}
                                </button>
                                <button class="btn btn-secondary" id="btn-clear-pin">
                                    ${t('common.clear')}
                                </button>
                            </div>
                            ${
                                this._pinConsumed
                                    ? `
                                <p class="settings-hint pin-consumed-hint">
                                    ${t('admin.pinConsumedHint')}
                                </p>
                            `
                                    : ''
                            }
                            ${this._renderPairRequestInternet()}
                            ${this._renderShortTvApproval()}
                        </div>
                    </div>
                `
                        : ''
                }

                <!-- Stream join PIN (multi_session_enabled), as the server shows it -->
                ${this._renderJoinPin()}

                <!-- Internet -->
                <div class="settings-section" id="admin-section-internet">
                    <h3 class="settings-section-title">${t('admin.internet')}${
                        this._internetEnabled &&
                        !this._lastError &&
                        (!this._active || this._awaitingRdv)
                            ? `<span class="cyber-loader" title="${this.esc(t('admin.internetComingUp'))}"
                                     aria-label="${this.esc(t('admin.internetComingUp'))}"></span>`
                            : ''
                    }</h3>

                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="chk-internet-enable"
                                   ${this._internetEnabled ? 'checked' : ''} />
                            <span class="settings-checkbox-text consent-highlight">${t('admin.enableInternet')}</span>
                        </label>
                    </div>

                    ${this._renderRouterPortBoxes()}

                    ${
                        this._activating
                            ? `<div id="internet-activation" class="internet-activation">${this._renderActivationSteps()}</div>`
                            : ''
                    }

                    ${
                        showDomain
                            ? `
                                <div class="admin-url-row">
                                    ${
                                        this._internetEnabled && this._active && domainUrl
                                            ? `<a href="${this.esc(domainUrl)}" target="_blank" rel="noopener" class="tunnel-url-link">${this.esc(domainUrl)}</a>`
                                            : `<span class="tunnel-url-disabled">${domainUrl ? this.esc(domainUrl) : ''}</span>`
                                    }
                                </div>
                    `
                            : ''
                    }

                    ${
                        showRendezvous
                            ? `
                                <div class="admin-url-row">
                                    <a href="${this.esc(this._rendezvousUrl)}" target="_blank" rel="noopener"
                                       class="tunnel-url-link" id="admin-rdv-url">${this.esc(this._rendezvousUrl)}</a>
                                    <button class="btn btn-secondary" id="btn-copy-rdv"
                                            type="button">${t('common.copy')}</button>
                                </div>
                                ${this._renderRendezvousNote()}
                                ${this._renderHostCode()}
                    `
                            : ''
                    }

                    <!-- Info frame (always visible): the exact consent wording. -->
                    <div class="internet-info-box">
                        <p><strong class="internet-important-label">${t('admin.importantLabel')}</strong><br>
                        ${this._internetConsentText()}</p>
                        <p>${
                            !this._upnpEnabled
                                ? t('admin.upnpDisabledNote')
                                : this._upnpAvailable
                                  ? t('admin.upnpAvailableNote')
                                  : t('admin.upnpUnavailableNote')
                        }</p>
                        ${this._publicIp ? `<p>${t('admin.publicIp')} <code>${this.esc(this._publicIp)}</code></p>` : ''}
                        <p>${t('admin.upnpLabel')} ${
                            !this._upnpEnabled
                                ? `<span class="text-muted">${t('admin.upnpDisabled')}</span>`
                                : this._upnpAvailable
                                  ? `<span class="text-success">${t('admin.available')}</span>`
                                  : `<span class="text-muted">${t('admin.notAvailable')}</span>`
                        }
                        </p>
                        ${
                            // A notice, not an error: the box stays ticked
                            // and the address keeps working (see the backend's
                            // checkDoubleNat). No address in it: the public IP
                            // is just above, and the remote view hides both.
                            this._upnpEnabled && this._upnpAvailable && this._behindAnotherNat
                                ? `<p id="internet-behind-nat">${t('admin.behindAnotherNat')}</p>`
                                : ''
                        }
                        ${
                            // No router answered UPnP: what that changes, and
                            // the one port to forward by hand if streams from
                            // outside fail.
                            this._upnpEnabled && this._upnpNoRouter
                                ? `<p id="internet-upnp-no-router">${t('admin.upnpNoRouter', { port: this._mediaPortFirst })}</p>`
                                : ''
                        }
                    </div>

                    <!-- Error display -->
                    ${
                        this._lastError
                            ? `
                        <div class="internet-info-box internet-info-error">
                            <p>${this.esc(this._lastError)}</p>
                        </div>
                    `
                            : ''
                    }

                    <!-- A 443 forward this install made, which the router will
                         not let it remove (TCP443_STUCK_NOTICE). -->
                    ${
                        this._router443StaleRefused
                            ? `
                        <div class="internet-info-box internet-info-error" id="tcp443-stuck">
                            <p>${AdminView.TCP443_STUCK_NOTICE}</p>
                        </div>
                    `
                            : ''
                    }

                    <!-- The same of any other forward this install made under
                         such an address (STALE_FORWARD_NOTICE). -->
                    ${
                        this._routerStaleRefused
                            ? `
                        <div class="internet-info-box internet-info-error">
                            <p>${AdminView.STALE_FORWARD_NOTICE}</p>
                        </div>
                    `
                            : ''
                    }

                    <!-- The list of router ports in server.json is refused
                         (PORT_LIST_REFUSED_NOTICE): a yes from the server, the
                         words this page's own. -->
                    ${
                        this._portListRefused
                            ? `
                        <div class="internet-info-box internet-info-error" id="port-list-refused">
                            <p>${AdminView.PORT_LIST_REFUSED_NOTICE}</p>
                        </div>
                    `
                            : ''
                    }

                    <!-- Consent renewal: the stored agreement described the
                         retired DNS mechanism, so nothing opens until the user
                         re-ticks the box under the current wording. -->
                    ${
                        this._phase === 'consent_required'
                            ? `
                        <div class="internet-info-box">
                            <p>${t('admin.consentRequired')}</p>
                        </div>
                    `
                            : ''
                    }

                    <!-- Enabled but the link never came up, with no specific
                         error (e.g. remote view where the reason is hidden) -->
                    ${
                        this._internetEnabled &&
                        !this._active &&
                        !this._lastError &&
                        !this._awaitingRdv &&
                        this._phase !== 'consent_required'
                            ? `
                        <div class="internet-info-box internet-info-error">
                            <p>${t('admin.internetNotActive')}</p>
                        </div>
                    `
                            : ''
                    }

                    <!-- Port Mapping: only shown when no hole is opened for us.
                         What to forward is the stream block, UDP, each port to
                         itself: the web port stays closed, the rendezvous
                         introduces the browser. A user-owned domain is the one
                         case that does need its HTTPS port forwarded. -->
                    ${
                        !this._upnpAvailable
                            ? `
                        <div class="settings-field u-pt-3">
                            <label class="settings-label">${t('admin.portMapping')}</label>
                            <p class="settings-hint">
                                ${t('admin.portMappingHint')}
                                <br />${t('admin.portMappingSource')} (<strong>UDP ${this._mediaPortFirst}-${this._mediaPortLast}</strong>) &rarr;
                                ${t('admin.portMappingDest')} (<strong>${this._getLocalIpForDisplay() ? this.esc(this._getLocalIpForDisplay()) + ':' : ''}${this._mediaPortFirst}-${this._mediaPortLast}</strong>)
                                ${this._getLocalIpForDisplay() ? '' : `<br />${t('admin.portMappingEnterIp')}`}
                                ${
                                    this._customDomain
                                        ? `<br />${t('admin.portMappingDomain')}
                                (<strong>TCP ${this._httpsPort}</strong>) &rarr;
                                (<strong>${this._getLocalIpForDisplay() ? this.esc(this._getLocalIpForDisplay()) + ':' : ''}${this._httpsPort}</strong>)`
                                        : `<br />${t('admin.portMappingNoWebPort')}`
                                }
                            </p>
                        </div>
                    `
                            : ''
                    }
                </div>

                <!-- Local Access -->
                ${
                    this._localIps.length || this._tvLinks.length
                        ? `
                <div class="settings-section">
                    <h3 class="settings-section-title">${t('admin.localAccess')}</h3>
                    <div class="settings-field u-pt-0">
                        ${this._localIps
                            .map(
                                (ip) => `
                        <div class="admin-url-row">
                            <a href="${this.esc(this._buildLocalUrl(ip))}" target="_blank" rel="noopener"
                               class="tunnel-url-link">${this.esc(this._buildLocalUrl(ip))}</a>
                            <button class="btn btn-secondary btn-copy-local" type="button"
                                    data-url="${this.esc(this._buildLocalUrl(ip))}">${t('common.copy')}</button>
                        </div>`,
                            )
                            .join('')}
                        ${this._tvLinks
                            .map(
                                (l) => `
                        <div class="admin-url-row">
                            <a href="${this.esc(l.url)}" target="_blank" rel="noopener"
                               class="tunnel-url-link">${this.esc(l.url)}</a>
                            <button class="btn btn-secondary btn-copy-local" type="button"
                                    data-url="${this.esc(l.url)}">${t('common.copy')}</button>
                        </div>
                        <p class="admin-url-note">${this.esc(
                            t('admin.localAccessTv', { address: l.client }),
                        )}</p>`,
                            )
                            .join('')}
                        <p class="settings-hint">
                            ${t('admin.localAccessHint')}
                            ${this._localIps.length > 1 ? `<br />${t('admin.localAccessMulti')}` : ''}
                        </p>
                    </div>
                </div>
                `
                        : ''
                }

                ${this._renderRemoteAdmin()}

                <!-- Certificate Authentication (localhost only) -->
                ${
                    this._isLocalhost()
                        ? `
                    <div class="settings-section">
                        <h3 class="settings-section-title">${t('admin.certAuth')}</h3>
                        <div class="settings-field u-pt-0">
                            <label class="settings-checkbox-label">
                                <input type="checkbox" id="chk-cert-auth"
                                       ${this._certAuthEnabled ? 'checked' : ''} />
                                <span class="settings-checkbox-text">${t('admin.enableCertAuth')}</span>
                            </label>
                            <p class="setting-desc">
                                ${t('admin.certAuthDesc')}
                            </p>
                            <div id="cert-download-area" style="${this._certAuthEnabled ? '' : 'display:none;'}">
                                <button class="btn btn-secondary u-mt-2" id="btn-download-cert">
                                    ${t('admin.downloadCert')}
                                </button>
                                <p class="settings-hint">
                                    ${t('admin.downloadCertHint')}
                                </p>
                                <div class="u-mt-2">
                                    <button class="btn btn-danger btn-small" id="btn-regenerate-cert">
                                        ${t('admin.regenerateCert')}
                                    </button>
                                    <span class="settings-hint u-ml-2">
                                        ${t('admin.regenerateCertHint')}
                                    </span>
                                </div>
                            </div>
                        </div>
                    </div>
                `
                        : ''
                }

                <!-- Active Sessions (localhost only) -->
                ${
                    this._isLocalhost()
                        ? `
                    <div class="settings-section" id="admin-section-sessions">
                        <h3 class="settings-section-title">${t('admin.activeSessions')}</h3>
                        <div class="settings-field u-pt-0">
                            <p class="setting-desc">
                                ${t('admin.activeSessionsDesc')}
                            </p>
                            <p class="settings-hint" id="admin-session-count">
                                ${
                                    this._activeSessions > 0
                                        ? t('admin.sessionCount', { count: this._activeSessions })
                                        : t('admin.noActiveSessions')
                                }
                            </p>
                            <div id="admin-sessions-table">
                                ${this._buildSessionsAreaHtml()}
                            </div>
                            <p class="admin-connection-history">
                                <a href="#" id="link-connection-history">${t('admin.connectionHistory')}</a>
                                <span class="settings-hint">${t('admin.connectionHistoryScope')}</span>
                            </p>
                            <p class="settings-hint">${t('admin.connectionHistoryHint')}</p>
                        </div>
                    </div>
                `
                        : ''
                }

                <!-- Server Configuration -->
                <div class="settings-section">
                    <h3 class="settings-section-title">${t('admin.serverConfig')}</h3>

                    ${
                        this._isLocalhost() && this._autostartSupported
                            ? `
                    <div class="settings-field" id="admin-autostart">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="chk-autostart"
                                   ${this._autostartEnabled ? 'checked' : ''} />
                            <span class="settings-checkbox-text">${t('admin.autostart')}</span>
                        </label>
                        <p class="setting-desc">${t('admin.autostartDesc')}</p>
                    </div>
                    `
                            : ''
                    }

                    <div class="settings-field" id="admin-packet-marking">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="chk-packet-marking"
                                   ${this._packetMarking ? 'checked' : ''} />
                            <span class="settings-checkbox-text">${t('admin.packetMarking')}</span>
                        </label>
                        <p class="setting-desc">${t('admin.packetMarkingDesc')}</p>
                    </div>

                    ${
                        this._viewerMicAllowed !== null
                            ? `
                    <div class="settings-field" id="admin-viewer-mic">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="chk-viewer-mic"
                                   ${this._viewerMicAllowed ? 'checked' : ''} />
                            <span class="settings-checkbox-text">${t('admin.viewerMic')}</span>
                        </label>
                        <p class="setting-desc">${t('admin.viewerMicDesc')}</p>
                    </div>
                    `
                            : ''
                    }

                    ${
                        this._hostLayoutOffered
                            ? `
                    <div class="settings-field" id="admin-host-layout">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="chk-host-layout"
                                   ${this._hostLayout ? 'checked' : ''} />
                            <span class="settings-checkbox-text">${t('admin.hostLayout', {
                                layout: escapeHtml(this._hostLayoutDetected),
                            })}</span>
                        </label>
                        <p class="setting-desc">${t('admin.hostLayoutDesc')}</p>
                    </div>
                    `
                            : ''
                    }

                    <div class="settings-field">
                        <label class="settings-label" for="admin-instance-name">
                            ${t('admin.instanceName')}
                        </label>
                        <span class="setting-desc">
                            ${t('admin.instanceNameDesc')}
                        </span>
                        <div class="u-row">
                            <input type="text" id="admin-instance-name" class="settings-input u-grow"
                                   autocomplete="off" spellcheck="false"
                                   maxlength="${this._instanceNameMax}"
                                   placeholder="${this.esc(this._defaultInstanceName)}"
                                   value="${this.esc(this._instanceName)}" />
                            <button class="btn btn-save u-shrink-0" id="btn-instance-name-save" disabled>
                                ${t('common.save')}
                            </button>
                        </div>
                        <p class="settings-hint">
                            ${t('admin.instanceNameHint', { name: this._defaultInstanceName })}
                        </p>
                    </div>

                    <div class="settings-field">
                        <label class="settings-label" for="select-transport-mode">
                            ${t('admin.transportMode')}
                        </label>
                        <select id="select-transport-mode" class="settings-select">
                            ${transportOptions
                                .map(
                                    (o) =>
                                        `<option value="${o.value}" ${o.value === this._transportMode ? 'selected' : ''}>${this.esc(o.label)}</option>`,
                                )
                                .join('')}
                        </select>
                        <p class="settings-hint">
                            ${t('admin.transportModeHint')}
                        </p>
                    </div>

                    <div class="settings-field">
                        <label class="settings-label" for="admin-https-port">
                            ${t('admin.httpsPort')}
                        </label>
                        <span class="setting-desc">
                            ${t('admin.httpsPortDesc')}
                        </span>
                        <div class="u-row">
                            <input type="number" id="admin-https-port" class="settings-input u-grow"
                                   placeholder="443"
                                   value="${this.esc(String(this._httpsPort))}"
                                   min="1" max="65535" />
                            <button class="btn btn-save u-shrink-0" id="btn-admin-save" disabled>
                                ${t('admin.saveReload')}
                            </button>
                        </div>
                    </div>
                </div>
                ${this._renderNativeHost()}
                ${this._renderAdvanced()}
                ${this._renderFeedback()}
            </div>
        `;

        this._mountViewModeSwitch();
        this._applyViewMode();
        this._markClean();
    }

    /** What Simple hides on this page, whatever each row is set to. */
    _advancedRows() {
        return [
            { sel: '#chk-cert-auth', up: '.settings-section' },
            {
                find: (root) => internetInfoLine(root, (p) => !!p.querySelector(':scope > code')),
            },
            {
                find: (root) =>
                    internetInfoLine(
                        root,
                        (p) => !!p.querySelector(':scope > .text-success, :scope > .text-muted'),
                    ),
            },
            { sel: '#chk-pair-request-internet', up: '.u-mt-3' },
            { sel: '#admin-short-tv' },
            { sel: '#router-port-boxes' },
            { sel: '#admin-section-internet > .settings-field.u-pt-3' },
            { sel: '#link-connection-history', up: 'p' },
            {
                find: (root) => {
                    const link = root.querySelector('#link-connection-history');
                    const p = link && link.closest('p');
                    return p ? p.nextElementSibling : null;
                },
            },
            { sel: '#chk-packet-marking', up: '.settings-field' },
            { sel: '#chk-viewer-mic', up: '.settings-field' },
            { sel: '#chk-host-layout', up: '.settings-field' },
            { sel: '#select-transport-mode', up: '.settings-field' },
            { sel: '#admin-https-port', up: '.settings-field' },
            { sel: '#chk-rdp-return', up: '.settings-field' },
            { sel: '#select-video-pipeline', up: '.settings-field' },
            { sel: '#admin-section-host-apps' },
        ];
    }

    /** The Simple | Advanced buttons in the header, showing the page's mode. */
    _mountViewModeSwitch() {
        const header = this.container.querySelector('.admin-header');
        const old = header && header.querySelector('.view-mode-switch');
        if (old) old.remove();
        mountViewModeSwitch(header, readViewMode('admin'), (mode) => {
            writeViewMode('admin', mode);
            this._applyViewMode();
        });
    }

    /** Simple or Advanced, as this browser last chose for this page. */
    _applyViewMode() {
        applyViewMode(
            this.container.querySelector('.admin-view'),
            readViewMode('admin'),
            this._advancedRows(),
        );
    }

    /**
     * Brings an element into view. When Simple hides it, the page turns to
     * Advanced first: a link to a setting always lands on it.
     */
    _revealInView(el) {
        if (!el) return;
        if (hiddenBySimple(el)) {
            writeViewMode('admin', ADVANCED);
            this._applyViewMode();
            this._mountViewModeSwitch();
        }
        el.scrollIntoView({ behavior: 'instant', block: 'start' });
    }

    // Text shown in each sortable cell. Sorting reads the same values, so the
    // order always matches what the column displays (a "Local Network" row sorts
    // under its label, not under the raw IP the backend sent).
    _sessionDisplay(s) {
        let location = s.location || '';
        let ip = s.ip || '';
        if (s.location === 'Local') {
            location = t('admin.localNetwork');
            ip = t('admin.localNetwork');
        } else if (s.city) {
            location = s.city + (s.country ? ', ' + s.country : '');
        }
        return {
            machine: s.machine_name || t('common.unknown'),
            authorized: s.created_at || 0,
            ip,
            location,
        };
    }

    _buildSessionsTableHtml(sessions) {
        const list = sessions || this._sessions;
        const rows = list
            .map((s) => {
                const cells = this._sessionDisplay(s);
                const location = this.esc(cells.location);
                const ip = this.esc(cells.ip);
                const streamingBadge = s.streaming
                    ? `<span class="session-streaming-badge" title="${this.esc(t('admin.streamingTitle'))}">${t('admin.streaming')}</span>`
                    : '';
                // A TV signed in over plain HTTP (issue #42): the tray's
                // "Streaming" entry leads here, and this is how it is found.
                const plainHttpBadge = s.lan_http
                    ? `<span class="session-plain-http-badge" title="${this.esc(t('admin.plainHttpTitle'))}">${t('admin.plainHttp')}</span>`
                    : '';
                // A TV let in for a short while by a paired device: by whom,
                // until when, and that it goes with that device's session.
                const shortTvLine =
                    s.lan_http && s.approver_bound
                        ? `<div class="session-short-tv">${this.esc(
                              t('admin.shortTvLine', {
                                  name: s.approved_by_name || t('common.unknown'),
                                  until: new Date((s.ends_at || 0) * 1000).toLocaleTimeString([], {
                                      hour: '2-digit',
                                      minute: '2-digit',
                                  }),
                              }),
                          )}</div>`
                        : '';
                return `
            <tr data-token="${this.esc(s.token)}" class="${s.streaming ? 'session-row-streaming' : ''}">
                <td><span class="session-name-edit" contenteditable="plaintext-only"
                          spellcheck="false"
                          data-token="${this.esc(s.token)}"
                          title="${this.esc(t('admin.editNameTitle'))}">${this.esc(cells.machine)}</span>${plainHttpBadge}${streamingBadge}${shortTvLine}</td>
                <td data-label="${this.esc(t('admin.colAuthorized'))}">${this._formatDate(s.created_at)}</td>
                <td data-label="${this.esc(t('admin.colIp'))}">${ip}</td>
                <td data-label="${this.esc(t('admin.colLocation'))}">${location}</td>
                <td class="session-action-cell">
                    <button class="btn btn-danger btn-small btn-session-revoke"
                            data-token="${this.esc(s.token)}"
                            data-machine="${this.esc(cells.machine)}"
                            title="${this.esc(t('admin.revokeTitle'))}">
                        ${t('admin.revoke')}
                    </button>
                </td>
            </tr>`;
            })
            .join('');

        const headers = [
            ['machine', t('admin.colMachine')],
            ['authorized', t('admin.colAuthorized')],
            ['ip', t('admin.colIp')],
            ['location', t('admin.colLocation')],
        ]
            .map(([key, label]) => {
                const active = this._sessionSortKey === key;
                const asc = this._sessionSortDir === 'asc';
                // aria-sort so screen readers announce the ordering the arrow shows.
                const aria = active ? (asc ? 'ascending' : 'descending') : 'none';
                const arrow = active ? (asc ? '▲' : '▼') : '';
                return `<th class="sessions-th-sortable${active ? ' sorted' : ''}"
                            data-sort="${key}" aria-sort="${aria}" tabindex="0"
                            title="${this.esc(t('admin.sortByColumn'))}">${label}<span class="sessions-sort-arrow">${arrow}</span></th>`;
            })
            .join('');

        return `
            <table class="sessions-table">
                <thead>
                    <tr>
                        ${headers}
                        <th>${t('admin.colAction')}</th>
                    </tr>
                </thead>
                <tbody>
                    ${rows}
                </tbody>
            </table>
        `;
    }

    // Sessions in display order: backend order (streaming first) until a column
    // header is clicked. Returns a copy — _sessions stays in backend order so a
    // poll refresh doesn't fight with the chosen sort.
    _getSortedSessions() {
        if (!this._sessionSortKey) return this._sessions;
        const key = this._sessionSortKey;
        const sign = this._sessionSortDir === 'asc' ? 1 : -1;
        return this._sessions.slice().sort((a, b) => {
            const va = this._sessionDisplay(a)[key];
            const vb = this._sessionDisplay(b)[key];
            return sign * this._compareSessionValues(key, va, vb);
        });
    }

    _compareSessionValues(key, va, vb) {
        if (key === 'authorized') return (va || 0) - (vb || 0);
        if (key === 'ip') {
            // Numeric octet order when both are IPv4, so .9 comes before .10.
            const na = this._ipToNumber(va);
            const nb = this._ipToNumber(vb);
            if (na !== null && nb !== null) return na - nb;
            // A label ("Local Network") against a real address: labels last.
            if (na !== null) return -1;
            if (nb !== null) return 1;
        }
        return String(va).localeCompare(String(vb), undefined, { sensitivity: 'base' });
    }

    _ipToNumber(value) {
        const parts = String(value).split('.');
        if (parts.length !== 4) return null;
        let n = 0;
        for (const part of parts) {
            if (!/^\d{1,3}$/.test(part)) return null;
            const octet = parseInt(part, 10);
            if (octet > 255) return null;
            n = n * 256 + octet;
        }
        return n;
    }

    // Click (or Enter/Space) on a header: first click sorts ascending, clicking
    // the active column again flips the direction. Sorting reshuffles every page,
    // so we jump back to the first one.
    _sortSessionsBy(key) {
        if (this._sessionSortKey === key) {
            this._sessionSortDir = this._sessionSortDir === 'asc' ? 'desc' : 'asc';
        } else {
            this._sessionSortKey = key;
            this._sessionSortDir = 'asc';
        }
        this._sessionPage = 0;
        this._renderSessionsTable();
    }

    _bindSessionSortHeaders(root) {
        root.querySelectorAll('.sessions-th-sortable').forEach((th) => {
            th.addEventListener('click', () => this._sortSessionsBy(th.dataset.sort));
            th.addEventListener('keydown', (e) => {
                if (e.key === 'Enter' || e.key === ' ') {
                    e.preventDefault();
                    this._sortSessionsBy(th.dataset.sort);
                }
            });
        });
    }

    _getPaginatedSessions() {
        const start = this._sessionPage * this._sessionsPerPage;
        return this._getSortedSessions().slice(start, start + this._sessionsPerPage);
    }

    _buildPaginationHtml() {
        const totalPages = Math.max(1, Math.ceil(this._sessions.length / this._sessionsPerPage));
        const currentPage = this._sessionPage + 1;
        return `
            <div class="sessions-pagination">
                <button class="btn btn-small btn-pagination" id="btn-page-prev"
                        ${this._sessionPage === 0 ? 'disabled' : ''}>
                    ${t('admin.prevPage')}
                </button>
                <span class="pagination-info">${t('admin.pageInfo', { current: currentPage, total: totalPages })}</span>
                <button class="btn btn-small btn-pagination" id="btn-page-next"
                        ${this._sessionPage >= totalPages - 1 ? 'disabled' : ''}>
                    ${t('admin.nextPage')}
                </button>
            </div>
        `;
    }

    _buildSessionsAreaHtml() {
        // Single point where the rows are turned into markup, so the signature
        // the poll compares against is always the one actually on screen.
        this._sessionsRendered = this._sessionsSignature();
        if (this._sessions.length === 0) {
            return `<p class="settings-hint">${t('admin.noActiveSessions')}</p>`;
        }
        const pageSessions = this._getPaginatedSessions();
        return this._buildSessionsTableHtml(pageSessions) + this._buildPaginationHtml();
    }

    _renderSessionsTable() {
        const container = this.container.querySelector('#admin-sessions-table');
        if (!container) return;

        // Clamp page if needed after data refresh
        const totalPages = Math.max(1, Math.ceil(this._sessions.length / this._sessionsPerPage));
        if (this._sessionPage >= totalPages) {
            this._sessionPage = totalPages - 1;
        }

        // innerHTML drops the focused header; remember it so keyboard sorting
        // survives the 5s poll refresh.
        const focusedSort = container.querySelector('.sessions-th-sortable:focus');
        const focusedSortKey = focusedSort ? focusedSort.dataset.sort : '';

        container.innerHTML = this._buildSessionsAreaHtml();

        if (focusedSortKey) {
            const th = container.querySelector(
                `.sessions-th-sortable[data-sort="${focusedSortKey}"]`,
            );
            if (th) th.focus();
        }

        // Re-bind revoke buttons
        container.querySelectorAll('.btn-session-revoke').forEach((btn) => {
            btn.addEventListener('click', () => this._revokeSession(btn));
        });

        // Re-bind editable session names
        this._bindSessionNameEdits(container);

        // Re-bind sortable column headers
        this._bindSessionSortHeaders(container);

        // Re-bind pagination buttons
        const prevBtn = container.querySelector('#btn-page-prev');
        const nextBtn = container.querySelector('#btn-page-next');
        if (prevBtn) {
            prevBtn.addEventListener('click', () => {
                if (this._sessionPage > 0) {
                    this._sessionPage--;
                    this._renderSessionsTable();
                }
            });
        }
        if (nextBtn) {
            nextBtn.addEventListener('click', () => {
                const maxPage = Math.ceil(this._sessions.length / this._sessionsPerPage) - 1;
                if (this._sessionPage < maxPage) {
                    this._sessionPage++;
                    this._renderSessionsTable();
                }
            });
        }
    }

    _formatDate(timestamp) {
        if (!timestamp) return '-';
        const d = new Date(timestamp * 1000);
        const pad = (n) => String(n).padStart(2, '0');
        return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())} ${pad(d.getHours())}:${pad(d.getMinutes())}`;
    }

    bindEvents() {
        // "Your controller has no driver" — the other half of the notice the
        // hosts page shows. Here too because this is the page someone opens
        // when something on the host is not working, and it is where they will
        // look for it. The server decides whether it may appear at all.
        const adminRoot = this.container.querySelector('#view-admin');
        const adminHeader = adminRoot && adminRoot.querySelector('.admin-header');
        GamepadDriverNotice.mount(adminRoot, adminHeader ? adminHeader.nextElementSibling : null);

        // Admin unlock prompt (LAN machine that is not the host). Bound before
        // everything else because in that state it is the only control on the
        // page — the rest of bindEvents just finds nothing.
        const unlockBtn = this.container.querySelector('#btn-admin-unlock');
        const unlockInput = this.container.querySelector('#admin-unlock-input');
        if (unlockBtn && unlockInput) {
            unlockBtn.addEventListener('click', () => this._unlockAdmin());
            unlockInput.addEventListener('keydown', (e) => {
                if (e.key === 'Enter') {
                    e.preventDefault();
                    this._unlockAdmin();
                }
            });
        }

        // Remote administration: the LAN door, and the password behind it
        const remoteChk = this.container.querySelector('#chk-remote-admin');
        if (remoteChk) {
            remoteChk.addEventListener('change', () => this._toggleRemoteAdmin(remoteChk.checked));
        }
        const internetAdminChk = this.container.querySelector('#chk-remote-admin-internet');
        if (internetAdminChk) {
            internetAdminChk.addEventListener('change', () =>
                this._toggleRemoteAdminInternet(internetAdminChk.checked),
            );
        }

        // QR code requests from outside the LAN, under the PIN: saved on the spot.
        const pairInternetChk = this.container.querySelector('#chk-pair-request-internet');
        if (pairInternetChk) {
            pairInternetChk.addEventListener('change', () =>
                this._togglePairRequestInternet(pairInternetChk.checked),
            );
        }
        // A TV let in for a short while by a paired device: saved on the spot.
        const shortTvChk = this.container.querySelector('#chk-short-tv');
        if (shortTvChk) {
            shortTvChk.addEventListener('change', () =>
                this._saveShortTv({ lan_http_short_approval: shortTvChk.checked }),
            );
        }
        const shortTvHours = this.container.querySelector('#sel-short-tv-hours');
        if (shortTvHours) {
            shortTvHours.addEventListener('change', () =>
                this._saveShortTv({ lan_http_short_hours: Number(shortTvHours.value) }),
            );
        }
        const setPassBtn = this.container.querySelector('#btn-set-admin-password');
        const passInput = this.container.querySelector('#admin-remote-password');
        if (setPassBtn && passInput) {
            setPassBtn.addEventListener('click', () => this._saveAdminPassword(passInput.value));
            passInput.addEventListener('keydown', (e) => {
                if (e.key === 'Enter') {
                    e.preventDefault();
                    this._saveAdminPassword(passInput.value);
                }
            });
        }
        const clearPassBtn = this.container.querySelector('#btn-clear-admin-password');
        if (clearPassBtn) {
            clearPassBtn.addEventListener('click', () => this._clearAdminPassword());
        }

        // Internet Access checkbox toggle
        // ── The router's ports: the shared port (by a restart) and 443 ──────
        this._bindRouterPortBoxes();

        const internetChk = this.container.querySelector('#chk-internet-enable');
        if (internetChk) {
            internetChk.addEventListener('change', async () => {
                if (internetChk.checked) {
                    await this._enableInternet();
                } else {
                    await this._disableInternet();
                }
            });
        }

        // Transport mode change
        const transportSelect = this.container.querySelector('#select-transport-mode');
        if (transportSelect) {
            transportSelect.addEventListener('change', () => {
                this._saveInternetPrefs();
            });
        }

        // Picture chain (Advanced): saved as soon as it changes
        const pipelineSelect = this.container.querySelector('#select-video-pipeline');
        if (pipelineSelect) {
            pipelineSelect.addEventListener('change', () => {
                this._saveVideoPipeline(pipelineSelect.value);
            });
        }

        // Apps on this PC: each change saved at once.
        this._bindHostApps();

        // Diagnostics (Advanced): the box saved at once, the archive on click.
        const debugChk = /** @type {HTMLInputElement|null} */ (
            this.container.querySelector('#chk-debug-mode')
        );
        if (debugChk) debugChk.addEventListener('change', () => void this._saveDiagMode(debugChk));
        const historyLink = this.container.querySelector('#link-connection-history');
        if (historyLink)
            historyLink.addEventListener('click', (e) => {
                e.preventDefault();
                void this._downloadConnectionHistory();
            });
        const logsBtn = this.container.querySelector('#btn-download-logs');
        if (logsBtn) logsBtn.addEventListener('click', () => void this._downloadLogs());
        const feedbackBtn = this.container.querySelector('#btn-send-feedback');
        if (feedbackBtn) feedbackBtn.addEventListener('click', () => this._openFeedback());

        // Port field dirty tracking
        const portInput = this.container.querySelector('#admin-https-port');
        if (portInput) {
            portInput.addEventListener('input', () => this._onFieldChange());
            portInput.addEventListener('change', () => this._onFieldChange());
            portInput.addEventListener('keydown', (e) => {
                if (e.key === 'Enter') {
                    e.preventDefault();
                    const saveBtn = this.container.querySelector('#btn-admin-save');
                    if (saveBtn && !saveBtn.disabled) saveBtn.click();
                }
            });
        }

        // Save Settings button
        const saveBtn = this.container.querySelector('#btn-admin-save');
        if (saveBtn) {
            saveBtn.addEventListener('click', async () => {
                const newPort = parseInt(portInput.value, 10);
                if (isNaN(newPort) || newPort < 1 || newPort > 65535) {
                    Toast.warning(t('admin.portRange'));
                    return;
                }

                saveBtn.disabled = true;
                saveBtn.classList.add('btn-loading');
                saveBtn.textContent = t('admin.saving');

                try {
                    const result = await BackendClient.saveAdminSettings({ https_port: newPort });
                    if (result.status === 'saved') {
                        Toast.success(t('admin.portChanged', { port: result.https_port }));

                        if (result.port_changed) {
                            const newUrl = new URL(window.location.href);
                            newUrl.port = String(result.https_port);
                            setTimeout(() => {
                                window.location.href = newUrl.toString();
                            }, 300);
                            return;
                        }

                        await this._loadState();
                        portInput.value = String(this._httpsPort);
                        this._markClean();
                    } else if (result.status === 'partial') {
                        Toast.success(t('admin.portSavedRestart'));
                    }
                } catch (err) {
                    console.error('[Admin] Failed to save settings:', err);
                    Toast.error(t('admin.saveFailed', { message: err.message }));
                } finally {
                    saveBtn.classList.remove('btn-loading');
                    saveBtn.textContent = t('admin.saveReload');
                    this._updateSaveButton();
                }
            });
        }

        // Copy the rendezvous address. This is the one thing on the page a user
        // has to get onto another device, so it earns a button rather than a
        // select-and-copy.
        const copyRdv = this.container.querySelector('#btn-copy-rdv');
        if (copyRdv) {
            copyRdv.addEventListener('click', async () => {
                try {
                    await navigator.clipboard.writeText(this._rendezvousUrl);
                    copyRdv.textContent = t('common.copied');
                    setTimeout(() => {
                        copyRdv.textContent = t('common.copy');
                    }, 2000);
                } catch (err) {
                    console.warn('[Admin] Clipboard write failed:', err);
                    // Leave the address selected so it can still be copied by hand.
                    const link = this.container.querySelector('#admin-rdv-url');
                    if (link) {
                        const range = document.createRange();
                        range.selectNodeContents(link);
                        const sel = window.getSelection();
                        sel.removeAllRanges();
                        sel.addRange(range);
                    }
                }
            });
        }

        // The code alone, for the Connect page and the TV app.
        const copyCode = this.container.querySelector('#btn-copy-host-code');
        const codeInput = /** @type {HTMLInputElement|null} */ (
            this.container.querySelector('#admin-host-code-input')
        );
        if (codeInput) codeInput.addEventListener('focus', () => codeInput.select());
        if (copyCode && codeInput) {
            copyCode.addEventListener('click', async () => {
                try {
                    await navigator.clipboard.writeText(codeInput.value);
                    copyCode.textContent = t('common.copied');
                    setTimeout(() => {
                        copyCode.textContent = t('common.copy');
                    }, 2000);
                } catch (err) {
                    console.warn('[Admin] Clipboard write failed:', err);
                    // Selected, it can still be copied by hand.
                    codeInput.focus();
                    codeInput.select();
                }
            });
        }

        // Same gesture for the LAN addresses: they are what a phone on the same
        // Wi-Fi needs, and there can be several of them, so each row gets its own
        // button rather than one that guesses which interface was meant.
        this.container.querySelectorAll('.btn-copy-local').forEach((btn) => {
            btn.addEventListener('click', async () => {
                const url = btn.dataset.url || '';
                if (!url) return;
                try {
                    await navigator.clipboard.writeText(url);
                    btn.textContent = t('common.copied');
                    setTimeout(() => {
                        btn.textContent = t('common.copy');
                    }, 2000);
                } catch (err) {
                    console.warn('[Admin] Clipboard write failed:', err);
                    // Leave the address selected so it can still be copied by hand.
                    const link = btn.parentElement?.querySelector('.tunnel-url-link');
                    if (link) {
                        const range = document.createRange();
                        range.selectNodeContents(link);
                        const sel = window.getSelection();
                        sel.removeAllRanges();
                        sel.addRange(range);
                    }
                }
            });
        });

        // Copy PIN button (only copies a real PIN, not "--------")
        const copyBtn = this.container.querySelector('#btn-copy-pin');
        if (copyBtn) {
            copyBtn.addEventListener('click', async () => {
                if (this._pin === '--------' || !this._pin) {
                    Toast.warning(t('admin.noPinToCopy'));
                    return;
                }
                try {
                    await navigator.clipboard.writeText(this._pin);
                    Toast.success(t('admin.pinCopied'));
                    copyBtn.textContent = t('common.copied');
                    setTimeout(() => {
                        copyBtn.textContent = t('common.copy');
                    }, 2000);
                } catch (err) {
                    console.warn('[Admin] Clipboard write failed:', err);
                    // Fallback: select the PIN text
                    const pinDisplay = this.container.querySelector('#admin-pin-display');
                    if (pinDisplay) {
                        const range = document.createRange();
                        range.selectNodeContents(pinDisplay);
                        const sel = window.getSelection();
                        sel.removeAllRanges();
                        sel.addRange(range);
                        Toast.info(t('admin.pinSelected'));
                    }
                }
            });
        }

        this._bindRememberMeRisk();
        this._bindJoinPin();

        // Generate PIN button (does NOT revoke existing sessions)
        const regenBtn = this.container.querySelector('#btn-regenerate-pin');
        if (regenBtn) {
            regenBtn.addEventListener('click', async () => {
                regenBtn.disabled = true;
                regenBtn.textContent = t('admin.generating');
                try {
                    const result = await BackendClient.generatePin();
                    this._pin = result.pin;
                    this._pinConsumed = false; // fresh PIN
                    this.render();
                    this.bindEvents();
                    Toast.success(t('admin.newPin', { pin: result.pin }));
                } catch (err) {
                    console.error('[Admin] Failed to generate PIN:', err);
                    Toast.error(t('admin.generateFailed', { message: err.message }));
                    regenBtn.disabled = false;
                    regenBtn.textContent = t('common.generate');
                }
            });
        }

        // Clear PIN button
        const clearBtn = this.container.querySelector('#btn-clear-pin');
        if (clearBtn) {
            clearBtn.addEventListener('click', async () => {
                clearBtn.disabled = true;
                clearBtn.textContent = t('admin.clearing');
                try {
                    const result = await BackendClient.clearPin();
                    this._pin = result.pin || '------';
                    this._pinConsumed = false;
                    this.render();
                    this.bindEvents();
                    Toast.info(t('admin.pinCleared'));
                } catch (err) {
                    console.error('[Admin] Failed to clear PIN:', err);
                    Toast.error(t('admin.clearFailed', { message: err.message }));
                    clearBtn.disabled = false;
                    clearBtn.textContent = t('common.clear');
                }
            });
        }

        // ── Streaming notifications ────────────────────────────────────────
        // Saved on the spot, like the toggles below it: there is nothing to
        // confirm, and the tray picks the new answer up on its next poll.
        const notifyChk = this.container.querySelector('#chk-stream-notifications');
        if (notifyChk) {
            notifyChk.addEventListener('change', async () => {
                const enabled = notifyChk.checked;
                try {
                    await BackendClient.saveAdminSettings({ stream_notifications: enabled });
                    this._streamNotifications = enabled;
                    Toast.success(
                        enabled
                            ? t('admin.streamNotificationsOn')
                            : t('admin.streamNotificationsOff'),
                    );
                } catch (err) {
                    console.error('[Admin] Failed to save notification setting:', err);
                    Toast.error(t('admin.saveFailed', { message: err.message }));
                    notifyChk.checked = !enabled; // revert
                }
            });
        }

        // ── Start at login ─────────────────────────────────────────────────
        // Saved on the spot. The server answers with what the OS now holds,
        // and the box follows that answer rather than the click: a login
        // item the OS refused to write must not show as written.
        const autostartChk = this.container.querySelector('#chk-autostart');
        if (autostartChk) {
            autostartChk.addEventListener('change', () => this._saveAutostart(autostartChk));
        }

        // ── Viewers' microphones (issue #69) ───────────────────────────────
        // Saved on the spot; the next stream reads it as it opens.
        const viewerMicChk = this.container.querySelector('#chk-viewer-mic');
        if (viewerMicChk) {
            viewerMicChk.addEventListener('change', async () => {
                const allowed = viewerMicChk.checked;
                try {
                    await BackendClient.saveStreamingSettings({ viewer_mic_allowed: allowed });
                    this._viewerMicAllowed = allowed;
                    Toast.success(allowed ? t('admin.viewerMicOn') : t('admin.viewerMicOff'));
                } catch (err) {
                    console.error("[Admin] Failed to save the viewers' microphone switch:", err);
                    Toast.error(t('admin.saveFailed', { message: err.message }));
                    viewerMicChk.checked = !allowed; // revert
                }
            });
        }

        // ── Network priority ───────────────────────────────────────────────
        // Saved on the spot; the next stream reads it as it opens.
        const markingChk = this.container.querySelector('#chk-packet-marking');
        if (markingChk) {
            markingChk.addEventListener('change', async () => {
                const enabled = markingChk.checked;
                try {
                    await BackendClient.saveAdminSettings({ packet_marking: enabled });
                    this._packetMarking = enabled;
                    Toast.success(
                        enabled ? t('admin.packetMarkingOn') : t('admin.packetMarkingOff'),
                    );
                } catch (err) {
                    console.error('[Admin] Failed to save network priority:', err);
                    Toast.error(t('admin.saveFailed', { message: err.message }));
                    markingChk.checked = !enabled; // revert
                }
            });
        }

        // ── Other screens off on the virtual display ───────────────────────
        // Saved on the spot; the next stream's virtual display reads it.
        const exclusiveChk = this.container.querySelector('#chk-vd-exclusive');
        if (exclusiveChk) {
            exclusiveChk.addEventListener('change', async () => {
                const enabled = exclusiveChk.checked;
                try {
                    await BackendClient.saveAdminSettings({ virtual_display_exclusive: enabled });
                    this._vdExclusive = enabled;
                    Toast.success(enabled ? t('admin.vdExclusiveOn') : t('admin.vdExclusiveOff'));
                } catch (err) {
                    console.error('[Admin] Failed to save the other screens option:', err);
                    Toast.error(t('admin.saveFailed', { message: err.message }));
                    exclusiveChk.checked = !enabled; // revert
                }
            });
        }

        // ── A session left by Remote Desktop ───────────────────────────────
        // Saved on the spot; read the next time Remote Desktop leaves one.
        const rdpReturnChk = this.container.querySelector('#chk-rdp-return');
        if (rdpReturnChk) {
            rdpReturnChk.addEventListener('change', async () => {
                const enabled = rdpReturnChk.checked;
                try {
                    await BackendClient.saveAdminSettings({ remote_desktop_return: enabled });
                    this._rdpReturn = enabled;
                    Toast.success(enabled ? t('admin.rdpReturnOn') : t('admin.rdpReturnOff'));
                } catch (err) {
                    console.error('[Admin] Failed to save the Remote Desktop option:', err);
                    Toast.error(t('admin.saveFailed', { message: err.message }));
                    rdpReturnChk.checked = !enabled; // revert
                }
            });
        }

        // ── This PC's keyboard layout for the touch keyboard ───────────────
        // Saved on the spot; the next stream reads it as it opens.
        const hostLayoutChk = this.container.querySelector('#chk-host-layout');
        if (hostLayoutChk) {
            hostLayoutChk.addEventListener('change', async () => {
                const enabled = hostLayoutChk.checked;
                try {
                    await BackendClient.saveAdminSettings({ keyboard_host_layout: enabled });
                    this._hostLayout = enabled;
                    Toast.success(enabled ? t('admin.hostLayoutOn') : t('admin.hostLayoutOff'));
                } catch (err) {
                    console.error('[Admin] Failed to save the keyboard layout option:', err);
                    Toast.error(t('admin.saveFailed', { message: err.message }));
                    hostLayoutChk.checked = !enabled; // revert
                }
            });
        }

        // ── Instance name ──────────────────────────────────────────────────
        // Its own SAVE rather than save-on-blur: this name travels to every
        // browser that has paired with this machine, and a value that commits
        // itself halfway through being typed would show up in someone else's
        // header as "DUAL".
        const nameInput = /** @type {HTMLInputElement|null} */ (
            this.container.querySelector('#admin-instance-name')
        );
        const nameSave = /** @type {HTMLButtonElement|null} */ (
            this.container.querySelector('#btn-instance-name-save')
        );
        if (nameInput && nameSave) {
            // The comparison is against the trimmed value on both sides, so
            // typing a space and deleting it does not leave SAVE lit.
            const isDirty = () => nameInput.value.trim() !== this._instanceName;
            const syncSave = () => {
                nameSave.disabled = !isDirty();
            };
            syncSave();
            nameInput.addEventListener('input', syncSave);

            const save = async () => {
                if (nameSave.disabled) return;
                const wanted = nameInput.value.trim();
                nameSave.disabled = true;
                try {
                    const result = await BackendClient.saveAdminSettings({
                        instance_name: wanted,
                    });
                    // The server's answer, not what was typed: it trims and
                    // clips, and the field has to show what was actually kept.
                    this._instanceName = result.instance_name || '';
                    nameInput.value = this._instanceName;
                    const shown = result.display_name || this._defaultInstanceName;
                    // The header above this page is showing the old name, and
                    // so is the register behind it. Announce rather than reach
                    // in: the shell owns both, and it is the shell that knows
                    // which entry in the register this machine is.
                    window.dispatchEvent(
                        new CustomEvent('mw-instance-renamed', { detail: { name: shown } }),
                    );
                    Toast.success(t('admin.instanceNameSaved', { name: shown }));
                } catch (err) {
                    console.error('[Admin] Failed to save instance name:', err);
                    Toast.error(t('admin.saveFailed', { message: err.message }));
                } finally {
                    syncSave();
                }
            };

            nameSave.addEventListener('click', save);
            nameInput.addEventListener('keydown', (e) => {
                if (e.key !== 'Enter') return;
                e.preventDefault();
                save();
            });
        }

        // ── Certificate Authentication ─────────────────────────────────────

        // Certificate auth checkbox toggle
        const certChk = this.container.querySelector('#chk-cert-auth');
        if (certChk) {
            certChk.addEventListener('change', async () => {
                const enabled = certChk.checked;
                try {
                    await BackendClient.saveAdminSettings({ cert_auth_enabled: enabled });
                    this._certAuthEnabled = enabled;
                    const area = this.container.querySelector('#cert-download-area');
                    if (area) {
                        area.style.display = enabled ? '' : 'none';
                    }
                    Toast.success(
                        enabled ? t('admin.certAuthEnabled') : t('admin.certAuthDisabled'),
                    );
                } catch (err) {
                    console.error('[Admin] Failed to save cert auth setting:', err);
                    Toast.error(t('admin.saveFailed', { message: err.message }));
                    certChk.checked = !enabled; // revert
                }
            });
        }

        // Download certificate button
        const downloadBtn = this.container.querySelector('#btn-download-cert');
        if (downloadBtn) {
            downloadBtn.addEventListener('click', async () => {
                downloadBtn.disabled = true;
                downloadBtn.textContent = t('admin.downloading');
                try {
                    const content = await BackendClient.downloadCertificate();
                    // Trigger file download via a temporary anchor
                    const blob = new Blob([content], { type: 'text/plain;charset=utf-8' });
                    const url = URL.createObjectURL(blob);
                    const a = document.createElement('a');
                    a.href = url;
                    a.download = 'moonlightweb-certificate.txt';
                    document.body.appendChild(a);
                    a.click();
                    document.body.removeChild(a);
                    URL.revokeObjectURL(url);
                    Toast.success(t('admin.certDownloaded'));
                } catch (err) {
                    console.error('[Admin] Failed to download certificate:', err);
                    Toast.error(t('admin.downloadFailed', { message: err.message }));
                } finally {
                    downloadBtn.disabled = false;
                    downloadBtn.textContent = t('admin.downloadCert');
                }
            });
        }

        // Regenerate certificate button
        const regenCertBtn = this.container.querySelector('#btn-regenerate-cert');
        if (regenCertBtn) {
            regenCertBtn.addEventListener('click', async () => {
                if (!confirm(t('admin.confirmRegenCert'))) {
                    return;
                }
                regenCertBtn.disabled = true;
                regenCertBtn.textContent = t('admin.regenerating');
                try {
                    await BackendClient.regenerateCertificate();
                    Toast.success(t('admin.certRegenerated'));
                    if (this._certAuthEnabled) {
                        // Re-enable the checkbox to trigger UI update
                        const chk = this.container.querySelector('#chk-cert-auth');
                        if (chk) chk.checked = true;
                    }
                } catch (err) {
                    console.error('[Admin] Failed to regenerate certificate:', err);
                    Toast.error(t('admin.regenerateFailed', { message: err.message }));
                } finally {
                    regenCertBtn.disabled = false;
                    regenCertBtn.textContent = t('admin.regenerateCert');
                }
            });
        }

        // Pagination buttons (must be bound immediately after render, not only in _renderSessionsTable)
        const prevBtn = this.container.querySelector('#btn-page-prev');
        const nextBtn = this.container.querySelector('#btn-page-next');
        if (prevBtn) {
            prevBtn.addEventListener('click', () => {
                if (this._sessionPage > 0) {
                    this._sessionPage--;
                    this._renderSessionsTable();
                }
            });
        }
        if (nextBtn) {
            nextBtn.addEventListener('click', () => {
                const maxPage = Math.ceil(this._sessions.length / this._sessionsPerPage) - 1;
                if (this._sessionPage < maxPage) {
                    this._sessionPage++;
                    this._renderSessionsTable();
                }
            });
        }

        // Revoke session buttons
        this.container.querySelectorAll('.btn-session-revoke').forEach((btn) => {
            btn.addEventListener('click', () => this._revokeSession(btn));
        });

        // Editable session names
        this._bindSessionNameEdits(this.container);

        // Sortable column headers of the sessions table
        this._bindSessionSortHeaders(this.container);

        // Close button
        const closeBtn = this.container.querySelector('#btn-admin-close');
        if (closeBtn) {
            closeBtn.addEventListener('click', () => {
                if (this._dirty) {
                    Toast.info(t('admin.changesDiscarded'));
                }
                this.onClose();
            });
        }
    }

    /**
     * Revoke the session the clicked button belongs to. Takes the button, not a
     * token: the machine name has to come from the very element that was
     * clicked, so the confirmation names the device the user actually hit even
     * if the table moved under the pointer between reading it and clicking.
     */
    async _revokeSession(btn) {
        const token = btn && btn.dataset.token;
        if (!token) return;

        const machine = btn.dataset.machine || t('common.unknown');
        if (!confirm(t('admin.confirmRevoke', { name: machine }))) return;

        btn.disabled = true;
        btn.textContent = t('admin.revoking');

        try {
            await BackendClient.revokeSession(token);
            Toast.success(t('admin.sessionRevoked'));

            // Remove from local list and re-render
            this._sessions = this._sessions.filter((s) => s.token !== token);
            this._activeSessions = this._sessions.length;
            this._renderSessionsTable();

            // Update session count in Active Sessions section
            const sessionCount = this.container.querySelector('#admin-session-count');
            if (sessionCount) {
                sessionCount.textContent =
                    this._activeSessions > 0
                        ? t('admin.sessionCount', { count: this._activeSessions })
                        : t('admin.noActiveSessions');
            }
        } catch (err) {
            console.error('[Admin] Failed to revoke session:', err);
            Toast.error(t('admin.revokeFailed', { message: err.message }));
            btn.disabled = false;
            btn.textContent = t('admin.revoke');
        }
    }

    // --- Editable session names ---

    _bindSessionNameEdits(root) {
        root.querySelectorAll('.session-name-edit').forEach((el) => {
            el.dataset.original = el.textContent.trim();
            el.addEventListener('focus', () => {
                el.dataset.original = el.textContent.trim();
            });
            el.addEventListener('keydown', (e) => {
                if (e.key === 'Enter') {
                    e.preventDefault();
                    el.blur();
                } else if (e.key === 'Escape') {
                    e.preventDefault();
                    el.textContent = el.dataset.original || '';
                    el.blur();
                }
            });
            el.addEventListener('blur', () => this._commitSessionName(el));
        });
    }

    async _commitSessionName(el) {
        const token = el.dataset.token;
        const original = (el.dataset.original || '').trim();
        let name = el.textContent.trim();

        // Empty or unchanged: revert to the stored value, no request.
        if (!name) {
            el.textContent = original;
            return;
        }
        if (name === original) {
            el.textContent = name;
            return;
        }
        if (name.length > 64) name = name.slice(0, 64);

        try {
            const result = await BackendClient.renameSession(token, name);
            const finalName = result.machine_name || name;
            el.textContent = finalName;
            el.dataset.original = finalName;
            const s = this._sessions.find((s) => s.token === token);
            if (s) s.machine_name = finalName;
            Toast.success(t('admin.sessionRenamed'));
        } catch (err) {
            console.error('[Admin] Failed to rename session:', err);
            Toast.error(t('admin.renameFailed', { message: err.message }));
            el.textContent = original; // revert on failure
        }
    }

    // Internet Access enable / disable

    // The exact agreement text shown next to the checkbox — and recorded
    // server-side as consent_message: per-session UPnP, peer-visible IP, no DNS
    // record, no certificate.
    _internetConsentText() {
        return t('admin.internetInfo1');
    }

    async _enableInternet() {
        // Show the activation loader immediately; the enable request blocks on the
        // backend while it runs through its steps, so we poll status.phase in
        // parallel to surface live progress in the loader.
        this._activating = true;
        this._phase = 'starting';
        this._internetEnabled = true;
        this._lastError = '';
        this.render();
        this.bindEvents();
        this._startPhasePolling();
        try {
            const result = await BackendClient.enableInternet({
                internet_access_enabled: true,
                auto_ip_detection: true,
                // Exact agreement text displayed next to the checkbox — recorded
                // server-side for traceability (versioned consent record).
                consent_message: this._internetConsentText() + ' / ' + t('admin.enableInternet'),
            });
            this._stopPhasePolling();
            this._activating = false;
            if (result.status === 'enabled') {
                Toast.success(
                    result.domain
                        ? t('admin.internetEnabled', { domain: result.domain })
                        : t('admin.internetEnabledLan'),
                );
                // Straight from the enable response — it carries the final domain
                // and external HTTPS port, computed by the time start() returned,
                // which a follow-up poll can miss if it transiently fails.
                this._domain = result.domain || this._domain;
                this._externalHttpsPort = result.external_https_port || this._externalHttpsPort;
                await this._loadInternetState();
                // The address is not known yet — keep looking for it.
                this._awaitRendezvousUrl();
                this.render();
                this.bindEvents();
            } else {
                Toast.error(t('admin.internetEnableFailed'));
                this._internetEnabled = false;
                await this._loadInternetState();
                this.render();
                this.bindEvents();
            }
        } catch (err) {
            this._stopPhasePolling();
            this._activating = false;
            console.error('[Admin] Failed to enable Internet Access:', err);
            Toast.error(t('admin.enableFailed', { message: err.message }));
            this._internetEnabled = false;
            this.render();
            this.bindEvents();
        }
    }

    // Poll status.phase while the (blocking) enable request is in flight so the
    // activation loader reflects the backend's current step.
    _startPhasePolling() {
        this._stopPhasePolling();
        this._phasePollTimer = setInterval(async () => {
            try {
                const status = await BackendClient.getInternetStatus();
                const phase = status.phase || '';
                if (phase && phase !== this._phase) {
                    this._phase = phase;
                    const loader = this.container.querySelector('#internet-activation');
                    if (loader) loader.innerHTML = this._renderActivationSteps();
                }
                // Terminal phase (success, failure, or consent renewal): close
                // the loader and refresh the full view. Needed when activation
                // was triggered by provisioning (no awaited enable call to
                // finalize). An empty phase is treated as "not reported yet",
                // never as terminal.
                if (phase === 'active' || phase === 'error' || phase === 'consent_required') {
                    this._stopPhasePolling();
                    this._activating = false;
                    await this._loadInternetState();
                    // Same race as the enable path below: 'active' is reported
                    // before the address has been claimed.
                    if (phase === 'active') this._awaitRendezvousUrl();
                    this.render();
                    this.bindEvents();
                }
            } catch (_err) {
                // Transient during activation (backend busy) — ignore and retry.
            }
        }, 700);
    }

    _stopPhasePolling() {
        if (this._phasePollTimer) {
            clearInterval(this._phasePollTimer);
            this._phasePollTimer = null;
        }
    }

    // Wait for the rendezvous address, then re-render.
    //
    // Enabling Internet Access cannot answer with it: claiming an address is a
    // round-trip the backend cannot run while it is holding the event loop for
    // this very request — /api/setup/apply says as much where it returns an
    // empty `rendezvous` on purpose, and the setup wizard covers itself by
    // polling /api/setup/status. This page had no such second look: it read the
    // status once, found no address, and left the box empty until the user
    // reloaded by hand (seen on the Windows ARM bench, 06/09/2026).
    //
    // Bounded, and not only against a slow line: a build with no rendezvous at
    // all never reports one, and an unbounded wait would leave this page
    // polling — and spinning — forever on a machine that is working as
    // intended. When the deadline passes we simply render what the backend does
    // report, which is exactly what a reload would have shown.
    _awaitRendezvousUrl(timeoutMs = 20000) {
        if (this._rendezvousUrl) return;
        this._stopRendezvousPolling();
        this._awaitingRdv = true;
        const deadline = Date.now() + timeoutMs;
        this._rdvPollTimer = setInterval(async () => {
            let found = false;
            try {
                const status = await BackendClient.getInternetStatus();
                found = !!(status.rendezvous && status.rendezvous.url);
            } catch (_err) {
                // Transient while the line comes up — keep waiting.
            }
            if (!found && Date.now() < deadline) return;
            this._stopRendezvousPolling();
            await this._loadInternetState();
            this.render();
            this.bindEvents();
        }, 700);
    }

    _stopRendezvousPolling() {
        if (this._rdvPollTimer) {
            clearInterval(this._rdvPollTimer);
            this._rdvPollTimer = null;
        }
        this._awaitingRdv = false;
    }

    // Turning Internet Access on used to move this page to the public
    // sub-domain, so the host machine ended up on the same origin as every
    // remote visitor. Removed with the sub-domain itself: remote visitors arrive
    // through the rendezvous now, the admin page is not reachable that way by
    // design, and a page that navigates away from loopback the moment a switch
    // is flipped is a page that took the owner's admin access with it.

    async _disableInternet() {
        try {
            await BackendClient.disableInternet();
            this._internetEnabled = false;
            Toast.success(t('admin.internetDisabled'));
            await this._loadInternetState();
            this.render();
            this.bindEvents();
        } catch (err) {
            console.error('[Admin] Failed to disable Internet Access:', err);
            Toast.error(t('admin.disableFailed', { message: err.message }));
            const chk = this.container.querySelector('#chk-internet-enable');
            if (chk) chk.checked = true;
        }
    }

    async _saveInternetPrefs() {
        const transportSelect = this.container.querySelector('#select-transport-mode');
        const newMode = transportSelect ? transportSelect.value : this._transportMode;

        // A streaming setting, saved with its siblings — routing it through the
        // internet-enable endpoint used to re-run the whole activation.
        try {
            await BackendClient.saveStreamingSettings({ transport_mode: newMode });
            this._transportMode = newMode;
            Toast.success(t('admin.transportSaved', { mode: newMode }));
        } catch (err) {
            console.warn('[Admin] Failed to save transport prefs:', err);
            Toast.error(t('admin.transportSaveFailed'));
        }
    }

    // --- Remote admin access: the password door, the LAN's and on request the
    // internet's (through the rendezvous only) ---
    // Under the PIN: whether a device may also ask to pair by its QR code from
    // outside the LAN. Off by default; either way the administrator types the
    // code it shows before it gets in.
    _renderPairRequestInternet() {
        return `
                            <div class="u-mt-3">
                                <label class="settings-checkbox-label">
                                    <input type="checkbox" id="chk-pair-request-internet"
                                           ${this._pairRequestInternet ? 'checked' : ''} />
                                    <span class="settings-checkbox-text">${t('admin.pairRequestInternet')}</span>
                                </label>
                                <p class="setting-desc">${t('admin.pairRequestInternetDesc')}</p>
                            </div>`;
    }

    // Under the QR code requests: whether a paired device of the house may let a
    // TV on plain HTTP in for a short while, and for how long (issue #42). On by
    // default; off, the TVs let in this way go at once.
    _renderShortTvApproval() {
        const hours = [2, 4, 8, 12]
            .map(
                (h) =>
                    `<option value="${h}" ${this._shortTvHours === h ? 'selected' : ''}>${t('admin.shortTvHoursValue', { hours: h })}</option>`,
            )
            .join('');
        return `
                            <div class="u-mt-3" id="admin-short-tv">
                                <label class="settings-checkbox-label">
                                    <input type="checkbox" id="chk-short-tv"
                                           ${this._shortTvApproval ? 'checked' : ''} />
                                    <span class="settings-checkbox-text">${t('admin.shortTv')}</span>
                                </label>
                                <p class="setting-desc">${t('admin.shortTvDesc')}</p>
                                <label class="setting-desc" for="sel-short-tv-hours">${t('admin.shortTvHours')}</label>
                                <select id="sel-short-tv-hours" class="settings-select">${hours}</select>
                                <p class="setting-desc">${t('admin.shortTvHoursDesc')}</p>
                            </div>`;
    }

    // Saved on the spot, as the box above. The server answers with what it kept.
    async _saveShortTv(body) {
        try {
            const res = await BackendClient.saveAdminSettings(body);
            if (typeof res?.lan_http_short_approval === 'boolean')
                this._shortTvApproval = res.lan_http_short_approval;
            if (typeof res?.lan_http_short_hours === 'number')
                this._shortTvHours = res.lan_http_short_hours;
            Toast.success(t('admin.shortTvSaved'));
        } catch (err) {
            console.error('[Admin] Failed to save the short TV approval setting:', err);
            Toast.error(t('admin.saveFailed', { message: err.message }));
        }
        const box = this.container.querySelector('#chk-short-tv');
        if (box) box.checked = this._shortTvApproval;
        const sel = this.container.querySelector('#sel-short-tv-hours');
        if (sel) sel.value = String(this._shortTvHours);
    }

    _renderRemoteAdmin() {
        return `
                <div class="settings-section">
                    <h3 class="settings-section-title">${t('admin.remoteAdmin')}</h3>
                    <div class="settings-field u-pt-0">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="chk-remote-admin"
                                   ${this._remoteAdminEnabled ? 'checked' : ''} />
                            <span class="settings-checkbox-text">${t('admin.remoteAdminEnable')}</span>
                        </label>
                        <p class="setting-desc">${t('admin.remoteAdminDesc')}</p>
                        ${
                            !this._remoteAdminEnabled
                                ? ''
                                : this._adminPasswordSet
                                  ? `<p class="settings-hint">${t('admin.remoteAdminCustom')}</p>`
                                  : `<div class="settings-status settings-status-pending">
                                         ${t('admin.remoteAdminNoPassword')}
                                     </div>`
                        }
                        ${
                            this._remoteAdminEnabled
                                ? `
                        <input type="password" id="admin-remote-password" class="settings-input u-mt-2"
                               autocomplete="new-password"
                               placeholder="${this.esc(t('admin.remoteAdminPlaceholder'))}" />
                        <div class="u-mt-2">
                            <button class="btn btn-neutral" id="btn-set-admin-password">
                                ${t('admin.remoteAdminChange')}
                            </button>
                            ${
                                this._adminPasswordSet
                                    ? `<button class="btn btn-secondary" id="btn-clear-admin-password">
                                ${t('admin.remoteAdminRemove')}
                            </button>`
                                    : ''
                            }
                        </div>
                        <p class="settings-hint u-mt-2">${t('admin.remoteAdminHint')}</p>
                        <div class="u-mt-3">
                            <label class="settings-checkbox-label">
                                <input type="checkbox" id="chk-remote-admin-internet"
                                       ${this._remoteAdminInternet ? 'checked' : ''} />
                                <span class="settings-checkbox-text">${t('admin.remoteAdminInternet')}</span>
                            </label>
                            <p class="setting-desc">${t('admin.remoteAdminInternetDesc')}</p>
                        </div>`
                                : ''
                        }
                    </div>
                </div>`;
    }

    // --- Advanced: the picture chain of a native session ---

    _videoPipelineOptions() {
        const labels = {
            auto: t('admin.videoPipelineAuto'),
            d3d11: t('admin.videoPipelineD3d11'),
            d3d12: t('admin.videoPipelineD3d12'),
            vaapi: t('admin.videoPipelineVaapi'),
            vulkan: t('admin.videoPipelineVulkan'),
        };
        // A stored value this OS does not list (a settings file carried across)
        // is no opinion here: nothing matches it, and the select shows Auto,
        // which is what runs.
        return this._videoPipelineValues.map((value) => [value, labels[value] || value]);
    }

    // Always there, for the diagnostics. The picture chain only where the
    // choice means something: the server says whether this machine has a GPU
    // with a chain to choose.
    /**
     * This machine's code: the rendezvous id the link ends with. The Connect
     * page and the TV app both ask for it, on devices where a whole link is
     * painful to type, so it is shown on its own, in capitals (Crockford
     * base32 reads them best: no I, L, O or U to mistake), with its own copy
     * button. Both readers fold case. Nothing is shown for a link that does
     * not end with a well-formed code.
     * @returns {string} the code in capitals, or ''
     */
    _hostCode() {
        let path = '';
        try {
            path = new URL(this._rendezvousUrl).pathname;
        } catch (_) {
            return '';
        }
        const last = path.split('/').filter(Boolean).pop() || '';
        return /^[0-9abcdefghjkmnpqrstvwxyz]{26}$/i.test(last) ? last.toUpperCase() : '';
    }

    _renderHostCode() {
        const code = this._hostCode();
        if (!code) return '';
        return `
                                <div class="settings-field" id="admin-host-code">
                                    <label class="settings-label" for="admin-host-code-input">
                                        ${t('admin.hostCode')}
                                    </label>
                                    <div class="u-row">
                                        <input type="text" id="admin-host-code-input"
                                               class="settings-input u-grow admin-host-code-input"
                                               readonly autocomplete="off" spellcheck="false"
                                               value="${this.esc(code)}" />
                                        <button class="btn btn-secondary u-shrink-0" id="btn-copy-host-code"
                                                type="button">${t('common.copy')}</button>
                                    </div>
                                    <p class="settings-hint">${t('admin.hostCodeHint')}</p>
                                </div>`;
    }

    /**
     * What only this PC's own MoonlightWeb host uses, apart from what serves
     * every host. Sunshine, Apollo and Wolf ignore all of it, and finding
     * these boxes among the server's settings made them read as if they did.
     * The section is shown only when it has at least one thing to offer.
     */
    _renderNativeHost() {
        const notifications = this._isLocalhost();
        if (
            !this._vdExclusiveSupported &&
            !this._rdpReturnSupported &&
            !notifications &&
            !this._videoPipelineSupported &&
            !this._hostAppsSupported
        ) {
            return '';
        }
        return `
                <!-- MoonlightWeb Host -->
                <div class="settings-section" id="admin-section-native-host">
                    <h3 class="settings-section-title">${t('admin.nativeHost')}</h3>
                    <p class="settings-section-desc">${t('admin.nativeHostDesc')}</p>
                    ${
                        this._vdExclusiveSupported
                            ? `
                    <div class="settings-field" id="admin-vd-exclusive">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="chk-vd-exclusive"
                                   ${this._vdExclusive ? 'checked' : ''} />
                            <span class="settings-checkbox-text">${t('admin.vdExclusive')}</span>
                        </label>
                        <p class="setting-desc">${t('admin.vdExclusiveDesc')}</p>
                    </div>`
                            : ''
                    }
                    ${
                        this._rdpReturnSupported
                            ? `
                    <div class="settings-field" id="admin-rdp-return">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="chk-rdp-return"
                                   ${this._rdpReturn ? 'checked' : ''} />
                            <span class="settings-checkbox-text">${t('admin.rdpReturn')}</span>
                        </label>
                        <p class="setting-desc">${t('admin.rdpReturnDesc')}</p>
                    </div>`
                            : ''
                    }
                    ${
                        notifications
                            ? `
                    <div class="settings-field" id="admin-stream-notifications">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="chk-stream-notifications"
                                   ${this._streamNotifications ? 'checked' : ''} />
                            <span class="settings-checkbox-text">${t('admin.streamNotifications')}</span>
                        </label>
                        <p class="setting-desc">${t('admin.streamNotificationsDesc')}</p>
                    </div>`
                            : ''
                    }
                    ${this._videoPipelineSupported ? this._renderVideoPipeline() : ''}
                    ${this._hostAppsSupported ? this._renderHostApps() : ''}
                </div>
        `;
    }

    /**
     * The connection history as a file (issue #42): who streamed this screen,
     * when, from where, over what, and how it ended.
     */
    async _downloadConnectionHistory() {
        try {
            const blob = await BackendClient.downloadConnectionHistory();
            const url = URL.createObjectURL(blob);
            const a = document.createElement('a');
            a.href = url;
            a.download = 'moonlightweb-connections.csv';
            document.body.appendChild(a);
            a.click();
            a.remove();
            setTimeout(() => URL.revokeObjectURL(url), 1000);
        } catch {
            Toast.error(t('admin.connectionHistoryFailed'));
        }
    }

    _renderAdvanced() {
        return `
                <!-- Advanced -->
                <div class="settings-section" id="admin-section-advanced">
                    <h3 class="settings-section-title">${t('admin.advanced')}</h3>
                    ${this._renderDiagMode()}
                    <div class="settings-field">
                        <span class="settings-label">${t('admin.logs')}</span>
                        <p class="setting-desc">${t('admin.logsDesc')}</p>
                        <div class="admin-logs-row">
                            <button class="btn btn-secondary" id="btn-download-logs">
                                ${t('admin.downloadLogs')}
                            </button>
                            <span class="admin-logs-progress" id="admin-logs-progress" role="progressbar"
                                  aria-valuemin="0" aria-valuemax="100" aria-valuenow="0" hidden>
                                <span class="admin-logs-progress-fill"></span>
                            </span>
                            <span class="settings-hint admin-logs-status" id="admin-logs-status"></span>
                        </div>
                    </div>
                </div>
        `;
    }

    // Last of the page, owner only (the whole page is), and only when this
    // server can send it.
    _renderFeedback() {
        if (!this._feedback) return '';
        return `
                <!-- Feedback -->
                <div class="settings-section" id="admin-section-feedback">
                    <h3 class="settings-section-title">${t('feedback.title')}</h3>
                    <div class="settings-field">
                        <p class="setting-desc">${t('feedback.desc')}</p>
                        <button class="btn btn-secondary" id="btn-send-feedback">
                            ${t('feedback.open')}
                        </button>
                    </div>
                </div>
        `;
    }

    // The dialog keeps what was typed to itself: nothing of it is logged here.
    _openFeedback() {
        const f = this._feedback;
        if (!f) return;
        showFeedbackDialog({
            maxMessage: Number.isInteger(f.max_message) && f.max_message > 0 ? f.max_message : 1600,
            attachment: f.attachment || null,
            send: (body) => BackendClient.sendFeedback(body),
            onSent: () => Toast.success(t('feedback.sent')),
        });
    }

    /**
     * The Debug box: the debug options and the detailed logs, one switch.
     * Locked on when --debug turned it on for this run: unticking it could not
     * turn it off. --verbose alone, a developer's switch, has no box.
     */
    _renderDiagMode() {
        const on = this._debugMode;
        const fromCli = this._debugModeCli;
        return `
                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="chk-debug-mode" ${on ? 'checked' : ''} ${fromCli ? 'disabled' : ''} />
                            <span class="settings-checkbox-text">${t('admin.debugMode')}</span>
                        </label>
                        <p class="setting-desc">${t('admin.debugModeDesc')}</p>
                        ${fromCli ? `<p class="settings-hint">${t('admin.setByCommandLine', { flag: '--debug' })}</p>` : ''}
                    </div>
        `;
    }

    _renderVideoPipeline() {
        return `
                    <div class="settings-field">
                        <label class="settings-label" for="select-video-pipeline">
                            ${t('admin.videoPipeline')}
                        </label>
                        <select id="select-video-pipeline" class="settings-select">
                            ${this._videoPipelineOptions()
                                .map(
                                    ([value, label]) =>
                                        `<option value="${value}" ${value === this._videoPipeline ? 'selected' : ''}>${this.esc(label)}</option>`,
                                )
                                .join('')}
                        </select>
                        <p class="settings-hint">
                            ${t(
                                this._videoPipelineValues.includes('vulkan')
                                    ? 'admin.videoPipelineHintLinux'
                                    : 'admin.videoPipelineHint',
                            )}
                        </p>
                    </div>
        `;
    }

    /**
     * Save the start-at-login box. The server answers with what the OS now
     * holds, and the box follows that answer rather than the click. A refusal
     * by the system says what to do about it, not only that it failed.
     * @param {HTMLInputElement} chk
     */
    async _saveAutostart(chk) {
        const enabled = chk.checked;
        try {
            const res = await BackendClient.saveAdminSettings({ autostart_enabled: enabled });
            this._autostartEnabled = res?.autostart_enabled === true;
            chk.checked = this._autostartEnabled;
            Toast.success(
                this._autostartEnabled ? t('admin.autostartOn') : t('admin.autostartOff'),
            );
        } catch (err) {
            console.error('[Admin] Failed to save start-at-login setting:', err);
            if (err?.responseBody?.code === 'autostart_denied')
                Toast.error(t('admin.autostartDenied'));
            else Toast.error(t('admin.saveFailed', { message: err.message }));
            chk.checked = !enabled; // revert
        }
    }

    /**
     * Save the Debug box. The server answers with the mode in force, which the
     * box then shows. It reaches this page at once; other pages pick it up the
     * next time they load.
     * @param {HTMLInputElement} chk
     */
    async _saveDiagMode(chk) {
        const enabled = chk.checked;
        try {
            const resp = await BackendClient.saveAdminSettings({ debug_mode: enabled });
            const inForce = resp.debug_mode === true;
            this._debugMode = inForce;
            chk.checked = inForce;
            void refreshClientLog();
            Toast.success(t(inForce ? 'admin.debugModeOn' : 'admin.debugModeOff'));
        } catch (err) {
            console.error('[Admin] Failed to save a diagnostic mode:', err);
            Toast.error(t('admin.saveFailed', { message: /** @type {Error} */ (err).message }));
            chk.checked = !enabled; // revert
        }
    }

    /**
     * Build the logs archive on the server, then download it, on one bar: the
     * compression fills the first 80 %, the transfer the rest.
     */
    async _downloadLogs() {
        if (this._logsBusy) return;
        const btn = /** @type {HTMLButtonElement|null} */ (
            this.container.querySelector('#btn-download-logs')
        );
        const bar = /** @type {HTMLElement|null} */ (
            this.container.querySelector('#admin-logs-progress')
        );
        const status = this.container.querySelector('#admin-logs-status');
        const fill = bar ? /** @type {HTMLElement|null} */ (bar.firstElementChild) : null;
        const setProgress = (/** @type {number} */ f) => {
            const pct = Math.round(Math.max(0, Math.min(1, f)) * 100);
            if (fill) fill.style.width = pct + '%';
            if (bar) bar.setAttribute('aria-valuenow', String(pct));
        };
        const say = (/** @type {string} */ text) => {
            if (status) status.textContent = text;
        };
        this._logsBusy = true;
        if (btn) btn.disabled = true;
        if (bar) bar.hidden = false;
        setProgress(0);
        say(t('admin.logsCompressing'));
        try {
            let s;
            try {
                s = await BackendClient.startLogArchive();
            } catch (err) {
                // Already being built (another tab): follow that one.
                if (/** @type {any} */ (err).statusCode !== 409) throw err;
                s = await BackendClient.getLogArchiveStatus();
            }
            while (s.state === 'running') {
                setProgress(s.total_bytes > 0 ? (0.8 * s.done_bytes) / s.total_bytes : 0);
                await new Promise((r) => setTimeout(r, 150));
                s = await BackendClient.getLogArchiveStatus();
            }
            if (s.state !== 'done') throw new Error(s.error || s.state);
            setProgress(0.8);
            say(t('admin.logsDownloading'));
            const blob = await BackendClient.downloadLogArchive((got, total) =>
                setProgress(0.8 + (0.2 * got) / total),
            );
            setProgress(1);
            const url = URL.createObjectURL(blob);
            const a = document.createElement('a');
            a.href = url;
            a.download = s.file_name || 'moonlightweb-logs.zip';
            document.body.appendChild(a);
            a.click();
            a.remove();
            setTimeout(() => URL.revokeObjectURL(url), 10000);
            const size =
                blob.size >= 1024 * 1024
                    ? (blob.size / (1024 * 1024)).toFixed(1) + ' MB'
                    : Math.max(1, Math.round(blob.size / 1024)) + ' KB';
            Toast.success(t('admin.logsReady', { size }));
        } catch (err) {
            console.error('[Admin] Logs archive failed:', err);
            Toast.error(t('admin.logsFailed', { message: /** @type {Error} */ (err).message }));
        } finally {
            this._logsBusy = false;
            if (btn) btn.disabled = false;
            say('');
            setTimeout(() => {
                if (bar && !this._logsBusy) bar.hidden = true;
            }, 600);
        }
    }

    // --- Apps on this PC (the native host's apps) ---

    // A card each on this host, beside the displays: the name the card shows,
    // the command or link that opens it, and its image. Where it opens is the
    // same for every app of this machine (screen): in its own gamescope, on
    // the virtual display, or on the primary display. Named for what it does:
    // folded under Advanced, it read as a diagnostic and explained nothing
    // (Bruno, 13/10/2026). It is the last part of the MoonlightWeb Host
    // section, since only this PC's own host opens these cards.
    _renderHostApps() {
        const full = this._hostApps.length >= this._hostAppsMax;
        const screen = this._hostAppsScreen;
        const desc =
            screen === 'virtual'
                ? t('admin.hostAppsDescVirtual')
                : screen === 'gamescope'
                  ? t('admin.hostAppsDescGamescope')
                  : t('admin.hostAppsDescPrimary');
        const rows = this._hostApps
            .map((app, i) => {
                const thumb = app.image
                    ? `<img src="${this.esc(this._hostAppImageUrl(app))}" alt="" loading="lazy">`
                    : '';
                const auto =
                    app.source && app.source !== 'user'
                        ? `<span class="host-app-badge">${t('admin.hostAppAuto')}</span>`
                        : '';
                return `
                        <li class="host-app-row">
                            <div class="host-app-thumb">${thumb}</div>
                            <div class="host-app-text">
                                <div class="host-app-title">
                                    <span class="host-app-name">${this.esc(app.name)}</span>${auto}
                                </div>
                                <code class="host-app-command">${this.esc(app.command)}</code>
                                <div class="host-app-actions">
                                    <button class="btn btn-secondary btn-small" data-host-app-image="${i}">
                                        ${t('admin.hostAppChangeImage')}
                                    </button>
                                    ${
                                        app.image
                                            ? `<button class="btn btn-secondary btn-small" data-host-app-image-remove="${i}">
                                        ${t('admin.hostAppRemoveImage')}
                                    </button>`
                                            : ''
                                    }
                                    <button class="btn btn-secondary btn-small" data-host-app-remove="${i}">
                                        ${t('admin.hostAppRemove')}
                                    </button>
                                </div>
                            </div>
                        </li>`;
            })
            .join('');
        // A launcher found on this PC whose card the owner removed: offered back.
        const restorable = this._hostAppsDetected
            .filter((d) => d.dismissed && !d.listed)
            .map(
                (d) => `
                    <p class="settings-hint host-apps-detected">
                        ${t('admin.hostAppsDetected', { name: this.esc(d.name) })}
                        <button class="btn btn-link" data-host-app-restore="${this.esc(d.source)}" ${full ? 'disabled' : ''}>
                            ${t('admin.hostAppRestore')}
                        </button>
                    </p>`,
            )
            .join('');
        return `
                <div class="host-apps admin-subsection" id="admin-section-host-apps">
                    <h4 class="admin-subsection-title">${t('admin.hostApps')}</h4>
                    <p class="settings-section-desc">${desc}</p>
                    ${
                        rows
                            ? `<ul class="host-app-list">${rows}</ul>`
                            : `<p class="settings-hint host-apps-empty">${t('admin.hostAppsEmpty')}</p>`
                    }
                    <div class="host-app-add">
                        <input type="text" id="host-app-name" class="settings-input host-app-name-input"
                               maxlength="40" placeholder="${this.esc(t('admin.hostAppName'))}"
                               aria-label="${this.esc(t('admin.hostAppName'))}" ${full ? 'disabled' : ''} />
                        <input type="text" id="host-app-command" class="settings-input host-app-command-input"
                               maxlength="1000" placeholder="${this.esc(t('admin.hostAppCommand'))}"
                               aria-label="${this.esc(t('admin.hostAppCommand'))}" ${full ? 'disabled' : ''} />
                        <label class="btn btn-secondary host-app-file-label${full ? ' is-disabled' : ''}">
                            <span id="host-app-file-name">${t('admin.hostAppImage')}</span>
                            <input type="file" id="host-app-file" class="u-hidden"
                                   accept="image/png,image/jpeg,image/webp" ${full ? 'disabled' : ''} />
                        </label>
                        <button class="btn btn-save u-shrink-0" id="btn-host-app-add" disabled>
                            ${t('admin.hostAppAdd')}
                        </button>
                    </div>
                    <p class="settings-hint host-apps-hint">${t('admin.hostAppsHint')}</p>
                    ${restorable}
                    ${full ? `<p class="settings-hint">${t('admin.hostAppsFull', { max: this._hostAppsMax })}</p>` : ''}
                    <input type="file" id="host-app-image-file" class="u-hidden"
                           accept="image/png,image/jpeg,image/webp" tabindex="-1" aria-hidden="true" />
                </div>`;
    }

    /**
     * The card's own image URL, as the host's grid asks for it — the hash in
     * it makes each version a URL of its own.
     * @param {{app_id: number, image?: string}} app
     */
    _hostAppImageUrl(app) {
        return `/api/hosts/moonlightweb-native-host/appasset?appid=${app.app_id}&v=${encodeURIComponent(app.image ?? '')}`;
    }

    _bindHostApps() {
        const section = this.container.querySelector('#admin-section-host-apps');
        if (!section) return;
        const name = /** @type {HTMLInputElement|null} */ (section.querySelector('#host-app-name'));
        const command = /** @type {HTMLInputElement|null} */ (
            section.querySelector('#host-app-command')
        );
        const file = /** @type {HTMLInputElement|null} */ (section.querySelector('#host-app-file'));
        const fileName = section.querySelector('#host-app-file-name');
        const add = /** @type {HTMLButtonElement|null} */ (
            section.querySelector('#btn-host-app-add')
        );
        const ready = () => {
            if (add && name && command) {
                add.disabled = !name.value.trim() || !command.value.trim() || name.disabled;
            }
        };
        if (name) name.addEventListener('input', ready);
        if (command) {
            command.addEventListener('input', ready);
            command.addEventListener('keydown', (e) => {
                if (e.key === 'Enter' && add && !add.disabled) add.click();
            });
        }
        if (file && fileName) {
            file.addEventListener('change', () => {
                fileName.textContent = file.files?.[0]?.name || t('admin.hostAppImage');
            });
        }
        if (add && name && command) {
            add.addEventListener('click', () => {
                const app = { name: name.value.trim(), command: command.value.trim() };
                void this._addHostApp(app, file?.files?.[0] ?? null);
            });
        }
        section.querySelectorAll('[data-host-app-remove]').forEach((btn) => {
            btn.addEventListener('click', () => {
                const index = Number(/** @type {HTMLElement} */ (btn).dataset.hostAppRemove);
                const removed = this._hostApps[index];
                void this._saveHostApps(
                    () =>
                        BackendClient.saveHostApps(
                            this._hostApps
                                .filter((_, i) => i !== index)
                                .map((a) => ({ id: a.id, name: a.name, command: a.command })),
                        ),
                    t('admin.hostAppRemoved', { name: removed?.name ?? '' }),
                );
            });
        });
        // One hidden file input serves every row's "Change the image".
        const picker = /** @type {HTMLInputElement|null} */ (
            section.querySelector('#host-app-image-file')
        );
        let pickedFor = -1;
        section.querySelectorAll('[data-host-app-image]').forEach((btn) => {
            btn.addEventListener('click', () => {
                pickedFor = Number(/** @type {HTMLElement} */ (btn).dataset.hostAppImage);
                if (picker) {
                    picker.value = '';
                    picker.click();
                }
            });
        });
        if (picker) {
            picker.addEventListener('change', () => {
                const app = this._hostApps[pickedFor];
                const picked = picker.files?.[0];
                if (!app || !picked) return;
                void this._saveHostApps(
                    async () =>
                        BackendClient.setHostAppImage(app.id, await this._hostAppPng(picked)),
                    t('admin.hostAppImageChanged', { name: app.name }),
                );
            });
        }
        section.querySelectorAll('[data-host-app-image-remove]').forEach((btn) => {
            btn.addEventListener('click', () => {
                const app =
                    this._hostApps[
                        Number(/** @type {HTMLElement} */ (btn).dataset.hostAppImageRemove)
                    ];
                if (!app) return;
                void this._saveHostApps(
                    () => BackendClient.removeHostAppImage(app.id),
                    t('admin.hostAppImageRemoved', { name: app.name }),
                );
            });
        });
        section.querySelectorAll('[data-host-app-restore]').forEach((btn) => {
            btn.addEventListener('click', () => {
                const source = /** @type {HTMLElement} */ (btn).dataset.hostAppRestore ?? '';
                const found = this._hostAppsDetected.find((d) => d.source === source);
                void this._saveHostApps(
                    () => BackendClient.restoreHostApp(source),
                    t('admin.hostAppRestored', { name: found?.name ?? source }),
                );
            });
        });
    }

    /**
     * Add one app, then its image when one was picked: the server gives the
     * new entry its id first.
     * @param {{name: string, command: string}} app
     * @param {File|null} image
     */
    async _addHostApp(app, image) {
        const before = new Set(this._hostApps.map((a) => a.id));
        await this._saveHostApps(
            async () => {
                let state = await BackendClient.saveHostApps([
                    ...this._hostApps.map((a) => ({ id: a.id, name: a.name, command: a.command })),
                    app,
                ]);
                const added = Array.isArray(state.apps)
                    ? state.apps.find((/** @type {{id: string}} */ a) => !before.has(a.id))
                    : null;
                if (image && added) {
                    state = await BackendClient.setHostAppImage(
                        added.id,
                        await this._hostAppPng(image),
                    );
                }
                return state;
            },
            t('admin.hostAppAdded', { name: app.name }),
        );
    }

    /**
     * The picked image as the card shows it: cropped to cover 3:4 and drawn
     * at the card's size, as a PNG in base64 — whatever the file was (JPEG,
     * WebP), the server reads PNG only.
     * @param {Blob} file
     * @returns {Promise<string>}
     */
    async _hostAppPng(file) {
        /** @type {ImageBitmap} */
        let bitmap;
        try {
            bitmap = await createImageBitmap(file);
        } catch {
            throw new Error(t('admin.hostAppImageUnreadable'));
        }
        const width = 600;
        const height = 800;
        const canvas = document.createElement('canvas');
        canvas.width = width;
        canvas.height = height;
        const ctx = canvas.getContext('2d');
        if (!ctx) throw new Error(t('admin.hostAppImageUnreadable'));
        const scale = Math.max(width / bitmap.width, height / bitmap.height);
        const w = bitmap.width * scale;
        const h = bitmap.height * scale;
        ctx.drawImage(bitmap, (width - w) / 2, (height - h) / 2, w, h);
        bitmap.close?.();
        return canvas.toDataURL('image/png').replace(/^data:image\/png;base64,/, '');
    }

    /**
     * Run one change, then show what the server kept.
     * @param {() => Promise<any>} change resolves to the section's new state
     * @param {string} done what the change did, once the server took it
     */
    async _saveHostApps(change, done) {
        try {
            this._applyHostAppsState(await change());
            Toast.success(done);
        } catch (err) {
            console.warn('[Admin] Failed to save the apps on this PC:', err);
            Toast.error(
                t('admin.hostAppsSaveFailed', { message: /** @type {Error} */ (err).message }),
            );
        }
        const section = this.container.querySelector('#admin-section-host-apps');
        if (section) {
            section.outerHTML = this._renderHostApps();
            this._bindHostApps();
            this._applyViewMode();
        }
    }

    /** @param {any} state {supported, max, screen, apps, detected} */
    _applyHostAppsState(state) {
        if (!state || typeof state !== 'object') return;
        this._hostAppsSupported = state.supported === true;
        if (state.max > 0) this._hostAppsMax = state.max;
        if (typeof state.screen === 'string') this._hostAppsScreen = state.screen;
        if (Array.isArray(state.apps)) this._hostApps = state.apps;
        if (Array.isArray(state.detected)) this._hostAppsDetected = state.detected;
    }

    // Saved at once, like the transport mode. It applies to the next stream: a
    // running one keeps the chain it was built on.
    async _saveVideoPipeline(value) {
        try {
            await BackendClient.saveStreamingSettings({ native_video_pipeline: value });
            this._videoPipeline = value;
            const option = this._videoPipelineOptions().find(([v]) => v === value);
            Toast.success(t('admin.videoPipelineSaved', { pipeline: option ? option[1] : value }));
        } catch (err) {
            console.warn('[Admin] Failed to save the video pipeline:', err);
            Toast.error(t('admin.videoPipelineSaveFailed'));
            // The select shows what is stored, not what failed to be.
            const select = this.container.querySelector('#select-video-pipeline');
            if (select) select.value = this._videoPipeline;
        }
    }

    // --- Helpers ---

    // Build the activation step checklist for the loader. Marks steps before the
    // current phase as done, the current one as spinning, the rest as pending.
    _renderActivationSteps() {
        // Two steps: find this machine's public address, then ask the router.
        // Nothing is registered and no certificate is ordered.
        const phases = [
            ['detecting_ip', t('admin.phaseDetectingIp')],
            ['configuring_ports', t('admin.phaseConfiguringPorts')],
        ];
        const order = phases.map((p) => p[0]);
        const done = this._phase === 'active';
        const cur = order.indexOf(this._phase);
        const items = phases
            .map(([, label], i) => {
                let cls = 'step-pending';
                let marker = '<span class="step-dot">○</span>';
                if (done || (cur >= 0 && i < cur)) {
                    cls = 'step-done';
                    marker = '<span class="step-check">✓</span>';
                } else if (i === cur) {
                    cls = 'step-active';
                    marker = '<span class="tunnel-spinner"></span>';
                }
                return `<li class="${cls}">${marker}<span class="step-label">${this.esc(label)}</span></li>`;
            })
            .join('');
        return `
            <div class="internet-activation-title">
                <span class="tunnel-spinner"></span>${this.esc(t('admin.activating'))}
            </div>
            <ul class="activation-steps">${items}</ul>`;
    }

    // Format a 6-char PIN as two groups of 3 for readability ("123 456",
    // "--- ---"). Any other length is returned unchanged.
    _formatPin(value) {
        const s = String(value || '');
        return s.length === 6 ? s.slice(0, 3) + ' ' + s.slice(3) : s;
    }

    esc(text) {
        return escapeHtml(text);
    }
}
