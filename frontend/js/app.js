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
 * MoonlightWeb — Application entry point
 *
 * Navigation architecture:
 *
 *   Single main view (in #main-content, with a history entry):
 *     - hosts  at  "/"  — host boxes carry their own app grids inline; an app
 *                         is launched directly from its host box.
 *
 *   Overlays (in #main-content, no persistent history entry):
 *     - admin     — guard pushState + URL "/admin"  (survives refresh)
 *     - settings  — guard pushState + URL "/settings"
 *     - streaming — guard pushState, no URL change (fullscreen via StreamView)
 *
 *   Switching overlays (e.g. settings → admin) uses replaceState
 *   so a single Back returns to the hosts view.
 *
 *   History stack possibilities:
 *     [{hosts}]                          — on Hosts
 *     [{hosts}, {overlay-guard, ...}]    — on Hosts + overlay
 *
 *   Back button: overlay guard is consumed first (→ close overlay),
 *   then the hosts view is shown.
 *
 *   Refresh behavior:
 *     /admin     → stays on Admin
 *     /          → stays on Hosts
 *     /settings  → redirect to Hosts
 *     /streaming → redirect to Hosts
 */
// First of all, before any other module runs: the key this page's link may
// carry leaves the address (net/linkKey.js). Nothing that follows — a request,
// a socket, a module that writes the address into a log — ever sees it there.
import { takeLinkKey, forgetLinkKey, putLinkKeyBack } from './net/linkKey.js';
// And the link straight to one app it may carry (issue #63), off the address
// before the page goes on: a reload or a Stop must never open the app again.
import {
    pendingAppLink,
    appLinkAddress,
    isAppLinkAlias,
    markAppIcon,
    watchAppLinks,
} from './net/appLink.js';
import {
    appIconMode,
    appIconAddress,
    appIconName as heldAsIconName,
    endAppIcon,
    forgetCachedAppLink,
    manifestWithAppLink,
} from './net/appIcon.js';
// Then, before any module prints: the page's console for the client log in
// debug mode (util/ClientLog.js).
import { keepClientLogOff, refreshClientLog } from './util/ClientLog.js';
import { HostListView } from './ui/HostListView.js';
import { StreamView } from './ui/StreamView.js';
import { lockLandscape } from './ui/StreamViewFullscreen.js';
import { SettingsView, isDebugBuild, launchEnhancerAlgo } from './ui/SettingsView.js';
import { AdminView } from './ui/AdminView.js';
import { LoginView } from './ui/LoginView.js';
import { SetupView } from './ui/SetupView.js';
import {
    PlayerJoinView,
    guestScreen,
    guestTouchPadMode,
    rememberGuestTouchPadMode,
} from './ui/PlayerJoinView.js';
import { openPairApprove, pairRequestFromPath } from './ui/PairApproveDialog.js';
import { openTvPairApprove, tvPairRequestFromPath } from './ui/TvPairApproveDialog.js';
import { TvSignInView } from './ui/TvSignInView.js';
import { qrDrawer } from './ui/qrSvg.js';
import { lanHttpStatus } from './api/LanHttpApi.js';
import { touchPadSettings } from './stream/TouchPadState.js';
import { touchModeOf } from './stream/TouchInput.js';
import { BackendClient, isLaunchKeyRefusal } from './api/BackendClient.js';
import { Toast } from './ui/Toast.js';
import { showAppLinkShortcut, closeAppLinkShortcut } from './ui/AppLinkShortcut.js';
import { appIconName } from './ui/AppShortcutSheet.js';
import { showAppLinkLoader, hideAppLinkLoader } from './ui/AppLinkLoader.js';
import { DiscordLink } from './ui/DiscordLink.js';
import * as RemoteNav from './ui/RemoteNav.js';
import * as ViewHeaderScroll from './ui/ViewHeaderScroll.js';
import { mainScroller, restoreScroll } from './util/mainScroll.js';
import { GamepadDriverNotice } from './ui/GamepadDriverNotice.js';
import { BMC_LOGO, BMC_FULL_LOGO } from './ui/bmcLogo.js';
import {
    SUPPORT_CHANGED_EVENT,
    noteGoodSession,
    showSupportButton,
    takeSupportIntroduction,
} from './util/supportNudge.js';
import { VersionGuard } from './util/VersionGuard.js';
import {
    IS_MOBILE_OR_TABLET,
    IS_HANDHELD,
    IS_LOW_MEMORY,
    IS_TV,
    IS_TOUCH_DEVICE,
    IS_IOS,
    IS_ANDROID,
    resolveTearing,
    hdrClientCapability,
    hdrLaunchCodec,
    av1HdrSoftwareDecode,
    SCM_AV1_MAIN10,
    chroma444ClientCapability,
    chroma444Codec,
    chroma444DeclineReason,
    hevcClientDecodes,
    av1ClientDecodes,
    IS_GECKO,
} from './util/BrowserDetect.js';
import {
    CODEC_AUTO,
    autoLaunchCodec,
    av1HardwareHere,
    h264HardwareHere,
    hevcFailedHere,
    migrateStoredCodecToAuto,
    plainHttpLaunchCodec,
} from './util/CodecAuto.js';
import {
    chainEndKey,
    hasVideoDecoder,
    hasWebRtc,
    launchWithoutWebCodecs,
    wantsOwnVideo,
} from './util/NoWebCodecs.js';
import { usableRung } from './util/RungWalk.js';
import { NO_LOCAL_CANDIDATE, NO_LOCAL_UDP } from './util/LocalUdp.js';
import {
    startRefreshRateMonitor,
    currentRefreshMilliHz,
    autoFps,
    measuredFps,
} from './util/RefreshRate.js';
import { computeAutoBitrate } from './util/AutoBitrate.js';
import { applyPyrowaveChoice } from './util/PyrowaveCodec.js';
import { DEFAULT_ASPECT, loadHostAspect, saveHostAspect } from './util/AspectRatio.js';
import {
    readResolutionChoice,
    resolveStreamSize,
    fitPixelBudget,
    autoMaxHeightFor,
    streamFootprint,
    tvOverAsk,
    devicePixelSize,
    nearlySameStreamSize,
    isAutoMode,
} from './util/StreamResolution.js';
import { bitratePresetOf, migratePreset, migrateStoredPreset } from './util/StreamPreset.js';
import {
    hardwareDecodeLimit,
    knownHardwareDecodeLimit,
    capSizeToDecoder,
    decoderRefuses,
} from './util/DecoderLimit.js';
import {
    capSizeToLimits,
    limitBitrateKbps,
    limitFps,
    setStreamLimits,
    streamLimits,
} from './util/StreamLimits.js';
import { openLiveSettings } from './ui/liveSettings.js';
import { saveLiveChoice } from './util/liveSettingsStore.js';
import { startAspectProbe } from './stream/AspectProbe.js';
import { AutoCeilingSession } from './stream/AutoCeilingSession.js';
import { autoCeilingMemory } from './util/AutoCeiling.js';
import { hostScreenOf } from './util/HostLimit.js';
import {
    recordCrashRelaunch,
    settledStreamState,
    shouldRelaunchAfterCrash,
} from './stream/CrashRelaunch.js';
import { recordRejoin, shouldTryRejoin, waitToRejoin } from './stream/LinkRejoin.js';
import { noteFailedRung } from './stream/FailedRungs.js';
import { GuestLadder } from './stream/GuestLadder.js';
import * as iosAudioUnlock from './audio/iosAudioUnlock.js';
import { init as i18nInit, applyDOM, t } from './i18n/i18n.js';
import { escapeHtml } from './util/escapeHtml.js';
import { showMultiSessionJoinDialog } from './ui/MultiSessionJoinDialog.js';
import {
    joinedEndToast,
    joinErrorText,
    isStartPinAnswer,
    isStartPinRequired,
} from './ui/MultiSessionText.js';
import { seatTokenOf } from './util/JoinedSeat.js';
import { micRequested, micSupported } from './audio/MicUplink.js';
import {
    HOST_KEY_MISSING,
    IDENTITY_CHANGED,
    KEY_REFUSED,
    KEY_UNREADABLE,
    askPinRebind,
    isBindRefusal,
    noteLocalPrivilege,
    onPlainLoopback,
    pinRebindAsked,
} from './util/pairingCrypto.js';
import {
    startTunnel,
    tunnelHostId,
    tunnelShareToken,
    pageCameThroughTunnel,
    isTunnelMode,
    bootstrapAddress,
} from './net/tunnelBridge.js';
import {
    unpackHandoffKeys,
    isHomeScreenHandoff,
    isHandoffKeySpent,
    markHandoffKeySpent,
} from './util/homeScreenKeys.js';
import { SecuringOverlay } from './ui/SecuringOverlay.js';
import { ourStunHost } from './api/IceServers.js';
import { probeWebRtc } from './api/UdpProbe.js';
import {
    forgetUdpFailed,
    iceLostBeforeChannels,
    pathFailure,
    rememberUdpFailed,
    skipUdpFor,
} from './util/UdpMemory.js';
import { InstanceMenu } from './ui/InstanceMenu.js';
import { currentInstanceRef, importInstances, rememberInstance } from './util/instances.js';
import { bootMark } from './util/bootTiming.js';
import { loadMappings } from './util/KeyMapping.js';

// Every module above arrived and ran: the boot watchdog (bootWatch.js) stands down.
window.mwBooted = true;

/** Reload this page. The key of its link goes back into the address first, when
 *  the host has not answered it yet (net/linkKey.js): the page that follows is
 *  the one to spend it. */
function reloadPage() {
    putLinkKeyBack();
    window.location.reload();
}

// ── Global error handler ──────────────────────────────────────────────────────
window.addEventListener('error', (evt) => {
    console.error('[MW] Uncaught error:', evt.error || evt.message, evt);
    const main = document.getElementById('main-content');
    if (main && main.children.length === 0) {
        main.innerHTML = `
            <div class="hosts-view">
                <div class="hosts-header"><h2>${t('appError.title')}</h2></div>
                <div class="hosts-error">
                    <p>${t('appError.failedToLoad')}</p>
                    <p class="hint">${escapeHtml((evt.error && evt.error.message) || evt.message || t('appError.unknownError'))}</p>
                    <button class="btn btn-reload">${t('common.retry')}</button>
                </div>
            </div>
        `;
        main.querySelector('.btn-reload').addEventListener('click', reloadPage);
    }
});

window.addEventListener('unhandledrejection', (evt) => {
    console.error('[MW] Unhandled Promise rejection:', evt.reason);
    const main = document.getElementById('main-content');
    if (main && main.children.length === 0) {
        const msg = (evt.reason && evt.reason.message) || String(evt.reason || 'Unknown error');
        main.innerHTML = `
            <div class="hosts-view">
                <div class="hosts-header"><h2>${t('appError.initTitle')}</h2></div>
                <div class="hosts-error">
                    <p>${escapeHtml(msg)}</p>
                    <button class="btn btn-reload">${t('common.retry')}</button>
                </div>
            </div>
        `;
        main.querySelector('.btn-reload').addEventListener('click', reloadPage);
    }
});

// The bootstrap's cache of the application's files (bootstrap/sw.js SHELL_CACHE),
// the one its service worker answers /manifest.webmanifest from.
const SHELL_CACHE = 'mw-shell';
/** Where the other machines' home-screen keys were kept until v0.4.1, which
 *  stopped asking for them: each was a live key to a machine that another
 *  machine's page, on this same origin, could read and spend from anywhere
 *  (security review R1, 26/10/2026). Emptied at start. */
const SIDE_KEYS_STORE = 'mw-hs-side-keys';

/** How long the boot waits for the host's answer on this browser's pairing key. */
const PAIRING_KEY_WAIT_MS = 1500;

/**
 * How long a link straight to one app waits, just before it launches the app
 * with no tap, for the host's answer on this browser's key (issue #63). A web
 * app made from a page on a phone holds that page's cookie but a key of its
 * own, made the first time it opens, which takes a while: the host's 409 came
 * after the boot's short wait, and the link launched an app the stream was
 * then refused for (benches of 14/11).
 */
const APP_LINK_PAIRING_KEY_WAIT_MS = 10000;

/** The person asked for the PIN screen after a refused stream: read by the boot
 *  that follows, and gone with it. */
const PIN_ASKED_KEY = 'mw_pin_asked';
/** This tab has reloaded once after a PIN, for the home-screen shortcut
 *  (App._reloadOnceForHomeScreen): never a second time, whatever follows. */
const HOME_SCREEN_RELOAD_KEY = 'mw_hs_reloaded';
/** How long a PIN login waits for the shortcut's manifest before it reloads
 *  anyway: a request stuck in the tunnel fails only at its own timeout, with
 *  the screen blank until then. */
const HOME_SCREEN_HANDOFF_WAIT_MS = 5000;
/** A screen change seen while a relaunch is on its way is looked at again
 *  this long after (App._onClientScreenChanged), until none is. */
const SCREEN_RECHECK_MS = 1500;
/** What a launch may wait for the browser's word on a rung of Auto's ceiling. */
const AUTO_CEILING_GUARD_MS = 300;

/** An address rendered as a clickable, copyable link in a banner. */
const linkHtml = (u) =>
    `<a href="${encodeURI(u)}" target="_blank" rel="noopener">${escapeHtml(u)}</a>`;

/** Set by "Don't show this again" in the "Streaming your own PC?" dialog (issue
 *  #25): someone testing on the host itself meets it on every launch. Same
 *  'off' convention as the notice popins' mute keys. */
const SELF_STREAM_WARN_KEY = 'mw_self_stream_warn';
function selfStreamWarnMuted() {
    try {
        return localStorage.getItem(SELF_STREAM_WARN_KEY) === 'off';
    } catch {
        return false;
    }
}

/** What the rendezvous' service worker answers by itself for a request the host
 *  never answered (bootstrap/sw.js): the line failed, no page holds it, no
 *  answer came in time. */
const LINE_FAILURES = [502, 503, 504];
/**
 * Whether a failed request carries the host's own answer. A status is one —
 * except, through the rendezvous, a failure the service worker reports itself.
 */
const hostAnswered = (err, direct) =>
    !!err?.statusCode && (!!direct || !LINE_FAILURES.includes(err.statusCode));

// The server's word for a host that did not show the certificate of its pairing.
const CERTIFICATE_CHANGED = 'certificate_changed';
// A refused start whose reason the server tags with a code is said in the
// page's language; any other refusal keeps the server's words.
const LAUNCH_REFUSAL_KEYS = {
    mac_display_away: 'launch.macDisplayAway',
    win_screen_locked: 'launch.hostScreenLocked',
    host_screen_unavailable: 'launch.hostScreenUnavailable',
    display_gone: 'launch.displayGone',
    app_gone: 'launch.appGone',
};
const launchRefusalWords = (err, app) => {
    const code = err?.responseBody?.code;
    const key = Object.hasOwn(LAUNCH_REFUSAL_KEYS, code ?? '') ? LAUNCH_REFUSAL_KEYS[code] : '';
    return key ? t(key, { name: app?.name ?? '' }) : '';
};
const isCertificateChanged = (err) => err?.responseBody?.code === CERTIFICATE_CHANGED;

// A stream the page starts again on its own, refused for the stream join PIN
// (multi_session_enabled): the stream ends, and its card starts it with the PIN.
const PIN_ASKED = 'pin_asked';
// The person closed the window that asked the stream join PIN of their launch.
const START_CANCELLED = 'start_cancelled';
const isStartCancelled = (err) => err?.message === START_CANCELLED && err.startCancelled === true;

/**
 * A guest's stream across its relaunches (MoonlightApp._runGuestLeg): an
 * invitation's guest on /p/ (joined null), or a device signed in here that
 * joined another device's stream (multi_session_enabled, issue #68).
 * @typedef {object} GuestLeg
 * @property {string} token the seat's invitation token
 * @property {GuestLadder} ladder the congestion ladder, across the relaunches
 * @property {{host: object, app: object|null, settings: object}|null} joined
 *           the joined device's host, app and own streaming settings
 * @property {boolean} [live] a joined device's stream reached the screen once
 * @property {() => any} info what the host said of the invitation (player/info)
 * @property {(args: any, transportIndex?: number, codec?: string, rejoin?: object) => Promise<void>} onJoin
 *           the leg again: a fallback, a rung, a step of the ladder, a rejoin
 * @property {() => void} refresh the leg is over: the join screen, or the app list
 * @property {(notice?: any) => void} renderEnded the owner ended the stream
 */

export const MoonlightApp = {
    // ── View instances persisted across overlays ─────────────────────────────
    state: 'loading',
    hostListView: null,
    streamView: null,
    settingsView: null,
    adminView: null,
    loginView: null,
    setupView: null,
    // The machine name in the header. Outlives every view — it belongs to the
    // shell, not to what is currently drawn inside it.
    instanceMenu: null,

    // ── HEVC fallback guard ─────────────────────────────────────────────────
    // Counts consecutive HEVC→H.264 fallback attempts to prevent infinite
    // re-launch loops. Reset to 0 each time the user initiates a new stream
    // (not a fallback). If H.264 also fails, stop falling back.
    _fallbackAttemptCount: 0,

    // performance.now() when the owner's current stream was launched; 0 when
    // none is running (see _noteSupportSession).
    _streamStartedAt: 0,

    // A TV on plain HTTP (issue #42): set once at startup, by _initPlainHttpTv.
    _plainHttpTv: false,

    // ── Navigation state (never destroyed by overlays) ──────────────────────
    _nav: {
        /** Always 'hosts' — the single main view */
        mainView: 'hosts',
        /** Reserved for future per-view state; currently unused */
        mainState: {},
        /** null | 'admin' | 'settings' | 'streaming' — current overlay */
        overlay: null,
        /**
         * Where the main view was scrolled when Settings or Admin covered it,
         * put back when it returns; null when no overlay covered it.
         */
        mainScrollTop: null,
    },

    async init() {
        console.log('[MW] Initializing MoonlightWeb...');
        bootMark('init');

        // A Stop the host refused for this browser's key: the app runs on, and
        // a PIN is what mends it (isLaunchKeyRefusal).
        BackendClient.onLaunchKeyRefused = () => this._showKeyRefused();

        // A stored HEVC becomes « Auto » once, before anything reads it
        // (util/CodecAuto.js).
        migrateStoredCodecToAuto();
        // Settings from before the presets get theirs, once: the defaults of
        // then become the default preset, anything chosen stays as it was
        // (util/StreamPreset.js).
        migrateStoredPreset();

        // Measure this screen's refresh rate now, and again whenever the
        // window may have changed screen, so a launch can tell the native
        // host without waiting for a measurement — see util/RefreshRate.js.
        // Not on the first-run wizard's plain-HTTP origin: it streams nothing
        // and keeps nothing, the measurement included.
        if (!onPlainLoopback()) startRefreshRateMonitor();

        // Before anything is on screen: the seal, whenever this page arrived
        // down a tunnel. The wait that follows is the connection being made and
        // the machine's identity being checked, and it happens on every open —
        // the cached interface removed the download, not the handshake.
        SecuringOverlay.show(pageCameThroughTunnel());

        // ── The connection to the host, when there is no route to it ────────
        // Reached at its own address — a LAN IP, localhost, a mesh VPN name —
        // this does nothing and returns false. Reached through the introduction
        // server, it is what every request below travels on, so it has to be up
        // before the first of them is made.
        try {
            // Up: this console can reach the host now, which it could not
            // when util/ClientLog.js first asked (debug mode, `[perf]` lines).
            if (await startTunnel((stage) => SecuringOverlay.stage(stage))) void refreshClientLog();
            bootMark('tunnel-up');
            // Closes the padlock and lifts the seal on its own schedule. Not
            // awaited: everything below renders behind it, so the moment it
            // holds costs the reveal and not the work.
            SecuringOverlay.finish();
        } catch (e) {
            SecuringOverlay.abort();
            // The page is on the rendezvous and the machine did not answer.
            // The bootstrap is the one place that can explain that and retry,
            // and it is where the address in the bar already points.
            console.error('[MW] The connection to the host failed:', e.message);
            if (tunnelHostId()) location.replace(bootstrapAddress());
            return;
        }

        // Mark iOS in CSS (UA sniff) — used to restore tick visibility on
        // the settings checkbox, where Safari's native tick is invisible.
        if (
            /iPhone|iPod|iPad/i.test(navigator.userAgent) ||
            (['MacIntel', 'Mac68K'].indexOf(navigator.platform) !== -1 && 'ontouchend' in document)
        ) {
            document.body.classList.add('ios');
        }

        // Block browser zoom on the app UI (allowed only on the stream surfaces).
        this._initZoomGuard();

        // ── Invited player (/p/<token> or /p) ──────────────────────────────
        // A guest has no account and no host list: their page is the join
        // screen and, after that, the stream. Handled before the auth check,
        // which would otherwise bounce them to a login they cannot pass.
        //
        // Two addresses, one page. Reached directly, the token is in the path.
        // Reached through the introduction server it is not, and cannot be — see
        // _initPlayerMode.
        //
        // A third spelling: the invitation exactly as the board hands it out,
        // `/<id>#t=<token>`, with only the domain swapped for one that reaches
        // this host directly (Tailscale Funnel, a Cloudflare tunnel, a domain of
        // one's own). Nothing in between reads that path here, so it is turned
        // into the direct form before anything else looks at the address — the
        // guest lands on the PIN screen, not on the owner's login.
        if (!pageCameThroughTunnel()) {
            const direct = window.location.pathname.match(/^\/[0-9a-z]{26}\/?$/i);
            const token = new URLSearchParams(window.location.hash.slice(1)).get('t');
            if (direct && token) history.replaceState(null, '', '/p/' + encodeURIComponent(token));
        }
        if (window.location.pathname === '/p' || window.location.pathname.startsWith('/p/')) {
            await this._initPlayerMode();
            return;
        }

        // iOS: pre-buffer the audio-session unlock element and authorize it on
        // the first user interaction, so the launch-click unlock reliably starts
        // it (a freshly-created <audio> can have its first .play() rejected).
        iosAudioUnlock.prime();

        // Reload the app if a newer build is deployed while it stays open.
        VersionGuard.start();

        // The admin page can rename this machine. When it does, the header above
        // it and the register behind that header are both out of date, and the
        // owner should see the name they just chose without reloading.
        window.addEventListener('mw-instance-renamed', (e) => {
            const name = /** @type {CustomEvent} */ (e).detail?.name;
            if (name) this._showInstanceName(name);
        });

        // ── Hide admin/settings buttons upfront for non-localhost ─────────
        // They will be revealed by _initNavButtons() if authenticated.
        this._hideNavButtonsConditionally();

        // ── A TV on plain HTTP (issue #42) ──────────────────────────────────
        // Listed in lan_http_clients, it reaches a short list of routes and
        // holds no HTTPS session: its own sign-in screen, then the hosts and
        // its stream. Any other browser on http:// gets the gate that reopens
        // the page on HTTPS, as before.
        if (window.location.protocol === 'http:' && (await this._initPlainHttpTv())) return;

        // ── Host key (#k=...) — the host machine's own entry points open the
        // page with one: spend it for a host-machine session BEFORE the auth
        // check.
        await this._redeemHostKey();

        // A page loaded on loopback STAYS on loopback. It used to move itself to
        // the public sub-domain, so that the host machine used the same address
        // as everyone else; everyone else now arrives through the rendezvous,
        // where local privilege is refused on purpose, and the sub-domain is
        // being retired. Loopback is the address that always works from here and
        // the only one that proves the browser runs on this machine.

        // ── Auth check: show login if remote and not authenticated ─────────
        const authOk = await this._checkAuth();
        bootMark('auth-checked', authOk ? 'signed in' : 'login shown');
        if (!authOk) return; // LoginView handles rendering, stop here
        await this._startSignedIn();
    },

    /**
     * The start of a signed-in page, once the auth check has passed: the setup
     * wizard when it is due, then the app itself.
     *
     * Plain HTTP on this machine's loopback is the first-run wizard's origin and
     * nothing else's (server/FirstRunLink.h). It keeps nothing, so it offers no
     * shortcut, and it does nothing but the wizard: no router, no control
     * channel, no housekeeping. Anything else there is the gate's link to HTTPS.
     */
    async _startSignedIn() {
        const plainLoopback = onPlainLoopback();
        // The page being made into a link's icon loaded the manifest written for
        // it just before the reload, key and all: left as it is, or a fresh key
        // would stand behind the one the icon carries. Any other page puts the
        // machine's own back (net/appIcon.js).
        if (!plainLoopback && !appIconMode()) this._offerHomeScreenHandoff();
        // A link that reaches an installed shortcut without a load (Android).
        // Not on the wizard's plain loopback, which follows no link.
        if (!plainLoopback && !this._stopWatchingAppLinks) {
            this._stopWatchingAppLinks = watchAppLinks((alias) => this._followAppLink(alias));
        }

        // ── First-run setup wizard (localhost only) ────────────────────────
        // macOS/Linux have no native installer, so the app hosts the setup
        // wizard. Windows reports setup_completed=true (its Inno Setup installer
        // owns provisioning), so the gate is a no-op there.
        const setupShown = await this._maybeShowSetup();
        if (setupShown) return; // SetupView handles rendering; continues on finish

        if (plainLoopback) {
            const main = document.getElementById('main-content');
            if (main) this._renderInsecureGate(main);
            return;
        }

        this._initNavButtons();
        this._initRouter();

        // Single-tab dedup: keep a control-channel WebSocket open so a second
        // app launch (Desktop shortcut) surfaces the admin page in THIS tab
        // instead of opening a duplicate.
        this._initControlChannel();

        // Background async housekeeping — never blocks the initial render.
        this._initAsync();
    },

    // =========================================================================
    // Control channel (single-tab dedup)
    // =========================================================================

    /**
     * Open a persistent WebSocket to the backend (proxied at /ws/control).
     * When the user clicks the Desktop shortcut while the app is already open,
     * the freshly-launched process asks the running backend to surface admin;
     * the backend broadcasts {"type":"focus-admin"} here, and this tab opens the
     * admin overlay + brings itself to the foreground — no duplicate tab.
     *
     * The host's own tab and nothing else: a relaunch happens on that machine,
     * and there is nothing to surface anywhere else — which is why the backend
     * refuses this path to a tunnel arrival outright, host key or not. Asking
     * _isHostMachine() rather than _isHostLocal() keeps a password-unlocked LAN
     * admin out of a socket that would only ever be refused to it, and the
     * tunnel test keeps the host's own tunnelled tab from reconnecting forever
     * against that refusal. Reconnects with capped exponential backoff so a
     * backend restart (or transient drop) re-establishes the channel.
     */
    _initControlChannel() {
        if (!this._isHostMachine() || pageCameThroughTunnel()) return;
        if (this._controlWs) return;

        const scheme = window.location.protocol === 'https:' ? 'wss' : 'ws';
        const url = `${scheme}://${window.location.host}/ws/control`;
        let backoff = 1000;

        const connect = () => {
            let ws;
            try {
                ws = new WebSocket(url);
            } catch (e) {
                console.warn('[MW] control channel: connect failed', e);
                this._controlReconnectTimer = setTimeout(connect, backoff);
                backoff = Math.min(backoff * 2, 30000);
                return;
            }
            this._controlWs = ws;
            ws.onopen = () => {
                backoff = 1000;
            };
            ws.onmessage = (ev) => {
                let msg;
                try {
                    msg = JSON.parse(ev.data);
                } catch {
                    return;
                }
                if (msg && msg.type === 'focus-admin') this._onFocusAdminRequest();
            };
            ws.onclose = () => {
                this._controlWs = null;
                this._controlReconnectTimer = setTimeout(connect, backoff);
                backoff = Math.min(backoff * 2, 30000);
            };
            ws.onerror = () => {
                try {
                    ws.close();
                } catch {
                    /* onclose handles reconnect */
                }
            };
        };
        connect();

        window.addEventListener('beforeunload', () => {
            if (this._controlReconnectTimer) clearTimeout(this._controlReconnectTimer);
            if (this._controlWs) {
                try {
                    this._controlWs.close();
                } catch {
                    /* tab is unloading anyway */
                }
            }
        });
    },

    /** Surface the admin overlay in response to a local relaunch. */
    _onFocusAdminRequest() {
        console.log('[MW] focus-admin requested by a new launch');
        try {
            window.focus();
        } catch {
            /* focus is best-effort; browsers may block cross-tab focus */
        }
        // Already on admin, or a stream is running (overlay open is blocked and
        // must not be disrupted) — nothing to navigate.
        if (this._nav.overlay === 'admin') return;
        this._openOverlay('admin');
    },

    // =========================================================================
    // A TV on plain HTTP (issue #42)
    // =========================================================================

    /**
     * A TV listed for plain HTTP: false for any other browser, which goes on
     * to the usual checks. Signed out, it shows its QR code and code until
     * someone lets it in, then starts again. Signed in, it gets the hosts and
     * nothing of the administration, the settings or the support link.
     * @returns {Promise<boolean>}
     */
    async _initPlainHttpTv() {
        const status = await lanHttpStatus();
        if (!status) return false;
        this._plainHttpTv = true;
        // Its console stays its own: the client log's routes are not a TV's.
        keepClientLogOff();
        this._hasAdminAccess = false;
        document.body.classList.add('plain-http-tv');
        for (const id of ['btn-admin', 'btn-settings', 'btn-bmc']) {
            const btn = document.getElementById(id);
            if (btn) btn.style.display = 'none';
        }
        if (!status.signed_in) {
            const main = document.getElementById('main-content');
            if (!main) return true;
            this.transition('login');
            // Its QR code once the encoder has come; its address as text otherwise.
            const qr = await qrDrawer();
            new TvSignInView(main, { onSignedIn: () => window.location.reload(), qr }).start();
            return true;
        }
        this._initRouter();
        // The PC's name and version in the header, which the stream's bar
        // repeats: the one part of _initAsync that is a TV's too.
        this._readServerIdentity();
        return true;
    },

    /** /api/health for the header alone, on a TV. Never holds the page up. */
    async _readServerIdentity() {
        try {
            this._showServerIdentity(await BackendClient.get('/api/health'), { alone: true });
        } catch (err) {
            console.warn('[MW] Server health check failed:', err);
        }
    },

    // =========================================================================
    // Invited player (/p/<token>)
    // =========================================================================

    /**
     * The whole app for a guest: the join screen, then the stream, then one of
     * the two dead ends (dead link, session ended by the owner). No session
     * cookie is ever involved — the PIN buys a cookie scoped to this one
     * invitation, and that is the guest's only credential.
     */
    async _initPlayerMode() {
        // The path first, the fragment second — the same order as the host
        // identifier, and for the same reason: what the address says out loud
        // beats what was carried across the handover.
        //
        // Direct or on the LAN, the invitation is /p/<token> and the token is
        // right there. Through the introduction server it is not: the path of
        // that address is spent naming this machine, and the token travels in
        // the fragment so that server never sees it. The page it lands on is
        // /p, and the token is beside it.
        const fromPath = window.location.pathname.startsWith('/p/')
            ? decodeURIComponent(window.location.pathname.slice('/p/'.length))
            : '';
        // Neither: somebody typed /p by hand. PlayerJoinView answers an empty
        // token with its dead-link screen, which is the honest reply.
        const token = fromPath || tunnelShareToken() || '';
        const container = document.getElementById('app');

        // A guest sees no app chrome at all.
        document.body.classList.add('player-mode');
        document.querySelectorAll('header, footer').forEach((el) => {
            /** @type {HTMLElement} */ (el).style.display = 'none';
        });

        // The guest's congestion ladder (issue #67, step 2), across the
        // relaunches of its leg: see stream/GuestLadder.js.
        /** @type {GuestLeg} */
        const leg = {
            token,
            ladder: new GuestLadder(),
            joined: null,
            info: () => view.info,
            onJoin: (args, transportIndex, codec, rejoin) =>
                this._runGuestLeg(leg, args, transportIndex, codec, rejoin),
            refresh: () => view.refresh(),
            renderEnded: (notice) => view.renderEnded(notice),
        };
        const view = new PlayerJoinView(container, token, leg.onJoin);

        await view.start();
    },

    /**
     * One leg of a guest's stream: the join, the view, and what follows it
     * (the transport chain, the H.264 fallback, the congestion ladder, the
     * rejoin after a crash, the end). An invitation's guest on /p/ and a
     * device that joined another device's stream (multi_session_enabled,
     * issue #68) both walk it; @p leg says which, and where each ends.
     * @param {GuestLeg} leg
     * @param {{height: number|'auto', screen: string|null, tv: boolean, gaming: boolean, touchScreen: boolean, padKey: string|null}} args
     * @param {number} [transportIndex]
     * @param {string} [codec]
     * @param {{reconnectOf?: string, rejoinOf?: string, ladder?: boolean, degrade?: number, aborted?: boolean}} [rejoin]
     */
    async _runGuestLeg(leg, args, transportIndex = 0, codec, rejoin = {}) {
        const { height, screen, tv, gaming, touchScreen, padKey } = args;
        // The guest's own Join starts the count of restarts after a
        // crash again (stream/CrashRelaunch.js), as the owner's launch,
        // and its ladder from the top.
        if (
            !rejoin.reconnectOf &&
            !rejoin.rejoinOf &&
            !rejoin.ladder &&
            transportIndex === 0 &&
            !codec
        ) {
            this._crashRelaunches = [];
            this._rejoins = [];
            leg.ladder.reset();
        }
        // Same question as the owner's launch, same one-minute memory:
        // a guest on a network that blocks UDP skips the UDP rungs.
        const udpBlocked = (await this._probeUdpCached()) === false;
        // A device that joined asks for its microphone as its own launches
        // would (its own settings); an invitation's guest has none to ask.
        const mic = !!leg.joined && micSupported() && micRequested(leg.joined.settings);
        const result = await BackendClient.playerJoin(
            leg.token,
            height,
            undefined,
            transportIndex,
            codec,
            udpBlocked,
            rejoin.reconnectOf,
            // What Auto is worked out from on the host (issue #67), the
            // ladder's step when this is one, and the stream taken back
            // after a cut.
            rejoin.ladder
                ? { screen, tv, degrade: rejoin.degrade }
                : { screen, tv, rejoinOf: rejoin.rejoinOf },
            mic,
        );
        // Asked and not taken (a level that only watches, the host's no…):
        // a line of the log with the host's reason, as for the owner.
        if (mic && result && result.mic === false) {
            console.info('[Mic] Not sent:', result.mic_why || '(no reason given)');
        }
        // Left from the veil while the rejoin was on its way.
        if (rejoin.aborted) {
            BackendClient.playerLeave().catch(() => {});
            return;
        }

        // A device that joined is signed in here: its app list waits under
        // the stream, as the owner's does. An invitation's guest leaves
        // its join screen, which the view replaces.
        if (leg.joined && !leg.live && this.state !== 'launching') {
            // Another page taken while the join was on its way.
            BackendClient.playerLeave().catch(() => {});
            iosAudioUnlock.release();
            if (this.hostListView) this.hostListView.clearLaunching();
            return;
        }
        const container = document.getElementById('app');
        // StreamView renders (and connects) from its constructor, so the
        // join screen has to be gone first. The veil of a rejoin after a
        // crash, or of a ladder's step, stays over the new stream until
        // its first frame.
        const veil =
            rejoin.reconnectOf || rejoin.rejoinOf || rejoin.ladder
                ? document.getElementById('stream-relaunch-loader')
                : null;
        if (!leg.joined) container.innerHTML = '';

        // The launch payload is the same shape as the owner's, so the whole
        // stream pipeline is reused verbatim — only the controls differ.
        const streamView = this._createStreamView(
            // The two comfort choices the join screen offered (a joined
            // device: its own settings). Everything else about the
            // pipeline was decided by the backend.
            { ...result, gamingMode: gaming === true },
            leg.joined
                ? leg.joined.host
                : { uuid: '', name: leg.info().machine_name, displayName: leg.info().machine_name },
            leg.joined
                ? // This device's own settings, as for its own streams: the
                  // video is the shared stream's, the rest is its own.
                  leg.joined.settings
                : {
                      // A guest gets no say over the pipeline: the backend fixed
                      // 60 fps, codec, bitrate and SDR. What is left is comfort.
                      show_performance_stats: false,
                      // Off, like the owner's default: the plain Canvas2D path
                      // is the fastest (see StreamView's renderer selection).
                      video_enhancement: 'off',
                      touch_screen: touchScreen === true,
                  },
            {
                sessionSlot: typeof result.slot === 'number' ? result.slot : 2,
                playerMode: true,
                // The owner's bar and settings, a guest's seat.
                joined: !!leg.joined,
                shareToken: leg.token,
                // One controller per invitation: the one picked on the
                // join screen, when the invitation allows a gamepad.
                gamepadAllowed: leg.info().permissions?.gamepad === true,
                keyboardMouseAllowed: leg.info().permissions?.keyboardMouse === true,
                padKey: padKey || null,
                // A joined device's on-screen controller follows its
                // settings, as the owner's does.
                ...(leg.joined
                    ? {}
                    : {
                          touchPad: { mode: guestTouchPadMode() },
                          onTouchPadMode: rememberGuestTouchPadMode,
                      }),
            },
        );
        this.streamView = streamView;
        if (veil) {
            container.appendChild(veil);
            this._holdRelaunchLoader(streamView);
        }
        // A joined device's stream is on: as the owner's launch, Back
        // leaves it for the app list (the guard below), and the list stops
        // asking its hosts meanwhile. Once, for the leg's first view.
        if (leg.joined && !leg.live) {
            leg.live = true;
            this._enterJoinedStream(leg);
        }

        // The guest walks the transport chain as the owner does: a rung
        // that never connects is replaced by the next one, in place,
        // instead of dropping them back on the join screen. One try per
        // rung — the backend holds the app session for the next one.
        const chain = Array.isArray(result.transport_chain) ? result.transport_chain : [];
        const at =
            typeof result.transport_index === 'number' ? result.transport_index : transportIndex;

        // The ladder the host sent, and the step this stream is on. A
        // native host has none: its governor follows the link itself.
        leg.ladder.adopt(result.native === true ? null : result.guest_ladder);
        if (leg.ladder.usable) {
            // One step to @p move: the toast first, as the owner's, then
            // this leg relaunched behind its last picture, on the same
            // rung and with the same cookie.
            const stepTo = async (move) => {
                const down = move.level > leg.ladder.level;
                (down ? Toast.warning : Toast.info)(t(move.toast.key, move.toast.params));
                const again = { ladder: true, degrade: move.level, aborted: false };
                const frame = await streamView.captureLastFrameAsync();
                if (this.streamView !== streamView || streamView._quitting) return;
                this._showRelaunchLoader(frame, {
                    stopLabel: leg.joined ? undefined : t('player.leave'),
                    onStop: () => {
                        again.aborted = true;
                        this._hideRelaunchLoader();
                        if (this.streamView) {
                            this.streamView.quit();
                            return;
                        }
                        BackendClient.playerLeave().catch(() => {});
                        leg.refresh();
                    },
                });
                streamView.onQuit = null;
                streamView.onConnectionFailed = null;
                streamView.onLinkLost = null;
                this.streamView = null;
                // Retired, not left: the next join replaces this worker.
                await streamView.quit({ silent: true, retire: true });
                try {
                    await leg.onJoin(args, at, codec, again);
                } catch (err) {
                    console.error('[MW] Guest ladder step failed:', err);
                    this._hideRelaunchLoader();
                    if (again.aborted) return;
                    // Its worker is still there: leaving frees the slot.
                    BackendClient.playerLeave().catch(() => {});
                    Toast.error(t('stream.streamDisconnected'));
                    leg.refresh();
                }
            };
            streamView.onCongestionSignal = () => leg.ladder.noteSignal(performance.now());
            streamView.onCongestion = () => {
                const move = leg.ladder.down(performance.now());
                if (move) stepTo(move);
            };
            // Back up once the link has been quiet long enough. Ends
            // with the view it was armed for.
            const climb = setInterval(() => {
                if (this.streamView !== streamView || streamView._quitting) {
                    clearInterval(climb);
                    return;
                }
                if (!streamView._firstFrameRendered) return;
                const move = leg.ladder.up(performance.now());
                if (move) {
                    clearInterval(climb);
                    stepTo(move);
                }
            }, 5000);
        }

        streamView.onQuit = () => {
            this.streamView = null;
            // This browser could not decode what the backend picked: back
            // in H.264, the guest's one fallback, on the transport that
            // just carried the frames. Without it a guest on a browser with
            // no HEVC decoder (Firefox, Chrome on Linux) never saw a frame.
            if (
                !codec &&
                streamView._codecFallbackRequested &&
                streamView._codecFallback?.codec === 'h264'
            ) {
                console.warn('[MW] Guest: codec fallback → H.264');
                // The guest loses 4:4:4 there as the owner does, and is
                // told the same way.
                if (streamView._yuv444) Toast.warning(t('launch.chroma444Fallback'));
                leg.onJoin(args, at, 'h264').catch((err) => {
                    console.error('[MW] Guest codec fallback failed:', err);
                    leg.refresh();
                });
                return;
            }
            // Back to the join screen: the invitation outlives the stream.
            // A joined device goes back to its app list instead (leg).
            if (streamView._sessionEndedByOwner) leg.renderEnded(streamView._sessionEndNotice);
            else leg.refresh();
        };
        streamView.onConnectionFailed = async (reason) => {
            const next = this._guestNextRung(reason, at, chain);
            if (next === null) {
                console.error(`[MW] Guest: ${chain[at] || '?'} failed (${reason})`);
                streamView.quit();
                return;
            }
            console.warn(`[MW] Guest: ${chain[at]} failed (${reason}) — trying ${chain[next]}`);
            Toast.warning(
                t('transport.connectFailed', {
                    from: this._transportLabel(chain[at]),
                    to: this._transportLabel(chain[next]),
                }),
            );
            streamView.onQuit = null;
            this.streamView = null;
            await streamView.quit({ silent: true, retire: true });
            try {
                await leg.onJoin(args, next, codec);
            } catch (err) {
                console.error('[MW] Guest relaunch failed:', err);
                leg.refresh();
            }
        };
        // The link went quiet: the same question, early (_onLiveLinkStall).
        streamView.onLinkStall = async () => {
            if (!streamView.streamId) return;
            const state = await BackendClient.playerStreamState(streamView.streamId);
            if (state === 'crashed' && this.streamView === streamView)
                streamView._handOffLinkLoss();
        };
        // The link went once connected. As the owner's (_onLiveLinkLost):
        // a worker that crashed under it is rejoined behind the veil, on
        // the same rung and with the same cookie; a network cut is waited
        // out under the same veil and the stream taken back once the
        // network answers (stream/LinkRejoin.js); anything else ends as
        // it always has.
        const gone = () =>
            this.streamView !== streamView ||
            streamView._quitting ||
            streamView._manualQuitting ||
            streamView._takenOver;
        /** The veil over the last picture; its button is Leave (or Stop). */
        const showVeil = async (again) => {
            const frame = await streamView.captureLastFrameAsync().catch(() => null);
            this._showRelaunchLoader(frame, {
                reconnecting: true,
                stopLabel: leg.joined ? undefined : t('player.leave'),
                onStop: () => {
                    again.aborted = true;
                    this._hideRelaunchLoader();
                    // Back already, under the veil until its first
                    // frame, or still waiting on the old one: its own
                    // Leave, which ends where the leg does (the join
                    // screen, or the app list).
                    if (this.streamView) {
                        this.streamView.quit();
                        return;
                    }
                    BackendClient.playerLeave().catch(() => {});
                    leg.refresh();
                },
            });
        };
        streamView.onLinkLost = async () => {
            let state = streamView.streamId
                ? await settledStreamState(() =>
                      BackendClient.playerStreamState(streamView.streamId),
                  )
                : 'unknown';
            if (gone()) return;
            /** @type {{reconnectOf?: string, rejoinOf?: string, aborted: boolean}} */
            let again = { rejoinOf: streamView.streamId, aborted: false };
            if (streamView.streamId && shouldTryRejoin(state, this._rejoins, Date.now())) {
                this._rejoins = recordRejoin(this._rejoins, Date.now());
                console.warn('[MW] Guest: the link went: waiting for the network');
                await showVeil(again);
                state = await waitToRejoin({
                    ask: () => BackendClient.playerStreamState(streamView.streamId),
                    cancelled: () => again.aborted || this.streamView !== streamView,
                });
                if (state === 'cancelled' || again.aborted) return;
                if (gone()) {
                    this._hideRelaunchLoader();
                    return;
                }
                if (state !== 'rejoin') {
                    // A crash heard meanwhile goes the crash's way below.
                    console.warn(`[MW] Guest: no stream to take back after the cut (${state})`);
                    this._hideRelaunchLoader();
                }
            }
            if (state !== 'rejoin') {
                const now = Date.now();
                if (!shouldRelaunchAfterCrash(state, this._crashRelaunches, now)) {
                    if (state === 'crashed')
                        console.warn('[MW] Guest: the stream worker crashed again — leaving');
                    streamView._linkLostDefault();
                    return;
                }
                this._crashRelaunches = recordCrashRelaunch(this._crashRelaunches, now);
                console.warn('[MW] Guest: the stream worker on the host crashed — rejoining');
                again = { reconnectOf: streamView.streamId, aborted: false };
                await showVeil(again);
            } else {
                console.info('[MW] Guest: the network is back, taking the stream back');
            }
            streamView.onQuit = null;
            streamView.onConnectionFailed = null;
            this.streamView = null;
            // Closed here only: its worker is gone, and a Leave now
            // would free the slot the rejoin comes back to.
            await streamView.quit({ silent: true, retire: true, takenOver: true });
            try {
                await leg.onJoin(args, at, codec, again);
            } catch (err) {
                console.error('[MW] Guest rejoin failed:', err);
                this._hideRelaunchLoader();
                if (again.aborted) return;
                Toast.error(t('stream.streamDisconnected'));
                leg.refresh();
            }
        };
    },

    // =========================================================================
    // History API Router
    // =========================================================================

    /** Prefix for overlay guard states — used to distinguish from main views */
    _GUARD_PREFIX: 'overlay::',

    /**
     * History API router:
     *   - popstate: if overlay is open → close it and consume the guard entry.
     *               Otherwise, navigate to the main view from the state.
     *   - Initial route: reads pathname. Only "/" and "/admin" survive refresh.
     */
    _initRouter() {
        window.addEventListener('popstate', () => {
            // The event's `state` is deliberately not read: there is only one
            // main view and both branches below reset it unconditionally.

            // ── Overlay guard was popped — close overlay, restore main view ──
            if (this._nav.overlay) {
                if (this._nav.overlay === 'streaming') {
                    if (this.streamView) {
                        if (!this.streamView._quitting) {
                            this.streamView.quit();
                        }
                        this.streamView = null;
                    }
                    this._nav.overlay = null;
                } else {
                    this._closeOverlay();
                }

                // Restore the (only) main view revealed by popping the guard.
                this._setMainView('hosts', {});
                return;
            }

            // ── Normal main-view navigation ──────────────────────────────────
            this._navigateToMainView();
        });

        // ── Initial route ──────────────────────────────────────────────────
        const path = window.location.pathname;
        let mainView, mainState, initialOverlay;
        // Deep link from the tray's "Streaming (n)" entry: the admin page, at
        // its sessions table. A path rather than a hash because the entry may
        // travel over the internet link, whose fragment already carries the
        // single-use host key.
        const overlayOptions = path === '/sessions' ? { scrollTo: 'sessions' } : undefined;
        // A device's QR code: /pair-<request>, read here once the page is signed
        // in (a PIN typed on the way included), then put to the administrator
        // over the hosts view. Anyone else is told it is the administrator's.
        const pairRequest = pairRequestFromPath(path);
        // A TV's QR code (issue #42): /tv-pair-<request>, over HTTPS, for the
        // administrator to let a TV on plain HTTP in.
        const tvPairRequest = tvPairRequestFromPath(path);

        if ((path === '/admin' || path === '/sessions') && this._canReachAdmin()) {
            // Admin survives refresh — shown as overlay on hosts. Admins only:
            // a remote session landing on /admin is sent to the hosts view
            // (unless it may unlock, in which case AdminView asks for the
            // password).
            mainView = 'hosts';
            mainState = { view: 'hosts' };
            initialOverlay = 'admin';
        } else {
            // All other paths → hosts (including apps, settings, streaming)
            mainView = 'hosts';
            mainState = { view: 'hosts' };
        }

        history.replaceState(mainState, '', initialOverlay === 'admin' ? '/admin' : '/');

        this._nav.mainView = mainView;
        this._nav.mainState = mainState;
        this._renderMainView();

        if (initialOverlay) {
            this._openOverlay(initialOverlay, overlayOptions);
        }
        if (pairRequest) openPairApprove(pairRequest);
        if (tvPairRequest) openTvPairApprove(tvPairRequest);
    },

    // =========================================================================
    // Main View Management
    // =========================================================================

    /**
     * Navigate to the main (hosts) view, cleaning up any overlay first.
     * Called from the popstate handler and showHostList.
     */
    _navigateToMainView() {
        // Close any open overlay before switching main view
        this._closeOverlay();
        this._setMainView('hosts', {});
    },

    /**
     * Set the main view (hosts) and render it into #main-content.
     * Destroys the previous main view and all overlays.
     * Also fixes the URL if an overlay left it at /admin or /settings.
     */
    _setMainView(view, state) {
        this._closeOverlay();
        this._destroyMainViews();

        this._nav.mainView = 'hosts';
        this._nav.mainState = {};

        const main = document.getElementById('main-content');
        if (!main) return;

        this._renderHosts(main);

        // Back from Settings or Admin: where the hosts view was, not where the
        // overlay was left — both scroll the same element.
        const top = this._nav.mainScrollTop;
        this._nav.mainScrollTop = null;
        if (top !== null) restoreScroll(mainScroller(main), top);

        // Fix URL if an overlay left it at /admin or /settings.
        if (window.location.pathname === '/admin' || window.location.pathname === '/settings') {
            history.replaceState({ view: 'hosts' }, '', '/');
        }
    },

    /**
     * Render the hosts view without pushing history or altering _nav.
     * Used by _initRouter and the popstate → _setMainView chain.
     */
    _renderMainView() {
        this._destroyMainViews();
        const main = document.getElementById('main-content');
        if (!main) return;
        this._renderHosts(main);
    },

    /** Build and start the HostListView, wiring app launches. */
    _renderHosts(main) {
        this.transition('host_list');
        this._updateNavHighlight('hosts');

        // Streaming needs a trusted TLS origin: the signaling WebSocket is wss://,
        // which a plain-HTTP page can't open against the self-signed localhost
        // cert (the browser never prompts for a WS cert — it just fails). The
        // loopback entry points open over http:// to dodge the cert warning /
        // Firefox blank page, so when we're on http:// show a gate that switches
        // to HTTPS instead of an unusable host list.
        if (window.location.protocol === 'http:' && !this._plainHttpTv) {
            this._renderInsecureGate(main);
            return;
        }

        this.hostListView = new HostListView(main, { plainHttp: this._plainHttpTv === true });
        this.hostListView.onLaunchApp = (host, app) => this.launchApp(host, app);
        this.hostListView.onAppLink = (host, app) => this._shareAppLink(host, app);
        this.hostListView.memoryKey = currentInstanceRef(tunnelHostId()).id;
        this.hostListView.canAdminister = !!this._hasAdminAccess;
        bootMark('host-page');
        this.hostListView.start();
        // A TV on plain HTTP: none of the banners below are its to read, and
        // their routes are not open to it.
        if (this._plainHttpTv) return;

        // The page being made into a link's icon says so, until Done.
        const icon = appIconMode();
        if (icon) this._showAppIcon(icon);

        // A link straight to one app (issue #63) this page was opened with:
        // served once, by pressing that app's card.
        const appLink = pendingAppLink();
        if (appLink) this._serveAppLink(appLink);

        // Tell the user how OTHER PCs reach this server (host machine), and —
        // on every machine — what is missing or better than the address they
        // are reading this page on.
        this._mountHostsBanners();

        // And, on the host machine only, say so when a controller has no driver
        // to reach the games through. The server decides who may be offered the
        // install; the check here only spares everyone else a pointless request.
        if (this._isHostMachine() && !BackendClient.adminLocked) {
            GamepadDriverNotice.mount(document.getElementById('view-hosts'));
        }
    },

    /**
     * Requirement: opened over http:// → hide the hosts and show a button that
     * reopens the app on the secure HTTPS origin (needed for streaming).
     */
    async _renderInsecureGate(main) {
        main.innerHTML = `
            <div class="insecure-gate" id="view-hosts">
                <div class="insecure-gate-icon" role="img" aria-hidden="true">\u{1F512}</div>
                <h2>${t('secure.title')}</h2>
                <p>${t('secure.explain')}</p>
                <button class="btn btn-neutral" id="btn-open-secure">${t('secure.openSecure')}</button>
            </div>`;

        // Build the HTTPS URL for this host (needs the HTTPS port).
        let httpsPort = 443;
        try {
            const admin = await BackendClient.getAdminSettings();
            httpsPort = admin.https_port || 443;
        } catch (err) {
            console.warn('[MW] Could not read HTTPS port for secure gate:', err);
        }
        const port = httpsPort !== 443 ? ':' + httpsPort : '';
        const url = 'https://' + window.location.hostname + port + '/';
        const btn = main.querySelector('#btn-open-secure');
        if (btn) btn.addEventListener('click', () => (window.location.href = url));
    },

    /**
     * Best-effort: resolve the URL other devices use to reach this server.
     *   - A claimed rendezvous address, while Internet Access is on → that,
     *     whoever is asking. It is the one address that works from the next room
     *     and from another country, and it is served under a certificate the
     *     browser already trusts. The identity survives the switch being turned
     *     off, so the check is on the switch and not on the address: naming an
     *     entrance nobody is holding open is worse than naming none.
     *   - Legacy sub-domain (Internet Access active, pre-retirement instance) →
     *     the public domain URL, with the external (router-side) port.
     *   - Otherwise → the LAN IP URL (with local HTTPS port).
     *
     * The order is the one AdminView and the share links already use, and for
     * the same reason: two live addresses for one machine is an invitation to
     * hand out the one that stops renewing in January 2027. The sub-domain is
     * only offered while there is nothing better.
     *
     * `remote` says whether the address reaches beyond this LAN — callers use it
     * instead of re-deriving "is this just the LAN IP" from the parts.
     *
     * Returns { url, remote, rendezvousUrl, rendezvousOnline, domain, localIp,
     * httpsPort, extPort, upnpAvailable, internetActive } or null on failure
     * (url may be '' when nothing is known).
     * Callable from any machine: a LAN browser gets the rendezvous address and
     * nothing else, a remote one gets neither and lands on `url === ''`.
     */
    async _computeRemoteAccessUrls() {
        let httpsPort = 443;
        let extPort = 443;
        let domain = '';
        let localIp = '';
        let upnpAvailable = false;
        let internetActive = false;
        let rendezvousUrl = '';
        let rendezvousOnline = false;
        try {
            // Settled, not all: the internet status is what every caller needs,
            // and the admin settings only supply a port fallback. Failing the
            // whole answer because a non-admin browser was refused the second
            // one would cost that browser both hosts-page banners.
            const [adminRes, status] = await Promise.all([
                BackendClient.getAdminSettings().catch((err) => {
                    console.warn('[MW] Could not read admin settings:', err);
                    return null;
                }),
                BackendClient.getInternetStatus(),
            ]);
            httpsPort = (adminRes && adminRes.https_port) || 443;
            domain = status.domain || '';
            localIp = status.local_ip || '';
            extPort = status.external_https_port || httpsPort;
            upnpAvailable = !!status.upnp_available;
            internetActive = !!status.active && !!status.internet_access_enabled;
            // Redacted for anything but a loopback caller or a browser sitting
            // on this LAN (it carries this instance's permanent identifier) —
            // see the route. A remote session falls through to the LAN IP below,
            // the address it is already reading this page on.
            rendezvousUrl = (status.rendezvous && status.rendezvous.url) || '';
            rendezvousOnline = !!(status.rendezvous && status.rendezvous.online);
        } catch (err) {
            console.warn('[MW] Could not read remote-access info:', err);
            return null;
        }

        let url = '';
        let remote = false;
        if (rendezvousUrl && internetActive) {
            // Not gated on the LINE being up: a line that dropped comes back on
            // its own, the address is still the right one, and callers say so
            // from `rendezvousOnline`. The switch is another matter — see above.
            url = rendezvousUrl;
            remote = true;
        } else if (internetActive && domain) {
            url = 'https://' + domain + (extPort !== 443 ? ':' + extPort : '');
            remote = true;
        } else if (localIp) {
            url = 'https://' + localIp + (httpsPort !== 443 ? ':' + httpsPort : '');
        }
        return {
            url,
            remote,
            rendezvousUrl,
            rendezvousOnline,
            domain,
            localIp,
            httpsPort,
            extPort,
            upnpAvailable,
            internetActive,
        };
    },

    /**
     * Put the informative banners at the top of the hosts page, in order:
     *
     *   1. "Other computers can connect at …" — host machine only. That
     *      sentence is worth reading on the machine itself and nowhere else: a
     *      LAN admin holding the password is already one of those other
     *      devices, and would be told the address of the page it is reading.
     *   2. The address hint — on every machine. Either "nothing outside this
     *      network reaches this server, turn Internet Access on", or, once it
     *      is on and this browser came in on the LAN address anyway, the public
     *      address that works from anywhere.
     *
     * One status fetch for both, and both mounted together so their order on
     * screen never depends on which request answered first.
     * Best-effort throughout: a failed status read leaves the page bannerless.
     */
    async _mountHostsBanners() {
        const info = await this._computeRemoteAccessUrls();
        if (!info) return;

        const view = document.getElementById('view-hosts');
        if (!view || view.querySelector('.remote-access-banner')) return;

        const banners = [];
        const showRemote = this._isHostMachine() && !!info.url;
        if (showRemote) banners.push(this._buildRemoteAccessBanner(info));
        const hint = this._buildAddressHintBanner(info, showRemote ? info.url : '');
        if (hint) banners.push(hint);
        if (!banners.length) return;

        const frag = document.createDocumentFragment();
        for (const b of banners) frag.appendChild(b);
        view.insertBefore(frag, view.firstChild);

        const enableLink = view.querySelector('#banner-enable-internet');
        if (enableLink) {
            enableLink.addEventListener('click', (e) => {
                e.preventDefault();
                this._openOverlay('admin', { scrollTo: 'internet' });
            });
        }
    },

    /** A banner box: the globe, then whatever HTML the caller composed. */
    _buildBanner(bodyHtml) {
        const banner = document.createElement('div');
        banner.className = 'remote-access-banner';
        banner.innerHTML = `<span class="remote-access-icon" aria-hidden="true">\u{1F310}</span>
            <span>${bodyHtml}</span>`;
        return banner;
    },

    /**
     * "Other computers can connect to this server at: <url>" — one address,
     * picked by _computeRemoteAccessUrls (rendezvous → legacy sub-domain → LAN).
     */
    _buildRemoteAccessBanner(info) {
        let bodyHtml = `${t('hosts.remoteAccess')} ${linkHtml(info.url)}`;
        // A held connection, not a published record: while it is down the
        // address is correct and answers to nobody. Saying so beats showing a
        // link that silently fails — but only about the address on screen. With
        // Internet Access off the line is down by definition and we are showing
        // the LAN IP, which is unaffected; the second box explains that case.
        if (info.url === info.rendezvousUrl && !info.rendezvousOnline) {
            bodyHtml += `<br><span class="banner-internet-hint">${escapeHtml(
                t('admin.rendezvousOffline'),
            )}</span>`;
        }
        return this._buildBanner(bodyHtml);
    },

    /**
     * The second box, and the only one a machine other than the host gets.
     *
     * Internet Access off → say so and point at the switch. Someone who clicked
     * past the installer's checkbox has no way of knowing what they turned down;
     * all they see is a server that works at home and nowhere else, which looks
     * like a broken product rather than a setting.
     *
     * Internet Access on, but this page was opened on the LAN address → name
     * the public address instead. We do not redirect there: a LAN session that
     * works right now would be sent through the introduction server, and it
     * would break outright whenever that line is down (or when the machine is
     * deliberately being used offline). Naming the address leaves the choice
     * where it belongs, and the link carries the browser over in one click.
     *
     * `shownUrl` is the address the banner above is already displaying, if any.
     * Returns an element, or null when there is nothing useful to say — the page
     * is already on the public address, or that banner just named it. The host
     * reading its own server on its LAN IP is the case that needs the second
     * test: it is the host machine (so it gets the first banner) AND it is not
     * on the public address (so it qualifies for this one), and without this it
     * would be told the same URL twice, one line apart.
     */
    _buildAddressHintBanner(info, shownUrl) {
        const hostname = window.location.hostname;

        if (!info.internetActive) {
            // Booth mode (--noadmin): nobody here can turn it on, so the
            // pointer at the admin page has nowhere to lead.
            if (BackendClient.adminLocked) return null;
            // The action is a clause of the sentence, not a second copy of it
            // bolted on the end. Built by escaping the whole translated line
            // first and putting the anchor back at a marker no escape touches,
            // so a locale string still cannot carry markup of its own.
            const MARK = '@@LINK@@';
            const label = escapeHtml(t('hosts.enableInternetLink'));
            // Only make it a link for a browser that may open the admin page at
            // all; on any other machine the clause stays plain text and the
            // sentence still says where the setting lives.
            const action = this._canReachAdmin()
                ? `<a href="#" id="banner-enable-internet" class="consent-highlight">${label}</a>`
                : label;
            const sentence = escapeHtml(
                t('hosts.internetDisabledHint', { domain: ourStunHost(), link: MARK }),
            );
            return this._buildBanner(sentence.replace(MARK, action));
        }

        if (!info.rendezvousUrl || shownUrl === info.rendezvousUrl) return null;
        // Already there — arrived through the tunnel, or typed the address.
        if (pageCameThroughTunnel()) return null;
        try {
            if (new URL(info.rendezvousUrl).hostname === hostname) return null;
        } catch (_e) {
            /* unparseable address — treat it as "not where we are" */
        }

        let bodyHtml = `${t('hosts.alsoReachableHint')} ${linkHtml(info.rendezvousUrl)}`;
        if (!info.rendezvousOnline) {
            bodyHtml += `<br><span class="banner-internet-hint">${escapeHtml(
                t('admin.rendezvousOffline'),
            )}</span>`;
        }
        return this._buildBanner(bodyHtml);
    },

    // =========================================================================
    // Overlay Management
    // =========================================================================

    /**
     * Open an overlay (admin, settings) in #main-content, replacing the
     * current main view.  Pushes (or replaces) a guard state so pressing
     * Back closes the overlay and restores the underlying main view.
     *
     * When switching overlays (e.g. settings → admin), the old guard is
     * replaced via replaceState so a single Back returns to the main view.
     *
     * @param {string} type - 'admin' | 'settings'
     * @param {object} [options] - forwarded to the overlay view (e.g.
     *                             { scrollTo: 'internet' } for AdminView)
     */
    _openOverlay(type, options) {
        // Admin is for the host machine and for LAN machines holding the remote
        // admin password (AdminView re-checks server-side data too).
        if (type === 'admin' && !this._canReachAdmin()) {
            console.warn('[MW] Admin overlay blocked: no admin access');
            return;
        }

        // ── Streaming has absolute priority ────────────────────────────────
        // Never let admin/settings open on top of (or under) an active or
        // launching stream — it corrupts the overlay/history state and the
        // view would pop up when the stream ends.
        if (
            this._nav.overlay === 'streaming' ||
            this.streamView ||
            this.state === 'launching' ||
            this.state === 'streaming'
        ) {
            console.warn('[MW] Overlay "' + type + '" blocked: streaming in progress');
            return;
        }

        const switching = !!this._nav.overlay;

        if (switching) {
            // Switching overlays: destroy the old one, replace guard state
            this._destroyOverlayViews();
        } else {
            // Opening on top of a main view: save main view state for restoration.
            // Its scroll first, while its content is still there to hold it:
            // the overlay renders into the same scroller (util/mainScroll.js).
            const scroller = mainScroller(document.getElementById('main-content'));
            this._nav.mainScrollTop = scroller ? scroller.scrollTop : null;
            if (this.hostListView && typeof this.hostListView.stop === 'function') {
                this.hostListView.stop();
            }
            this._destroyMainViews();
        }

        this._nav.overlay = type;

        const main = document.getElementById('main-content');
        if (!main) return;
        main.innerHTML = '';
        // An overlay starts at its top, whatever was scrolled before it.
        restoreScroll(mainScroller(main), 0);

        const guardState = {
            view: this._GUARD_PREFIX + type,
            mainView: this._nav.mainView,
            hostUuid: this._nav.mainState.hostUuid,
            hostDisplayName: this._nav.mainState.hostDisplayName,
        };

        const url = '/' + type;
        if (switching) {
            history.replaceState(guardState, '', url);
        } else {
            history.pushState(guardState, '', url);
        }

        if (type === 'admin') {
            this.transition('admin');
            this.adminView = new AdminView(main, () => history.back(), options);
            this.adminView.start();
            this._updateNavHighlight('admin');
        } else {
            this.transition('settings');
            this.settingsView = new SettingsView(main, () => history.back());
            this.settingsView.start();
            this._updateNavHighlight('settings');
        }
    },

    /**
     * Close the current overlay (admin/settings) and destroy its view.
     * Does NOT restore the main view — callers (popstate handler, button
     * handlers) are responsible for restoring the main view afterwards.
     */
    _closeOverlay() {
        if (!this._nav.overlay) return;

        if (this._nav.overlay === 'streaming') {
            console.warn(
                '[MW] _closeOverlay called with streaming overlay — use popstate or Stop button',
            );
            return;
        }

        this._nav.overlay = null;
        this._destroyOverlayViews();

        // Clear main content (caller will re-render the appropriate view)
        const main = document.getElementById('main-content');
        if (main) main.innerHTML = '';

        this._updateNavHighlight(null);
    },

    /** Destroy admin/settings overlay views. */
    _destroyOverlayViews() {
        if (this.adminView) {
            this.adminView.destroy();
            this.adminView = null;
        }
        if (this.settingsView) {
            this.settingsView.destroy();
            this.settingsView = null;
        }
    },

    // =========================================================================
    // Non-blocking async setup
    // =========================================================================

    async _initAsync() {
        try {
            const health = await BackendClient.get('/api/health');
            console.log('[MW] Server:', health);
            this._showServerIdentity(health);
        } catch (err) {
            console.warn('[MW] Server health check failed:', err);
        }

        // No statistics question is put here, on purpose. The census carries no
        // field that identifies anyone, so what is owed is the disclosure and a
        // way to refuse, and both live on the Settings page. A consent banner
        // for data that identifies no one teaches people to click past the ones
        // that matter. The consent machinery is still in place, unasked, for
        // the day a field needs it — see AppSettings.h.
    },

    /**
     * The header's version and machine name, from /api/health's answer: what
     * the stream's bar repeats while the header is hidden.
     *
     * @param {{version?: string, name?: string} | null} health
     * @param {{alone?: boolean}} [opts] see _showInstanceName
     */
    _showServerIdentity(health, { alone = false } = {}) {
        // Reflect the real backend version in the header. The HTML ships an
        // empty, hidden placeholder so we never flash a stale/wrong number:
        // the tag stays invisible until the real version arrives here.
        if (health && health.version) {
            const versionEl = /** @type {HTMLElement} */ (
                document.querySelector('.app-header .version')
            );
            if (versionEl) {
                versionEl.textContent = 'v' + health.version;
                versionEl.hidden = false;
            }
        }
        // The name this machine calls itself, from the same answer. Written
        // to the register first and drawn from it second, so the menu
        // includes the machine it is being drawn on — and so a machine
        // renamed in its admin page is renamed in this browser's menu the
        // next time the browser visits it, which is the only moment the new
        // name can be learned.
        if (health && health.name) this._showInstanceName(health.name, { alone });
    },

    /**
     * Put this machine's name in the header, and make it a menu if there is
     * anywhere to go.
     *
     * Both steps in one place because the order matters: the register is
     * written before the menu is drawn, so the machine on screen appears in its
     * own list — ticked — rather than being the one entry missing from it.
     *
     * @param {string} name
     * @param {{alone?: boolean}} [opts] alone: the name and nothing else, for a
     *        TV on plain HTTP — no menu of machines it could not open from there,
     *        and nothing written to its register.
     */
    _showInstanceName(name, { alone = false } = {}) {
        const mount = document.getElementById('instance-menu');
        if (!mount) return;

        const ref = currentInstanceRef(tunnelHostId());
        if (!alone) rememberInstance({ ...ref, name });

        if (!this.instanceMenu) this.instanceMenu = new InstanceMenu(mount);
        this.instanceMenu.render(ref.id, name, alone ? [] : undefined);
    },

    // =========================================================================
    // Auth Check
    // =========================================================================

    /**
     * Check if the remote visitor is authenticated.
     * Shows LoginView if not authenticated and not on localhost.
     * Returns true if the app should continue initializing, false otherwise.
     */
    /**
     * Redeem the host key this page was opened with, if it was opened with one.
     *
     * It says "the browser asking is running on the host machine", and the
     * backend answers with a session flagged as the host's — admin access,
     * without the peer address having to be loopback. It rides in the fragment
     * of the link (`#k=`), the one part of a URL a browser never sends to the
     * server it fetched the page from, on two kinds of link:
     *
     *   this machine's own address (the tray, a launch, the installer's last
     *           page).
     *   a rendezvous link. The introduction server sees which machine is
     *           wanted and not the key to it. This is how the owner gets an
     *           admin page under a certificate the browser already trusts,
     *           instead of accepting a warning on loopback.
     *
     * Either way the key left the address as the page loaded, before anything
     * else ran (net/linkKey.js), and is spent here. Single-use at the far end:
     * the host spends the key as it recognises it.
     *
     * On a rendezvous link it is kept until the host has ANSWERED, not
     * forgotten as it is sent: a page that goes back through the bootstrap
     * while the request is in flight — the connection dropped, a busy machine
     * — starts over from the address it leaves for, and an address without
     * the key is a PIN screen. So until the host has said yes or no, a page
     * that leaves takes the key along (bootstrapAddress, reloadPage); a
     * request that never got an answer leaves it for the next attempt to
     * spend. A page the host serves itself has no bootstrap to go back
     * through: a request that never got an answer there costs a click on the
     * icon again.
     */
    async _redeemHostKey() {
        const link = takeLinkKey();
        if (!link) return;
        // The first-run wizard's plain-HTTP origin keeps nothing and binds
        // nothing: a key that reached it anyway (no link of ours carries one
        // there) is off the address already, and is dropped unspent.
        if (onPlainLoopback()) {
            forgetLinkKey();
            return;
        }
        const { key: raw, direct } = link;

        let answered = false;
        const handoff = unpackHandoffKeys(raw);
        if (isHomeScreenHandoff(handoff)) {
            // Not the host key: the keys a home-screen shortcut was made with
            // (see _offerHomeScreenHandoff). Same fragment, same single use,
            // an ordinary session at the end of each.
            answered = await this._redeemHomeScreenKeys(handoff, direct);
        } else {
            try {
                await BackendClient.redeemHostKey(raw, { direct });
                answered = true;
                console.log('[MW] Host key redeemed — host-machine session granted');
            } catch (err) {
                // The host's own answer ends it; anything else is the request
                // not arriving, and the key is still worth carrying.
                answered = hostAnswered(err, direct);
                console.warn('[MW] Host key redemption failed:', err);
            }
        }
        // The host has said yes or no: nothing takes the key along any more.
        if (answered) forgetLinkKey();
    },

    /**
     * A home-screen shortcut's first start: spend the key of this machine
     * here, and the keys of the other machines on a line to each of them.
     *
     * Every launch of the shortcut starts from the same address and carries
     * every key again, so a key that has had its answer — a session, or a
     * refusal — is remembered and not sent a second time: sent back spent, it
     * would count against the abuse guard like a wrong PIN, launch after
     * launch. The other machines are done when they are done; nothing on
     * screen waits for them, and one that is off keeps its key for a later
     * launch, within the key's life.
     *
     * Resolves true once this machine has answered (or had already): from
     * then on nothing takes the key along. `direct` says the page is one the
     * host serves itself (see hostAnswered).
     */
    async _redeemHomeScreenKeys({ own, others }, direct) {
        let answered = !own || (await isHandoffKeySpent(own));
        if (!answered) {
            try {
                const resp = await BackendClient.redeemHomeScreenKey(
                    own,
                    `${LoginView.suggestedMachineName()} (home screen)`,
                );
                answered = true;
                importInstances(resp?.instances);
                console.log('[MW] Home-screen key redeemed — signed in without a PIN');
            } catch (err) {
                answered = hostAnswered(err, direct);
                console.warn('[MW] Home-screen key redemption failed:', err);
            }
            if (answered) await markHandoffKeySpent(own);
        }
        // The other machines' keys a shortcut of before v0.4.1 carries are left
        // unspent: this page no longer opens a line to another machine with
        // that machine's key (R1). Each asks its PIN the first time the
        // shortcut opens it, and the keys die on their own within a day.
        if (others.length)
            console.log(
                `[MW] ${others.length} other machine(s) in this shortcut: their PIN is asked there`,
            );
        return answered;
    },

    /**
     * Get this signed-in page ready to become a home-screen shortcut.
     *
     * A shortcut runs in a storage of its own, so everything it should start
     * with has to leave with the one thing Safari gives it: the address in the
     * manifest. The host writes a single-use key into that address for a
     * signed-in session (/api/app/web-manifest), for this machine only: the
     * shortcut asks another machine's PIN the first time it opens it. This
     * browser's list of machines stays in the browser (the bootstrap's tunnel.js
     * answers that request for the applications of before), so the shortcut's
     * menu fills as it is used.
     *
     * All best-effort. The manifest with the key is fetched and written over the
     * copy the service worker holds — the phone reads
     * the manifest while its share sheet is up, with this page's scripts
     * paused behind it, so a request the worker would send to this page waits
     * out the worker's timeout and the shortcut is made with nothing; the
     * worker's cache answers on its own. Last, the manifest link is pointed at
     * a fresh URL, because the browser read it when the page loaded — before
     * the PIN, on a first visit — and that copy carries no key. The shortcut's
     * name is taken from that answer too: before the PIN, the host leaves the
     * machine's name out of the shell.
     *
     * Not from a shortcut: it has no share sheet.
     *
     * Resolves 'ready' when the signed-in manifest is in place, 'failed' when it
     * could not be (the shortcut then asks for the PIN, as before), and null
     * where there is nothing to prepare: no tunnel, or a shortcut. The console
     * says which of the first two it was.
     */
    async _offerHomeScreenHandoff(appLink = null, appName = '') {
        try {
            localStorage.removeItem(SIDE_KEYS_STORE);
        } catch {
            /* nothing kept, or no storage */
        }
        const ownId = tunnelHostId();
        if (!ownId || this._runsAsShortcut()) return null;
        // A shortcut to one app (issue #63): the same manifest, opening the link
        // (net/appIcon.js). The alias is written into it here and never asked
        // for: it is in no address that leaves the page. And only on a page the
        // bootstrap's worker answers for (sw.js askThePage): one that has lost
        // its worker would have nothing to put the manifest in.
        if (appLink && !pageCameThroughTunnel()) return 'failed';
        const go = isAppLinkAlias(appLink) ? appLink : null;
        try {
            const fresh = await fetch(`/api/app/web-manifest?t=${Date.now()}`, {
                cache: 'no-store',
            });
            if (!fresh.ok) {
                console.warn(`[MW] Home-screen shortcut not prepared: HTTP ${fresh.status}`);
                return 'failed';
            }
            let manifest = await fresh.json();
            // The shell this page was drawn from may come from before the PIN,
            // without the machine's name: the host gives it to a signed-in
            // session only. The shortcut takes its name from this answer — but a
            // link's icon is named after its app and its host, here as by the
            // page (_showAppIcon).
            const title = document.querySelector('meta[name="apple-mobile-web-app-title"]');
            if (go) manifest = manifestWithAppLink(manifest, go, appName);
            else if (title && typeof manifest.name === 'string' && manifest.name)
                title.setAttribute('content', manifest.name);
            // The bootstrap's cache, under the file's own name: what the worker
            // matches a request for /manifest.webmanifest against (sw.js).
            const shell = await caches.open(SHELL_CACHE);
            await shell.put(
                '/manifest.webmanifest',
                new Response(JSON.stringify(manifest), {
                    headers: { 'Content-Type': 'application/manifest+json' },
                }),
            );
        } catch (err) {
            console.warn('[MW] Home-screen shortcut not prepared:', err);
            return 'failed';
        }
        const link = document.querySelector('link[rel="manifest"]');
        if (link) link.setAttribute('href', `/manifest.webmanifest?t=${Date.now()}`);
        console.log('[MW] Home-screen shortcut prepared: a shortcut made now opens signed in');
        return 'ready';
    },

    /**
     * _offerHomeScreenHandoff, waited for @p ms at most. Resolves what it
     * resolved, or 'timeout' when the time ran out first; the handoff itself
     * goes on, and the signed-in start after a reload asks for it again.
     */
    async _offerHomeScreenHandoffWithin(ms) {
        let timer;
        const late = new Promise((resolve) => {
            timer = setTimeout(() => resolve('timeout'), ms);
        });
        const result = await Promise.race([this._offerHomeScreenHandoff(), late]);
        clearTimeout(timer);
        if (result === 'timeout')
            console.warn(`[MW] Home-screen shortcut not prepared within ${ms} ms`);
        return result;
    },

    /**
     * Reload this tab once after a PIN, so that a home-screen shortcut is made
     * from what the page loads signed in (see onSignedIn in _checkAuth).
     *
     * Once per tab: the mark stays in this tab's session storage, so a later
     * PIN in the same tab, or a reload that comes back to the PIN screen, never
     * reloads again. Without session storage there is no mark to keep, and the
     * page does not reload at all. True when the reload is under way.
     */
    _reloadOnceForHomeScreen() {
        try {
            if (sessionStorage.getItem(HOME_SCREEN_RELOAD_KEY) === '1') return false;
            sessionStorage.setItem(HOME_SCREEN_RELOAD_KEY, '1');
        } catch {
            return false;
        }
        console.log('[MW] Reloading once so a home-screen shortcut takes the signed-in page');
        this._reloadPage();
        return true;
    },

    /**
     * The link straight to one app of a host (issue #63), from its card's
     * button: copied on a computer; on a phone or a tablet, this page made into
     * that link until Done, so that "Add to Home Screen" makes an icon that
     * opens the app in one tap.
     */
    async _shareAppLink(host, app) {
        let alias = '';
        try {
            const made = await BackendClient.createAppLink(host.uuid, app.id);
            alias = made && made.alias;
        } catch (err) {
            console.warn('[MW] Link straight to an app not made:', err);
            const full = err && err.responseBody && err.responseBody.error === 'app_links_full';
            Toast.error(t(full ? 'appLink.full' : 'appLink.makeFailed'));
            return;
        }
        const url = appLinkAddress(alias, {
            origin: window.location.origin,
            tunnelId: tunnelHostId(),
        });
        if (!url) {
            Toast.error(t('appLink.makeFailed'));
            return;
        }
        const title = appIconName(host, app);

        if (!IS_TOUCH_DEVICE) {
            try {
                await navigator.clipboard.writeText(url);
                Toast.success(t('appLink.copied', { name: app.displayName }));
            } catch (err) {
                console.warn('[MW] Link straight to an app not copied:', err);
                Toast.error(t('appLink.copyFailed'));
            }
            return;
        }

        // An installed shortcut has no browser around it to add to the home
        // screen from: the system's share sheet is all there is.
        if (this._runsAsShortcut()) {
            if (typeof navigator.share === 'function') {
                navigator.share({ title, url }).catch(() => {});
            } else {
                try {
                    await navigator.clipboard.writeText(url);
                    Toast.success(t('appLink.copied', { name: app.displayName }));
                } catch {
                    Toast.error(t('appLink.copyFailed'));
                }
            }
            return;
        }
        await this._makeAppIcon(alias, title);
    },

    /**
     * Makes this page into the icon of a link straight to one app
     * (net/appIcon.js). A phone makes its icon from the manifest the page
     * loaded with, so the page reloads already being that link, noted in this
     * tab first: straight to the host on "/?icon=<alias>", whose shell names the
     * link's manifest; through the introduction server on its own address, once
     * the worker's cache holds that manifest — only the fragment changes, and
     * the alias is in no request. @p title names the icon, and is the name a
     * phone proposes for it as well (I63FULL).
     */
    async _makeAppIcon(alias, title) {
        closeAppLinkShortcut({ reload: false });
        if (tunnelHostId()) {
            if (
                (await this._offerHomeScreenHandoff(alias, title)) !== 'ready' ||
                !markAppIcon(alias, title)
            ) {
                Toast.error(t('appLink.makeFailed'));
                // Whatever was written goes back to the machine's own.
                if (!(await forgetCachedAppLink())) this._offerHomeScreenHandoff();
                return;
            }
            try {
                history.replaceState(
                    history.state,
                    '',
                    window.location.pathname +
                        window.location.search +
                        appIconAddress(alias).slice(1),
                );
            } catch {
                /* the mark alone is enough: the reload finds it */
            }
            this._reloadPage();
            return;
        }
        // Straight to the host only: a page the worker answers for, without a
        // tunnel of its own, has no shell of the host's to ask for.
        if (pageCameThroughTunnel() || !markAppIcon(alias, title)) {
            Toast.error(t('appLink.makeFailed'));
            return;
        }
        // The icon's names go with the request, for the host to give back in
        // the manifest: it looks nothing up (server/HomeScreenShell.h). Only
        // when it holds as one. The name alone: the host gives it back as the
        // short name too (I63FULL).
        const name = heldAsIconName(title);
        this._openAddress(`/?icon=${alias}` + (name ? `&n=${encodeURIComponent(name)}` : ''));
    },

    /**
     * The page as the icon of a link straight to one app, until Done, a tap
     * outside the banner or a launch: the link in the address, the app and the
     * host as the title — which names the icon, the manifest naming nothing —
     * and the banner saying where the browser's own button is.
     */
    _showAppIcon({ alias, title }) {
        const appleTitle = document.querySelector('meta[name="apple-mobile-web-app-title"]');
        const before = {
            title: document.title,
            appleTitle: appleTitle ? appleTitle.getAttribute('content') : null,
        };
        const address = appIconAddress(alias);
        try {
            history.replaceState(history.state, '', address);
        } catch {
            /* the manifest carries the link all the same */
        }
        const name = title || document.title;
        document.title = name;
        if (appleTitle) appleTitle.setAttribute('content', name);
        const hint = IS_IOS
            ? 'appLink.homeScreenHintIos'
            : IS_ANDROID
              ? 'appLink.homeScreenHintAndroid'
              : 'appLink.homeScreenHint';
        showAppLinkShortcut({
            title: name,
            hint: t(hint),
            onClose: ({ reload }) => this._endAppIcon(before, address, reload),
        });
    },

    /**
     * Puts the page back as it was before it became a link's icon: this tab's
     * mark, the title, the address, the manifest link and, through the tunnel,
     * the manifest the worker's cache holds. Done reloads too, so that what the
     * page loaded is the machine's own again; a tap elsewhere or a launch does
     * not, or what was tapped would be lost.
     */
    async _endAppIcon(before, address, reload) {
        endAppIcon();
        document.title = before.title;
        const appleTitle = document.querySelector('meta[name="apple-mobile-web-app-title"]');
        if (appleTitle && before.appleTitle !== null)
            appleTitle.setAttribute('content', before.appleTitle);
        // A browser that reads the manifest again when it installs (Chrome on
        // Android) then makes the machine's own icon.
        const manifestLink = document.querySelector('link[rel="manifest"]');
        if (manifestLink) manifestLink.setAttribute('href', '/manifest.webmanifest');
        if (window.location.pathname + window.location.search + window.location.hash === address) {
            try {
                history.replaceState(history.state, '', '/');
            } catch {
                /* left as it is */
            }
        }
        if (tunnelHostId()) {
            const back = await this._offerHomeScreenHandoffWithin(HOME_SCREEN_HANDOFF_WAIT_MS);
            if (back !== 'ready') await forgetCachedAppLink();
        }
        if (!reload) return;
        if (tunnelHostId()) this._reloadPage();
        else this._openAddress('/');
    },

    /** A link that reached this installed shortcut without a load (watchAppLinks). */
    _followAppLink(alias) {
        // A TV on plain HTTP follows none: their routes are not open to it.
        if (this._plainHttpTv) return;
        // Waiting in this tab, it is served by the next host list otherwise.
        if (this.state === 'host_list' && this.hostListView) this._serveAppLink(alias);
    },

    /**
     * Serves a link straight to one app (issue #63): the app's launch shows at
     * once rather than the list of hosts it goes through, and nothing is
     * launched with no tap from a session that is another browser's.
     *
     * That is what an iOS web app made from a page is: it holds the page's
     * cookie but a key of its own, and the host refuses its stream — after the
     * app was launched. So the host's answer on this browser's key is waited
     * for here, just before the launch, wherever the link came from (a load, or
     * a shortcut already open that only changed its fragment). Refused: the
     * PIN, once; the link waits through it and is served after.
     */
    async _serveAppLink(alias) {
        if (!this.hostListView) return;
        showAppLinkLoader();
        if (await this._appLinkKeyRefused()) {
            hideAppLinkLoader();
            this._askPinAgain();
            return;
        }
        const launches = this._launchCalls;
        try {
            await this.hostListView.openAppLink(alias, (name) => showAppLinkLoader(name));
        } finally {
            // Nothing launched (gone, missing, a question answered no): the page.
            // Launched: the loader stays until the stream, or the list again.
            if (this._launchCalls === launches) hideAppLinkLoader();
        }
    },

    /** Whether the host refuses this browser's key (see _serveAppLink). */
    async _appLinkKeyRefused() {
        // The host machine has no PIN to ask for, and a booth refuses one.
        if (this._isHostMachine() || BackendClient.adminLocked) return false;
        let timer;
        const answer = await Promise.race([
            BackendClient.ensurePairingKey().catch(() => null),
            new Promise((resolve) => {
                timer = setTimeout(resolve, APP_LINK_PAIRING_KEY_WAIT_MS, null);
            }),
        ]);
        clearTimeout(timer);
        return !!answer?.sessionKeyRefused;
    },

    /** Leaves this page for @p address on this origin, without a history entry. */
    _openAddress(address) {
        window.location.replace(address);
    },

    /** Whether this page IS an installed shortcut rather than a browser tab. */
    _runsAsShortcut() {
        return (
            navigator.standalone === true ||
            (typeof matchMedia === 'function' && matchMedia('(display-mode: standalone)').matches)
        );
    },

    /**
     * True when this browser has admin access: it is the host machine's own
     * browser, or a LAN machine that unlocked with the remote admin password.
     * On the host's word alone (/api/auth/status, see _readAccess), never on
     * this page's address. In booth mode (--noadmin) the host says no to all.
     */
    _isHostLocal() {
        return !!this._hasAdminAccess;
    },

    /**
     * True only when this browser really runs on the host machine. Narrower
     * than _isHostLocal(): a password-unlocked LAN admin has the same rights
     * but none of the local desktop the setup wizard needs. On the host's word
     * alone, as above.
     */
    _isHostMachine() {
        return !!this._isRealHostMachine;
    },

    /**
     * True when the admin page may be opened at all — either this browser
     * already has admin access, or it is a LAN machine that can unlock it with
     * the password (AdminView renders the prompt in that case).
     */
    _canReachAdmin() {
        return this._isHostLocal() || !!this._adminUnlockAvailable;
    },

    /** What /api/auth/status says this browser may do here. */
    _readAccess(status) {
        this._hasAdminAccess = !!status.is_localhost;
        // Which offers a transport may take without the host's key: see
        // mayTakeUncheckedOffer.
        noteLocalPrivilege(status.is_localhost);
        this._isRealHostMachine = !!status.is_host_machine;
        // A LAN machine the operator gave the admin password to: it may ask
        // for the admin page even though it is not the host.
        this._adminUnlockAvailable = !!status.admin_unlock_available;
    },

    async _checkAuth() {
        this.state = 'auth_check';
        console.log('[MW] Checking authentication...');

        const main = document.getElementById('main-content');
        if (!main) return true;

        try {
            const status = await BackendClient.getAuthStatus();
            this._readAccess(status);

            // Localhost or already authenticated — proceed, unless this session
            // is another browser's and no stream could start from here, or the
            // person just asked to pair this browser again.
            const signedIn = status.is_localhost || status.authenticated;
            const pinAsked =
                this._takePinAsked() && !status.is_host_machine && !status.admin_locked;
            const sessionKeyRefused = signedIn && (await this._sessionHasAnotherKey(status));
            if (signedIn && !sessionKeyRefused && !pinAsked) return true;

            // Booth mode (--noadmin) lets no new device in: a PIN would be refused.
            if (status.admin_locked) {
                main.innerHTML = `
                    <div class="hosts-view">
                        <div class="hosts-header"><h2>${t('appError.boothTitle')}</h2></div>
                        <div class="hosts-error"><p>${t('appError.boothBody')}</p></div>
                    </div>
                `;
                return false;
            }

            // Not authenticated and not localhost — show login
            const onSignedIn = async () => {
                // On successful login, re-initialize the app
                console.log('[MW] Authentication successful, re-initializing...');
                this.loginView = null;
                // Seen on an iPhone (Safari 26.5): a shortcut made from this page
                // without a reload was made from what the page loaded before the
                // PIN, without the machine's name or the key; after a reload it
                // had both. So once the signed-in manifest has been asked for,
                // ready or not, a page reached through the tunnel reloads, once,
                // before anything else is drawn. The wait is bounded: past it the
                // page reloads anyway, and the signed-in start asks again.
                const handoff = await this._offerHomeScreenHandoffWithin(
                    HOME_SCREEN_HANDOFF_WAIT_MS,
                );
                if (handoff && this._reloadOnceForHomeScreen()) return;
                // The host offers its admin page to signed-in sessions only, so
                // the answer read above, from before the login, never offers it.
                // Read again, the button is there from the first visit.
                try {
                    this._readAccess(await BackendClient.getAuthStatus());
                } catch (err) {
                    console.warn('[MW] Auth re-check after login failed:', err);
                }
                this._initNavButtons();
                this._initRouter();
                this._initAsync();
            };
            this.loginView = new LoginView(main, onSignedIn, {
                sessionKeyRefused,
                askPin: pinAsked,
            });

            main.innerHTML = '';
            this.transition('login');
            this.loginView.start();
            return false;
        } catch (err) {
            console.warn('[MW] Auth check failed:', err);
            // If we can't reach the server, show error in main content
            main.innerHTML = `
                <div class="hosts-view">
                    <div class="hosts-header"><h2>${t('appError.connectionTitle')}</h2></div>
                    <div class="hosts-error">
                        <p>${t('appError.unableToConnect')}</p>
                        <p class="hint">${escapeHtml(err.message || t('appError.unknownError'))}</p>
                        <button class="btn btn-reload">${t('common.retry')}</button>
                    </div>
                </div>
            `;
            main.querySelector('.btn-reload').addEventListener('click', reloadPage);
            return false;
        }
    },

    /** Was the PIN screen asked for by the page before this one? Once only. */
    _takePinAsked() {
        try {
            const asked = sessionStorage.getItem(PIN_ASKED_KEY) === '1';
            sessionStorage.removeItem(PIN_ASKED_KEY);
            return asked;
        } catch {
            return false;
        }
    },

    /**
     * The host refused this browser's key. The PIN makes it a session of its own
     * and destroys none, where logging out would end the session of any other
     * browser holding the same one. Through a reload, so that nothing of the page
     * it replaces is still running behind the PIN screen.
     */
    _askPinAgain() {
        try {
            sessionStorage.setItem(PIN_ASKED_KEY, '1');
        } catch {
            return; // Nowhere to say it: the reload would change nothing.
        }
        this._reloadPage();
    },

    _reloadPage() {
        reloadPage();
    },

    /**
     * An offer named another host identity than the paired one (IDENTITY_CHANGED):
     * straight to the PIN screen, where the PIN is proved or not sent at all
     * (BackendClient.validatePin). Nothing of the pairing is let go here, on an
     * offer's word: a proved PIN replaces it. Once per tab: false when this tab
     * went there already, on the host machine (no PIN screen) and in a booth (no
     * PIN taken), and the caller then says so with a toast.
     */
    _askPinForIdentity() {
        if (this._isHostMachine() || BackendClient.adminLocked || pinRebindAsked()) return false;
        if (!askPinRebind()) return false;
        this._askPinAgain();
        return true;
    },

    /**
     * A transport refused an offer for want of the host's key (HOST_KEY_MISSING).
     * On the LAN the host hands it over to a session it already knows
     * (BackendClient.ensurePairingKey); the same transport then starts again.
     * Not got, from the internet for one, the refusal ends the launch with the PIN.
     */
    async _askHostKeyThenRelaunch(cur) {
        let identity = null;
        try {
            identity = await BackendClient.ensurePairingKey();
        } catch {
            identity = null;
        }
        if (this._nav.overlay !== 'streaming' || this._startupAborted) return;
        if (identity?.hostPublicKey) {
            console.log('[MW-BIND] Host key collected — starting the same transport again');
            this._relaunchTransport(cur);
            return;
        }
        this._onTransportFailed(HOST_KEY_MISSING);
    },

    /**
     * Says the host refused this browser's key, or that this browser holds no key of
     * the host's to check it with: a PIN mends either. Once however many launches it
     * took: the words stay until read. The host machine has no PIN screen to go to,
     * and a booth refuses a PIN.
     */
    _showKeyRefused(words = 'transport.keyRefused') {
        this._keyRefusedToast?.dismiss();
        const canAskPin = !this._isHostMachine() && !BackendClient.adminLocked;
        this._keyRefusedToast = Toast.error(t(words), {
            sticky: true,
            action: canAskPin
                ? { label: t('transport.enterPin'), onClick: () => this._askPinAgain() }
                : undefined,
        });
    },

    /**
     * What to say when no key of the host's is held here. The host machine has no
     * PIN to pair with: its page is told how to come back with the key, by the
     * icon. Only on the host's own word (is_host_machine), never on this page's
     * address: a page at localhost may be a tunnel's far end.
     */
    _hostKeyMissingWords() {
        return this._isRealHostMachine
            ? 'transport.hostKeyMissingOnHost'
            : 'transport.hostKeyMissing';
    },

    /**
     * The rung a guest tries after this failure, or null when there is none. A
     * refused binding ends it whatever is left, same rule as the owner's: the wss
     * rung has nothing to bind.
     */
    _guestNextRung(reason, at, chain) {
        return isBindRefusal(reason) || at + 1 >= chain.length ? null : at + 1;
    },

    /**
     * MW-BIND-v1: a session created before this mechanism existed has no pairing
     * key. Register one now rather than asking the user for a PIN they already
     * gave. The server only accepts it from loopback, the LAN or a mesh VPN, and
     * answers 403 otherwise.
     *
     * True when the session already belongs to another browser's key, which is
     * what an iOS home-screen app gets: the cookie of the browser it was added
     * from, in a storage of its own and so with a key of its own. The host refuses
     * every stream from there, rightly, since it cannot tell this from a stolen
     * cookie. A PIN gives this browser a session of its own and leaves the other
     * one alone; logging out would end the other browser's session with it.
     *
     * The host machine has no PIN to ask for, and a booth refuses one. A LAN machine
     * unlocked with the admin password reads as is_localhost too, and is left to the
     * application as well: the PIN is generated on the admin page, and on a host with
     * no screen this may be the only machine that can reach it. Should a stream be
     * refused, the message offers it the PIN screen, once it has its PIN. Waited for,
     * so that the host list never shows only to be taken away, but not for long: a
     * host slow to answer here is no reason to hold up the app, and a stream
     * refused later still says why.
     */
    async _sessionHasAnotherKey(status) {
        // No key is made on the first-run wizard's plain-HTTP origin: it has no
        // session to compare with either (local privilege, no login).
        if (onPlainLoopback()) return false;
        let timer;
        const answer = await Promise.race([
            BackendClient.ensurePairingKey().catch(() => null),
            new Promise((resolve) => {
                timer = setTimeout(resolve, PAIRING_KEY_WAIT_MS, null);
            }),
        ]);
        clearTimeout(timer);
        return !!answer?.sessionKeyRefused && !status.is_localhost && !status.admin_locked;
    },

    /**
     * On localhost, check whether setup is pending and, if so, render the
     * SetupView. Shown on first run, but also on later launches whenever an
     * essential step is missing (no host on this machine at all — e.g. stale
     * settings from a previous install), with the completed steps pre-checked.
     * "Skip for now" dismisses it persistently for this browser.
     * Returns true when the wizard was shown (init() should stop; the wizard
     * reloads the page when finished). Best-effort: any error just lets normal
     * init continue.
     */
    async _maybeShowSetup() {
        // Every step needs the local desktop, so this is the host machine's
        // wizard — not a password-unlocked LAN admin's.
        if (!this._isHostMachine() || BackendClient.adminLocked) return false;

        try {
            const status = await BackendClient.getSetupStatus();
            // Windows provisioning is owned by the Inno Setup installer.
            if (!status || status.os === 'Windows') return false;
            // Headless host (server, container): every step the wizard offers
            // needs a desktop — installing Sunshine (nothing to capture, no GPU,
            // and pkexec has no agent to ask), a login item, opening a browser.
            // The terminal owns that machine: `moonlightweb --status`,
            // `--new-pin`, `--enable-internet`. Reachable here only through an
            // SSH tunnel to localhost, so just stay out of the way.
            if (status.headless) return false;
            const firstRun = status.setup_completed === false;
            // Past the first run, the wizard only comes back when this machine
            // has no host of its own. A machine that streams itself has one
            // (design §19, §20) and must never be re-asked — otherwise every
            // launch would re-pop the wizard on a perfectly set-up Mac or Linux
            // box that simply has no Sunshine installed, which is now the
            // normal shape rather than a broken install.
            //
            // For the Sunshine machines, only its *installed* state gates the
            // re-show: `paired` is discovered asynchronously (mDNS host list),
            // so at cold start a fully set-up machine often reports paired=false
            // for a moment — which used to re-pop the wizard on every launch. If
            // Sunshine is installed but momentarily unpaired, the hosts page
            // handles pairing itself.
            // ⚠️ An administrator who set `native_host_enabled` to false in
            // server.json has `native.possible === false` on purpose, not
            // because anything is missing. Without this line, that machine —
            // a front end for other hosts, which is exactly what the setting is
            // for — would be shown the first-run wizard at every launch as if
            // its install were broken. A switched-off host is a decision, and
            // the paragraph above exists to stop nagging about decisions.
            const hostSwitchedOff = !!(status.native && status.native.enabled === false);
            const hasHost =
                hostSwitchedOff ||
                !!(status.native && status.native.possible) ||
                !!(status.sunshine && status.sunshine.installed);
            const dismissed = localStorage.getItem('mw_setup_dismissed') === '1';
            if (!firstRun && (hasHost || dismissed)) return false;
        } catch (err) {
            console.warn('[MW] Setup status check failed:', err);
            return false;
        }

        const main = document.getElementById('main-content');
        if (!main) return false;
        main.innerHTML = '';
        this.transition('setup');
        this.setupView = new SetupView(main, () => {
            this.setupView = null;
        });
        this.setupView.start();
        return true;
    },

    // =========================================================================
    // Global zoom guard
    // =========================================================================

    /**
     * Prevent browser zoom on the application UI. Zoom gestures are allowed
     * only on the stream surfaces (<canvas>/<video> and the transparent input
     * layer covering them), where StreamViewTouch owns the pinch handling.
     *
     * The viewport meta (user-scalable=no) is ignored by iOS Safari and the
     * body touch-action CSS doesn't cover Ctrl+wheel on desktop, so both
     * paths need explicit JS guards.
     */
    _initZoomGuard() {
        const onStreamSurface = (target) =>
            target instanceof Element &&
            !!target.closest('#stream-canvas, #stream-video, #stream-input-layer');

        // iOS Safari pinch — non-standard gesture events, fired even with
        // user-scalable=no. preventDefault() is the only reliable block.
        for (const type of ['gesturestart', 'gesturechange', 'gestureend']) {
            document.addEventListener(
                type,
                (e) => {
                    if (!onStreamSurface(e.target)) e.preventDefault();
                },
                { passive: false, capture: true },
            );
        }

        // Safari fallback: an in-progress pinch is also reported on touchmove
        // via the proprietary `scale` property.
        document.addEventListener(
            'touchmove',
            (e) => {
                if (e.scale !== undefined && e.scale !== 1 && !onStreamSurface(e.target)) {
                    e.preventDefault();
                }
            },
            { passive: false, capture: true },
        );

        // Desktop: Ctrl+wheel (mouse) and trackpad pinch (delivered as a
        // ctrlKey wheel event) trigger page zoom unless prevented.
        window.addEventListener(
            'wheel',
            (e) => {
                if (e.ctrlKey && !onStreamSurface(e.target)) e.preventDefault();
            },
            { passive: false, capture: true },
        );
    },

    // =========================================================================
    // Nav Buttons
    // =========================================================================

    /**
     * Keep the admin/settings buttons hidden until the app knows who is
     * looking. Both start hidden in index.html — nothing here has to run for
     * the page to be safe — but a view that re-renders the header would drop
     * that inline style, so the invariant is restated once at boot.
     * _initNavButtons() is what reveals them, after the auth check.
     */
    _hideNavButtonsConditionally() {
        const btnAdmin = document.getElementById('btn-admin');
        if (btnAdmin) btnAdmin.style.display = 'none';
        const btnSettings = document.getElementById('btn-settings');
        if (btnSettings) btnSettings.style.display = 'none';
    },

    _initNavButtons() {
        const btnAdmin = document.getElementById('btn-admin');
        if (btnAdmin) {
            // Shown to admins, and to LAN machines that can unlock the page with
            // the remote admin password — that offer is the whole point.
            if (!this._canReachAdmin()) {
                btnAdmin.style.display = 'none';
            } else {
                btnAdmin.style.display = '';
            }
            btnAdmin.addEventListener('click', () => {
                if (this._nav.overlay === 'admin') {
                    history.back();
                } else if (this._nav.overlay) {
                    this._openOverlay('admin');
                } else {
                    this._openOverlay('admin');
                }
            });
        }

        const btnSettings = document.getElementById('btn-settings');
        if (btnSettings) {
            // Authenticated (or host machine) — always available.
            btnSettings.style.display = '';
            btnSettings.addEventListener('click', () => {
                if (this._nav.overlay === 'settings') {
                    history.back();
                } else if (this._nav.overlay) {
                    this._openOverlay('settings');
                } else {
                    this._openOverlay('settings');
                }
            });
        }

        // Buy me a coffee: a plain link, so the browser opens the new tab. It
        // comes and goes with the count and the Settings switch.
        const btnBmc = document.getElementById('btn-bmc');
        if (btnBmc && !btnBmc.dataset.wired) {
            // Wired once: this runs again after a login.
            btnBmc.dataset.wired = '1';
            const logo = btnBmc.querySelector('.header-btn-bmc-logo');
            if (logo) logo.innerHTML = BMC_LOGO;
            const full = btnBmc.querySelector('.header-btn-bmc-full');
            if (full) full.innerHTML = BMC_FULL_LOGO;
            btnBmc.addEventListener('click', () => btnBmc.classList.remove('is-new'));
            window.addEventListener(SUPPORT_CHANGED_EVENT, () => this._refreshSupportButton());
            this._refreshSupportButton();
        }
    },

    /**
     * Show or hide the header's Buy me a coffee button (util/supportNudge.js
     * decides). Never in booth mode. The visit it first appears on, it glows.
     */
    _refreshSupportButton() {
        const btnBmc = document.getElementById('btn-bmc');
        if (!btnBmc) return;
        const show = !BackendClient.adminLocked && showSupportButton();
        btnBmc.hidden = !show;
        if (show && takeSupportIntroduction()) btnBmc.classList.add('is-new');
        if (!show) btnBmc.classList.remove('is-new');
    },

    _updateNavHighlight(active) {
        const btnAdmin = document.getElementById('btn-admin');
        if (btnAdmin) {
            btnAdmin.classList.toggle('nav-active', active === 'admin');
        }
        const btnSettings = document.getElementById('btn-settings');
        if (btnSettings) {
            btnSettings.classList.toggle('nav-active', active === 'settings');
        }
    },

    // =========================================================================
    // Navigation — Main Views
    // =========================================================================

    showHostList() {
        this._closeOverlay();
        history.pushState({ view: 'hosts' }, '', '/');
        this._setMainView('hosts', {});
    },

    // =========================================================================
    // Remote connection detection
    // =========================================================================

    /**
     * Returns true if the current connection is from outside the local network.
     * UPnP warnings and certain UI elements are only relevant for remote access.
     */
    _isRemoteConnection() {
        const hostname = window.location.hostname;
        // Localhost / loopback
        if (hostname === 'localhost' || hostname === '127.0.0.1' || hostname === '[::1]')
            return false;
        // Private IP ranges (LAN)
        if (/^10\./.test(hostname)) return false;
        if (/^192\.168\./.test(hostname)) return false;
        if (/^172\.(1[6-9]|2[0-9]|3[0-1])\./.test(hostname)) return false;
        // Everything else (domain, public IP) is remote
        return true;
    },

    // =========================================================================
    // Streaming (fullscreen overlay)
    // =========================================================================

    async launchApp(host, app, codecOverride, hdrOverride, opts) {
        // Counted for a link straight to one app, which tells from it whether its
        // card's press reached a launch (_serveAppLink).
        this._launchCalls = (this._launchCalls || 0) + 1;
        // Another launch, a codec fallback included: that choice showed nothing.
        this._liveChoice = null;
        // A launch is already in flight or a stream is active — ignore. A second
        // launch here would trigger a backend take-over of the session the user
        // just started. (HostListView blocks card clicks too; this covers every
        // other entry point.)
        if (this.state === 'launching' || this.state === 'streaming') {
            console.warn(`[MW] Launch of "${app.name}" ignored: state=${this.state}`);
            return;
        }
        // A stream is no time to be making a link's icon: the banner goes, and
        // the page is put back as it was, without a reload.
        closeAppLinkShortcut({ reload: false });

        // Why 4:4:4 was not asked of the host this time, if it was not. Set by
        // the two places below that drop it, read by _createStreamView.
        this._chroma444Declined = null;

        // Streaming your own PC: browser + MoonlightWeb + Sunshine all on ONE
        // machine (host flagged local AND this browser is on the host). Fun
        // "Inception" loop, but pointless — warn once and let the user proceed
        // ("Stream anyway") or back out. Skipped on codec/HDR fallback relaunches
        // and when already confirmed. The dialog re-invokes launchApp from its own
        // click so the iOS audio-unlock gesture below stays valid.
        //
        // The second half is _isHostMachine(), never _isHostLocal(): the question
        // here is where this browser physically is, not what it is allowed to do.
        // A phone that unlocked the remote admin password has every right of the
        // host and none of its screen — telling it that it is about to stream the
        // computer it is sitting at is simply false.
        if (
            !codecOverride &&
            !(opts && opts.skipSelfStreamWarn) &&
            host &&
            host.isLocalHost &&
            this._isHostMachine() &&
            !selfStreamWarnMuted()
        ) {
            this._showSelfStreamWarning(host, app);
            return;
        }

        // A host whose app outlives the stream (issue #24): Stop left an app
        // running, and Sunshine runs one at a time. The same app is simply
        // resumed by the server; ANOTHER one is the viewer's call — quit it, or
        // resume it instead — and it has to be asked before /start, whose
        // take-over would already have ended whoever streams it. The audio
        // unlock is taken now, while the click still counts as a gesture.
        if (!codecOverride && !(opts && opts.runningChecked) && host && host.resumableApps) {
            iosAudioUnlock.prepareForLaunch(48000);
            let running = 0;
            try {
                const answer = await BackendClient.getRunningApp(host.uuid);
                running = Number(answer && answer.currentGameId) || 0;
            } catch (e) {
                // Unknown: launch anyway — the server still refuses to join
                // the wrong app, and says so with app_running.
                console.warn('[MW] Running app unknown, launching anyway:', e);
            }
            if (running > 0 && running !== app.id) {
                iosAudioUnlock.release();
                this._showAppRunningDialog(host, app, running);
                return;
            }
        }

        // iOS: create + unlock the AudioContext and start the silent element NOW,
        // while we still hold the launch-click user activation. The audio pipeline
        // is created only after the network round-trip below, by which point no
        // gesture is left — a context created then never acquires the loudspeaker
        // route and the session stays "ambient" (Silent-switch / ringer volume)
        // until the user taps the stream. AudioPipeline adopts this context.
        // No-op off iOS.
        iosAudioUnlock.prepareForLaunch(48000);

        // "Start streams in fullscreen" (Settings): asked here, on the launch
        // click, for the same reason — once the stream is up no gesture is
        // left and the browser refuses. A codec/HDR fallback relaunch has no
        // click behind it; the stream view falls back on its own there.
        if (!codecOverride) this._enterLaunchFullscreen();

        console.log(
            `[MW] Launching: ${app.name} (id=${app.id}) on ${host.displayName}` +
                (codecOverride ? ` (forced codec: ${codecOverride})` : '') +
                (hdrOverride !== undefined ? ` (forced HDR: ${hdrOverride})` : ''),
        );
        this.transition('launching');
        Toast.info(t('launch.launching', { name: app.name }));
        // A Mac without Accessibility streams a picture that ignores every
        // press, and macOS says nothing: said here, once per launch.
        if (!codecOverride && host.lacksInputPermission)
            Toast.warning(t('hosts.nativeInputPermissionStream'));

        // Reset fallback counter on user-initiated launch (not a fallback re-launch)
        if (!codecOverride) {
            this._fallbackAttemptCount = 0;
            // Reset transport-chain fallback state for a fresh launch.
            this._transportIndex = 0;
            this._firstTransportRetried = false;
            this._launchRetried = false;
            this._hostKeyAsked = false;
            // Restarts after a worker crash (stream/CrashRelaunch.js), and
            // streams taken back after a cut (stream/LinkRejoin.js): counted
            // from this launch on.
            this._crashRelaunches = [];
            this._rejoins = [];
            this._rejoinOf = null;
            this._reconnectOf = null;
            // Reset the congestion-degradation ladder. The overrides are
            // session-only (never persisted): a fresh launch always starts from
            // the user's own settings.
            this._degradeLevel = 0;
            this._degradeOverrides = {};
            this._lastDegradeTime = 0;
            this._qualityHeldSaid = false;
            this._enhancementAutoForced = false;
            // Automatic quality-upgrade state (see _maybeUpgradeQuality).
            this._lastCongSignal = 0;
            this._lastUpgradeTime = 0;
            this._upgradeStableMs = 75000;
            this._climbBack = null;
            this._climbsOver = false;
            // A new launch: what the last one was refused no longer holds.
            this._keyRefusedToast?.dismiss();
            this._keyRefusedToast = null;
            this._originalStreamHeight = undefined;
            // Aspect probe: one bar measurement per user-initiated launch,
            // and a watch on the host's own shape for as long as the stream
            // lasts (see _startAspectProbe). A relaunch inside the same session
            // — codec fallback, degradation, the aspect correction itself —
            // inherits the verdict instead of measuring again.
            this._stopAspectProbe();
            this._aspectProbeDone = false;
            // Native HDR (see _reconcileNativeHdr): a decoder that failed on it
            // declines it for the rest of this launch, and the relaunch last
            // tried is remembered so a host that refuses is not asked in a loop.
            this._nativeHdrDeclined = false;
            this._nativeHdrAttempt = null;
            // Dual-stream state: fresh launch starts on slot 0 with an unknown
            // (assumed possible) dual capability; any stale standby dies here.
            this._abortStandby('fresh launch');
            this._activeSlot = 0;
            this._dualSupported = undefined;
            // Does UDP get out of this network? Asked now, answered while the
            // rest of the launch is prepared, read just before /start: a
            // relaunch in this session keeps the same answer.
            this._udpProbe = this._probeUdpCached();
            // Whether UDP failed toward this host before (util/UdpMemory.js):
            // decided once per launch, just before /start, when the host has
            // said whether this browser is on its network.
            this._udpSkipped = undefined;
            this._udpFailedHere = false;
            // No UDP candidate of this browser's own on a rung of this launch
            // (_onTransportFailed): asked again by every launch.
            this._noLocalUdp = false;
            // Every rung of this launch that failed signalled no candidate at
            // all (_onTransportFailed): undefined until one fails.
            this._noCandidateAtAll = undefined;
        }

        // Store host/app for HEVC fallback re-launch
        this._lastStreamHost = host;
        this._lastStreamApp = app;

        // When this evening's stream started, for _noteSupportSession. A codec
        // fallback relaunch is the same stream carrying on: it keeps the time.
        if (!codecOverride) this._streamStartedAt = performance.now();

        // A user-initiated launch clears any previous abort (a codec/HDR
        // fallback relaunch is a continuation of the aborted one — it must
        // keep the flag so it bails out below).
        if (!codecOverride) this._startupAborted = false;

        // The administrator's ceilings (util/StreamLimits.js): waited for once
        // per page, then read again behind each launch for the next one — the
        // server holds the launch to them either way.
        await this._readStreamLimits();

        // Read per-browser streaming settings from localStorage
        // (defaults come from server on first visit via SettingsView)
        let streamingSettings = {};
        const stored = localStorage.getItem('mw-streaming-settings');
        if (stored) {
            try {
                streamingSettings = JSON.parse(stored);
            } catch (e) {
                console.warn('[MW] Failed to parse streaming settings from localStorage:', e);
            }
        }
        // The preset's values over the ones it holds (util/StreamPreset.js):
        // nothing stored yet is the default preset, as a first visit to
        // Settings would make it.
        streamingSettings = migratePreset(streamingSettings);

        // Session-only congestion-degradation overrides (bitrate/fps/transport).
        // They survive codec/HDR fallback relaunches within the same session and
        // are reset on a fresh user-initiated launch above. localStorage (the UI
        // settings) is never touched.
        Object.assign(streamingSettings, this._degradeOverrides || {});

        // The microphone asked of the host: the list's choice, by default the
        // system's, and never from a browser that could not capture it.
        streamingSettings.mic_enabled = micSupported() && micRequested(streamingSettings);

        // Override codec if provided (codec fallback chain)
        if (codecOverride) {
            streamingSettings.video_codec = codecOverride;
            // The H.264 fallback exists because the browser couldn't decode the
            // negotiated stream (e.g. HEVC Main10 HDR, unsupported on Android
            // Chrome). Drop HDR and 4:4:4 too: H.264 HDR is carried as High 4:4:4
            // Predictive 10-bit (profile 244, avc1.f4002a), which is even less
            // widely decodable and re-triggers the decode-error spiral. Fall all
            // the way back to plain 8-bit 4:2:0 H.264 for maximum compatibility.
            if (codecOverride === 'h264') {
                streamingSettings.hdr_enabled = false;
                // Remember that the user had asked for it: the overlay says so.
                if (streamingSettings.chroma_444_enabled) this._chroma444Declined = '4:4:4 dropped';
                streamingSettings.chroma_444_enabled = false;
            }
            // The stream that asked for this fallback had frames arriving: its
            // transport works. Started from the top, the chain would spend every
            // rung above it on their deadlines again — on a UDP-blocked network,
            // half a minute of failures before the same wss rung comes back.
            // Pinned first instead; the backend keeps the rest behind it.
            const chain = this._transportChain || [];
            const provenRung = chain[this._transportIndex || 0];
            if ((this._transportIndex || 0) > 0 && provenRung && !streamingSettings.transport_mode)
                streamingSettings.transport_mode = provenRung;
        }
        // Explicit HDR override from the fallback chain (e.g. AV1 HDR → HEVC SDR
        // drops HDR). undefined means "leave the stored preference untouched".
        if (hdrOverride !== undefined) {
            streamingSettings.hdr_enabled = hdrOverride === true;
        }
        // « Auto » (util/CodecAuto.js): HEVC, the codec the host is asked for,
        // unless HDR below finds that HEVC cannot do the job (hdrLaunchCodec),
        // or, in a browser whose HEVC already failed (hevcFailedHere), AV1 of
        // a host that encodes it where the hardware decodes it (or, in Firefox,
        // where it already ran smoothly), H.264 otherwise, where AV1 failed
        // too or the host has none. No codec stored at all is still the
        // server's default, as before. A fallback relaunch keeps the word of
        // the launch it follows: the overlay still says Auto.
        if (!codecOverride) {
            this._codecAuto = streamingSettings.video_codec === CODEC_AUTO;
            // A TV on plain HTTP asks H.264 for Auto, and for no codec stored
            // at all (plainHttpLaunchCodec). The launch is still an Auto one:
            // the host is told so, and HDR is not asked (below).
            const tvCodec = this._plainHttpTv
                ? plainHttpLaunchCodec(streamingSettings.video_codec)
                : streamingSettings.video_codec;
            // Auto under Performance asks H.264 first, the codec the most
            // hardware decodes (03/12/2026): latency first. Not with
            // the HDR box ticked, which H.264 cannot carry, nor of the native
            // host, which picks HDR from both screens: Auto's HEVC there. Where
            // this browser decodes no H.264 by the hardware, Auto's own choice.
            const performanceH264 =
                this._codecAuto &&
                tvCodec === streamingSettings.video_codec &&
                streamingSettings.stream_preset === 'performance' &&
                streamingSettings.hdr_enabled !== true &&
                host.backendType !== 'native';
            const h264Hardware = performanceH264
                ? await h264HardwareHere({ gecko: IS_GECKO })
                : false;
            if (performanceH264 && !h264Hardware)
                console.log('[MW] Performance: no H.264 by the hardware here — Auto as it is');
            if (tvCodec !== streamingSettings.video_codec) {
                this._codecAuto = true;
                streamingSettings.video_codec = tvCodec;
                console.log('[MW] Auto: a TV on plain HTTP — asking H.264');
            } else if (h264Hardware) {
                streamingSettings.video_codec = 'h264';
                console.log('[MW] Auto under Performance: asking H.264');
            } else if (this._codecAuto) {
                // The browser is asked about its AV1 only where the answer counts.
                const av1 = hevcFailedHere()
                    ? { hardware: await av1HardwareHere({ gecko: IS_GECKO }), gecko: IS_GECKO }
                    : {};
                streamingSettings.video_codec = autoLaunchCodec(
                    host.serverCodecModeSupport || 0,
                    undefined,
                    undefined,
                    undefined,
                    av1,
                );
                if (streamingSettings.video_codec !== 'hevc')
                    console.log(
                        '[MW] Auto: HEVC failed in this browser before — asking ' +
                            (streamingSettings.video_codec === 'av1' ? 'AV1' : 'H.264') +
                            ` (AV1 by the hardware here: ${av1.hardware ? 'yes' : 'no'})`,
                    );
            }
        }
        // Whatever codec Auto named above, the host is told it was Auto: a
        // native host whose hardware HEVC refuses to start then streams its
        // hardware H.264 instead of HEVC in software (issue #54). A codec
        // chosen by hand, or forced by a fallback relaunch, is kept.
        streamingSettings.codec_auto = !codecOverride && this._codecAuto === true;
        // « PyroWave (Wired LAN only) »: asked of a host that says it codes it,
        // by a browser that decodes it, with the HDR box off; otherwise this
        // launch is an Auto one, without a word (util/PyrowaveCodec.js). Read
        // before the native host's HDR below, which follows the screens and
        // gives way to PyroWave on the host (8-bit SDR).
        applyPyrowaveChoice(streamingSettings, host, { codecOverride, hdrOverride });
        // The native host decides HDR from both screens, never from the
        // checkbox: asked whenever this screen can show it, granted when the
        // host's display is in HDR. An SDR screen gets SDR from an HDR host —
        // the host's OS tone-maps its desktop into the 8-bit capture. A codec
        // fallback that dropped HDR because this browser failed to decode it
        // is the one thing that keeps it off, until the next launch.
        const nativeHost = host.backendType === 'native';
        if (nativeHost && (codecOverride === 'h264' || hdrOverride === false)) {
            this._nativeHdrDeclined = true;
        }
        if (nativeHost) {
            const cap = await hdrClientCapability();
            streamingSettings.hdr_enabled =
                hdrOverride === true || (cap.ok && !this._nativeHdrDeclined);
            console.log(
                '[MW] Native host: HDR ' +
                    (streamingSettings.hdr_enabled ? 'asked' : 'not asked') +
                    ' (display=' +
                    cap.display +
                    ' webgpu=' +
                    cap.webgpu +
                    ' decode=' +
                    cap.decode +
                    (this._nativeHdrDeclined ? ', declined by the decoder' : '') +
                    ')',
            );
        }
        // HDR is never asked of the host for a client that cannot show it —
        // display in an HDR mode, WebGPU, a 10-bit decoder. The settings page
        // greys the box out on such a device; this catches a preference saved
        // while the desktop was still in HDR (Windows toggle, a laptop moved to
        // another screen). PQ pixels on an SDR output clip.
        // Dev: mw_hdr_request = '1' asks anyway — the way to exercise the
        // HDR→SDR tone-map path on an SDR screen.
        if (streamingSettings.hdr_enabled && !nativeHost) {
            const cap = await hdrClientCapability();
            let devForce = false;
            try {
                devForce = localStorage.getItem('mw_hdr_request') === '1';
            } catch (e) {}
            if (!cap.ok && !devForce) {
                console.log(
                    '[MW] HDR preference ignored: display=' +
                        cap.display +
                        ' webgpu=' +
                        cap.webgpu +
                        ' decode=' +
                        cap.decode,
                );
                streamingSettings.hdr_enabled = false;
            }
        }
        // Auto's H.264 (this browser's HEVC failed) is asked without HDR: H.264
        // HDR is High 4:4:4 Predictive 10-bit, which nearly nothing decodes, and
        // H.264 SDR is where the fallback from HEVC would have ended anyway.
        // Auto's AV1 in its place is asked in SDR too: what the bench measured
        // (07/11/2026), and an AV1 HDR that failed would fall back through the
        // HEVC this browser already failed (StreamView's fallback chain).
        // With 4:4:4 asked it stays H.264, as before: AV1 4:4:4 was not measured.
        const autoInstead =
            streamingSettings.video_codec === 'h264' || streamingSettings.video_codec === 'av1';
        if (this._codecAuto && !codecOverride && autoInstead) {
            if (streamingSettings.video_codec === 'av1' && streamingSettings.chroma_444_enabled) {
                console.log('[MW] Auto: 4:4:4 asked — H.264 rather than AV1');
                streamingSettings.video_codec = 'h264';
            }
            if (streamingSettings.hdr_enabled)
                console.log(
                    `[MW] Auto in ${streamingSettings.video_codec === 'av1' ? 'AV1' : 'H.264'}: HDR not asked`,
                );
            streamingSettings.hdr_enabled = false;
        }
        // The codec HDR asks for (hdrLaunchCodec): HEVC for an AV1 this
        // browser hands opaque and breaks on import (WebKit); AV1 for Auto's
        // HEVC with the enhancer, which only AV1's readback keeps in HDR.
        const hdrOn = streamingSettings.hdr_enabled === true;
        const enhanced = streamingSettings.video_enhancement === 'on';
        const autoAv1 = !codecOverride && this._codecAuto === true && hdrOn && enhanced;
        const hdrCodec = hdrLaunchCodec(streamingSettings.video_codec, hdrOn, {
            auto: autoAv1,
            enhanced,
            hostAv1Hdr: ((host.serverCodecModeSupport || 0) & SCM_AV1_MAIN10) !== 0,
            av1Software: autoAv1 ? await av1HdrSoftwareDecode() : false,
        });
        if (!codecOverride && hdrCodec !== streamingSettings.video_codec) {
            console.log(
                hdrCodec === 'av1'
                    ? '[MW] Auto, HDR with the enhancer: HEVC frames cannot be read here — asking AV1 HDR'
                    : '[MW] AV1 HDR: this browser hands its frames opaque — asking HEVC HDR',
            );
            streamingSettings.video_codec = hdrCodec;
        }

        // 4:4:4 is asked of the host only in a codec this browser decodes it in
        // (HEVC RExt, H.264 High 4:4:4). Chrome on Windows once decoded
        // neither: asked anyway, the stream came up, failed three decodes and
        // fell back to 4:2:0 H.264 three seconds later (B7, 03/09/2026).
        // Chrome 157 on Windows with an RTX decodes HEVC 4:4:4 (13/11/2026):
        // the answer depends on the browser and the GPU. A browser that
        // decodes only H.264 4:4:4 is asked H.264 4:4:4 rather than an HEVC one
        // it would drop in the same way (25/09/2026, Chrome on an AMD iGPU).
        // The settings page greys the box out when neither can; this catches a
        // preference saved on another browser (the settings travel with the
        // account), and says so.
        if (streamingSettings.chroma_444_enabled) {
            const cap = await chroma444ClientCapability();
            const asked = streamingSettings.video_codec;
            const codec = chroma444Codec(asked, cap);
            if (!codec) {
                console.log(
                    `[MW] 4:4:4 preference ignored: this browser decodes no 4:4:4 in ${asked || 'hevc'}`,
                );
                this._chroma444Declined = 'no 4:4:4 decoder';
                streamingSettings.chroma_444_enabled = false;
                // Said once: the preference is put away in this browser, whose
                // settings page greys the box out anyway.
                if (this._persistChroma444Disabled() && !codecOverride)
                    Toast.warning(t('settings.chroma444BrowserUnsupported'));
            } else if (codec !== (asked || 'hevc')) {
                console.log(
                    `[MW] 4:4:4: this browser decodes it in ${codec} only — asking ${codec}`,
                );
                streamingSettings.video_codec = codec;
            }
        }

        // Mobile: request lower-bandwidth audio (10ms Opus frames, half the
        // packet rate) to ease transmission on constrained networks. Negligible
        // quality loss on phone speakers.
        if (IS_MOBILE_OR_TABLET) {
            streamingSettings.low_audio = true;
        }

        // Power Saving (mobile): force the native video transport, UDP first.
        // webrtc-media-udp is tried before any TCP/DataChannel fallback, so the
        // <video> pipeline (no canvas) and UDP have priority. The other settings
        // (H.264, no HDR/enhancement, no tearing, 720p/60) are already in the stored
        // object because SettingsView applied them when the mode was enabled.
        if (streamingSettings.power_save) {
            streamingSettings.transport_mode = 'webrtc-media-udp';
        }

        // No STUN answer: the backend skips the UDP rungs for an internet
        // browser instead of letting each one run to its ICE deadline. So it
        // does where UDP failed toward this host on this kind of network and
        // another rung carried the stream (issue #48), until UDP is tried
        // again (util/UdpMemory.js). Never on the host's own network.
        if (this._udpSkipped === undefined) {
            this._udpSkipped = this._viewerOnLan === true ? null : skipUdpFor(host && host.uuid);
            if (this._udpSkipped)
                console.log(
                    `[MW] UDP failed toward this host on this network before — UDP rungs` +
                        ` skipped (${this._udpSkipped.skip}/${this._udpSkipped.of}, tried` +
                        ' again after that or a day)',
                );
        }
        if ((await this._udpProbe) === false || this._udpSkipped)
            streamingSettings.udp_blocked = true;
        // No WebCodecs in this browser (a hardened Firefox turns them off): the
        // DataChannel and WebSocket transports have no decoder to give frames
        // to. The browser's own WebRTC video first, in H.264 (util/NoWebCodecs.js).
        // After every codec step above, so none of them turns it back.
        const codecsHere = {
            hasVideoDecoder: hasVideoDecoder(),
            hasWebRtc: hasWebRtc(),
            plainHttpTv: this._plainHttpTv === true,
        };
        if (wantsOwnVideo(codecsHere)) {
            streamingSettings = launchWithoutWebCodecs(streamingSettings, codecsHere);
            console.log(
                '[MW] No WebCodecs in this browser — asking H.264 on its own WebRTC video' +
                    ` (${streamingSettings.transport_mode})`,
            );
        }
        // This browser's own settings leave WebRTC off or relay-only (issue
        // #73): no WebRTC rung can connect. The WebSocket transport needs no
        // WebRTC, but it rides the TLS connection that serves the page, so the
        // backend keeps it only for a browser that reached the host directly
        // (its LAN address, or a domain of its own). Through the rendezvous
        // nothing can stream: say so before /start, so nothing is started on
        // the host — nor quit, which would end a game left running there.
        const webrtcLimit = this._webrtcLimit();
        if (webrtcLimit && (isTunnelMode() || pageCameThroughTunnel())) {
            iosAudioUnlock.release();
            this._hideRelaunchLoader();
            if (this.hostListView) {
                this.hostListView.clearLaunching({ failed: true });
                this.hostListView.start();
            }
            Toast.error(t(webrtcLimit === 'off' ? 'launch.webrtcOff' : 'launch.webrtcRelayOnly'), {
                sticky: true,
            });
            this.transition('app_list');
            return;
        }
        if (webrtcLimit) streamingSettings.transport_mode = 'wss';

        // Aspect ratio → the backend derives the even width from this "W:H"
        // string. The goal is a frame the HOST fills edge to edge, since anything
        // else comes back with black bars encoded into the picture.
        //
        //   1. an explicit Settings choice wins, and the probe stays out of it;
        //   2. otherwise the ratio the last session measured for this host, so a
        //      known host starts correct from its first frame;
        //   3. otherwise 16:9, corrected within seconds by the probe.
        //
        // Sunshine publishes no display format, so this is the only way to know
        // (see stream/AspectProbe.js).
        //
        // The native host needs none of the above: it streams its display's own
        // shape whatever is asked (only the height is ours), states it in the
        // launch reply, and rebuilds the stream at the new shape when its
        // display changes mode — see _adoptNativeFormat. So for it the ratio is
        // always Auto, whatever Settings say, and whatever the display's shape:
        // the white list of screen ratios is the probe's, which a host that
        // tells its size does not need.
        //
        // Before any of that, the resolution choice becomes the size this
        // launch asks for (util/StreamResolution.js): a fixed rung leaves the
        // width to the ratio logic above; Auto on a native host, "Match my
        // screen" and "Custom" fix both — the size IS the shape, so the probe
        // and the memory stay out of it — and tell a native host to fit its
        // display's shape inside that box (upscaling, and switching its
        // display to the size, for "Match my screen" only). Auto and "Match my
        // screen" follow this screen: turned or moved to another monitor, the
        // stream is relaunched at the new size (_onClientScreenChanged).
        //
        // The frame rate is resolved first, since the pixel budget below
        // weighs the two together (the automatic bitrate the size brings
        // counts its pixels only).
        const fpsAuto = !(streamingSettings.stream_fps > 0);
        this._applyResolvedFps(streamingSettings);
        // What this browser has earned from this host: read once per launch the
        // viewer asked for, a codec fallback carries on with it.
        if (!codecOverride || !this._autoCeiling) this._startAutoCeiling(host, streamingSettings);
        else this._autoCeiling.reopen();
        const choice = readResolutionChoice(streamingSettings);
        const sizeAt = (autoMaxHeight) =>
            resolveStreamSize(
                {
                    mode: choice.mode,
                    height: streamingSettings.stream_height,
                    customWidth: choice.customWidth,
                    customHeight: choice.customHeight,
                },
                {
                    nativeHost,
                    touch: IS_HANDHELD,
                    // A TV's Auto stops at 720 lines: latency first.
                    tv: IS_TV,
                    // "MoonlightWeb Virtual Display" or an app in gamescope: the
                    // screen is made for this stream, so every choice names an
                    // exact size instead of a box to fit into (see
                    // util/StreamResolution.js).
                    virtualDisplay: app?.isMadeForStream === true,
                    autoMaxHeight,
                    // The presets' rules: Performance's ceiling follows where
                    // the host sees this browser, Balanced works at the host's
                    // shape as its last session here told it.
                    lan: this._viewerOnLan === true,
                    hostAspect: nativeHost ? loadHostAspect(host.uuid) : null,
                },
            );
        this._fpsAuto = fpsAuto;
        // Which Auto the live settings' Auto goes back to (_applyLiveSettings).
        this._autoResolution = isAutoMode(choice.mode) ? choice.mode : 'auto';
        const askedFps = streamingSettings.stream_fps;
        const decodeLimit = await hardwareDecodeLimit(streamingSettings.video_codec);
        const askAt = this._autoCeilingAsk(
            sizeAt,
            streamingSettings,
            askedFps,
            choice.mode,
            fpsAuto,
            decodeLimit,
        );
        if (!codecOverride) await this._guardAutoCeiling(askAt, streamingSettings);
        const size = sizeAt(autoMaxHeightFor(this._autoCeilingBudget()));
        const budgeted = this._applyPixelBudget(streamingSettings, size, choice.mode, fpsAuto);
        const bounded = this._capToDecoder(budgeted, decodeLimit);
        if (this._autoCeiling) this._autoCeiling.weigh(askAt, isAutoMode(choice.mode) || fpsAuto);
        this._applyResolvedSize(streamingSettings, bounded);
        if (IS_TV) this._warnTvOverAsk(streamingSettings, isAutoMode(choice.mode) && fpsAuto);
        // A gamescope session keeps the size it was started at (a new size
        // would only find it again, framed): turning the phone relaunches
        // nothing there.
        this._sizeFollowsScreen = size.followsScreen && app?.isGamescope !== true;
        this._sizeOnVirtualDisplay = app?.isMadeForStream === true;
        // The ladder's session-only rung and bitrate outrank the choice: a
        // relaunch through here (a codec fallback under congestion) keeps
        // what the ladder brought the stream down to.
        for (const key of ['stream_height', 'stream_bitrate']) {
            const o = this._degradeOverrides || {};
            if (o[key] !== undefined) streamingSettings[key] = o[key];
        }
        // …and a preset's floor never asks more lines than that rung.
        if (streamingSettings.stream_min_height > streamingSettings.stream_height)
            streamingSettings.stream_min_height = streamingSettings.stream_height;
        // A bitrate the viewer set, under the administrator's ceiling.
        if (streamingSettings.stream_bitrate > 0)
            streamingSettings.stream_bitrate = limitBitrateKbps(streamingSettings.stream_bitrate);
        // A stored ratio counts only when a debug build forced it and said so
        // (SettingsView marks it): the dropdown left the product in 0.3.1, and
        // a "4:3" a user forced before then is Auto from here on.
        const chosenAspect =
            streamingSettings.stream_aspect_forced === true
                ? streamingSettings.stream_aspect
                : 'auto';
        // The shape the budget and the decoder left (`bounded`), not Auto's box
        // before them: 1080 lines at the box's 2216:1440 made a 16:10 screen's
        // Quality stream 1662x934 of a 16:9 host (30/11/2026).
        if (bounded.aspect) {
            streamingSettings.stream_aspect = bounded.aspect;
            // The native host still states the shape it settled on, and that
            // is worth remembering for the next fixed-rung launch.
            this._aspectAuto = nativeHost;
        } else {
            this._aspectAuto = nativeHost || !chosenAspect || chosenAspect === 'auto';
            streamingSettings.stream_aspect = this._aspectAuto
                ? loadHostAspect(host.uuid) || DEFAULT_ASPECT
                : chosenAspect;
        }
        streamingSettings.follow_display_shape = nativeHost;
        console.log(
            '[MW] Resolution ' +
                choice.mode +
                ' → ' +
                (size.height || 'native') +
                (size.aspect ? ' @ ' + size.aspect : '') +
                (size.fitBox ? (size.allowUpscale ? ' (box, may upscale)' : ' (box)') : '') +
                (streamingSettings.stream_min_height > 0
                    ? ', floor ' + streamingSettings.stream_min_height + ' lines'
                    : '') +
                (streamingSettings.stream_preset
                    ? ' — preset ' + streamingSettings.stream_preset
                    : ''),
        );

        try {
            // Asked once more if the line to the machine drops under it
            // (launchAppKeepingLine): the second press the person would make.
            // With the stream join PIN when the server asks it (_startWithPin).
            const result = await this._startWithPin(
                host,
                app,
                streamingSettings,
                !!codecOverride || !!(opts && opts.autoCeilingRetried),
            );
            // Log only safe fields — never log the full response as it may contain
            // internal IP info (e.g. sessionUrl exposes Sunshine's LAN address).
            console.log('[MW] Launch result:', {
                status: result.status,
                videoCodec: result.videoCodec,
                gamingMode: result.gamingMode,
                transport: result.transport,
                transport_mode: result.transport_mode,
                upnpAvailable: result.upnpAvailable,
                signalingUrl: result.signalingUrl,
            });

            // Stop pressed while this launch was in flight — the session is
            // already up on the host, so hand it straight back.
            if (this._startupAborted) {
                console.warn('[MW] Launch completed after an abort — quitting the new session');
                if (result.status === 'streaming') {
                    try {
                        await BackendClient.quitApp(host.uuid, { session_slot: 0 });
                    } catch (e) {
                        /* ignore */
                    }
                }
                return;
            }

            if (result.status === 'streaming') {
                // Dismiss "Launching..." toast so only the current status is visible
                await Toast.dismissAll();
                Toast.success(t('launch.started', { name: app.name }));
                // Streaming, but over the WebSocket transport because of the
                // browser's WebRTC settings: say why it may be slower.
                if (webrtcLimit) Toast.warning(t('launch.webrtcWss'));

                // ── Streaming overlay guard ────────────────────────────────
                // Push a guard state so Back from streaming goes to Apps.
                // The guard is consumed by popstate, leaving Apps in history.
                this._nav.overlay = 'streaming';
                this.transition('streaming');

                // Pause main view timers (apps view, which has no polling,
                // but hosts might resume polling when we return)
                if (this.hostListView && typeof this.hostListView.stop === 'function') {
                    this.hostListView.stop();
                }

                const guardState = {
                    view: this._GUARD_PREFIX + 'streaming',
                    mainView: this._nav.mainView,
                    hostUuid: this._nav.mainState.hostUuid,
                    hostDisplayName: this._nav.mainState.hostDisplayName,
                };
                history.pushState(guardState, '');

                // Remember context so a failed transport can be relaunched with
                // the next entry in the priority chain (see _onTransportFailed).
                this._lastStreamingSettings = streamingSettings;
                this._noteLiveQuality();
                // A codec/HDR fallback re-launch (codecOverride set) is not a
                // fresh user launch — don't re-show the shortcuts/help slide.
                this._startStreamView(result, host, streamingSettings, !!codecOverride);
                // New StreamView rendered on top — drop any bridging loader left
                // by a codec/HDR fallback re-launch.
                this._hideRelaunchLoader();
            } else {
                // 200 with a status this build doesn't stream on. Without this
                // branch nothing happened at all: state stayed 'launching'
                // forever, so the guard at the top of launchApp refused every
                // later launch, the app card kept spinning on "Launching…" and
                // any bridging loader stayed up — only a reload got out of it,
                // and the reload landed on the same dead end.
                console.error('[MW] Launch returned an unexpected status:', result.status);
                iosAudioUnlock.release();
                this._hideRelaunchLoader();
                if (this.hostListView) {
                    this.hostListView.clearLaunching({ failed: true });
                    this.hostListView.start();
                }
                Toast.error(t('launch.failed'));
                this.transition('app_list');
            }
        } catch (err) {
            // The window that asked the stream join PIN was closed: the launch
            // simply ends, nothing went wrong.
            if (isStartCancelled(err)) {
                console.log('[MW] Launch cancelled at the stream join PIN');
                iosAudioUnlock.release();
                if (this.hostListView) {
                    this.hostListView.clearLaunching();
                    this.hostListView.start();
                }
                this.transition('app_list');
                return;
            }
            // Several devices on one stream (multi_session_enabled, issue #68):
            // another device streams this host, and nobody's stream is ended
            // from here. Theirs can be joined: the card goes back to idle and
            // the join window opens.
            if (
                err &&
                err.statusCode === 409 &&
                err.responseBody &&
                err.responseBody.error === 'stream_in_use'
            ) {
                console.log('[MW] Launch: another device streams this host, join offered');
                iosAudioUnlock.release();
                this._hideRelaunchLoader();
                if (this.hostListView) {
                    this.hostListView.clearLaunching();
                    this.hostListView.start();
                }
                this.transition('app_list');
                this._showJoinPrompt(host, err.responseBody);
                return;
            }
            console.error('[MW] Launch failed:', err);
            if (this._retryBelowAutoCeiling(err, host, app, codecOverride, opts)) return;
            // Launch failed before the audio pipeline could take over the iOS
            // session hold — release it so we don't keep a silent element looping.
            iosAudioUnlock.release();
            this._hideRelaunchLoader();
            // Revert the app card stuck on "Launching..." back to its idle state
            // and resume the host poll (paused when the launch began). The
            // stream screen never opened, so the card carries the bad news
            // itself: a one-second orange fade back to neutral, saying "that
            // didn't take" and leaving a card that is plainly clickable again.
            if (this.hostListView) {
                this.hostListView.clearLaunching({ failed: true });
                this.hostListView.start();
            }
            // The host refused the launch for this browser's key: nothing was
            // started, and a PIN mends it. Never retried with another key.
            if (isLaunchKeyRefusal(err)) {
                this._showKeyRefused();
                this.transition('app_list');
                return;
            }
            // Sunshine couldn't start video capture (503) — usually no awake
            // display on the host, sometimes a macOS permission it can't be
            // granted programmatically. Show an explicit dialog whose wording and
            // repair buttons follow the payload's local_host / local_os.
            // Another app runs on the host and the server would not join it in
            // place of this one (the check above could not tell in time).
            if (err && err.responseBody && err.responseBody.code === 'app_running') {
                if (this.hostListView) this.hostListView.clearLaunching();
                this._showAppRunningDialog(host, app, Number(err.responseBody.runningAppId) || 0);
                this.transition('app_list');
                return;
            }
            if (err && err.responseBody && err.responseBody.code === 'video_capture_failed') {
                this._showVideoCaptureHelp(host, app, err.message, err.responseBody);
                this.transition('app_list');
                return;
            }
            if (isCertificateChanged(err)) {
                this._sayCertificateChanged(host, app);
                this.transition('app_list');
                return;
            }
            // The card may have been painted from the list this browser
            // remembered, and an app deleted in Sunshine since then fails here
            // like anything else — with a message that blames the wrong thing.
            // Re-ask the host: the grid drops the dead card on its own, and if
            // the app really is gone we say so instead. Not awaited — an
            // unreachable host would hold the explanation for its whole timeout,
            // so the generic message goes out now and is only replaced once the
            // host has actually answered. A display's card is gone from the
            // list while its screen sleeps too: the server's words, which say
            // to wake it, stay (display_gone).
            if (this.hostListView) {
                const displayGone =
                    !!err && !!err.responseBody && err.responseBody.code === 'display_gone';
                this.hostListView
                    .confirmAppExists(host, app)
                    .then(async (exists) => {
                        if (exists || this.state === 'streaming' || this.state === 'launching')
                            return;
                        if (displayGone) return;
                        await Toast.dismissAll();
                        Toast.error(t('launch.appGone', { name: app.name }));
                    })
                    .catch(() => {});
            }
            // Distinguish a client-side timeout (backend hung/crashed) from a
            // regular failure so the user gets a clear, actionable message.
            const msg =
                err && (err.aborted || err.message === 'server_timeout')
                    ? t('launch.timeout')
                    : err && err.statusCode === 409 && err.message === 'somebody_signed_in'
                      ? t('hosts.somebodySignedIn')
                      : err && err.message === 'not_your_stream'
                        ? t('multiSession.notYourStream')
                        : launchRefusalWords(err, app) || err.message || t('launch.failed');
            // The stream join PIN: a start this page made again on its own
            // says the stream stopped (its card asks the PIN); a click's start
            // held back for too many tries says for how long.
            let pinWords = '';
            if (isStartPinAnswer(err)) {
                pinWords =
                    codecOverride || (opts && opts.autoCeilingRetried)
                        ? t('multiSession.pinAgain')
                        : joinErrorText(err).text;
            }
            Toast.error(pinWords || msg);
            this.transition('app_list');
        }
    },

    /**
     * The /start of launchApp, with the stream join PIN when the server asks
     * for it (multi_session_enabled, issue #68). A launch from a click that is
     * answered 401 pin_required opens the PIN window (_askStartPin), and the
     * same start goes again with the four digits typed. A start this page
     * makes again on its own (@p again: another codec or HDR, a rung lower)
     * says it is the same stream and never opens the window: a refusal is
     * thrown as any other.
     * @param {object} host
     * @param {object} app
     * @param {object} streamingSettings
     * @param {boolean} again
     * @returns {Promise<any>} the server's answer; rejects with what it
     *   refused, or START_CANCELLED when the PIN window was closed
     */
    async _startWithPin(host, app, streamingSettings, again) {
        const seq = (this._startSeq = (this._startSeq || 0) + 1);
        try {
            return await BackendClient.launchAppKeepingLine(
                host.uuid,
                app.id,
                streamingSettings,
                again ? { sameStream: true } : {},
            );
        } catch (err) {
            // Only this page's launch in flight, from a click, asked for the
            // PIN it did not send.
            if (
                again ||
                !isStartPinRequired(err) ||
                seq !== this._startSeq ||
                this._startupAborted ||
                this.state !== 'launching'
            )
                throw err;
            return this._askStartPin(host, app, streamingSettings);
        }
    },

    /**
     * The PIN window of a launch the server asked the stream join PIN of. Its
     * Start sends the same start again with the PIN; a wrong PIN or too many
     * tries are said in the window, which stays; anything else closes it and
     * goes the way of any refused launch.
     * @returns {Promise<any>} as _startWithPin
     */
    _askStartPin(host, app, streamingSettings) {
        return new Promise((resolve, reject) => {
            /** @type {{close: () => void}|null} */
            let win = null;
            const cancelled = () => {
                const e = /** @type {any} */ (new Error(START_CANCELLED));
                e.startCancelled = true;
                return e;
            };
            win = showMultiSessionJoinDialog({
                purpose: 'start',
                hostName: host.displayName || host.name || '',
                theirApp: app.name || '',
                pinRequired: true,
                onJoin: async (pin) => {
                    // The launch was stopped while the window was open: it
                    // ends here, and nothing is sent.
                    if (this._startupAborted || this.state !== 'launching') {
                        if (win) win.close();
                        reject(cancelled());
                        return;
                    }
                    // This click is the last gesture before the stream, as the
                    // launch click was: the sound and the fullscreen are taken
                    // now, before anything is awaited.
                    iosAudioUnlock.prepareForLaunch(48000);
                    this._enterLaunchFullscreen();
                    let result;
                    try {
                        result = await BackendClient.launchAppKeepingLine(
                            host.uuid,
                            app.id,
                            streamingSettings,
                            { pin },
                        );
                    } catch (err) {
                        // Said in the window, which stays open.
                        if (isStartPinAnswer(err) && !this._startupAborted) throw err;
                        if (win) win.close();
                        reject(err);
                        return;
                    }
                    if (win) win.close();
                    resolve(result);
                },
                onCancel: () => reject(cancelled()),
            });
        });
    },

    /**
     * Playful confirmation shown when the user is about to stream the very PC
     * they're sitting at (the "Inception" loop). Offers the address another
     * device reaches this machine at (rendezvous, else the legacy sub-domain,
     * else the LAN IP — see _computeRemoteAccessUrls), a "Stream anyway" escape
     * hatch, and a Cancel.
     *
     * Cancel (or Escape / backdrop click) reverts the launching card and resumes polling;
     * "Stream anyway" re-invokes launchApp with the warning suppressed — done from
     * the button's own click so the iOS audio-unlock user gesture stays valid.
     */
    /**
     * Another app already runs on a host whose app outlives the stream: the
     * question Moonlight asks too. Quit it and launch this one, resume it
     * instead, or back out. The choices re-invoke launchApp from their own
     * click, so the iOS audio unlock keeps a gesture to hang on to.
     */
    /**
     * Several devices on one stream (multi_session_enabled, issue #68): @p
     * info's device streams this host. This one may join their stream, with
     * the server's PIN when it asks for one; nothing here ends theirs.
     * @param {object} host
     * @param {{owner?: string, app_id?: number, join_offered?: boolean}} info what the host said of their stream
     */
    async _showJoinPrompt(host, info) {
        if (document.querySelector('.ms-join-overlay')) return;
        // A TV on plain HTTP joins by its session alone: no PIN is asked of
        // it, and it has no key to sign the join with.
        const plainHttpTv = this._plainHttpTv === true;
        // Whether the server asks the PIN may have changed since this page
        // loaded (the admin turns it on or off): its word now, or the last one.
        if (!plainHttpTv) {
            try {
                await BackendClient.getAuthStatus();
            } catch {
                // The last word stands.
            }
        }
        if (document.querySelector('.ms-join-overlay')) return;
        const theirAppId = Number(info && info.app_id) || 0;
        const entry =
            this.hostListView && this.hostListView.appsByHost
                ? this.hostListView.appsByHost[host.uuid]
                : null;
        const theirs = ((entry && entry.apps) || []).find((a) => a.id === theirAppId);
        const hostName = host.displayName || host.name || '';
        showMultiSessionJoinDialog({
            hostName,
            ownerName:
                (info && typeof info.owner === 'string' && info.owner) || t('multiSession.someone'),
            theirApp: theirs ? theirs.name : t('appRunning.unknownApp'),
            pinRequired: !plainHttpTv && BackendClient.multiSessionPinRequired === true,
            // The server's word: no session on this PC, no Join it would take.
            joinOffered: !(info && info.join_offered === false),
            onJoin: async (pin) => {
                // This click is the last gesture before the stream, as the
                // owner's launch click: the sound and the fullscreen are
                // taken now, before anything is awaited.
                iosAudioUnlock.prepareForLaunch(48000);
                this._enterLaunchFullscreen();
                this.transition('launching');
                let token = '';
                try {
                    const joined = await BackendClient.joinStream(host.uuid, theirAppId, pin, {
                        plainHttpTv,
                    });
                    // The seat's invitation ("/p/<token>"); its cookie is set
                    // (on plain HTTP, the server keeps it for this TV).
                    token = seatTokenOf(joined && joined.url);
                    if (!token) throw new Error(t('launch.failed'));
                } catch (err) {
                    // Still on the dialog, which says why.
                    iosAudioUnlock.release();
                    this.transition('app_list');
                    throw err;
                }
                // Not awaited: the dialog goes, and the stream opens on this
                // page as the owner's does.
                this._openJoinedStream(host, theirs || null, token);
            },
            onCancel: () => {
                if (this.hostListView) {
                    this.hostListView.clearLaunching();
                    this.hostListView.start();
                }
            },
        });
    },

    /**
     * The stream this device joined (_showJoinPrompt), opened on this page as
     * the owner's own: the launching card, the stream's start-up steps, the
     * owner's bar with Leave for Stop, and the app list back once it ends.
     * Its seat is a guest's, by the invitation @p token the join handed over.
     * @param {object} host
     * @param {object|null} app their app, when this list knows it
     * @param {string} token
     */
    async _openJoinedStream(host, app, token) {
        const hostName = host.displayName || host.name || '';
        if (app) Toast.info(t('launch.launching', { name: app.name }));
        /** @type {GuestLeg|null} */
        let leg = null;
        try {
            const info = await BackendClient.playerInfo(token);
            // This device's own settings, as its own launches read them.
            let settings = {};
            try {
                settings = JSON.parse(localStorage.getItem('mw-streaming-settings') || '{}') || {};
            } catch (e) {
                console.warn('[MW] Failed to parse streaming settings from localStorage:', e);
            }
            settings = migratePreset(settings);
            // As an invitation's Join: a browser that cannot decode HEVC says
            // so now, and the shared stream goes H.264 once. A TV on plain
            // HTTP shows it in its own <video>, in H.264, as its own launches.
            const codec =
                this._plainHttpTv === true ||
                (info && info.shared_feed === true && !(await hevcClientDecodes()))
                    ? 'h264'
                    : undefined;
            leg = {
                token,
                ladder: new GuestLadder(),
                joined: { host, app, settings },
                info: () => info || {},
                onJoin: (args, transportIndex, c, rejoin) =>
                    this._runGuestLeg(
                        /** @type {GuestLeg} */ (leg),
                        args,
                        transportIndex,
                        c,
                        rejoin,
                    ),
                // Left, or gone: back to the app list.
                refresh: () => this._leaveJoinedStream(),
                renderEnded: (notice) => this._leaveJoinedStream(joinedEndToast(notice, hostName)),
            };
            await this._runGuestLeg(
                leg,
                {
                    // Auto, from this screen: the host works the picture out.
                    height: 'auto',
                    ...guestScreen(),
                    // Mouse gaming mode as a launch from this device has it:
                    // off unless its settings turned it on.
                    gaming: settings.gaming_mode === true,
                    touchScreen: settings.touch_screen === true,
                    // The first pad pressed, as the owner's stream takes it.
                    padKey: null,
                },
                0,
                codec,
            );
        } catch (err) {
            console.error('[MW] Joining the stream failed:', err);
            if (leg && leg.live) {
                this._leaveJoinedStream();
                Toast.error(t('stream.streamDisconnected'));
                return;
            }
            // The seat goes with the launch that never came.
            BackendClient.playerLeave().catch(() => {});
            iosAudioUnlock.release();
            this._hideRelaunchLoader();
            if (this.hostListView) {
                this.hostListView.clearLaunching({ failed: true });
                this.hostListView.start();
            }
            this.transition('app_list');
            // Their stream ended on the way: said as the join dialog says it.
            const code = err && err.responseBody && err.responseBody.error;
            Toast.error(
                code === 'session_ended' ? t('multiSession.streamEnded') : t('launch.failed'),
            );
        }
    },

    /**
     * A joined device's stream is on screen (_runGuestLeg, its first view):
     * what the owner's launch does at that moment. Back leaves it.
     * @param {GuestLeg} leg
     */
    _enterJoinedStream(leg) {
        const app = leg.joined && leg.joined.app;
        Toast.dismissAll().then(() => {
            if (app) Toast.success(t('launch.started', { name: app.name }));
        });
        this._nav.overlay = 'streaming';
        this.transition('streaming');
        if (this.hostListView && typeof this.hostListView.stop === 'function') {
            this.hostListView.stop();
        }
        history.pushState(
            {
                view: this._GUARD_PREFIX + 'streaming',
                mainView: this._nav.mainView,
                hostUuid: this._nav.mainState.hostUuid,
                hostDisplayName: this._nav.mainState.hostDisplayName,
            },
            '',
        );
    },

    /**
     * A joined device's stream is over (left, or ended for everyone): back to
     * the app list, as the owner's Stop goes, saying @p toast when given.
     * @param {string} [toast]
     */
    _leaveJoinedStream(toast) {
        this.streamView = null;
        this._hideRelaunchLoader();
        StreamView.releaseSoftKeyboard();
        iosAudioUnlock.release();
        if (this.hostListView) this.hostListView.clearLaunching();
        // Back already taken (popstate): its own way to the list.
        if (this._nav.overlay === 'streaming') {
            this._nav.overlay = null;
            this.transition('host_list');
            if (history.state && history.state.view === this._GUARD_PREFIX + 'streaming') {
                history.back();
            } else {
                this._renderMainView();
                history.replaceState({ view: 'hosts' }, '', '/');
            }
        } else if (this.state === 'launching') {
            this.transition('app_list');
            if (this.hostListView) this.hostListView.start();
        }
        if (toast) Toast.info(toast);
    },

    _showAppRunningDialog(host, app, runningId) {
        // A question about the launch: the page it is asked over, not a loader.
        hideAppLinkLoader();
        if (document.querySelector('.app-running-overlay')) return;
        const entry =
            this.hostListView && this.hostListView.appsByHost
                ? this.hostListView.appsByHost[host.uuid]
                : null;
        const apps = (entry && entry.apps) || [];
        const runningApp = apps.find((a) => a.id === runningId) || null;
        const runningName = runningApp ? runningApp.name : t('appRunning.unknownApp');

        const overlay = document.createElement('div');
        overlay.className = 'pairing-overlay app-running-overlay';
        const resumeHtml = runningApp
            ? `<button class="btn btn-secondary app-running-resume">${escapeHtml(
                  t('appRunning.resume', { name: runningName }),
              )}</button>`
            : '';
        overlay.innerHTML = `
            <div class="pairing-dialog" role="dialog" aria-modal="true">
                <h3>${escapeHtml(t('appRunning.title'))}</h3>
                <p class="pairing-instruction">${escapeHtml(
                    t('appRunning.body', {
                        running: runningName,
                        host: host.displayName || host.name || '',
                        app: app.name,
                    }),
                )}</p>
                <p class="pairing-instruction app-running-error" hidden></p>
                <div class="pairing-actions pairing-actions-stack app-running-actions">
                    <button class="btn btn-danger app-running-quit">${escapeHtml(
                        t('appRunning.quitAndLaunch', { name: app.name }),
                    )}</button>
                    ${resumeHtml}
                    <button class="btn btn-secondary app-running-cancel">${escapeHtml(
                        t('common.cancel'),
                    )}</button>
                </div>
            </div>
        `;

        let busy = false;
        const onKey = (e) => {
            if (e.key === 'Escape' && !busy) cancel();
        };
        const cleanup = () => {
            document.removeEventListener('keydown', onKey);
            overlay.remove();
        };
        const cancel = () => {
            cleanup();
            // Nothing failed: the viewer chose not to go on.
            if (this.hostListView) {
                this.hostListView.clearLaunching();
                this.hostListView.start();
            }
        };
        const resume = () => {
            cleanup();
            if (this.hostListView) this.hostListView.clearLaunching();
            this.launchApp(host, runningApp, undefined, undefined, {
                skipSelfStreamWarn: true,
                runningChecked: true,
            });
        };
        const quitAndLaunch = async () => {
            if (busy) return;
            busy = true;
            // The gesture is this click; the quit below outlasts it.
            iosAudioUnlock.prepareForLaunch(48000);
            const quitBtn = overlay.querySelector('.app-running-quit');
            overlay.querySelectorAll('button').forEach((b) => (b.disabled = true));
            quitBtn.textContent = t('appRunning.quitting', { name: runningName });
            try {
                await BackendClient.stopHostSession(host.uuid);
            } catch (e) {
                // Several devices on one stream (issue #68): one that joined
                // it keeps it from being ended for everyone from here.
                if (e && e.responseBody?.error === 'not_your_stream') {
                    busy = false;
                    cleanup();
                    iosAudioUnlock.release();
                    if (this.hostListView) {
                        this.hostListView.clearLaunching();
                        this.hostListView.start();
                    }
                    Toast.error(t('multiSession.stopSessionRefused'));
                    return;
                }
                console.error('[MW] Quitting the running app failed:', e);
                busy = false;
                iosAudioUnlock.release();
                overlay.querySelectorAll('button').forEach((b) => (b.disabled = false));
                quitBtn.textContent = t('appRunning.quitAndLaunch', { name: app.name });
                const errEl = /** @type {HTMLElement} */ (
                    overlay.querySelector('.app-running-error')
                );
                errEl.textContent = t('appRunning.quitFailed', { name: runningName });
                errEl.hidden = false;
                return;
            }
            cleanup();
            host.currentGameId = 0;
            // Its seat's answer too, where each device has one (MultiSeat).
            if (this.hostListView && this.hostListView.forgetDeviceRunning)
                this.hostListView.forgetDeviceRunning(host.uuid);
            if (this.hostListView) this.hostListView.clearLaunching();
            this.launchApp(host, app, undefined, undefined, {
                skipSelfStreamWarn: true,
                runningChecked: true,
            });
        };

        overlay.querySelector('.app-running-cancel').addEventListener('click', cancel);
        const resumeBtn = overlay.querySelector('.app-running-resume');
        if (resumeBtn) resumeBtn.addEventListener('click', resume);
        overlay.querySelector('.app-running-quit').addEventListener('click', quitAndLaunch);
        overlay.addEventListener('click', (e) => {
            if (e.target === overlay && !busy) cancel();
        });
        document.addEventListener('keydown', onKey);
        document.body.appendChild(overlay);
    },

    async _showSelfStreamWarning(host, app) {
        hideAppLinkLoader();
        // Guard against a double-open (e.g. a replayed click).
        if (document.querySelector('.self-stream-overlay')) return;

        const overlay = document.createElement('div');
        overlay.className = 'pairing-overlay self-stream-overlay';
        // The dialog opens on the click, the address joins it when known: right
        // after the instance starts, the status request can queue behind other
        // slow ones for seconds, and the choice never depended on it.
        overlay.innerHTML = `
            <div class="pairing-dialog">
                <h3>${escapeHtml(t('selfStream.title'))}</h3>
                <p class="pairing-instruction">${escapeHtml(t('selfStream.body'))}</p>
                <div class="self-stream-url-slot"></div>
                <label class="self-stream-mute">
                    <input type="checkbox" class="self-stream-mute-check">
                    <span>${escapeHtml(t('selfStream.dontShowAgain'))}</span>
                </label>
                <div class="pairing-actions">
                    <button class="btn btn-secondary self-stream-cancel">${escapeHtml(
                        t('common.cancel'),
                    )}</button>
                    <button class="btn self-stream-go">${escapeHtml(
                        t('selfStream.streamAnyway'),
                    )}</button>
                </div>
            </div>
        `;

        const onKey = (e) => {
            if (e.key === 'Escape') cancel();
        };
        const cleanup = () => {
            document.removeEventListener('keydown', onKey);
            overlay.remove();
        };
        const cancel = () => {
            cleanup();
            // Revert the app card stuck on "Launching..." and resume the host poll
            // (both paused by HostListView before it called onLaunchApp). No
            // alert colour: nothing failed, the user chose not to go on.
            if (this.hostListView) {
                this.hostListView.clearLaunching();
                this.hostListView.start();
            }
        };
        const proceed = () => {
            // Kept only on the way in: Cancel says this launch was a mistake,
            // and the warning is what catches the next one.
            const mute = /** @type {HTMLInputElement} */ (
                overlay.querySelector('.self-stream-mute-check')
            );
            if (mute && mute.checked) {
                try {
                    localStorage.setItem(SELF_STREAM_WARN_KEY, 'off');
                } catch {}
            }
            cleanup();
            this.launchApp(host, app, undefined, undefined, { skipSelfStreamWarn: true });
        };

        overlay.querySelector('.self-stream-cancel').addEventListener('click', cancel);
        overlay.querySelector('.self-stream-go').addEventListener('click', proceed);
        overlay.addEventListener('click', (e) => {
            if (e.target === overlay) cancel();
        });
        document.addEventListener('keydown', onKey);
        document.body.appendChild(overlay);

        // The "reach me from elsewhere" URL, best-effort. Plain (non-clickable)
        // text so the user can select and copy it into a browser on another
        // device.
        const info = await this._computeRemoteAccessUrls();
        const url = info && info.url ? info.url : '';
        const slot = overlay.querySelector('.self-stream-url-slot');
        if (!url || !slot || !overlay.isConnected) return;
        const offlineHtml =
            url === info.rendezvousUrl && !info.rendezvousOnline
                ? `<p class="setting-desc">${escapeHtml(t('admin.rendezvousOffline'))}</p>`
                : '';
        slot.innerHTML = `<p class="self-stream-url">${escapeHtml(t('selfStream.useUrl'))}
                   <span class="self-stream-url-value">${escapeHtml(url)}</span></p>${offlineHtml}`;
    },

    /**
     * Explicit modal shown when Sunshine can't start video capture (503 on
     * /launch). The dominant cause is a display problem on the HOST — none
     * connected, or a locked session whose screen went to sleep: a blanked
     * output stops producing frames, so the host's capture backend has nothing
     * to grab. macOS adds a second cause of its own, a missing Screen Recording
     * permission, so its wording is a separate branch instead of the headline.
     *
     * The two repair buttons drive /api/system/* , which act on the machine
     * running MoonlightWeb — NOT on the Sunshine host being launched. They are
     * therefore offered only when that host IS this machine (`local_host` from
     * the backend) and this browser sits on it; for a remote host they would
     * restart the wrong PC's Sunshine. Likewise the privacy pane exists only on
     * macOS, so that button follows the host machine's real OS (`local_os`).
     *   1. Open the Screen Recording settings pane so the user can grant it.
     *   2. Restart Sunshine + retry the launch. macOS only applies a freshly
     *      granted TCC permission to a *relaunched* process, so a Sunshine that
     *      was already running keeps failing capture even after the user ticks
     *      the box — the reason the dialog "reappears even though I authorized
     *      it". Restarting Sunshine is what actually clears the error, and it
     *      re-runs the encoder probe everywhere else too, which is the fix once
     *      a display is back.
     * Buttons are stacked (column) so the long "Open Screen Recording settings"
     * label fits inside the narrow dialog instead of being clipped.
     */
    _showVideoCaptureHelp(host, app, detail, info) {
        const name = (host && (host.displayName || host.name)) || '';
        // The failing host is this very machine, and this browser is on it —
        // the only situation where the buttons below reach the right Sunshine.
        const canAct =
            !!(info && info.local_host) && this._isHostMachine() && !BackendClient.adminLocked;
        const isMac = canAct && info.local_os === 'macOS';
        // Advice differs by whose machine (and which OS) needs the fixing.
        const bodyKey = !canAct
            ? 'permission.videoCapture.bodyRemote'
            : isMac
              ? 'permission.videoCapture.bodyMac'
              : 'permission.videoCapture.bodyLocal';

        const overlay = document.createElement('div');
        overlay.className = 'pairing-overlay';
        const openBtn = isMac
            ? `<button class="btn btn-open btn-open-screenrec">${escapeHtml(
                  t('permission.videoCapture.openSettings'),
              )}</button>`
            : '';
        const hostBtns = canAct
            ? `${openBtn}
               <button class="btn btn-save btn-restart-sunshine">${escapeHtml(
                   t('permission.videoCapture.restartRetry'),
               )}</button>`
            : '';
        overlay.innerHTML = `
            <div class="pairing-dialog">
                <h3>${escapeHtml(t('permission.videoCapture.title'))}</h3>
                <p class="pairing-instruction">${escapeHtml(t(bodyKey, { name }))}</p>
                <div class="pairing-actions pairing-actions-stack">
                    ${hostBtns}
                    <button class="btn btn-secondary btn-dismiss">${escapeHtml(
                        t('common.close'),
                    )}</button>
                </div>
            </div>
        `;
        const close = () => overlay.remove();
        overlay.addEventListener('click', (e) => {
            if (e.target === overlay) close();
        });
        overlay.querySelector('.btn-dismiss').addEventListener('click', close);
        const ob = overlay.querySelector('.btn-open-screenrec');
        if (ob) {
            ob.addEventListener('click', async () => {
                try {
                    await BackendClient.openScreenRecordingSettings();
                    Toast.info(t('permission.videoCapture.opened'));
                } catch (e) {
                    console.warn('[MW] open screen recording settings failed:', e);
                    Toast.error(e.message || t('permission.videoCapture.openFailed'));
                }
            });
        }
        const rb = /** @type {HTMLButtonElement} */ (
            overlay.querySelector('.btn-restart-sunshine')
        );
        if (rb) {
            rb.addEventListener('click', async () => {
                rb.disabled = true;
                rb.classList.add('btn-loading');
                try {
                    // Stop then start so the new process reads the just-granted
                    // Screen Recording permission (TCC only applies it on
                    // relaunch) and re-runs its encoder probe against whatever
                    // display is there now. Give the fresh process a moment to
                    // open its GameStream port before retrying the launch.
                    await BackendClient.stopSunshine();
                    await new Promise((r) => setTimeout(r, 800));
                    await BackendClient.startSunshine();
                    await new Promise((r) => setTimeout(r, 3000));
                    Toast.info(t('permission.videoCapture.restarted'));
                    close();
                    if (app) this.launchApp(host, app);
                } catch (e) {
                    console.warn('[MW] restart Sunshine failed:', e);
                    Toast.error(e.message || t('permission.videoCapture.restartFailed'));
                    rb.disabled = false;
                    rb.classList.remove('btn-loading');
                }
            });
        }
        document.body.appendChild(overlay);
    },

    /**
     * Create the StreamView for a successful launch response and wire its
     * callbacks. Shared by the initial launch and transport-chain relaunches.
     * Stores the backend-reported transport fallback chain + index.
     */
    _startStreamView(result, host, streamingSettings, suppressShortcuts = false) {
        // Dual-stream bookkeeping: which backend slot this view runs on, and
        // whether the host proved able to run two concurrent sessions.
        const slot = typeof result.slot === 'number' ? result.slot : 0;
        this._activeSlot = slot;
        if (typeof result.dual_supported === 'boolean') this._dualSupported = result.dual_supported;

        // Track the fallback chain reported by the backend.
        this._transportChain = Array.isArray(result.transport_chain) ? result.transport_chain : [];
        this._transportIndex =
            typeof result.transport_index === 'number' ? result.transport_index : 0;
        // A stream's first rung starts the list of failed ones anew.
        if (this._transportIndex === 0) this._failedRungs = [];
        this._rungStartedAt = Date.now();

        // The backend dropped a transport the admin setting asked for by name
        // (wss cannot run through the rendezvous — it needs the TLS connection
        // that serves the page). Say it once per user-initiated launch, on the
        // same reasoning as the shortcuts slide below: a relaunch re-reports the
        // same substitution, and repeating it on every degrade step is noise.
        if (result.transport_dropped && !suppressShortcuts) {
            Toast.warning(
                t('transport.unavailableRemote', {
                    mode: this._transportLabel(result.transport_dropped),
                    used: this._transportLabel(this._transportChain[this._transportIndex] || ''),
                }),
            );
        }

        // The microphone was on and the host could not take it (a remote host,
        // no virtual cable…): a line of the log with the host's own reason, not
        // a banner. The 🎤 button is not drawn, which is what the viewer sees;
        // the host logs the same refusal on its side (Session.cpp).
        if (streamingSettings.mic_enabled === true && result.mic === false) {
            console.info('[Mic] Not sent:', result.mic_why || '(no reason given)');
        }

        this.streamView = this._createStreamView(result, host, streamingSettings, {
            sessionSlot: slot,
            slotUniqueId: BackendClient.clientUniqueIdForSlot(slot),
        });

        // The keyboard/gesture help slide shows once per user-initiated launch.
        // Suppress it on transport relaunches (congestion degradation / fallback
        // chain / codec fallback) so it doesn't re-pop on every degrade step.
        this.streamView._suppressShortcutsSlide = suppressShortcuts;
        // Which stream it shows, as the host answered (a boolean): the shared
        // feed after a cut, or its own encoder.
        this.streamView._fedLeg = result.fed === true;

        this._wireLiveView(this.streamView);
        this._armUpgradeTimer();
        this._adoptNativeFormat(result);
        this._startAspectProbe();
    },

    // ── Host aspect probe ─────────────────────────────────────────────────

    /**
     * Work out the host's real screen format and relaunch at it if we guessed
     * wrong: from the shape the host encoded when it refused the frame we asked
     * for, or failing that from the black bars Sunshine pads with.
     *
     * Runs only in "Auto" and only on the first stream view of a user-initiated
     * launch. The bar measurement lasts a few seconds — see stream/AspectProbe.js
     * for why that window is what keeps a letterboxed video from being mistaken
     * for a 4:3 host — after which only the host restating its own shape can
     * reopen the question.
     */
    _startAspectProbe() {
        if (!this._aspectAuto || this._aspectProbeDone) return;
        // The native host states its shape (launch reply, then `displayformat`)
        // — nothing to measure, and a measurement could only disagree.
        if (this._lastStreamNative) return;
        this._stopAspectProbe();
        this._aspectProbeStop = startAspectProbe({
            getSurface: () => (this.streamView ? this.streamView.getProbeSurface() : null),
            getRequestedAspect: () => (this._lastStreamingSettings || {}).stream_aspect,
            hostPads: !this._lastStreamNative,
            onResult: (aspect, reason) => this._onAspectMeasured(aspect, reason),
        });
    },

    // ── Native host: display format and HDR ───────────────────────────────

    /**
     * Take in what a native session started on (launch reply, or the standby's
     * reply at promotion): the frame's shape, remembered for Auto, and the
     * dynamic range on both sides of the host. Clears the state for any other
     * host, which is what switches the handlers below off.
     */
    _adoptNativeFormat(result) {
        if (!result || result.native !== true || typeof result.hdr !== 'boolean') {
            this._nativeFormat = null;
            return;
        }
        this._nativeFormat = {
            // What the renderer was built for: fixed for this view's life.
            viewHdr: result.hdr === true,
            // What the frames are now: an HDR session whose display left HDR
            // drops to SDR on its own, under a renderer still set for PQ.
            hdr: result.hdr === true,
            displayHdr: result.display_hdr === true,
            hdrCapable: result.hdr_capable === true,
        };
        // This session IS the answer to what it asked: HDR asked of an HDR
        // display on a capable encoder and still refused (a capture route with
        // no HDR) is not asked again until the wish changes; granted, a later
        // change may ask anything.
        const f = this._nativeFormat;
        const asked =
            (this._lastStreamingSettings || {}).hdr_enabled === true &&
            f.displayHdr &&
            f.hdrCapable;
        this._nativeHdrAttempt = f.hdr === asked ? null : asked;
        this._noteNativeAspect(result.stream_width, result.stream_height);
        this._followFrameBitrate(result.stream_width, result.stream_height);
        this._watchClientDynamicRange();
        // The screens may have changed while this session was being set up.
        this._reconcileNativeHdr('session start');
    },

    /**
     * Write a resolved size (util/StreamResolution.js) into a launch's
     * settings: the height, the "W:H" that fixes the width when the size
     * fixes the shape, the native host's reading of it (a box to fit, may it
     * upscale, should its display switch to it) — and the bitrate, when it is
     * the estimate's rather than the user's: the pixels the stream will
     * carry, not the ones a rung stood for in Settings. Power Saving keeps
     * its own reduced bitrate.
     */
    _applyResolvedSize(settings, size) {
        settings.stream_height = size.height;
        settings.stream_fit_box = size.fitBox;
        settings.stream_allow_upscale = size.allowUpscale;
        settings.stream_match_display = size.matchDisplay;
        // What a native host fits instead when it cannot take the display
        // mode "Match my screen" asks for: Auto's box.
        settings.stream_fallback_width = size.fallback ? size.fallback.width : 0;
        settings.stream_fallback_height = size.fallback ? size.fallback.height : 0;
        // A preset's floor (util/StreamResolution.js, presetBox): the lines a
        // native host keeps at its own shape — never more than this frame's,
        // which the budget may have brought down.
        settings.stream_min_height =
            size.minHeight > 0 && size.height > 0 ? Math.min(size.minHeight, size.height) : 0;
        if (size.aspect) settings.stream_aspect = size.aspect;
        if (settings.stream_bitrate_auto !== false && !settings.power_save) {
            settings.stream_bitrate = this._autoBitrateFor(
                settings,
                size.height || 1080,
                size.aspect || '16:9',
            );
        }
    },

    /**
     * Write the frame rate this launch asks for: "Auto" (stream_fps 0, the
     * default) is this screen's own refresh rate, measured by the browser
     * (util/RefreshRate.js) and held to AUTO_FPS_MAX — one streamed frame per
     * refresh, which is also the cadence the native host's virtual display is
     * created at, since the same measurement travels with /start. A screen
     * that could not be measured, and every fixed choice, is left exactly as
     * it is: the backend reads a 0 it still gets as 60.
     *
     * The stored preference is untouched — this is the launch's copy — and
     * the rate is resolved once per launch, not followed mid-stream: the host
     * is told of a change through `clientrefresh` and paces to it without a
     * relaunch.
     */
    /**
     * On a TV, say when the launch asks more than Auto would: the stream goes
     * as asked, the viewer chose it, but a TV's decoder may not keep up
     * (util/StreamResolution.js, tvOverAsk). Once per page and setting, not at
     * every relaunch of the same stream.
     * @param {object} settings the launch's copy, size and rate resolved
     * @param {boolean} allAuto both size and rate left to Auto
     */
    _warnTvOverAsk(settings, allAuto) {
        if (allAuto) return;
        const over = tvOverAsk({
            height: settings.stream_height > 0 ? settings.stream_height : 0,
            fps: settings.stream_fps > 0 ? settings.stream_fps : 60,
            autoFps: autoFps() || 0,
        });
        if (!over) return;
        const key = over.height + '@' + over.fps;
        if (this._tvOverAskShown === key) return;
        this._tvOverAskShown = key;
        console.warn(
            '[MW] TV asked ' + key + ' — Auto would take ' + over.autoHeight + '@' + over.autoFps,
        );
        Toast.warning(t('launch.tvOverAsk', over));
    },

    _applyResolvedFps(settings) {
        // A rate the viewer named, under the administrator's ceiling (Auto's
        // is already: util/RefreshRate.js, autoFps).
        if (settings.stream_fps > 0) {
            const held = limitFps(settings.stream_fps);
            if (held !== settings.stream_fps)
                console.log(
                    '[MW] Frame rate limit: ' + settings.stream_fps + ' → ' + held + ' fps',
                );
            settings.stream_fps = held;
            return;
        }
        const fps = autoFps();
        if (!fps) return;
        const panel = measuredFps();
        console.log(
            '[MW] Auto frame rate: ' +
                fps +
                ' fps' +
                (panel > fps ? ' (this screen refreshes at ' + panel + ' Hz)' : ''),
        );
        settings.stream_fps = fps;
    },

    /**
     * Hold the size and the frame rate of this launch under the pixel budget,
     * and tell the host what rate it may not exceed.
     *
     * A resolution and a frame rate are picked apart and multiply together;
     * whenever one of the two was ours to pick, the product is ours to keep
     * sane (util/StreamResolution.js, fitPixelBudget) — with the half that
     * was ours: a resolution or a rate the viewer named stays, and only the
     * Auto one comes down for it. Two explicit choices are left exactly as
     * asked.
     *
     * `stream_fps_max` is the ceiling the native host must respect: without
     * it, a client presenting on vsync gets the nearest divisor of its own
     * refresh within a fifth of the setting (CadenceAlign.h), which would
     * happily answer an Auto 120 with the 144 its panel runs at and put the
     * budget back where it was. A rate the viewer named carries no ceiling —
     * that alignment is worth its 20%.
     *
     * @returns {object} the size to launch at
     */
    _applyPixelBudget(settings, size, mode, fpsAuto) {
        delete settings.stream_fps_max;
        if (!isAutoMode(mode) && !fpsAuto) return size;
        const bounded = fitPixelBudget(size, settings.stream_fps, {
            clientFps: measuredFps(),
            aspect: settings.stream_aspect,
            resolutionNamed: !isAutoMode(mode),
            rateNamed: !fpsAuto,
            budget: this._autoCeilingBudget(),
        });
        if (bounded.capped) {
            console.log(
                '[MW] Pixel budget: ' +
                    (size.aspect || size.height + ' lines') +
                    ' at ' +
                    (settings.stream_fps || 60) +
                    ' fps → ' +
                    (bounded.size.aspect || bounded.size.height + ' lines') +
                    ' at ' +
                    bounded.fps +
                    ' fps',
            );
            settings.stream_fps = bounded.fps;
        }
        if (fpsAuto || bounded.capped) settings.stream_fps_max = settings.stream_fps || 60;
        return bounded.size;
    },

    /** The pixels a second this launch may spend: see AutoCeilingSession. */
    _autoCeilingBudget() {
        return this._autoCeiling ? this._autoCeiling.budget : undefined;
    },

    /** Read what this browser has earned from @p host, for this launch. */
    _startAutoCeiling(host, settings) {
        // A launch that gave up before any view ended: nothing crashed.
        if (this._autoCeiling) this._autoCeiling.end();
        this._autoCeiling = new AutoCeilingSession({
            host: host.uuid,
            codec: settings.video_codec,
            native: host.backendType === 'native',
            device: {
                tv: IS_TV,
                handheld: IS_HANDHELD,
                lowMemory: IS_LOW_MEMORY,
                powerSave: settings.power_save === true,
            },
            memory: autoCeilingMemory(undefined, undefined, tunnelHostId()),
        });
        if (this._autoCeilingPageWatch) return;
        // A tab killed from the background, or a page left, is no crash.
        this._autoCeilingPageWatch = true;
        window.addEventListener('pagehide', () => {
            if (this._autoCeiling) this._autoCeiling.pause();
        });
        document.addEventListener('visibilitychange', () => {
            if (!this._autoCeiling) return;
            if (document.hidden) this._autoCeiling.pause();
            else this._autoCeiling.resume();
        });
    },

    /**
     * What this launch comes to under a budget, the way _applyPixelBudget and
     * _capToDecoder would make it.
     * @param {(autoMaxHeight: number) => object} sizeAt the size for a ceiling
     * @param {object} settings
     * @param {number} fps the rate asked for, before any budget
     * @param {string} mode the resolution's mode
     * @param {boolean} fpsAuto
     * @param {{width:number, height:number}|null} limit the decoder's
     * @returns {(budget: number) => {width:number, height:number, fps:number,
     *            pixelRate:number}}
     */
    _autoCeilingAsk(sizeAt, settings, fps, mode, fpsAuto, limit) {
        const aspect = settings.stream_aspect;
        const clientFps = measuredFps();
        return (budget) => {
            const size = sizeAt(autoMaxHeightFor(budget));
            const fit =
                !isAutoMode(mode) && !fpsAuto
                    ? { size, fps }
                    : fitPixelBudget(size, fps, {
                          clientFps,
                          aspect,
                          resolutionNamed: !isAutoMode(mode),
                          rateNamed: !fpsAuto,
                          budget,
                      });
            return streamFootprint(
                capSizeToDecoder(capSizeToLimits(fit.size).size, limit).size,
                fit.fps,
                aspect,
            );
        };
    },

    /** The browser's outright "no" brings this launch down a rung, in the time
     *  a launch can spare. See AutoCeilingSession.guard. */
    async _guardAutoCeiling(askAt, settings) {
        if (!this._autoCeiling) return;
        await this._autoCeiling.guard(
            askAt,
            (ask, left) =>
                decoderRefuses(
                    settings.video_codec,
                    {
                        width: ask.width,
                        height: ask.height,
                        fps: ask.fps,
                        bitrate:
                            this._autoBitrateFor(
                                settings,
                                ask.height,
                                ask.width + ':' + ask.height,
                            ) * 1000,
                    },
                    left,
                ),
            AUTO_CEILING_GUARD_MS,
        );
    },

    /**
     * The host refused a launch at a rung on trial: once, it goes again a rung
     * down, with no message. Not for a host that did not answer (the network
     * then, not the rung), nor for the refusals that have their own dialog.
     * @returns {boolean} the launch is on its way again
     */
    _retryBelowAutoCeiling(err, host, app, codecOverride, opts) {
        const session = this._autoCeiling;
        if (!session || codecOverride || (opts && opts.autoCeilingRetried)) return false;
        if (this._startupAborted || !err || !(err.statusCode >= 500)) return false;
        const code = err.responseBody && err.responseBody.code;
        if (code === 'app_running' || code === 'video_capture_failed') return false;
        if (!session.refused()) return false;
        this.transition('app_list');
        this.launchApp(host, app, undefined, undefined, {
            ...opts,
            skipSelfStreamWarn: true,
            autoCeilingRetried: true,
        });
        return true;
    },

    /** The estimate's bitrate, in kbps, for a frame of that size — the LAN
     *  rule when the host sees this browser on its own network, the preset's
     *  share of it (util/StreamPreset.js bitratePresetOf) — under the
     *  administrator's ceiling. */
    _autoBitrateFor(settings, height, aspect) {
        return limitBitrateKbps(
            computeAutoBitrate(
                height,
                aspect,
                settings.chroma_444_enabled === true,
                settings.hdr_enabled === true,
                this._viewerOnLan === true,
                bitratePresetOf(settings),
            ) * 1000,
        );
    },

    /**
     * Read the administrator's ceilings from the server: awaited the first
     * time (a launch that knew none would ask, then show, more than it gets),
     * in the background after that. Never more than a second and a half.
     * The same answer says whether the host sees this browser on its own
     * network (`viewer_lan`), which the automatic bitrate follows; unread or
     * from a server that does not say, the Internet rule. It also says whether
     * this is a debug build (isDebugBuild, as the settings page reads it);
     * unread, a release build's launch.
     */
    async _readStreamLimits() {
        const read = BackendClient.getStreamingSettings()
            .then((data) => {
                setStreamLimits(data);
                this._debugBuild = isDebugBuild(data);
                this._streamLimitsRead = true;
                const lan = data && data.viewer_lan === true;
                if (lan !== (this._viewerOnLan === true))
                    console.log('[MW] Auto bitrate: ' + (lan ? 'LAN' : 'Internet') + ' rule');
                this._viewerOnLan = lan;
            })
            .catch((e) => console.info('[MW] Stream limits not read:', e && e.message));
        if (this._streamLimitsRead) return;
        await Promise.race([read, new Promise((resolve) => setTimeout(resolve, 1500))]);
    },

    /**
     * Bring a launch size under what this browser's hardware decoder takes
     * (util/DecoderLimit.js): beyond it a stream does not degrade, it does not
     * start. Every choice goes through here, a named one included — the
     * alternative to a smaller picture is none.
     */
    _capToDecoder(size, limit) {
        // The administrator's resolution first (util/StreamLimits.js): every
        // choice, a named one included, like the decoder's below.
        const admin = capSizeToLimits(size);
        if (admin.capped) {
            const { width, height } = streamLimits();
            console.log(
                '[MW] Resolution limit ' +
                    width +
                    'x' +
                    height +
                    ': ' +
                    (size.aspect || size.height + ' lines') +
                    ' → ' +
                    (admin.size.aspect || admin.size.height + ' lines'),
            );
            size = admin.size;
        }
        const { size: capped, capped: changed } = capSizeToDecoder(size, limit);
        if (changed)
            console.log(
                '[MW] Hardware decoder takes ' +
                    limit.width +
                    'x' +
                    limit.height +
                    ' at most: ' +
                    (size.aspect || size.height + ' lines') +
                    ' → ' +
                    (capped.aspect || capped.height + ' lines'),
            );
        // A size held to a hard limit carries no preset floor: raised at a
        // host shape other than the one assumed, the frame could cross that
        // very limit. The box alone, then.
        if ((admin.capped || changed) && capped.minHeight > 0) return { ...capped, minHeight: 0 };
        return capped;
    },

    /**
     * The native host said what frame it streams (launch reply, or
     * `displayformat` mid-stream): an automatic bitrate follows it — Auto
     * asked for this screen's size and got the host's, smaller; the host's
     * display changed mode under the session. Moved on the host between two
     * frames (`clientbitrate` → its rate governor's ceiling), no relaunch.
     */
    _followFrameBitrate(width, height) {
        const settings = this._lastStreamingSettings;
        if (!settings || settings.stream_bitrate_auto === false || settings.power_save) return;
        if (!(width > 0) || !(height > 0)) return;
        // The ladder holds the bitrate down: its word, not the estimate's.
        if (this._degradeOverrides && this._degradeOverrides.stream_bitrate !== undefined) return;
        const kbps = this._autoBitrateFor(settings, height, width + ':' + height);
        if (kbps === settings.stream_bitrate) return;
        console.log(
            '[MW] Bitrate follows the frame ' + width + 'x' + height + ': ' + kbps / 1000 + ' Mbps',
        );
        settings.stream_bitrate = kbps;
        if (this.streamView) this.streamView.sendClientBitrate(kbps);
    },

    /**
     * This screen changed under the stream — turned, or the window moved to a
     * monitor of another size or scale — and the choice follows this screen
     * (Auto on the native host, "Match my screen"): the stream is relaunched
     * at the new size, seamlessly where the host allows two sessions. Nothing
     * happens when the size the host is asked for does not change, or only by
     * a few pixels (nearlySameStreamSize).
     *
     * One relaunch at a time: a change while one is on its way is looked at
     * again once it is over, against the screen as it is by then. Two in a row
     * superseded each other on the host, and the second one's virtual display
     * was asked for while the first was still being set (15/10/2026).
     */
    _onClientScreenChanged(device) {
        if (!this._sizeFollowsScreen || this._nav.overlay !== 'streaming') return;
        if (this._standbyView || this._standbyLaunching || this._relaunching) {
            clearTimeout(this._screenRecheckTimer);
            this._screenRecheckTimer = setTimeout(
                () => this._onClientScreenChanged(devicePixelSize()),
                SCREEN_RECHECK_MS,
            );
            return;
        }
        const settings = this._lastStreamingSettings;
        const host = this._lastStreamHost;
        if (!settings || !host) return;
        const choice = readResolutionChoice(settings);
        const sizeAt = (autoMaxHeight) =>
            resolveStreamSize(
                {
                    mode: choice.mode,
                    height: settings.stream_height,
                    customWidth: choice.customWidth,
                    customHeight: choice.customHeight,
                },
                {
                    nativeHost: host.backendType === 'native',
                    device,
                    touch: IS_HANDHELD,
                    tv: IS_TV,
                    virtualDisplay: this._sizeOnVirtualDisplay === true,
                    autoMaxHeight,
                    lan: this._viewerOnLan === true,
                    hostAspect: host.backendType === 'native' ? loadHostAspect(host.uuid) : null,
                },
            );
        const size = sizeAt(autoMaxHeightFor(this._autoCeilingBudget()));
        // The new screen carries its own budget: a window moved from a 1080p
        // monitor to a 4K one asks for more pixels, and the pair is weighed
        // again before anything is relaunched. An Auto rate is read from the
        // measurement again for that — this relaunch is the one moment where
        // it costs nothing, and starting from a rate an earlier budget had
        // already cut would ratchet the stream down screen after screen.
        const fps = settings.stream_fps;
        const fpsAuto = this._fpsAuto === true;
        if (fpsAuto) settings.stream_fps = autoFps() || settings.stream_fps;
        const askedFps = settings.stream_fps;
        const decodeLimit = knownHardwareDecodeLimit(settings.video_codec);
        const bounded = this._capToDecoder(
            this._applyPixelBudget(settings, size, choice.mode, fpsAuto),
            decodeLimit,
        );
        if (
            nearlySameStreamSize(bounded, {
                height: settings.stream_height,
                aspect: settings.stream_aspect,
            }) &&
            settings.stream_fps === fps
        )
            return;
        console.log(
            '[MW] This screen is now ' +
                (device ? device.width + 'x' + device.height : '?') +
                ' — relaunching at ' +
                (bounded.aspect || bounded.height) +
                ' at ' +
                (settings.stream_fps || 60) +
                ' fps',
        );
        if (this._autoCeiling)
            this._autoCeiling.weigh(
                this._autoCeilingAsk(sizeAt, settings, askedFps, choice.mode, fpsAuto, decodeLimit),
                isAutoMode(choice.mode) || fpsAuto,
            );
        this._applyResolvedSize(settings, bounded);
        this._qualityRelaunch(this._transportIndex || 0);
    },

    /** The native frame's shape becomes the session's aspect, and the host's
     *  memory — the frame IS the display's shape. Kept exact, never snapped to
     *  the list of screen ratios: a 3600x2338 panel is 1662:1080, not 3:2. */
    _noteNativeAspect(width, height) {
        if (!this._aspectAuto || !(width > 0) || !(height > 0)) return;
        const aspect = width + ':' + height;
        if (this._lastStreamHost) saveHostAspect(this._lastStreamHost.uuid, aspect);
        const settings = this._lastStreamingSettings;
        if (settings && settings.stream_aspect !== aspect) {
            console.log('[MW] Native host shape: ' + settings.stream_aspect + ' → ' + aspect);
            settings.stream_aspect = aspect;
        }
    },

    /** `displayformat` from the native host: its display changed mode, shape
     *  or dynamic range mid-stream. */
    _onHostDisplayFormat(msg) {
        const f = this._nativeFormat;
        if (!f) return;
        f.hdr = msg.hdr === true;
        f.displayHdr = msg.displayHdr === true;
        f.hdrCapable = msg.hdrCapable === true;
        this._noteNativeAspect(msg.frameWidth, msg.frameHeight);
        this._followFrameBitrate(msg.frameWidth, msg.frameHeight);
        this._reconcileNativeHdr('host display changed', true);
    },

    /** Watch, once per page, for this screen entering or leaving HDR — a
     *  window dragged to another monitor, the OS toggle. */
    _watchClientDynamicRange() {
        if (this._dynamicRangeWatched || typeof window.matchMedia !== 'function') return;
        this._dynamicRangeWatched = true;
        const mq = window.matchMedia('(dynamic-range: high)');
        let last = mq.matches;
        const onChange = () => {
            if (mq.matches === last) return;
            last = mq.matches;
            this._reconcileNativeHdr('this screen changed');
        };
        if (typeof mq.addEventListener === 'function') mq.addEventListener('change', onChange);
        else if (typeof mq.addListener === 'function') mq.addListener(onChange);
        // The event alone is not enough: Chrome 153 on Windows dispatches it for
        // the first HDR toggle of a page and never again, while `matches` keeps
        // following every one (measured 15/09/2026 on the reference bench — off,
        // on, off, on: one event). So the answer is also read every two seconds;
        // it costs a media query evaluation and nothing else, and reconciling is
        // a no-op outside a native stream.
        // The same tick takes up a change a share held back, once it is over.
        setInterval(() => {
            onChange();
            if (this._nativeHdrDeferred && !this._sharePinsQuality()) {
                this._nativeHdrDeferred = false;
                this._reconcileNativeHdr('share over');
            }
        }, 2000);
    },

    /**
     * Keep a native stream's dynamic range on the rule both screens set:
     * HDR when this screen can show it AND the host's display is in HDR (on an
     * encoder that carries it), SDR otherwise. Any mismatch is a new session —
     * the renderer is chosen at stream start and cannot swap — through the
     * same seamless transition as a quality change.
     *
     * @param {string} reason for the log line
     * @param {boolean} [hostChange] the host's display moved, which a share
     *   does not hold back
     */
    async _reconcileNativeHdr(reason, hostChange = false) {
        if (!this._nativeFormat) return;
        const cap = await hdrClientCapability();
        const f = this._nativeFormat;
        if (!f) return;
        const want = cap.ok && f.displayHdr && f.hdrCapable && !this._nativeHdrDeclined;
        if (want === f.viewHdr && f.hdr === f.viewHdr) return;

        const settings = this._lastStreamingSettings;
        if (!settings || this._nav.overlay !== 'streaming' || !this.streamView) return;
        // A transition already in flight adopts its own result, and this runs
        // again from there.
        if (this._standbyView || this._relaunching) return;
        // A share pins the stream against this side's own changes: a window
        // dragged to another screen is the owner's business, and the guests
        // would ride along on it. The host's display is everyone's picture, so
        // its change still goes through — the relaunch retires the owner's leg
        // only, and every guest keeps their own. What was skipped here is
        // taken up again once the share is over (_watchClientDynamicRange).
        if (!hostChange && this._sharePinsQuality()) {
            if (!this._nativeHdrDeferred)
                console.log('[MW] Native HDR (' + reason + '): held back while a share is active');
            this._nativeHdrDeferred = true;
            return;
        }
        // Asked once already and the host answered otherwise (a capture path
        // with no HDR, say): not again until the wish itself changes.
        if (this._nativeHdrAttempt === want) return;
        this._nativeHdrAttempt = want;

        console.log(
            '[MW] Native HDR (' +
                reason +
                '): stream ' +
                (f.viewHdr ? 'HDR' : 'SDR') +
                ' → ' +
                (want ? 'HDR' : 'SDR') +
                ' (host display ' +
                (f.displayHdr ? 'HDR' : 'SDR') +
                ', this screen ' +
                (cap.ok ? 'HDR' : 'SDR') +
                ')',
        );
        settings.hdr_enabled = cap.ok && !this._nativeHdrDeclined;
        this._qualityRelaunch(this._transportIndex || 0, { hostChange });
    },

    /** Drop the probe, measurement and watch alike (quit, or a fresh launch
     *  superseding it). */
    _stopAspectProbe() {
        if (this._aspectProbeStop) {
            this._aspectProbeStop();
            this._aspectProbeStop = null;
        }
    },

    /**
     * Verdict of the probe. The bar measurement speaks once and is then done
     * for the session; the probe's watch can speak again later, but only when
     * the host itself changes the shape it encodes — a signal no picture can
     * imitate. The handle is kept either way, so quitting still stops it.
     */
    _onAspectMeasured(aspect, reason) {
        this._aspectProbeDone = true;
        if (!aspect) return;

        const host = this._lastStreamHost;
        // Remembered for the next launch on this host, which then starts at the
        // right format instead of spending its first seconds at 16:9. Always
        // re-measured, so a wrong reading never outlives one session.
        if (host) saveHostAspect(host.uuid, aspect);

        const settings = this._lastStreamingSettings;
        if (!settings || settings.stream_aspect === aspect) return;
        // The stream has to still be ours to relaunch.
        if (this._nav.overlay !== 'streaming' || !this.streamView) return;
        // A relaunch already in flight would be replaced mid-transition.
        if (this._standbyView || this._relaunching) return;
        // A share pins the stream: guests would ride along on a transition they
        // never asked for (same reasoning as the quality ladder).
        if (this._sharePinsQuality()) return;

        console.log('[MW] Host aspect ' + reason + ': ' + settings.stream_aspect + ' → ' + aspect);
        // Session-only, like the degradation overrides: the next fresh launch
        // reads the user's settings again (and the memory above).
        settings.stream_aspect = aspect;
        this._qualityRelaunch(this._transportIndex || 0);
    },

    /**
     * The callbacks of the view on screen — the first one of a launch, and
     * the standby a seamless relaunch swaps in. One list for both: the
     * swapped-in view once missed onClientScreenChanged, and a second screen
     * change after a relaunch relaunched nothing (N95 bench, 16/10/2026).
     */
    _wireLiveView(sv) {
        // onQuit: normal end (Stop button / mid-stream disconnect).
        sv.onQuit = () => this._onStreamingQuit();
        // onConnectionFailed: transport never connected → try the next entry
        // in the priority chain (or give up if the chain is exhausted).
        sv.onConnectionFailed = (reason) => this._onTransportFailed(reason);
        // onLinkLost: the link went once connected → ask the host why, and
        // start the stream again if its worker crashed (_onLiveLinkLost).
        sv.onLinkLost = () => this._onLiveLinkLost(sv);
        // onLinkStall: nothing came over the link for a moment → ask the host
        // at once whether the worker crashed (_onLiveLinkStall).
        sv.onLinkStall = () => this._onLiveLinkStall(sv);
        // onFeedMode: the host's word, while this app is shared, on which
        // stream to watch (_onFeedMode).
        sv.onFeedMode = (feed, cut) => this._onFeedMode(feed, cut);
        // onCongestion: sustained congestion detected mid-stream → relaunch with
        // a degraded session-only profile (bitrate −30% steps, resolution rungs,
        // media transport, 60 fps cap). See _onStreamCongested().
        sv.onCongestion = () => this._onStreamCongested();
        // onCongestionSignal: every individual congestion hint (IDR/PLI/drops).
        // Tracks quiet time for the automatic quality upgrade.
        sv.onCongestionSignal = () => {
            this._lastCongSignal = performance.now();
        };
        sv.onHostDisplayFormat = (msg) => this._onHostDisplayFormat(msg);
        sv.onClientScreenChanged = (device) => this._onClientScreenChanged(device);
        sv.onLiveSettings = () => this._openLiveSettings();
        // onLive: the first picture on screen — the rung it came by works.
        // Settings changed by hand are kept from there on, too.
        sv.onLive = () => {
            this._noteRungCarried();
            this._keepLiveChoice();
        };
        sv.autoCeilingIdle = () => !!(this._standbyView || this._relaunching);
        const ceiling = this._autoCeiling;
        sv.autoCeilingMeter = ceiling ? ceiling.meter(performance.now()) : null;
        sv.autoCeilingOnTrial = () => !!(ceiling && ceiling.onTrial);
        sv.autoCeilingMaxPixelRate = ceiling ? ceiling.stepCeiling : 0;
        sv.autoCeilingLine = () => (ceiling ? ceiling.statsLine : null);
    },

    /**
     * Build a StreamView (active or standby) from a successful launch response.
     * Shared by _startStreamView and the seamless dual-stream transition.
     */
    _createStreamView(result, host, streamingSettings, viewOpts = {}) {
        const isRemote = this._isRemoteConnection();
        const upnpEnabled = true;
        const internalTransport = result.transport || (result.signalingUrl ? 'webrtc' : 'wss');
        const transportMode = result.transport_mode || internalTransport;
        // Respect the "show performance stats" setting, off unless ticked — as
        // the settings page and the backend read it. A first stream to a new
        // host has no value yet, and showed the card under an unticked box.
        const showPerfStats = streamingSettings.show_performance_stats === true;
        // Touch/trackpad sensitivity (default 2.2)
        const touchSensitivity =
            typeof streamingSettings.touch_sensitivity === 'number'
                ? streamingSettings.touch_sensitivity
                : 2.2;
        // Mobile only: what a finger does (Touch input). Touch Screen Mode's
        // absolute mouse for 'screen', and for 'native' too: native touch
        // (issue #70) rides on it, for a host that takes no touch.
        const touchMode = touchModeOf(streamingSettings);
        const touchScreen = touchMode !== 'trackpad';
        // Allow tearing (default on): disables VSync pacing and presents frames
        // on decode via a desynchronized canvas (Chromium desktop only — forced
        // off elsewhere, where the flag is a no-op). resolveTearing also decides
        // what an older save — written under the previous OFF default — means.
        const tearing = resolveTearing(streamingSettings);
        // Video worker mode: 'auto' (heuristic — desktop only), 'on' or 'off'.
        const videoWorker = streamingSettings.video_worker;
        // Video enhancement (WebGPU upscale/sharpen). Forced OFF on MediaTrack:
        // <video> cannot be processed by WebGPU, so a MediaTrack last-resort
        // attempt always streams without enhancement.
        let videoEnhancement = streamingSettings.video_enhancement === 'on' ? 'on' : 'off';
        if (internalTransport === 'webrtc-media') videoEnhancement = 'off';
        // The algorithm, named by hand in a debug build only: outside one, or
        // saved by one and read by a release build, 'auto' (MWRELALGO).
        const videoEnhancementAlgo = launchEnhancerAlgo(
            streamingSettings.video_enhancement_algo,
            this._debugBuild === true,
        );
        // HDR: requires a WebGPU-capable browser and Sunshine negotiating HEVC
        // Main10 / AV1 10-bit. The decoder colorSpace is set accordingly.
        // A native session reports what it granted: it is asked for HDR whenever
        // this screen can show it, so the request says nothing about the stream.
        const hdrEnabled =
            result.native === true && typeof result.hdr === 'boolean'
                ? result.hdr
                : streamingSettings.hdr_enabled === true;
        // Audio time-stretch (WSOLA) — server kill switch (env MW_AUDIO_TIME_STRETCH).
        // Read fresh from the launch result; defaults to on when unspecified.
        const audioTimeStretch = result.audio_time_stretch !== false;
        // Loss recovery: the backend answers whether the stream really encodes
        // with intra-refresh (native host only, and only if the encoder granted
        // it). When it does, a gap repairs itself within a couple of frames and
        // the client stops asking for keyframes — see RIDE_OUT_LOSS in
        // BackendClient. Read from the reply, never from what we asked for.
        // Gamepad profile: 'auto' in production, where the right behaviour is to
        // guess correctly and a visible setting would turn a detection bug into a
        // question asked of the user. The forced values exist only in debug
        // builds, to tell "the detection was wrong" from "the profile is wrong".
        const gamepadProfile = streamingSettings.gamepad_profile || 'auto';
        const opts = {
            ...viewOpts,
            plainHttp: this._plainHttpTv === true,
            intraRefresh: result.intra_refresh === true,
            gamepadProfile,
            // Multiplier on relative mouse motion (pointer lock). The host never
            // learns the viewer's mouse resolution, so a low-DPI mouse makes a
            // game slow to aim with, and this is the one place to answer it.
            mouseSensitivity: streamingSettings.mouse_sensitivity,
            // Turns the notched wheel around, not the trackpad, on this device.
            invertWheel: streamingSettings.invert_wheel === true,
            // Cmd and Ctrl trade places between a Mac and a PC (ShortcutSwap.js).
            cmdCtrlSwap: streamingSettings.cmd_ctrl_swap === true,
            // Every key to the host in fullscreen, not only in gaming mode.
            fullscreenAllKeys: streamingSettings.fullscreen_all_keys === true,
            // The viewer's key mapping (util/KeyMapping.js), never an
            // invitation's guest's: a device that joined has its settings, and
            // its mapping with them.
            keyMappings:
                viewOpts.playerMode !== true || viewOpts.joined === true ? loadMappings() : null,
            // A guest has no settings page: only what they chose in their dialog.
            touchPad: viewOpts.touchPad || touchPadSettings(streamingSettings),
            // The fingers as the host's own touch, where it takes touch (#70).
            nativeTouch: touchMode === 'native',
            // Click-to-photon probe: the host says whether it raises its flag
            // on every click (debug builds on Windows, setting on). Only then
            // does the view install its measuring side.
            latencyFlag: result.latency_flag === true,
            // The host is this machine's own screen (mw-native-host): the mouse
            // is sent at its raw report rate there — see _bindPointerRaw.
            nativeHost: result.native === true,
            // The host took this viewer's microphone (audio/MicUplink.js): the
            // view answers the audio section with it. The owner's, or a device
            // that joined their stream; never an invitation's guest's.
            mic: (viewOpts.playerMode !== true || viewOpts.joined === true) && result.mic === true,
            // How it sounds (Settings → Microphone sound): MIC_QUALITY's name.
            micQuality: streamingSettings.mic_quality,
            // The virtual display drawn by another GPU than the display it
            // replaced, when the host says so: the view tells the user to
            // restart a stuttering app, once the stream shows the stall —
            // see util/vdGpuApartNotice.js.
            vdGpuApart:
                result.vd_gpu_apart && typeof result.vd_gpu_apart === 'object'
                    ? result.vd_gpu_apart
                    : null,
            // This browser streams the machine it runs on ("Stream anyway"):
            // what the host injects comes back to this very window, and the
            // view must not send it again — see StreamView.handleKeyDown.
            selfStream: !!(host && host.isLocalHost && this._isHostMachine()),
            // The frame rate this launch asked for: the ceiling the view's
            // decode-rate governor climbs back to — see DecodeRateGovernor.
            streamFps: Number(streamingSettings.stream_fps) || 0,
            // …and whether it was Auto's choice: only then may the detection
            // step the stream above it (stream/CadenceStepper.js).
            fpsAuto: this._fpsAuto === true,
            // "Quit the app when the stream stops": Stop then closes the app on
            // a host where it would otherwise keep running for a resume.
            quitAppOnStop: streamingSettings.quit_app_on_stop === true,
            // "Start streams in fullscreen": the launch click already asked
            // for it; the view completes it where that was not possible.
            fullscreenOnStart: streamingSettings.fullscreen_on_start === true,
            // "Hide the full-screen handle": a phone's or tablet's own choice.
            hideFsHandle: streamingSettings.hide_fs_handle === true,
            // "Hide the header": this browser's own choice, kept on it.
            hideHeader: streamingSettings.hide_header === true,
            // Its encoder heals a lost frame with a delta (reference
            // invalidation): the view then decodes through a gap.
            refInvalidation: result.ref_invalidation === true,
            // The size the native host streams: the view cuts a decoded AV1
            // frame padded past it back to it (stream/FrameCrop.js).
            frameSize:
                result.native === true && result.stream_width > 0 && result.stream_height > 0
                    ? { width: result.stream_width, height: result.stream_height }
                    : null,
            // The native host's screen and what this launch asked of it: the
            // stats card says "host limit" when that screen capped the stream
            // (util/HostLimit.js). Never a guest's, who asked for no size.
            hostScreen:
                viewOpts.playerMode !== true ? hostScreenOf(result, streamingSettings) : null,
            // Frames per intra-refresh wave (0 when the stream does not
            // refresh that way): sizes the ride-out watchdog in frames.
            intraRefreshFrames: Number(result.intra_refresh_frames) || 0,
            // "NVENC" / "AMF" / "oneVPL", for the stats overlay — only the
            // native host, whose encoder runs on this very machine, can name it.
            nativeEncoder: typeof result.native_encoder === 'string' ? result.native_encoder : '',
            // The card launched (a screen on the native host), for the stats
            // overlay. A guest launched none.
            screenName:
                viewOpts.playerMode !== true && this._lastStreamApp
                    ? this._lastStreamApp.displayName || ''
                    : '',
            // The host codes PyroWave (this browser's codec for a wired LAN,
            // util/PyrowaveCodec.js): this page decodes it itself
            // (stream/ultra/UltraPlayer.js). Never a guest's: its feed is the
            // owner's H.264, HEVC or AV1.
            ultraCodec:
                viewOpts.playerMode !== true && result.ultra_codec === 'pyrowave' ? 'pyrowave' : '',
            // What /start told the host this screen refreshes at, so the view
            // only speaks up again when the number changes.
            clientRefreshMilliHz: currentRefreshMilliHz(),
            // 4:4:4 asked for and not obtained, and by whom. Three different
            // things end the same way - the browser decodes no 4:4:4 profile, a
            // codec fallback dropped it along with the codec, or the host simply
            // does not encode it (AMF and oneVPL never do, NVENC not in AV1) -
            // and until now all three ended in silence: the overlay showed a
            // plain codec name and the viewer had no way to tell a granted 4:2:0
            // from a refused 4:4:4. The two client-side reasons are recorded at
            // the moment of the drop; what is left is the host's answer.
            // The codec was Auto's to choose: the overlay says so beside it.
            codecAuto: viewOpts.playerMode !== true && this._codecAuto === true,
            // A native host that grants HDR drops 4:4:4 to keep it: said as such.
            chroma444Declined: chroma444DeclineReason(
                this._chroma444Declined,
                streamingSettings.chroma_444_enabled === true,
                result.yuv444 === true,
                result.native === true && result.hdr === true,
            ),
            // What the host knows this stream by: asked how it ended once its
            // link goes (_onLiveLinkLost).
            streamId: typeof result.stream_id === 'string' ? result.stream_id : '',
        };
        // The degradation ladder stands down for the native host — see
        // _onStreamCongested.
        this._lastStreamNative = result.native === true;

        return new StreamView(
            document.getElementById('app'),
            this._streamWsUrl(result.signalingUrl || result.wsUrl),
            host,
            result.videoCodec,
            result.gamingMode !== false,
            upnpEnabled,
            result.upnpAvailable !== false,
            internalTransport,
            transportMode,
            isRemote,
            showPerfStats,
            touchSensitivity,
            tearing,
            videoWorker,
            videoEnhancement,
            videoEnhancementAlgo,
            result.yuv444 === true,
            hdrEnabled,
            touchScreen,
            audioTimeStretch,
            opts,
        );
    },

    /**
     * Anchor the signaling WebSocket to the exact origin the page was loaded
     * from, keeping only the backend-provided path (/ws or /ws/stream).
     *
     * The WS is proxied through the same HTTPS port as the page (HttpServer
     * upgrades /ws), but the backend builds the URL from its *internal* HTTPS
     * port (443). When this instance is reached through a non-standard external
     * port — e.g. the UPnP multi-instance fallback maps public :44729 → internal
     * :443 — the backend emits wss://domain/ws (i.e. :443), which the router
     * forwards to a *different* instance that owns external 443. The result is an
     * immediate 1006 "connection failed" and every transport falls through.
     * window.location.host already carries the correct host:port (the REST calls
     * use it and succeed), so reuse it verbatim.
     */
    _streamWsUrl(rawUrl) {
        let path = '/ws';
        try {
            if (rawUrl) path = new URL(rawUrl, window.location.href).pathname || '/ws';
        } catch (e) {
            console.warn('[MW] Could not parse signaling URL, defaulting to /ws:', rawUrl, e);
        }
        const scheme = window.location.protocol === 'https:' ? 'wss' : 'ws';
        return `${scheme}://${window.location.host}${path}`;
    },

    /**
     * probeUdp, remembered for a minute: a user who stops and starts again on
     * the same network does not wait for the same answer twice. A false is
     * logged — it is the one that changes the session.
     *
     * @returns {Promise<boolean|null>}
     */
    _probeUdpCached() {
        const now = Date.now();
        const cached = this._udpProbeCache;
        if (cached && now - cached.at < 60000) return Promise.resolve(cached.verdict);
        return probeWebRtc(1500).then(({ udp: verdict, limit }) => {
            this._udpProbeCache = { at: Date.now(), verdict, limit };
            if (limit) console.log(`[MW] WebRTC probe: this browser's WebRTC is ${limit}`);
            else if (verdict === false)
                console.log('[MW] UDP probe: no STUN answer in 1.5 s — UDP looks blocked here');
            return verdict;
        });
    },

    /**
     * What the last probe said about this browser's own WebRTC (issue #73):
     * 'off', 'relay-only', or null. No transport of ours streams through
     * either, so a launch stops with a message instead of trying every rung.
     *
     * @returns {null|'off'|'relay-only'}
     */
    _webrtcLimit() {
        const cached = this._udpProbeCache;
        return (cached && cached.limit) || null;
    },

    /**
     * The stream is on screen: the rung it came by works (util/UdpMemory.js).
     * A UDP rung clears what was held against UDP toward this host; another
     * rung, after a UDP rung of this launch failed on its path, is what the
     * next launches start on. Not on the host's own network.
     */
    _noteRungCarried() {
        const host = this._lastStreamHost;
        if (!host || !host.uuid || this._viewerOnLan === true) return;
        const rung = (this._transportChain || [])[this._transportIndex || 0] || '';
        if (rung.endsWith('-udp')) {
            forgetUdpFailed(host.uuid);
        } else if (rung && this._udpFailedHere) {
            this._udpFailedHere = false;
            rememberUdpFailed(host.uuid);
            console.log(
                `[MW] UDP failed toward this host, ${rung} carried the stream — the next` +
                    ' launches start past UDP',
            );
        }
    },

    /** Human-readable label for a transport mode (warning toasts / logs). */
    _transportLabel(mode) {
        const keys = {
            'webrtc-dc-udp': 'transport.webrtcDcUdp',
            'webrtc-dc-tcp': 'transport.webrtcDcTcp',
            'webrtc-media-udp': 'transport.webrtcMediaUdp',
            'webrtc-media-tcp': 'transport.webrtcMediaTcp',
            wss: 'transport.wss',
        };
        return keys[mode] ? t(keys[mode]) : mode;
    },

    /**
     * The live view's link went after it connected (StreamView.onLinkLost).
     * The host says how that stream ended (stream/CrashRelaunch.js): a worker
     * that crashed under it is started again on the transport that worked,
     * behind the "Reconnecting…" veil and with no /quit, which would take the
     * guests and the host's app down with it. A network cut (the host says
     * live or dropped, or does not answer) is waited out under the same veil
     * and the stream taken back once the network answers
     * (stream/LinkRejoin.js). Anything else (the app closed, Stop or a
     * take-over elsewhere) ends as it always has.
     */
    async _onLiveLinkLost(sv) {
        const host = this._lastStreamHost;
        let state =
            sv.streamId && host
                ? await settledStreamState(() => BackendClient.streamState(host.uuid, sv.streamId))
                : 'unknown';
        // Stop pressed, a notice from the host, or a relaunch that replaced
        // this view while the answer came: the ending is theirs.
        if (sv !== this.streamView || sv._quitting || sv._manualQuitting || sv._takenOver) return;
        if (
            sv.streamId &&
            host &&
            !this._relaunching &&
            shouldTryRejoin(state, this._rejoins, Date.now())
        ) {
            state = await this._waitOutCut(sv, host);
            if (state === 'rejoin' || state === 'cancelled') return;
            if (sv !== this.streamView || sv._quitting || sv._manualQuitting || sv._takenOver) {
                this._hideRelaunchLoader();
                return;
            }
            // A crash heard meanwhile goes the crash's way, under the veil
            // already up; anything else ends below as it always has.
            if (state !== 'crashed' && state !== 'signed_in') this._hideRelaunchLoader();
        }
        if (state === 'ended' && !this._relaunching && this._climbInDoubt(sv)) {
            this._stepBackFromClimb('the host ended the stream');
            return;
        }
        const now = Date.now();
        if (this._relaunching || !shouldRelaunchAfterCrash(state, this._crashRelaunches, now)) {
            if (state === 'crashed')
                console.warn('[MW] The stream worker crashed again — ending the stream');
            sv._linkLostDefault();
            return;
        }
        if (state === 'crashed' && sv.autoCeilingMeter)
            sv.autoCeilingMeter.noteSick('worker_crash', true);
        this._crashRelaunches = recordCrashRelaunch(this._crashRelaunches, now);
        // Named to the host until a launch succeeds (_doRelaunchTransport).
        this._reconnectOf = sv.streamId;
        if (state === 'signed_in') {
            console.info("[MW] Signed in through the PC's sign-in screen — streaming its screen");
        } else {
            console.warn('[MW] The stream worker on the host crashed — starting the stream again');
        }
        this._relaunchTransport(this._transportIndex || 0);
    },

    /**
     * A network cut, as the host or its silence tells it (_onLiveLinkLost):
     * the last picture stays under the "Reconnecting..." veil while the host
     * is asked about the stream again, until it can be taken back. Stop on
     * the veil ends it all. Resolves with 'rejoin' once the stream is being
     * taken back (rejoin_of, on the same transport), 'cancelled' after Stop,
     * or what the host said of a stream not to wait for ('timeout' when the
     * window ran out).
     * @param {StreamView} sv
     * @param {{uuid: string}} host
     * @returns {Promise<string>}
     */
    async _waitOutCut(sv, host) {
        this._rejoins = recordRejoin(this._rejoins, Date.now());
        console.warn('[MW] The link went: waiting for the network to take the stream back');
        const frame = await sv.captureLastFrameAsync().catch(() => null);
        if (sv !== this.streamView || sv._quitting || sv._manualQuitting) return 'cancelled';
        this._startupAborted = false;
        this._showRelaunchLoader(frame, { reconnecting: true });
        const verdict = await waitToRejoin({
            ask: () => BackendClient.streamState(host.uuid, sv.streamId),
            cancelled: () => this._startupAborted || sv !== this.streamView || sv._quitting,
        });
        if (verdict === 'cancelled') return verdict;
        if (verdict !== 'rejoin') {
            console.warn(`[MW] No stream to take back after the cut (${verdict})`);
            return verdict;
        }
        console.info('[MW] The network is back — taking the stream back');
        // Named to the host until a launch succeeds (_doRelaunchTransport).
        this._rejoinOf = sv.streamId;
        this._relaunchTransport(this._transportIndex || 0);
        return verdict;
    },

    /**
     * Nothing has come over the live view's link for a moment while it still
     * counts as up (StreamView._checkLinkStall). The host knows of a crashed
     * worker within a tenth of a second, ICE takes some 8 s to call the link
     * dead: a crash heard now is handed to _onLiveLinkLost at once. Anything
     * else changes nothing — a stalling link carries on, or ends as it does.
     */
    async _onLiveLinkStall(sv) {
        const host = this._lastStreamHost;
        if (!sv.streamId || !host) return;
        const state = await BackendClient.streamState(host.uuid, sv.streamId);
        if ((state !== 'crashed' && state !== 'signed_in') || sv !== this.streamView) return;
        console.warn(
            state === 'signed_in'
                ? "[MW] The link went quiet: the PC's sign-in screen was signed in through"
                : '[MW] The link went quiet: the host says its stream worker crashed',
        );
        sv._handOffLinkLoss();
    },

    /**
     * The end of a launch that has given up: through the view's quit() when
     * there is one. A failed relaunch has already taken it down, and then its
     * onQuit is called here, or the page would stay on an empty stream screen.
     */
    _endAfterFailedLaunch() {
        this._reconnectOf = null;
        this._rejoinOf = null;
        this._hideRelaunchLoader();
        if (this.streamView) this.streamView.quit({ silent: true });
        else this._onStreamingQuit();
    },

    /**
     * Said in the viewer's language, where the server's own answer is English.
     * The list asked for here is what marks the host on the server, whose next
     * answer keeps the card on the message for as long as it holds.
     */
    _sayCertificateChanged(host, app) {
        Toast.error(t('hosts.certificateChangedMessage'));
        if (this.hostListView) this.hostListView.confirmAppExists(host, app).catch(() => {});
    },

    /**
     * Whether this browser can only show the MediaTrack rungs' picture: the
     * same question the launch asks when it chooses its own WebRTC video
     * (util/NoWebCodecs.js). A TV on plain HTTP is not asked, its chain is
     * MediaTrack only already.
     */
    _mediaRungsOnly() {
        return wantsOwnVideo({
            hasVideoDecoder: hasVideoDecoder(),
            hasWebRtc: hasWebRtc(),
            plainHttpTv: this._plainHttpTv === true,
        });
    },

    /**
     * A transport failed to establish a connection. If there is a next entry in
     * the priority chain, relaunch with it (warning toast). Otherwise show a
     * final error and return to the apps view.
     */
    _onTransportFailed(reason) {
        // Ignore if streaming was already torn down (e.g. user pressed Back).
        if (this._nav.overlay !== 'streaming') return;
        // The user pressed Stop on the relaunch loader: the chain is over.
        if (this._startupAborted) {
            console.warn(`[MW] Transport failure ignored (startup aborted): ${reason}`);
            return;
        }
        // The ACTIVE transport failed: any standby leg is moot (the legacy
        // relaunch below takes over every slot anyway).
        this._abortStandby('active transport failed');
        // Ignore if the user pressed Stop (quit animation / quit in progress) —
        // relaunching here would resurrect the session being stopped.
        if (this.streamView && (this.streamView._manualQuitting || this.streamView._quitting)) {
            console.warn(`[MW] Transport failure ignored (stopping): ${reason}`);
            return;
        }
        if (this._climbInDoubt(this.streamView) && this._judgeFailedClimb(reason)) return;

        const chain = this._transportChain || [];
        const cur = this._transportIndex || 0;
        // Told with the next start, whichever rung that is (FailedRungs.js).
        this._failedRungs = noteFailedRung(
            this._failedRungs || [],
            chain[cur],
            this._rungStartedAt ? Date.now() - this._rungStartedAt : 0,
        );

        // Back after a worker crash, and the host refused: that stream is not
        // this page's to take back any more (another device streams the host
        // since). It ends as it would have without the restart.
        if (reason === 'reconnect_refused') {
            console.warn('[MW] The host refused the restart after a crash — ending the stream');
            Toast.error(t('stream.streamDisconnected'));
            this._endAfterFailedLaunch();
            return;
        }

        // Another machine answers at this host's address: the server sent it
        // nothing, and no retry or other transport changes who answers there.
        if (reason === CERTIFICATE_CHANGED) {
            console.error(`[MW] ${chain[cur] || '?'}: the host showed another certificate`);
            this._sayCertificateChanged(this._lastStreamHost, this._lastStreamApp);
            this._endAfterFailedLaunch();
            return;
        }

        // The stream join PIN is asked again (multi_session_enabled): no other
        // transport gets past it, and no window opens without a click. The
        // stream ends; its card starts it with the PIN.
        if (reason === PIN_ASKED) {
            console.warn('[MW] The stream join PIN is asked again — ending the stream');
            Toast.error(t('multiSession.pinAgain'));
            this._endAfterFailedLaunch();
            return;
        }

        // The launch itself never returned a session (timeout, 502, Sunshine
        // refusal). Nothing was tried at the transport level — no offer, no ICE
        // — so walking down the chain would spend the remaining transports on a
        // host that is simply not answering, and end on "no transport works"
        // when the truth is "the host never started the stream". Charge it to
        // the host: one retry on the SAME transport, then say what happened.
        // (2026-08-07: a wedged Sunshine ate all three rungs this way.)
        if (reason === 'launch_failed') {
            // The backend also 502s when the requested index no longer exists —
            // the chain can shrink between attempts (a codec change drops the
            // MediaTrack transports). That one really is chain exhaustion, and
            // retrying an index that is gone would never resolve.
            const exhausted = cur >= chain.length;
            if (exhausted || this._launchRetried) {
                // A launch that fails right after a transport failed is usually
                // OUR doing: the relaunch reaches the host while it is still
                // tearing the abandoned session down, so /launch stalls past its
                // budget. Ending the session here strands the user on the very
                // transport that just proved unusable, and the rungs that need
                // no UDP at all (dc-tcp, wss) are never tried — exactly what a
                // phone whose UDP path is blocked needs. Walk on instead, but
                // without granting another launch retry: one attempt per rung,
                // so a genuinely wedged host still costs seconds, not minutes.
                const nextRung = usableRung(chain, cur + 1, {
                    mediaOnly: this._mediaRungsOnly(),
                    noUdp: this._noLocalUdp === true,
                });
                if (!exhausted && this._firstTransportRetried && nextRung < chain.length) {
                    console.warn(
                        `[MW] Launch failed on ${chain[cur]} after a transport failure —` +
                            ` moving to ${chain[nextRung]} rather than ending here`,
                    );
                    // Not "connection failed": this rung never got as far as
                    // a connection, the host did not start it.
                    Toast.warning(
                        t('transport.launchFailedNext', {
                            from: this._transportLabel(chain[cur]),
                            to: this._transportLabel(chain[nextRung]),
                        }),
                    );
                    this._relaunchTransport(nextRung);
                    return;
                }
                // Walked the whole chain on the way here: the honest message is
                // "nothing works", not "the host refused one launch".
                const walkedOut = exhausted || this._firstTransportRetried;
                console.error(
                    `[MW] Launch failed on ${chain[cur] || '?'} — giving up`,
                    walkedOut ? '(chain exhausted)' : '(retried once)',
                );
                Toast.error(t(walkedOut ? 'transport.allFailed' : 'transport.launchFailed'));
                this._endAfterFailedLaunch();
                return;
            }
            this._launchRetried = true;
            console.warn(
                `[MW] Launch failed on ${chain[cur] || '?'} — retrying the same transport`,
            );
            this._relaunchTransport(cur);
            return;
        }

        // MW-BIND refused the host (or we could not sign): the launch ends here.
        // Not retried, not walked down the chain — the wss rung carries the
        // stream with no DTLS and so nothing to bind, and reaching it after a
        // refusal would stream to the very peer that failed to prove itself.
        // Before this, a browser whose pairing had gone stale spent 10–20 s on
        // three refused attempts and then streamed over wss without a word.
        if (isBindRefusal(reason)) {
            const hostRefusedUs = reason === KEY_REFUSED;
            const noHostKey = reason === HOST_KEY_MISSING;
            // No key of the host's here: asked for once, the way the boot does on
            // the LAN, before the PIN. Got, the same transport starts again.
            if (noHostKey && !this._hostKeyAsked) {
                this._hostKeyAsked = true;
                this._askHostKeyThenRelaunch(cur);
                return;
            }
            // The offer names another host identity: the PIN screen, once per tab.
            if (reason === IDENTITY_CHANGED) {
                console.error(
                    `[MW] ${chain[cur] || '?'}: the host presents another identity` +
                        ' — ending the launch, no fallback transport',
                );
                this._endAfterFailedLaunch();
                if (!this._askPinForIdentity()) this._showKeyRefused('login.identityChanged');
                return;
            }
            const keyUnreadable = reason === KEY_UNREADABLE;
            console.error(
                `[MW] ${chain[cur] || '?'}: ` +
                    (hostRefusedUs
                        ? 'the host refused our key'
                        : keyUnreadable
                          ? 'the host refused a hello that named no key'
                          : noHostKey
                            ? "no stored key of the host's to check its offer"
                            : 'the host failed MW-BIND') +
                    ' — ending the launch, no fallback transport',
            );
            if (hostRefusedUs) this._showKeyRefused();
            else if (keyUnreadable) this._showKeyRefused('transport.keyUnreadable');
            else if (noHostKey) this._showKeyRefused(this._hostKeyMissingWords());
            else Toast.error(t('transport.identityRefused'));
            this._endAfterFailedLaunch();
            return;
        }

        // WebCodecs cannot decode anything on this machine/browser: retrying the
        // same transport (or any other WebCodecs-based one) is pointless.
        const decoderFail = reason === 'decoder_unsupported';

        // Always retry the FIRST transport once before moving down the chain — a
        // single transient ICE failure on the preferred transport shouldn't
        // immediately downgrade. The retry is silent (no warning toast).
        //
        // Not after an ICE timeout: that is the whole ICE deadline spent with no
        // pair ever answering — a network that blocks this transport, not a
        // blip — and a second deadline on the same rung only made a browser on
        // a UDP-blocked network wait twice as long for the rung that works.
        // The flag still records that a transport failed: the launch_failed
        // branch above walks on rather than giving up once it is set.
        //
        // Nor when ICE connected and went before a channel opened: a path
        // that answers the checks and carries nothing does so again (issue
        // #48, a car on LTE, seven seconds lost each time).
        const iceTimedOut = /ice timeout/i.test(String(reason)) || iceLostBeforeChannels(reason);
        // A UDP rung that its path failed: remembered for this host once a
        // later rung shows the stream (_noteRungCarried).
        if (/-udp$/.test(chain[cur] || '') && pathFailure(reason)) this._udpFailedHere = true;
        // This browser signalled no UDP candidate of its own (util/LocalUdp.js):
        // no "-udp" rung of this launch can pair, the retry included. Kept for
        // this launch only and never written to UdpMemory: the next launch
        // asks again.
        // No candidate at all is no UDP one either. Whether every failed rung
        // of this launch had none picks the words at the end of the chain.
        const noLocalCandidate = reason === NO_LOCAL_CANDIDATE;
        this._noCandidateAtAll = this._noCandidateAtAll !== false && noLocalCandidate;
        const noLocalUdp = reason === NO_LOCAL_UDP || noLocalCandidate;
        if (noLocalUdp) this._noLocalUdp = true;
        if (cur === 0 && (iceTimedOut || noLocalUdp)) this._firstTransportRetried = true;
        if (cur === 0 && !this._firstTransportRetried && !decoderFail && !iceTimedOut) {
            this._firstTransportRetried = true;
            console.warn(`[MW] Transport ${chain[0]} failed (${reason}) — retrying once (silent)`);
            this._relaunchTransport(0);
            return;
        }

        // On a decode-capability failure, skip every other WebCodecs-based
        // transport (webrtc-dc-*, wss) and jump straight to a native-media one
        // (<video> RTP decodes via the browser's regular media stack). A
        // browser with no VideoDecoder at all does the same from its first
        // failure on: those rungs cannot show it a picture.
        const next = usableRung(chain, cur + 1, {
            mediaOnly: decoderFail || this._mediaRungsOnly(),
            noUdp: this._noLocalUdp === true,
        });
        if (next < chain.length) {
            const tried = (this._failedRungs || []).find((r) => r.rung === chain[cur]);
            console.warn(
                `[MW] Transport ${chain[cur]} failed after ${Math.round((tried ? tried.ms : 0) / 1000)} s` +
                    ` (${reason}) — trying ${chain[next]}`,
            );
            Toast.warning(
                t('transport.connectFailed', {
                    from: this._transportLabel(chain[cur]),
                    to: this._transportLabel(chain[next]),
                }),
            );
            this._relaunchTransport(next);
        } else {
            console.error(
                `[MW] All transports failed (last: ${chain[cur] || '?'}, reason: ${reason})`,
            );
            // A decoder that showed nothing, with no MediaTrack transport in
            // this launch: the browser's words, not the network's. No
            // candidate of the browser's on any rung: its words too.
            Toast.error(
                t(
                    chainEndKey(reason, chain, cur, {
                        noCandidate: this._noCandidateAtAll === true,
                    }),
                ),
            );
            // quit() fires onQuit → _onStreamingQuit, which handles navigation
            // back to the apps view. silent: suppress the "Stream end" toast.
            this._endAfterFailedLaunch();
        }
    },

    /** Full-screen loader shown during a transport relaunch so the apps view is
     *  never revealed between tearing down the old StreamView and rendering the
     *  new one. Reuses the StreamView startup-loader visuals. When a frozen
     *  last frame of the outgoing stream is provided (quality transition on a
     *  live stream), the connection steps are NOT shown: just the frame with a
     *  small corner spinner, so the switch reads as a brief pause, not a
     *  reconnection.
     *
     *  opts.reconnecting: the host's worker crashed and the stream starts
     *  again — the frame (or the bare surround) goes under a veil that says
     *  "Reconnecting…", the loader centred over it. opts.onStop and
     *  opts.stopLabel: an invited guest's way out, which is Leave; none for
     *  the owner and a joined device, whose way out is Stop. */
    _showRelaunchLoader(freezeFrame, opts = {}) {
        if (document.getElementById('stream-relaunch-loader')) return;
        const el = document.createElement('div');
        el.id = 'stream-relaunch-loader';
        if (opts.reconnecting) {
            el.classList.add('is-reconnecting');
            el.innerHTML =
                '<div class="startup-loader" aria-hidden="true"><div class="startup-loader-ring"></div></div>';
            const label = document.createElement('div');
            label.className = 'relaunch-reconnecting';
            label.setAttribute('role', 'status');
            label.textContent = t('stream.reconnecting');
            el.appendChild(label);
            if (freezeFrame) {
                freezeFrame.className = 'relaunch-freeze-frame';
                el.insertBefore(freezeFrame, el.firstChild);
            }
        } else if (freezeFrame) {
            el.classList.add('has-freeze-frame');
            el.innerHTML =
                '<div class="startup-loader" aria-hidden="true"><div class="startup-loader-ring"></div></div>';
            freezeFrame.className = 'relaunch-freeze-frame';
            el.insertBefore(freezeFrame, el.firstChild);
        } else {
            // Mirror the StreamView startup overlay (3 steps, step 1 active) so a
            // transport retry never flickers from 3 steps down to a single line and
            // back — common on macOS where the first ICE attempt often retries once.
            el.innerHTML =
                '<div class="startup-loader" aria-hidden="true"><div class="startup-loader-ring"></div></div>' +
                '<div class="startup-step active" data-step="1"><span class="startup-step-dot"></span>' +
                '<span class="startup-step-label">' +
                t('stream.connecting') +
                '</span></div>' +
                '<div class="startup-step" data-step="2"><span class="startup-step-dot"></span>' +
                '<span class="startup-step-label">' +
                t('stream.startingVideo') +
                '</span></div>' +
                '<div class="startup-step" data-step="3"><span class="startup-step-dot"></span>' +
                '<span class="startup-step-label">' +
                t('stream.streamReady') +
                '</span></div>';
        }
        // Escape hatch — appended after the innerHTML above so it survives it.
        // The loader is fixed/inset:0 on top of everything and the outgoing
        // StreamView (which owned the header, hence the Stop button) is already
        // torn down: without a Stop of its own the user is locked in for the
        // whole relaunch. A transport chain that keeps failing walks one launch
        // per step, so that lock-in lasts a minute or more with a page reload as
        // the only way out.
        const header = document.createElement('div');
        header.className = 'stream-header';
        const stopBtn = document.createElement('button');
        stopBtn.className = 'btn stream-quit-btn';
        stopBtn.id = 'btn-relaunch-quit';
        stopBtn.textContent =
            opts.stopLabel || (IS_MOBILE_OR_TABLET ? t('stream.stop') : t('stream.stopStreaming'));
        stopBtn.onclick = opts.onStop || (() => this._abortStreamStartup());
        header.appendChild(stopBtn);
        el.appendChild(header);
        document.getElementById('app').appendChild(el);
    },

    /**
     * User pressed Stop while the startup/relaunch loader was up: give up on
     * the whole launch (transport chain included) and go back to the apps view.
     *
     * The launch in flight cannot be cancelled server-side mid-request, so the
     * flag is checked after every await that could mount a StreamView, and a
     * best-effort /quit kills whatever session the backend ends up starting.
     */
    async _abortStreamStartup() {
        if (this._startupAborted) return;
        console.warn('[MW] Stream startup aborted by the user');
        this._startupAborted = true;
        this._reconnectOf = null;
        this._rejoinOf = null;
        this._abortStandby('startup aborted');
        this._hideRelaunchLoader();
        this._stopUpgradeTimer();
        StreamView.releaseSoftKeyboard();
        this._carryViewState = null;
        iosAudioUnlock.release();

        const sv = this.streamView;
        this.streamView = null;
        if (sv) {
            sv.onQuit = null;
            sv.onConnectionFailed = null;
            sv.onCongestion = null;
            sv.onCongestionSignal = null;
            try {
                await sv.quit({ silent: true });
            } catch (e) {
                /* ignore */
            }
        } else if (this._lastStreamHost) {
            // No live view to quit through — tell the backend directly so a
            // session that finishes launching right after this doesn't dangle.
            try {
                await BackendClient.quitApp(this._lastStreamHost.uuid, {
                    session_slot: this._activeSlot || 0,
                });
            } catch (e) {
                /* ignore */
            }
        }

        // The last StreamView teardown normally drops this, but an abort can
        // land with no view left to do it (the loader is the only thing on
        // screen) — and the class keeps the whole app hidden underneath.
        if (!document.querySelector('.stream-overlay')) {
            document.body.classList.remove('streaming-active');
        }

        this._nav.overlay = null;
        this.transition('host_list');
        if (this.hostListView) {
            // Neutral, not the orange of a refused launch: the stream screen was
            // up and said whatever there was to say. Coming back to an alarming
            // card would report the same failure a second time, on a surface the
            // user is now looking at to pick something else.
            this.hostListView.clearLaunching();
            this.hostListView.start();
        }
        if (history.state && history.state.view === this._GUARD_PREFIX + 'streaming') {
            history.back();
        } else {
            this._renderMainView();
            history.replaceState({ view: 'hosts' }, '', '/');
        }
    },

    _hideRelaunchLoader() {
        const el = document.getElementById('stream-relaunch-loader');
        if (el) el.remove();
    },

    /** Persist hdr_enabled=false in localStorage so the Settings HDR checkbox
     *  reflects an automatic HDR fallback. Best-effort (ignores parse errors). */
    _persistHdrDisabled() {
        try {
            const stored = localStorage.getItem('mw-streaming-settings');
            const settings = stored ? JSON.parse(stored) : {};
            settings.hdr_enabled = false;
            localStorage.setItem('mw-streaming-settings', JSON.stringify(settings));
        } catch (e) {
            console.warn('[MW] Failed to persist HDR fallback to localStorage:', e);
        }
    },

    /**
     * Same, for the 4:4:4 preference the H.264 fallback drops (see launchApp:
     * H.264 4:4:4 is profile 244, less decodable than what already failed).
     * Without this the checkbox keeps claiming 4:4:4 while every stream is
     * 4:2:0, which is how a bench measured "4:4:4" twelve times and got H.264.
     * @returns {boolean} whether 4:4:4 was actually on, so the caller can tell
     *   a real loss from a no-op.
     */
    _persistChroma444Disabled() {
        try {
            const stored = localStorage.getItem('mw-streaming-settings');
            const settings = stored ? JSON.parse(stored) : {};
            const was = settings.chroma_444_enabled === true;
            settings.chroma_444_enabled = false;
            localStorage.setItem('mw-streaming-settings', JSON.stringify(settings));
            return was;
        } catch (e) {
            console.warn('[MW] Failed to persist 4:4:4 fallback to localStorage:', e);
            return false;
        }
    },

    /**
     * Tear down the current StreamView and relaunch the same app with the next
     * transport index. The backend recomputes the (identical) chain and attempts
     * the requested index.
     */
    async _relaunchTransport(nextIndex) {
        const host = this._lastStreamHost;
        const app = this._lastStreamApp;
        if (!host || !app) {
            if (this.streamView) this.streamView.quit({ silent: true });
            return;
        }

        // One relaunch at a time: a stale event from the outgoing view (its
        // deferred connection-failure callback, a late congestion signal)
        // landing during the awaits below must not start a second concurrent
        // teardown+launch on the same slot — the two launches would race and
        // the loser's session kills the winner's stream.
        if (this._relaunching) return;
        this._relaunching = true;
        this._liveChangePending = false;
        this._noteLiveQuality();
        let failReason = null;
        try {
            failReason = await this._doRelaunchTransport(nextIndex, host, app);
        } finally {
            this._relaunching = false;
        }
        // Chain advance runs outside the guard so its own relaunch is not
        // swallowed by the in-flight check.
        if (failReason) this._onTransportFailed(failReason);
    },

    /** Guarded body of _relaunchTransport. Returns a failure reason for the
     *  transport chain (null on success). */
    async _doRelaunchTransport(nextIndex, host, app) {
        // A legacy relaunch takes over every slot — drop any in-flight standby.
        this._abortStandby('legacy relaunch');
        // The stream's worker crashed (_onLiveLinkLost): the same relaunch,
        // under the "Reconnecting…" veil, naming the lost stream to the host.
        const reconnectOf = this._reconnectOf || null;
        // Or its link went in a network cut (_waitOutCut): the stream is
        // taken back, naming it the same way (rejoin_of).
        const rejoinOf = reconnectOf ? null : this._rejoinOf || null;
        const comingBack = !!(reconnectOf || rejoinOf);

        // Claim and silence the outgoing view BEFORE the first await: from here
        // on, none of its events may re-enter the relaunch machinery or surface
        // disconnect/error toasts while the frame capture is in flight.
        // (_manualQuitting mutes its onError/onClose handlers; quit() below
        // only guards on _quitting, so the teardown still runs.)
        const sv = this.streamView;
        this.streamView = null;
        if (sv) {
            sv.onQuit = null;
            sv.onConnectionFailed = null;
            sv.onCongestion = null;
            sv.onCongestionSignal = null;
            sv._manualQuitting = true;
        }

        // A relaunch is a transport change, not a new session: the successor
        // inherits the zoom/pan the user set and the open soft keyboard. The
        // keyboard bridge must go up BEFORE the teardown below blurs and removes
        // the outgoing capture element, or the keyboard closes for good.
        // _carryViewState keeps the snapshot alive when a launch fails and the
        // chain advances — by then there is no live view left to read it from.
        const viewState = sv ? sv.captureViewState() : this._carryViewState;
        this._carryViewState = viewState;
        if (viewState && viewState.kbdVisible) StreamView.bridgeSoftKeyboard();

        // Bridge the relaunch with the outgoing stream's frozen last image when
        // it presented frames (congestion degradation, not a failed connect), so
        // the interruption stays discreet. Async capture: also works in
        // video-worker mode (OffscreenCanvas snapshot round-trip, bounded at
        // 400ms) — the sync path returns null there, which used to force the
        // black steps-loader on every quality fallback for desktop users.
        const freezeFrame = sv ? await sv.captureLastFrameAsync() : null;
        // Loader up BEFORE teardown so the apps view underneath is never
        // revealed (stay on the stream initialization screen).
        this._showRelaunchLoader(freezeFrame, { reconnecting: comingBack });

        // Quietly tear down the outgoing StreamView (no navigation, no toast).
        // retire: keep the Sunshine host app session alive — we relaunch the
        // same app right below. A non-retire quit cancels it, and that cancel
        // is exactly what wrecked the transport chain in the 2026-07-19 logs:
        // Sunshine spends ~12s tearing the app down (the next /resume stalls
        // then 503s), the frontend connect timeout fires mid-RTSP-handshake,
        // and the killed handshake leaves a stale session key that makes every
        // later attempt die with "Failed to decrypt RTSP response".
        //
        // After a crash, closed here only (takenOver): the worker is gone with
        // its slot, and the host has nothing left to quit.
        if (sv) {
            try {
                await sv.quit(
                    comingBack
                        ? { silent: true, retire: true, takenOver: true }
                        : { silent: true, retire: true },
                );
            } catch (e) {
                /* ignore */
            }
        }

        this._transportIndex = nextIndex;

        // Relaunch targeting the next chain index. Same settings otherwise (plus
        // any session-only degradation overrides); the backend recomputes the
        // chain and picks chain[nextIndex].
        const settings = {
            ...this._lastStreamingSettings,
            ...(this._degradeOverrides || {}),
            transport_index: nextIndex,
            failed_rungs: this._failedRungs || [],
        };
        try {
            const result = await BackendClient.launchApp(
                host.uuid,
                app.id,
                reconnectOf
                    ? { ...settings, reconnect_of: reconnectOf }
                    : rejoinOf
                      ? { ...settings, rejoin_of: rejoinOf }
                      : settings,
            );
            // Stop pressed while this relaunch was in flight: _abortStreamStartup
            // had no view to quit through (the outgoing one is already gone), so
            // hand the freshly started session back here instead of mounting it.
            if (this._startupAborted) {
                console.warn('[MW] Relaunch completed after an abort — quitting the new session');
                if (result.status === 'streaming') {
                    try {
                        // A legacy relaunch is never a standby: it always lands
                        // on slot 0 (the backend forces reqSlot=0 there).
                        await BackendClient.quitApp(host.uuid, { session_slot: 0 });
                    } catch (e) {
                        /* ignore */
                    }
                }
                return null;
            }
            if (result.status === 'streaming') {
                // The host answered: whatever refused the previous launch is
                // over, so a later one earns its retry again. (Loop-safe — this
                // only resets after a session actually started.)
                this._launchRetried = false;
                this._reconnectOf = null;
                this._rejoinOf = null;
                // Transport relaunch (fallback chain / congestion degradation) —
                // suppress the shortcuts slide so it doesn't re-pop each step.
                // Pass the merged settings so the degradation overrides (reduced
                // height, auto-SGSR enhancement) reach the new StreamView.
                this._startStreamView(result, host, settings, true);
                // Deferred to the new view's first frame (the pan clamp needs
                // its frame size) — the bridge holds the keyboard until then.
                if (this.streamView) {
                    this.streamView.restoreViewState(viewState);
                    this._carryViewState = null;
                }
                if ((freezeFrame || comingBack) && this.streamView) {
                    this._holdRelaunchLoader(this.streamView);
                } else {
                    // New StreamView rendered its own #stream-view on top — drop
                    // the bridging loader.
                    this._hideRelaunchLoader();
                }
            } else {
                console.warn('[MW] Relaunch rejected for index', nextIndex, result.status);
                return 'launch_failed';
            }
        } catch (err) {
            // The host would not take this stream back after its crash.
            if (reconnectOf && err && err.statusCode === 409 && err.message === 'reconnect_refused')
                return 'reconnect_refused';
            // Nor after the cut: another device streams the host since, or
            // the stream has been taken back too often. The same ending.
            if (
                rejoinOf &&
                err &&
                (err.message === 'rejoin_refused' || err.message === 'rejoin_too_soon')
            )
                return 'reconnect_refused';
            if (isCertificateChanged(err)) return CERTIFICATE_CHANGED;
            // Refused for this browser's key: the launch ends, as a refused
            // binding does, and a PIN mends it.
            if (isLaunchKeyRefusal(err)) return KEY_REFUSED;
            // The stream join PIN is asked again: no window here, the stream
            // ends and its card asks it.
            if (isStartPinAnswer(err)) return PIN_ASKED;
            // The host never gave us a session — a timeout, a 502, a Sunshine
            // refusal. That is a verdict on the HOST, not on this transport, so
            // it must not be charged to the chain (see _onTransportFailed).
            console.warn('[MW] Relaunch failed for index', nextIndex, err);
            return 'launch_failed';
        }
        return null;
    },

    /**
     * Hold the relaunch loader over @p sv until its first frame (bounded — the
     * failure paths hide the loader themselves, this timer only covers a
     * silent stall).
     *
     * On expiry the frame moves BEHIND the loader instead of going away with
     * it: a host that stopped encoding (still screen, no damage, so the IDRs
     * we keep asking for are applied to a frame that is never captured) leaves
     * the new view with an empty canvas, and dropping the cover there used to
     * reveal it as a black screen that stood until the user moved the mouse.
     * As a poster it keeps showing what the host screen actually looks like,
     * and — unlike the loader — it lets the pointer through, so that mouse
     * move is possible. StreamView drops it on its first frame.
     */
    _holdRelaunchLoader(sv) {
        const failsafe = setTimeout(() => {
            const img = document.querySelector('#stream-relaunch-loader .relaunch-freeze-frame');
            if (img && this.streamView) this.streamView.showStalePoster(img);
            this._hideRelaunchLoader();
        }, 15000);
        sv.onFirstFrame = () => {
            clearTimeout(failsafe);
            this._hideRelaunchLoader();
        };
    },

    // ── Seamless dual-stream transition ───────────────────────────────────

    /**
     * Relaunch for a QUALITY transition (degrade or upgrade step): when the
     * host can run two concurrent sessions, prepare the new stream on the
     * OTHER slot while the current one keeps playing, and swap the display on
     * its first decoded frame — no loader, no interruption. Otherwise (or when
     * anything about the standby fails) fall back to the legacy relaunch.
     */
    /**
     * A live share pins the stream. The ladder reacts to the owner's own link,
     * but a share adds guests whose links are their own problem — and the
     * switch itself is disruptive: it relaunches on the other slot, so on a
     * jittery network the owner spent more time transitioning than streaming,
     * and the guests rode along. While a link is out there the settings are the
     * owner's to change by hand. One exception: a native host whose display
     * enters or leaves HDR (see _reconcileNativeHdr) — that picture is the
     * guests' too.
     */
    _sharePinsQuality() {
        return !!(this.streamView && this.streamView.hasActiveShare());
    },

    /**
     * @param {number} relaunchIndex transport chain index to relaunch on
     * @param {{hostChange?: boolean, byHand?: boolean}} [opts] what a share does
     *   not pin the stream against: the native host's display moved
     *   (hostChange), the owner's own choice (byHand)
     */
    _qualityRelaunch(relaunchIndex, opts = {}) {
        // Belt and braces: the entry points already bail out, but nothing else
        // should be able to relaunch a shared stream by accident.
        if (!opts.hostChange && !opts.byHand && this._sharePinsQuality()) {
            console.log('[MW] Quality transition skipped: a share is active');
            return;
        }
        // A TV on plain HTTP has one stream, never a standby beside it (the
        // host refuses one): it changes quality by starting again.
        const canSeamless =
            !this._plainHttpTv &&
            this._dualSupported !== false &&
            this.streamView &&
            this.streamView._firstFrameRendered &&
            !this._standbyView;
        if (canSeamless) this._seamlessRelaunch(relaunchIndex);
        else this._relaunchTransport(relaunchIndex);
    },

    /**
     * The host, while this app has guests on its shared stream, says which
     * stream the owner watches: the one encode its guests watch (true), or an
     * encoder of its own (false), 30 s after the last guest. The usual seamless
     * switch, with no cut: the new leg takes over on its first picture. Not a
     * quality change, so a share does not pin it; and one that fails leaves
     * the live stream as it is — the host asks again later.
     *
     * With @p cut, the host takes one session: this stream ends first, and the
     * same app starts again the way a quality change does there (the relaunch
     * under its loader and frozen picture), onto the shared feed. The owner
     * stays on it until it stops, unless the feed is given up on: then the
     * order is the way back (feed false), the same relaunch onto an encoder of
     * its own, behind its last picture.
     * @param {boolean} feed
     * @param {boolean} [cut]
     */
    _onFeedMode(feed, cut = false) {
        const live = this.streamView;
        if (!live || !live._firstFrameRendered) return;
        if (feed === (live._fedLeg === true)) return;
        if (this._standbyView || this._standbyLaunching) return;
        if (this._plainHttpTv) return;
        if (cut === true) {
            if (this._relaunching) return;
            console.log(
                feed
                    ? '[MW] The host asks for the shared feed, after a cut'
                    : "[MW] The shared feed is gone, back on this stream's own encoder",
            );
            this._relaunchTransport(this._transportIndex || 0);
            return;
        }
        if (this._dualSupported === false) return;
        console.log('[MW] The host asks for the', feed ? 'shared feed' : 'own encoder');
        this._seamlessRelaunch(this._transportIndex || 0, { feedSwitch: true });
    },

    /**
     * @param {number} relaunchIndex
     * @param {{feedSwitch?: boolean}} [opts] feedSwitch: asked by the host
     *   (_onFeedMode); a failure keeps the live stream, never relaunches it.
     */
    async _seamlessRelaunch(relaunchIndex, opts = {}) {
        const feedSwitch = opts.feedSwitch === true;
        const host = this._lastStreamHost;
        const app = this._lastStreamApp;
        if (!host || !app) return feedSwitch ? undefined : this._relaunchTransport(relaunchIndex);

        // Ping-pong: the standby always takes the slot the live stream is NOT on.
        const standbySlot = this._activeSlot === 0 ? 1 : 0;
        const standbyUid = BackendClient.clientUniqueIdForSlot(standbySlot);
        const settings = {
            ...this._lastStreamingSettings,
            ...(this._degradeOverrides || {}),
            transport_index: relaunchIndex,
            session_slot: standbySlot,
            standby: true,
            client_uniqueid: standbyUid,
        };
        console.log('[MW] Seamless transition: preparing standby stream on slot', standbySlot);

        let result;
        // Until the host answers there is no standby view yet, and a screen
        // change must not start a second launch on the same slot.
        this._standbyLaunching = true;
        try {
            // A standby that may ride a native host's shared stream (HEVC): a
            // browser that decodes no HEVC says so, and the stream goes H.264
            // before it rides (the host asks again once it has).
            if (host.backendType === 'native' && (hevcFailedHere() || !(await hevcClientDecodes())))
                settings.feed_codec = 'h264';
            result = await BackendClient.launchApp(host.uuid, app.id, settings);
        } catch (err) {
            this._standbyLaunching = false;
            if (isCertificateChanged(err)) return this._onTransportFailed(CERTIFICATE_CHANGED);
            if (isLaunchKeyRefusal(err)) return this._onTransportFailed(KEY_REFUSED);
            // The stream join PIN: the live stream stays as it is. A legacy
            // relaunch would end it only to be refused the same way.
            if (isStartPinAnswer(err)) {
                console.warn('[MW] Standby refused for the stream join PIN — the stream stays');
                return;
            }
            if (feedSwitch) {
                console.warn('[MW] Feed switch: the standby launch failed — the stream stays', err);
                return;
            }
            console.warn('[MW] Standby launch failed — legacy relaunch:', err);
            return this._relaunchTransport(relaunchIndex);
        }
        this._standbyLaunching = false;
        if (feedSwitch && result.status !== 'streaming') {
            // Says nothing about two sessions: the stream stays as it is.
            console.warn('[MW] Feed switch: no standby (' + result.status + ') — the stream stays');
            return;
        }
        if (result.status === 'dual_unavailable') {
            // Capability probe answered: this host cannot host a second
            // concurrent session — remember it and use the legacy path.
            console.warn(
                '[MW] Host cannot run two concurrent sessions (' +
                    (result.reason || 'unknown') +
                    ') — legacy relaunch',
            );
            this._dualSupported = false;
            return this._relaunchTransport(relaunchIndex);
        }
        if (result.status !== 'streaming') return this._relaunchTransport(relaunchIndex);
        // The live stream may have died while the standby was launching.
        if (!this.streamView) return;

        const sv = this._createStreamView(result, host, settings, {
            standby: true,
            sessionSlot: standbySlot,
            slotUniqueId: standbyUid,
        });
        sv._suppressShortcutsSlide = true;
        // Which stream this leg shows, as the host answered (a boolean).
        sv._fedLeg = result.fed === true;
        // A host's feed switch: its failure keeps the host's two sessions.
        sv._feedSwitch = feedSwitch;
        this._standbyView = sv;
        this._standbyResult = result;
        sv.onFirstFrame = () => this._promoteStandby();
        sv.onConnectionFailed = (reason) => this._failStandby('connect failed: ' + reason);
        sv.onQuit = () => this._failStandby('standby quit');
        // Failsafe: a standby that never produces a frame must not dangle.
        this._standbyTimer = setTimeout(() => this._failStandby('timeout'), 25000);
    },

    /**
     * The host said the standby was streaming and it never showed a picture
     * (issue #36). That host cannot run two sessions of one app, and on a
     * Sunshine the failed attempt can leave the running app unable to stream
     * at all until it is quit — so it is never tried there again, by this page
     * or (told through the standby's /quit) by the backend, which keeps it
     * across restarts. The live stream was never the problem: it keeps playing
     * at the quality it has, and the next step of the ladder takes the classic
     * relaunch. Tearing the live stream down here to apply the step anyway is
     * what used to leave every resume without a picture.
     */
    async _failStandby(reason) {
        const sv = this._standbyView;
        if (!sv) return;
        // Unless its worker crashed: that says nothing of the host, which
        // stays free to run two sessions.
        const host = this._lastStreamHost;
        const crashed =
            sv.streamId && host
                ? (await settledStreamState(() =>
                      BackendClient.streamState(host.uuid, sv.streamId),
                  )) === 'crashed'
                : false;
        if (this._standbyView !== sv) return;
        this._restoreLiveQuality();
        // The owner is waiting for this one: said, as nothing on screen does.
        if (this._liveChangePending) Toast.warning(t('liveSettings.failed'));
        this._liveChangePending = false;
        this._liveChoice = null;
        // A climb on a standby costs nothing when it fails: the live stream
        // never stopped, and the next step takes the classic relaunch.
        if (this._climbBack) this._enhancementAutoForced = this._climbBack.autoForced;
        this._climbBack = null;
        if (crashed) {
            console.warn('[MW] The standby stream worker crashed — the host keeps two sessions');
            this._abortStandby(reason + ' (worker crashed)');
            return;
        }
        if (sv._feedSwitch) {
            // On the shared feed, or leaving it: that says nothing of the
            // host's two sessions, and the host asks again later.
            console.warn('[MW] Feed switch: the standby showed no picture — the stream stays');
            this._abortStandby(reason + ' (feed switch)');
            return;
        }
        this._dualSupported = false;
        console.warn('[MW] Standby never showed a picture — this host is kept to one session');
        this._abortStandby(reason, { dualFailed: true });
    },

    /**
     * What the live stream was launched with: settings, ladder overrides and
     * rung. Every quality change writes the wished-for state first and then
     * relaunches; a standby that fails puts this back, so the state never
     * claims a quality the stream does not have.
     */
    _noteLiveQuality() {
        this._liveQuality = {
            settings: this._lastStreamingSettings ? { ...this._lastStreamingSettings } : null,
            overrides: this._degradeOverrides
                ? { ...this._degradeOverrides }
                : this._degradeOverrides,
            level: this._degradeLevel,
            originalHeight: this._originalStreamHeight,
        };
    },

    _restoreLiveQuality() {
        const q = this._liveQuality;
        if (!q) return;
        // In place: the view and the ladder hold this object.
        const s = this._lastStreamingSettings;
        if (s && q.settings) {
            for (const k of Object.keys(s)) delete s[k];
            Object.assign(s, q.settings);
        }
        this._degradeOverrides = q.overrides ? { ...q.overrides } : q.overrides;
        this._degradeLevel = q.level;
        this._originalStreamHeight = q.originalHeight;
    },

    /** First decoded frame on the standby: swap the display, hand over input
     *  and audio, retire the old view. The user never sees a loader. */
    _promoteStandby() {
        if (this._standbyTimer) {
            clearTimeout(this._standbyTimer);
            this._standbyTimer = null;
        }
        const sv = this._standbyView;
        const result = this._standbyResult || {};
        this._standbyView = null;
        this._standbyResult = null;
        if (!sv) return;
        const oldView = this.streamView;
        // Zoom/pan and the soft-keyboard state belong to the user, not to the
        // stream leg — read them off the outgoing view before it is retired.
        const viewState = oldView ? oldView.captureViewState() : null;

        console.log('[MW] Seamless transition: first frame on standby — switching display');
        this._transportChain = Array.isArray(result.transport_chain)
            ? result.transport_chain
            : this._transportChain;
        this._transportIndex =
            typeof result.transport_index === 'number' ? result.transport_index : 0;
        this._activeSlot =
            typeof result.slot === 'number' ? result.slot : this._activeSlot === 0 ? 1 : 0;
        if (typeof result.dual_supported === 'boolean') this._dualSupported = result.dual_supported;
        this._noteLiveQuality();
        this._climbBack = null;
        this._liveChangePending = false;
        this._keepLiveChoice();

        this.streamView = sv;
        sv.onFirstFrame = null;
        this._wireLiveView(sv);
        sv.activate();
        // Before the retirement below: the successor's capture element takes the
        // focus over while the outgoing one still holds it, so the OS keyboard
        // never sees a gap and stays up. (The standby already has a frame, so
        // this applies the zoom straight away.)
        sv.restoreViewState(viewState);
        this._armUpgradeTimer();
        this._adoptNativeFormat(result);

        // Retire the old view quietly: its slot-scoped /quit only touches its
        // own leg, and `retire` preserves the display state (fullscreen) for
        // the successor.
        if (oldView) {
            oldView.onQuit = null;
            oldView.onConnectionFailed = null;
            oldView.onCongestion = null;
            oldView.onCongestionSignal = null;
            oldView.quit({ silent: true, retire: true }).catch(() => {});
        }
    },

    /** Tear down a failed/stale standby; the live stream is left as it is.
     *  opts.dualFailed: tell the backend this host cannot run two sessions. */
    _abortStandby(reason, opts = {}) {
        if (this._standbyTimer) {
            clearTimeout(this._standbyTimer);
            this._standbyTimer = null;
        }
        const sv = this._standbyView;
        this._standbyView = null;
        this._standbyResult = null;
        if (!sv) return;
        console.warn('[MW] Standby stream aborted (' + reason + ')');
        sv.onQuit = null;
        sv.onConnectionFailed = null;
        sv.onFirstFrame = null;
        try {
            sv.quit({ silent: true, retire: true, dualFailed: opts.dualFailed === true }).catch(
                () => {},
            );
        } catch (e) {
            /* ignore */
        }
    },

    /** Effective stream height (px) for the degradation ladder. stream_height 0
     *  means "Same as Host": probe the live stream's real frame height, and
     *  assume the 1080p reference when that is unknown too. */
    _effectiveStreamHeight(effective) {
        if (effective.stream_height > 0) return effective.stream_height;
        const live = this.streamView ? this.streamView.currentFrameHeight() : 0;
        return live > 0 ? live : 1080;
    },

    /**
     * Sustained congestion reported by StreamView: relaunch the CURRENT stream
     * with a degraded, session-only profile. The user's settings in the UI are
     * never touched — a fresh launch starts from them again.
     *
     * Escalation ladder — one knob per congestion event, in order (state-based,
     * so a knob that is already at its floor is skipped naturally):
     *   1. bitrate −30%
     *   2. resolution one rung down (2160→1440→1080→720), bitrate aligned to
     *      the new height; the upscaler is auto-enabled when the user streams
     *      without video enhancement so the drop stays visually discreet
     *   3. switch to the native media transport (RTP: no SCTP queueing/cwnd)
     *   4. cap at 60 fps (+ bitrate −30%)
     *   5+ bitrate −30% … floor at 2 Mbps, then remaining resolution rungs
     * Once every knob is at its floor, keep restarting the transport — a fresh
     * SCTP/ICE state is exactly what a manual stop/start fixes.
     */
    _onStreamCongested() {
        if (this._nav.overlay !== 'streaming') return;
        // A seamless transition is already in flight — let it finish first.
        if (this._standbyView) return;
        // The native host runs its own rate governor, fed twice a second by
        // this receiver's link report (StreamView._startLinkReporting): it
        // lowers the encoder's bitrate between two frames the moment the queue
        // builds, and raises it back through quiet. Relaunching the session
        // for a −30 % bitrate step would throw away a picture the host is
        // already adapting, twenty seconds late. The ladder keeps its other
        // hosts.
        if (this._lastStreamNative) {
            console.warn('[MW] Sustained congestion on the native host — its governor handles it');
            return;
        }
        // Sharing pins the stream: see _qualityRelaunch. Bail out here rather
        // than at the relaunch, so no toast promises a step that never happens.
        if (this._sharePinsQuality()) return;
        // What the viewer named is not the ladder's to lower.
        const named = this._namedQuality();
        if (named.height && named.bitrate) {
            this._noteQualityHeld();
            return;
        }
        const now = performance.now();
        // 15s floor between two ladder steps: enough for the relaunched stream
        // to show whether the previous step fixed the congestion, short enough
        // that a still-choppy stream keeps escalating instead of lingering.
        if (this._lastDegradeTime && now - this._lastDegradeTime < 15000) return;
        this._lastDegradeTime = now;
        this._climbBack = null;

        // Flap guard: congestion soon after an automatic upgrade means the
        // network hadn't really recovered — require a longer stable period
        // before the next upgrade attempt (backoff, capped at 10 min).
        if (this._lastUpgradeTime && now - this._lastUpgradeTime < 60000) {
            this._upgradeStableMs = Math.min(600000, (this._upgradeStableMs || 75000) * 2);
            console.warn(
                '[MW] Congestion right after an upgrade — stable period now ' +
                    Math.round(this._upgradeStableMs / 1000) +
                    's',
            );
        }

        this._degradeOverrides = this._degradeOverrides || {};
        const o = this._degradeOverrides;
        const effective = { ...this._lastStreamingSettings, ...o };
        const curBitrate = effective.stream_bitrate > 0 ? effective.stream_bitrate : 20000;
        const curFps = effective.stream_fps > 0 ? effective.stream_fps : 60;
        const curHeight = this._effectiveStreamHeight(effective);
        const chain = this._transportChain || [];
        const curTransport = chain[this._transportIndex || 0] || '';
        const onMedia = curTransport.startsWith('webrtc-media');

        this._degradeLevel = (this._degradeLevel || 0) + 1;

        let relaunchIndex = this._transportIndex || 0;
        let toastKey;
        const toastParams = {};

        // Every rung cuts the bitrate — dropping resolution without the
        // bitrate following barely shrinks the encoded bandwidth. First rung
        // −50% (bite hard while the network is actively hurting), following
        // rungs −30%. Floor at 2 Mbps.
        const factor = this._degradeLevel === 1 ? 0.5 : 0.7;
        let newBitrate = Math.max(2000, Math.round(curBitrate * factor));

        if (curHeight > 720 && !named.height) {
            // Resolution one rung down alongside the bitrate cut, never below
            // 720p (the bitrate alone keeps descending once 720p is reached).
            const next = [2160, 1440, 1080, 720].find((r) => r < curHeight);
            // Remember the pre-degradation height so the automatic upgrade can
            // restore a "Same as Host" (height 0) setting to its real value.
            if (this._originalStreamHeight === undefined) this._originalStreamHeight = curHeight;
            o.stream_height = next;
            // Cap at the recommendation for the new height (never raise),
            // the preset's share of it included.
            const autoKbps =
                computeAutoBitrate(
                    next,
                    effective.stream_aspect,
                    effective.chroma_444_enabled === true,
                    effective.hdr_enabled === true,
                    this._viewerOnLan === true,
                    bitratePresetOf(effective),
                ) * 1000;
            newBitrate = Math.max(2000, Math.min(newBitrate, autoKbps));
            toastKey = 'stream.degradeResolution';
            toastParams.res = String(next);
            // Upscaler auto-enable: scale the reduced stream back to the
            // display size so the drop stays visually discreet. Session-only
            // override — the user's Settings checkbox is never touched. Not
            // applicable on the media transport (<video> element, no canvas).
            //
            // 'auto', never a named algorithm: the renderer routes it (F0e) —
            // MWSR on WebGL2 in SDR (WebGPU on an iPhone), WebGPU in HDR. This used to name
            // 'sgsr', which forced the WebGPU pass on a stream the user had
            // chosen to run on Canvas2D — the pass that costs 20 ms in a worker
            // on macOS (F0), on exactly the link that was already struggling.
            //
            // Not on a device of a gigabyte or less: its GPU is of the same
            // class (a Mi TV's Mali-G31 lost the WebGL context to the pass,
            // 01/10/2026), and the smaller stream is the relief.
            if (
                effective.video_enhancement !== 'on' &&
                !onMedia &&
                !o.transport_mode &&
                !IS_LOW_MEMORY
            ) {
                o.video_enhancement = 'on';
                o.video_enhancement_algo = 'auto';
                this._enhancementAutoForced = true;
                toastKey = 'stream.degradeResolutionUpscale';
            }
        } else if (named.height && newBitrate < curBitrate) {
            // A named resolution stays: the bitrate alone goes down for it.
            toastKey = 'stream.degradeBitrate';
            toastParams.mbps = (newBitrate / 1000).toFixed(1);
        } else if (!onMedia && !o.transport_mode) {
            o.transport_mode = 'webrtc-media-udp';
            relaunchIndex = 0; // forced mode is first in the recomputed chain
            toastKey = 'stream.degradeMedia';
        } else if (named.bitrate) {
            this._noteQualityHeld();
            return;
        } else if (o.stream_fps === undefined && curFps > 60 && !named.fps) {
            o.stream_fps = 60;
            toastParams.mbps = (newBitrate / 1000).toFixed(1);
            toastKey = 'stream.degradeBitrateFps';
        } else if (newBitrate < curBitrate) {
            toastKey = 'stream.degradeBitrate';
            toastParams.mbps = (newBitrate / 1000).toFixed(1);
        } else {
            // Every knob at its floor: plain transport restart (fresh
            // SCTP/ICE state, same effect as a manual stop/start).
            toastKey = 'stream.degradeRestart';
        }
        if (newBitrate < curBitrate && !named.bitrate) o.stream_bitrate = newBitrate;

        console.warn(
            '[MW] Sustained congestion — degrade step ' + this._degradeLevel + ':',
            JSON.stringify(o),
        );
        Toast.warning(t(toastKey, toastParams));
        this._qualityRelaunch(relaunchIndex);
    },

    /**
     * Which values of the live stream the viewer named, in Settings or while it
     * plays, rather than left to Auto.
     */
    _namedQuality() {
        const settings = this._lastStreamingSettings || {};
        return {
            height: !isAutoMode(readResolutionChoice(settings).mode),
            fps: this._fpsAuto === false,
            bitrate: settings.stream_bitrate_auto === false,
        };
    },

    /** Say once per stream that the network struggles and the quality stays. */
    _noteQualityHeld() {
        if (this._qualityHeldSaid) return;
        this._qualityHeldSaid = true;
        console.warn('[MW] Sustained congestion — the quality was chosen by hand and stays');
        Toast.info(t('stream.degradeHeld'));
    },

    // ── Settings changed by hand, while it plays ──────────────────────────

    /** The window of the stream bar's Settings button (ui/liveSettings.js). */
    async _openLiveSettings() {
        const sv = this.streamView;
        const host = this._lastStreamHost;
        if (!sv || !sv._rootEl || !host || !this._lastStreamingSettings) return;
        const [hevc, av1] = await Promise.all([hevcClientDecodes(), av1ClientDecodes()]);
        // Stopped, or swapped for another view, while the browser answered.
        if (this.streamView !== sv || !sv._rootEl) return;
        openLiveSettings({
            root: sv._rootEl,
            settings: { ...this._lastStreamingSettings, ...(this._degradeOverrides || {}) },
            hostCodecs: host.serverCodecModeSupport,
            decodes: { hevc, av1 },
            auto: {
                height: isAutoMode(readResolutionChoice(this._lastStreamingSettings).mode),
                fps: this._fpsAuto === true,
                codec: this._codecAuto === true,
            },
            onApply: (choice) => this._applyLiveSettings(choice),
            onClose: () => sv._refocusCapture(),
        });
    },

    /**
     * Change this stream's settings, and this browser's for the next ones once
     * a picture came with them (_keepLiveChoice). The usual quality relaunch, seamless where
     * the host runs two sessions; a bitrate alone on the native host moves
     * between two frames.
     * @param {import('./ui/liveSettings.js').LiveChoice} choice what changed
     */
    async _applyLiveSettings({ height, fps, mbps, codec }) {
        const autoCodec = codec === CODEC_AUTO ? await this._autoCodecHere() : null;
        const settings = this._lastStreamingSettings;
        const host = this._lastStreamHost;
        if (!this.streamView || !settings || !host) return;
        if (this._standbyView || this._standbyLaunching || this._relaunching) {
            Toast.info(t('liveSettings.busy'));
            return;
        }
        // What the owner names outranks what the ladder had brought it down to.
        const ladder = this._degradeOverrides || {};
        const native = host.backendType === 'native';
        if (codec !== undefined) {
            settings.video_codec = autoCodec || codec;
            settings.codec_auto = autoCodec !== null;
            this._codecAuto = settings.codec_auto;
            // As the H.264 fallback does: what next to no browser decodes.
            if (settings.video_codec === 'h264') settings.hdr_enabled = false;
            if (settings.video_codec !== 'hevc') settings.chroma_444_enabled = false;
        }
        if (fps !== undefined) {
            delete ladder.stream_fps;
            this._fpsAuto = fps === 'auto';
            settings.stream_fps = fps === 'auto' ? 0 : fps;
            this._applyResolvedFps(settings);
        }
        if (mbps !== undefined) {
            delete ladder.stream_bitrate;
            settings.stream_bitrate_auto = mbps === 'auto';
            settings.stream_bitrate =
                mbps === 'auto'
                    ? this._autoBitrateFor(
                          settings,
                          settings.stream_height || 1080,
                          settings.stream_aspect || '16:9',
                      )
                    : limitBitrateKbps(mbps * 1000);
        }
        if (height !== undefined) {
            delete ladder.stream_height;
            if (settings.stream_bitrate_auto !== false) delete ladder.stream_bitrate;
            if (this._enhancementAutoForced) {
                delete ladder.video_enhancement;
                delete ladder.video_enhancement_algo;
                this._enhancementAutoForced = false;
            }
            this._originalStreamHeight = undefined;
            settings.stream_resolution =
                height === 'auto' ? this._autoResolution || 'auto' : 'fixed';
            if (height !== 'auto') settings.stream_height = height;
        }
        // Weighed together, as at launch: an Auto one gives way to the other.
        if (height !== undefined || fps !== undefined) this._resolveLiveSize(settings, host);
        // Nothing is left to the ladder: nor may it climb back later on.
        const named = this._namedQuality();
        let relaunchIndex = this._transportIndex || 0;
        if (named.height && named.bitrate) {
            // Its transport named the first entry of the chain it is taken out of.
            if (ladder.transport_mode) relaunchIndex = 0;
            this._degradeOverrides = {};
            this._degradeLevel = 0;
            this._enhancementAutoForced = false;
        }
        this._qualityHeldSaid = false;
        // A moment for the new settings before the ladder judges them.
        this._lastDegradeTime = performance.now();
        this._climbBack = null;
        console.log('[MW] Settings changed by hand:', JSON.stringify({ height, fps, mbps, codec }));
        if (native && height === undefined && fps === undefined && codec === undefined) {
            this.streamView.sendClientBitrate(settings.stream_bitrate);
            this._noteLiveQuality();
            saveLiveChoice({ mbps });
            return;
        }
        Toast.info(t('liveSettings.applying'));
        this._liveChangePending = true;
        this._liveChoice = { height, fps, mbps, codec };
        this._qualityRelaunch(relaunchIndex, { byHand: true });
    },

    /** The stream shows with the settings chosen by hand: keep them. */
    _keepLiveChoice() {
        const choice = this._liveChoice;
        this._liveChoice = null;
        if (choice) saveLiveChoice(choice);
    },

    /** The codec Auto asks this host for, as at launch (autoLaunchCodec). */
    async _autoCodecHere() {
        const host = this._lastStreamHost;
        const av1 = hevcFailedHere()
            ? { hardware: await av1HardwareHere({ gecko: IS_GECKO }), gecko: IS_GECKO }
            : {};
        return autoLaunchCodec(
            (host && host.serverCodecModeSupport) || 0,
            undefined,
            undefined,
            undefined,
            av1,
        );
    },

    /** Write the size that @p settings' resolution choice and frame rate come to. */
    _resolveLiveSize(settings, host) {
        const native = host.backendType === 'native';
        const choice = readResolutionChoice(settings);
        const fpsAuto = this._fpsAuto === true;
        const askedFps = settings.stream_fps;
        const sizeAt = (autoMaxHeight) =>
            resolveStreamSize(
                {
                    mode: choice.mode,
                    height: settings.stream_height,
                    customWidth: choice.customWidth,
                    customHeight: choice.customHeight,
                },
                {
                    nativeHost: native,
                    touch: IS_HANDHELD,
                    tv: IS_TV,
                    virtualDisplay: this._sizeOnVirtualDisplay === true,
                    autoMaxHeight,
                    lan: this._viewerOnLan === true,
                    hostAspect: native ? loadHostAspect(host.uuid) : null,
                },
            );
        const size = sizeAt(autoMaxHeightFor(this._autoCeilingBudget()));
        const limit = knownHardwareDecodeLimit(settings.video_codec);
        const bounded = this._capToDecoder(
            this._applyPixelBudget(settings, size, choice.mode, fpsAuto),
            limit,
        );
        if (this._autoCeiling)
            this._autoCeiling.weigh(
                this._autoCeilingAsk(sizeAt, settings, askedFps, choice.mode, fpsAuto, limit),
                isAutoMode(choice.mode) || fpsAuto,
            );
        this._sizeFollowsScreen = size.followsScreen && this._lastStreamApp?.isGamescope !== true;
        this._applyResolvedSize(settings, bounded);
    },

    // ── Automatic quality upgrade ─────────────────────────────────────────

    /** Poll timer driving _maybeUpgradeQuality while a degraded profile is
     *  active. Armed on every StreamView creation, stopped on quit. */
    _armUpgradeTimer() {
        this._stopUpgradeTimer();
        this._upgradeTimer = setInterval(() => this._maybeUpgradeQuality(), 5000);
    },

    _stopUpgradeTimer() {
        if (this._upgradeTimer) {
            clearInterval(this._upgradeTimer);
            this._upgradeTimer = null;
        }
    },

    /**
     * Step the degraded session-only profile back toward the user's settings
     * once the network has been quiet long enough (no congestion signal for
     * _upgradeStableMs, default 75s — doubled every time an upgrade flaps,
     * see _onStreamCongested). One knob per step, reverse of the degradation
     * ladder: fps → preferred transport → resolution (one rung up, restoring
     * the user's enhancement setting with the final rung) → bitrate.
     *
     * A step that fails before its first picture is undone (_stepBackFromClimb),
     * and the session climbs no more.
     */
    _maybeUpgradeQuality() {
        if (this._nav.overlay !== 'streaming') return;
        // A seamless transition is already in flight — let it finish first.
        if (this._standbyView) return;
        // Sharing pins the stream: see _qualityRelaunch.
        if (this._sharePinsQuality()) return;
        const sv = this.streamView;
        if (!sv || !sv._firstFrameRendered || sv._quitting || sv._manualQuitting) return;
        // This view has shown a picture: the climb that brought it succeeded.
        // Not while a standby launch is out, whose climb is still in doubt.
        if (!this._standbyLaunching) this._climbBack = null;
        if (this._climbsOver) return;
        const o = this._degradeOverrides;
        if (!o || Object.keys(o).length === 0) return;
        const base = this._lastStreamingSettings || {};

        const now = performance.now();
        const quietSince = Math.max(
            this._lastCongSignal || 0,
            this._lastDegradeTime || 0,
            this._lastUpgradeTime || 0,
        );
        if (!quietSince || now - quietSince < (this._upgradeStableMs || 75000)) return;

        let relaunchIndex = this._transportIndex || 0;
        let toastKey;
        const toastParams = {};
        // Read before any knob moves. _liveQuality is replaced, never written
        // into, so this keeps the rung the stream is on past the relaunch.
        const back = {
            quality: this._liveQuality,
            transportIndex: relaunchIndex,
            autoForced: !!this._enhancementAutoForced,
        };

        if (o.stream_fps !== undefined) {
            delete o.stream_fps;
            toastKey = 'stream.upgradeFps';
        } else if (o.transport_mode !== undefined) {
            delete o.transport_mode;
            relaunchIndex = 0; // back to the preferred entry of the natural chain
            toastKey = 'stream.upgradeTransport';
        } else if (o.stream_height !== undefined) {
            const userHeight = base.stream_height > 0 ? base.stream_height : 0;
            const target = userHeight > 0 ? userHeight : this._originalStreamHeight || 1080;
            const next = [1080, 1440, 2160].find((r) => r > o.stream_height);
            if (!next || next >= target) {
                delete o.stream_height;
                toastParams.res = String(target);
                // The reduced resolution goes away — the auto-forced upscaler
                // override goes with it (the user's own setting applies again).
                if (this._enhancementAutoForced) {
                    delete o.video_enhancement;
                    delete o.video_enhancement_algo;
                    this._enhancementAutoForced = false;
                }
            } else {
                o.stream_height = next;
                toastParams.res = String(next);
            }
            toastKey = 'stream.upgradeResolution';
        } else if (o.stream_bitrate !== undefined) {
            const userBitrate = base.stream_bitrate > 0 ? base.stream_bitrate : 20000;
            const next = Math.round(o.stream_bitrate / 0.7);
            if (next >= userBitrate) {
                delete o.stream_bitrate;
                toastParams.mbps = (userBitrate / 1000).toFixed(1);
            } else {
                o.stream_bitrate = next;
                toastParams.mbps = (next / 1000).toFixed(1);
            }
            toastKey = 'stream.upgradeBitrate';
        } else {
            // Leftover overrides only (no user-visible knob) — clear them.
            for (const k of Object.keys(o)) delete o[k];
        }

        this._lastUpgradeTime = now;
        if (Object.keys(o).length === 0) this._degradeLevel = 0;
        if (!toastKey) return; // nothing user-visible changed — no relaunch

        console.log('[MW] Network stable — upgrade step, remaining overrides:', JSON.stringify(o));
        Toast.info(t(toastKey, toastParams));
        this._climbBack = back.quality ? back : null;
        this._qualityRelaunch(relaunchIndex);
    },

    /** A climb is out and @p sv has shown no picture of it yet. A view that has
     *  settles it: whatever ends that view has nothing to do with the climb. */
    _climbInDoubt(sv) {
        if (!this._climbBack) return false;
        if (sv && sv._firstFrameRendered) {
            this._climbBack = null;
            return false;
        }
        return true;
    },

    /**
     * A transport failure while a climb is in doubt (_onTransportFailed).
     * Returns true when the failure is taken here. Issue #36: the rung below
     * was streaming a moment ago from this same browser and network, so a host
     * or a decoder that cannot take the new rung is the climb's doing:
     *  - launch_failed, after the retry every launch gets: the host refuses;
     *  - no_video, decoder_unsupported: connected, and no picture ever came;
     *  - any other reason (the link closed before connecting): only if the host
     *    says the stream ended on its side. Sunshine can drop it that fast.
     * Not the climb's doing, and left to the transport chain: an ICE timeout (a
     * network that blocks this transport), a refused MW-BIND or restart.
     */
    _judgeFailedClimb(reason) {
        if (reason === 'launch_failed' && !this._launchRetried) return false;
        if (
            reason === 'launch_failed' ||
            reason === 'no_video' ||
            reason === 'decoder_unsupported'
        ) {
            this._stepBackFromClimb(reason);
            return true;
        }
        const sv = this.streamView;
        const host = this._lastStreamHost;
        const notTheClimb =
            isBindRefusal(reason) ||
            reason === 'reconnect_refused' ||
            /ice timeout/i.test(String(reason)) ||
            !sv ||
            !sv.streamId ||
            !host;
        if (notTheClimb) {
            this._climbBack = null;
            return false;
        }
        settledStreamState(() => BackendClient.streamState(host.uuid, sv.streamId)).then(
            (state) => {
                // Stop pressed, or another relaunch took over, while the host answered.
                if (!this._climbBack || sv !== this.streamView) return;
                if (this._nav.overlay !== 'streaming' || this._startupAborted) return;
                if (sv._quitting || sv._manualQuitting) return;
                if (state === 'ended') {
                    this._stepBackFromClimb(`${reason}, and the host ended the stream`);
                } else {
                    this._climbBack = null;
                    this._onTransportFailed(reason);
                }
            },
        );
        return true;
    },

    /**
     * The climb failed before its first picture (issue #36: Sunshine out of GPU
     * memory for the bigger encoder, the session gone in half a second). The
     * host had no standby, so the stream it replaced is already closed: resume
     * on the rung that worked. The session climbs no more, or the next stable
     * minute would knock the stream down again. Once only: if the rung below
     * fails too, the stream ends the way any other does. A launch by the user
     * starts from their own settings again.
     */
    _stepBackFromClimb(why) {
        const back = this._climbBack;
        this._climbBack = null;
        this._climbsOver = true;
        console.warn(`[MW] Quality climb failed (${why}) — back to the rung that worked`);
        this._liveQuality = back.quality;
        this._restoreLiveQuality();
        this._enhancementAutoForced = back.autoForced;
        this._launchRetried = false;
        this._relaunchTransport(back.transportIndex);
    },

    /**
     * Called when streaming ends (Stop button, disconnect, or HEVC fallback).
     * Popstate handler may have already cleaned up (if Back was pressed).
     * This method only acts if the overlay is still marked as 'streaming'.
     *
     * If the stream ended because HEVC is not supported (_codecFallbackRequested),
     * automatically re-launch with H.264 forced. The fallback counter prevents
     * infinite loops if H.264 also fails.
     */
    _endAutoCeiling() {
        const session = this._autoCeiling;
        if (!session) return;
        const sv = this.streamView;
        const fallback = sv && sv._codecFallbackRequested ? sv._codecFallback : null;
        // Opaque HDR frames say nothing of this machine's strength.
        if (fallback && fallback.reason !== 'opaque-hdr-frames' && sv.autoCeilingMeter)
            sv.autoCeilingMeter.noteSick('codec_fallback', true);
        session.end();
        if (!fallback) this._autoCeiling = null;
    },

    _onStreamingQuit() {
        // A stream that lasted counts toward the coffee thank-you — read before
        // anything below drops the view. A codec fallback is not an end: the
        // relaunch carries the same stream on.
        if (!(this.streamView && this.streamView._codecFallbackRequested))
            this._noteSupportSession();
        this._endAutoCeiling();

        // Drop any lingering transport-relaunch loader and the upgrade poll,
        // and any standby leg of a seamless transition (the live stream ended).
        this._hideRelaunchLoader();
        this._stopUpgradeTimer();
        this._stopAspectProbe();
        this._nativeFormat = null;
        this._abortStandby('active stream ended');
        this._reconnectOf = null;
        this._rejoinOf = null;
        this._climbBack = null;
        // The session is over — no successor will claim the inherited display
        // state, and a bridged soft keyboard must not outlive the stream.
        this._carryViewState = null;
        StreamView.releaseSoftKeyboard();
        // Guard: if popstate already handled cleanup, skip.
        // This prevents double-navigation when:
        //   a) User presses Back → popstate fires quit() + navigates
        //   b) streamView.quit() completes and calls onQuit
        // Without this guard, both popstate and onQuit would navigate.
        if (this._nav.overlay !== 'streaming') {
            this.streamView = null;
            iosAudioUnlock.release(); // real teardown — drop the iOS session hold
            return;
        }

        // Capture fallback state BEFORE nulling streamView
        const fallbackRequested = this.streamView && this.streamView._codecFallbackRequested;
        const fallbackTarget = this.streamView && this.streamView._codecFallback;
        // Whether the stream that asks for it was asked HDR: only then is HDR lost.
        const fallbackFromHdr = !!(this.streamView && this.streamView._hdrEnabled);
        const fallbackHost = this._lastStreamHost;
        const fallbackApp = this._lastStreamApp;

        this._nav.overlay = null;
        this.streamView = null;

        // ── Codec fallback chain ──────────────────────────────────────────
        // When the browser cannot decode the negotiated config, the stream quits
        // with _codecFallbackRequested=true and a _codecFallback {codec, hdr}
        // target. Chain: HEVC HDR → AV1 HDR → HEVC SDR → H.264 SDR. Re-launch
        // with the next step (loader stays up so Apps is never revealed).
        if (fallbackRequested && fallbackTarget && fallbackHost && fallbackApp) {
            this._fallbackAttemptCount++;
            // The chain has at most 3 hops; allow up to 4 attempts as a safety net.
            if (this._fallbackAttemptCount > 4) {
                console.error('[MW] Codec fallback chain exhausted, giving up');
                iosAudioUnlock.release(); // giving up — drop the iOS session hold
                this._hideRelaunchLoader();
                this.transition('host_list');
                if (history.state && history.state.view === this._GUARD_PREFIX + 'streaming') {
                    history.back();
                } else {
                    this._renderMainView();
                    history.replaceState({ view: 'hosts' }, '', '/');
                }
                Toast.error(t('launch.hevcH264Unsupported'));
                return;
            }

            // The same codec again, on keyframes (StreamView._checkSilentDecoder):
            // nothing the viewer asked for is lost, so nothing to tell them.
            const sameCodecAgain = fallbackTarget.reason === 'silent-decoder';
            console.warn(
                sameCodecAgain
                    ? `[MW] Relaunch on keyframes: the decoder went silent (attempt ${this._fallbackAttemptCount})`
                    : (fallbackTarget.reason === 'opaque-hdr-frames'
                          ? '[MW] Relaunch without the HDR readback (opaque frames)'
                          : '[MW] Codec fallback') +
                          ` → ${fallbackTarget.codec}` +
                          `${fallbackTarget.hdr ? ' HDR' : ' SDR'} (attempt ${this._fallbackAttemptCount})`,
            );

            // When the fallback drops HDR, persist the unchecked preference so the
            // Settings HDR checkbox reflects reality, and inform the user. Not
            // when the stream had no HDR to drop: an SDR HEVC falling back to
            // H.264 told a viewer who never asked for HDR that it was
            // unavailable (Firefox, 28/10/2026).
            if (fallbackTarget.hdr === false && fallbackFromHdr && !sameCodecAgain) {
                // Not for the native host, which never reads the checkbox: its
                // HDR comes back on the next launch if this screen can show it.
                if (fallbackHost && fallbackHost.backendType !== 'native')
                    this._persistHdrDisabled();
                Toast.warning(t('launch.hdrFallback', { to: fallbackTarget.codec.toUpperCase() }));
            }
            // The H.264 fallback silently drops 4:4:4 as well (launchApp), and
            // that loss had no voice at all: the overlay reads "H264" with no
            // mention of chroma, so a viewer who asked for 4:4:4 has no way to
            // learn they are watching 4:2:0. Say it exactly like HDR — whenever
            // the stream that failed asked for it, not only when the saved
            // preference still did (a launch can ask 4:4:4 the storage no
            // longer holds, and then the loss went unsaid again).
            if (fallbackTarget.codec === 'h264' && !sameCodecAgain) {
                const asked = (this._lastStreamingSettings || {}).chroma_444_enabled === true;
                if (this._persistChroma444Disabled() || asked) {
                    Toast.warning(t('launch.chroma444Fallback'));
                }
            }

            // Keep the full-screen loader up across teardown + relaunch so the
            // Apps view is never flashed between attempts.
            this._showRelaunchLoader();

            // Pop the streaming guard from history (without revealing Apps: the
            // loader covers it).
            if (history.state && history.state.view === this._GUARD_PREFIX + 'streaming') {
                history.back();
            }

            this.transition('host_list'); // Reset state for re-launch
            this.launchApp(fallbackHost, fallbackApp, fallbackTarget.codec, fallbackTarget.hdr);
            return;
        }

        // Reset fallback counter on successful non-fallback quit
        this._fallbackAttemptCount = 0;

        // Real streaming exit — release the iOS playback-session hold.
        iosAudioUnlock.release();

        this.transition('host_list');

        // Pop the streaming guard from history to reveal the hosts view below.
        if (history.state && history.state.view === this._GUARD_PREFIX + 'streaming') {
            // Guard still present — pop it via history.back(). This fires
            // popstate which navigates to the hosts view.
            history.back();
        } else {
            // Guard already consumed (e.g. user pressed Back before pressing
            // Stop). Render the hosts view directly.
            this._renderMainView();
            history.replaceState({ view: 'hosts' }, '', '/');
        }
    },

    /**
     * One owner stream is over: hand its length to util/supportNudge.js, which
     * counts it if it lasted. Guests quit through their own path and never get
     * here. Spends the start time, so a second call for the same stream is a
     * no-op.
     */
    _noteSupportSession() {
        const started = this._streamStartedAt;
        this._streamStartedAt = 0;
        if (started > 0) noteGoodSession((performance.now() - started) / 1000);
    },

    // =========================================================================
    // Cleanup helpers
    // =========================================================================

    _destroyMainViews() {
        if (this.hostListView) {
            this.hostListView.destroy();
            this.hostListView = null;
        }
        if (this.loginView) {
            this.loginView.destroy();
            this.loginView = null;
        }
    },

    // ── Legacy helpers kept for backward compat ──────────────────────────────

    transition(newState) {
        console.log(`[MW] State: ${this.state} -> ${newState}`);
        this.state = newState;
        // A link's loader goes when the stream is there, or the launch ended.
        if (newState === 'streaming' || newState === 'host_list') hideAppLinkLoader();
        // Fullscreen entered by the launch click: the stream takes it over
        // (and leaves it on Stop); a launch that ends anywhere else gives it
        // back, so a failed launch never strands the user in a fullscreen
        // host list.
        if (this._launchFullscreen && newState !== 'launching') {
            this._launchFullscreen = false;
            if (newState !== 'streaming' && document.fullscreenElement) {
                document.exitFullscreen().catch(() => {});
            }
        }
    },

    /**
     * Enter fullscreen from the launch click when Settings ask for it.
     * The Fullscreen API needs a user gesture, and the launch click is the
     * last one before the stream: by the time the stream is up, the browser
     * refuses (Chrome, Firefox and Safari keep a click "active" ~5 s). An
     * iPhone has no Fullscreen API for the page at all — StreamView fills
     * the page instead (_applyFullscreenOnStart).
     */
    _enterLaunchFullscreen() {
        this._launchFullscreen = false;
        let wanted = false;
        try {
            const stored = JSON.parse(localStorage.getItem('mw-streaming-settings') || '{}');
            wanted = stored.fullscreen_on_start === true;
        } catch (e) {
            /* unreadable settings: the default, off */
        }
        const root = document.documentElement;
        if (!wanted || document.fullscreenElement || typeof root.requestFullscreen !== 'function')
            return;
        this._launchFullscreen = true;
        // On a phone, fullscreen comes sideways and stays so (lockLandscape) —
        // asked now, while the launch click still counts as a gesture.
        root.requestFullscreen().then(lockLandscape, (err) => {
            this._launchFullscreen = false;
            console.warn('[MW] Fullscreen at launch refused:', err.message);
        });
    },
};

// Boot
document.addEventListener('DOMContentLoaded', async () => {
    // Load translations before the first render, then translate the static
    // markup (header buttons / footer) that exists in index.html.
    await i18nInit();
    applyDOM(document);
    // The community button lives outside every view — drawn once here, after
    // the catalogs are in so its label is not the English one for a French
    // reader, and left alone from then on. The stream hides it in CSS.
    DiscordLink.mount();
    // Arrows and pads get around the pages on a TV (nothing is attached
    // elsewhere). Before the app, so its listeners see the keys first.
    RemoteNav.init();
    // The Settings / Admin title follows the scroll (settings.css).
    ViewHeaderScroll.init();
    MoonlightApp.init();
});
