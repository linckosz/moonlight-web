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
 * MoonlightWeb — Streaming Settings view
 *
 * Streaming-related user preferences (video codec, resolution, bitrate, etc.).
 * Settings are stored in localStorage (per-browser) with default values
 * fetched from the server on first visit.
 *
 * Layout:
 *   - Video section: resolution, FPS, HDR, bitrate
 *   - Advanced section: video enhancement, codec, mute host, tearing,
 *     performance stats, gaming mode
 */
import { BackendClient } from '../api/BackendClient.js';
import { Toast } from './Toast.js';
import { t, getLanguage, setLanguage, AVAILABLE_LANGUAGES } from '../i18n/i18n.js';
import { escapeHtml } from '../util/escapeHtml.js';
import { titleVersionHtml } from './titleVersion.js';
import { shortcutsGridHtml, shortcutsTitle } from '../util/shortcutsHelp.js';
import { noticeDetailsHtml } from './PrivacyNotice.js';
import { BMC_FULL_LOGO } from './bmcLogo.js';
import {
    SUPPORT_URL,
    SUPPORT_BUTTON_AT,
    goodSessionCount,
    isSupportHidden,
    setSupportHidden,
} from '../util/supportNudge.js';
import {
    GamepadRemapDialog,
    connectedPads,
    resolvePad,
    sourceBadge,
} from './GamepadRemapDialog.js';
import { padKey, padName } from '../stream/gamepadMapping.js';
import { kindIconSvg } from './DeviceArt.js';
import {
    getMapping,
    listMappings,
    removeMapping,
    CHANGED_EVENT,
} from '../util/gamepadMappingsStore.js';
import {
    SUPPORTS_CANVAS_TEARING,
    IS_HANDHELD,
    IS_LOW_MEMORY,
    IS_MOBILE_OR_TABLET,
    IS_TOUCH_DEVICE,
    IS_TV,
    resolveTearing,
    touchEnabled,
    supportsDisplayHdr,
    hdrClientCapability,
    chroma444ClientCapability,
    supportsGamingMode,
} from '../util/BrowserDetect.js';
import { touchPadSettings } from '../stream/TouchPadState.js';
import { TOUCH_MODES, touchModeOf } from '../stream/TouchInput.js';
import { wheelSourceSupport } from '../stream/WheelSource.js';
import { TouchPadLayoutEditor } from './TouchPadLayoutEditor.js';
import { applyViewMode, mountViewModeSwitch, readViewMode, writeViewMode } from './viewMode.js';
import { showFeedbackDialog } from './FeedbackDialog.js';

/**
 * What Simple hides on this page: the rows most people never touch. Each
 * entry finds an element of the row, and climbs to the row itself.
 */
const SETTINGS_ADVANCED_ROWS = [
    { sel: '#settings-stream-bitrate', up: '.settings-field' },
    { sel: '#settings-video-enhancement', up: '.settings-field' },
    { sel: '#settings-video-codec', up: '.settings-field' },
    { sel: '#settings-quit-app-on-stop', up: '.settings-field' },
    { sel: '#settings-hide-fs-handle', up: '.settings-field' },
    { sel: '#settings-tearing', up: '.settings-field' },
    { sel: '#settings-chroma-444', up: '.settings-field' },
    { sel: '#settings-mouse-sensitivity', up: '.settings-field' },
    { sel: '#settings-invert-wheel', up: '.settings-field' },
    { sel: '#settings-sensitivity', up: '.settings-field' },
    { sel: '#settings-section-native-host' },
    { sel: '#settings-fullscreen-all-keys', up: '.settings-field' },
    { sel: '#settings-touch-pad-edit', up: '.settings-field' },
    { sel: '#settings-touch-pad-vibrate', up: '.settings-field' },
    { sel: '#settings-touch-pad-outside', up: '.settings-field' },
];
import * as RemoteNav from './RemoteNav.js';
import {
    HID_KINDS,
    deviceKey,
    hidHelpFor,
    linkModel,
    loadForwarded,
    saveForwarded,
} from '../hid/HidPassthrough.js';
import { isGameDevice } from '../hid/hidWire.js';
import { openHidHelp } from './HidHelpDialog.js';
import { confirmAction } from './ConfirmDialog.js';
import { hostUpdate, canSelfUpdate } from './HostUpdate.js';
import { Host } from '../models/Host.js';
import { aspectToNumber, computeAutoBitrate } from '../util/AutoBitrate.js';
import { autoFps, measuredFps } from '../util/RefreshRate.js';
import { ASPECT_VALUES, SCREEN_ASPECTS } from '../util/AspectRatio.js';
import {
    AUTO_MAX_HEIGHT,
    BALANCED_MIN_HEIGHT,
    CUSTOM_SIZE_MAX,
    CUSTOM_SIZE_MIN,
    FIXED_HEIGHTS,
    TV_AUTO_MAX_HEIGHT,
    autoBox,
    bitrateReference,
    clampCustomSize,
    devicePixelSize,
    fitPixelBudget,
    autoMaxHeightFor,
    isAutoMode,
    pictureLines,
    presetBox,
    presetFixedHeight,
    readResolutionChoice,
} from '../util/StreamResolution.js';
import {
    DEFAULT_PRESET,
    PRESETS,
    PRESET_CUSTOM,
    bitratePresetOf,
    choosePreset,
    currentPreset,
    customMemoryOf,
    isPreset,
    migratePreset,
    presetOf,
    toCustom,
} from '../util/StreamPreset.js';
import { previewCeiling } from '../util/AutoCeiling.js';
import {
    bitrateSliderMax,
    customSizeMax,
    hasStreamLimits,
    limitBitrateMbps,
    limitFps,
    rungAllowed,
    setStreamLimits,
    streamLimits,
} from '../util/StreamLimits.js';
import { tunnelHostId } from '../net/tunnelBridge.js';
import { endAppIcon, forgetCachedAppLink } from '../net/appIcon.js';
import { audioSourceOptions, normalizeAudioSource } from './audioSourceOptions.js';
import {
    CODEC_PYROWAVE,
    PYROWAVE_FALLBACK,
    anyHostCodesPyrowave,
    pyrowaveBlocker,
} from '../util/PyrowaveCodec.js';
import { CODEC_AUTO, codecAfterAutoMigration } from '../util/CodecAuto.js';
import { othersOffChecked, othersOffOffer } from '../util/OthersOff.js';
import {
    loadMicDevice,
    micRequested,
    micSupported,
    namedMicrophones,
    saveMicDevice,
} from '../audio/MicUplink.js';

import { openKeyMappingDialog } from './KeyMappingDialog.js';
import { CODEC_NAMES, serverVideoText } from './MultiSessionText.js';

const STORAGE_KEY = 'mw-streaming-settings';

/** The name of each preset, and Custom's, as the preset row shows them. */
const PRESET_LABEL_KEYS = {
    performance: 'settings.presetPerformance',
    balanced: 'settings.presetBalanced',
    quality: 'settings.presetQuality',
    [PRESET_CUSTOM]: 'settings.presetCustom',
};

// The microphone list's values, a device being its prefix and its id.
const MIC_OFF = 'off';
const MIC_SYSTEM = 'system';
const MIC_PICK = 'pick';
const MIC_DEVICE_PREFIX = 'device:';

/**
 * Touch input's choices (issue #70), named and explained. Whole keys, so the
 * i18n check sees each one.
 * @param {'trackpad' | 'screen' | 'native'} mode
 */
function touchModeLabel(mode) {
    if (mode === 'native') return t('settings.touchModeNative');
    if (mode === 'screen') return t('settings.touchModeScreen');
    return t('settings.touchModeTrackpad');
}

/** @param {'trackpad' | 'screen' | 'native'} mode */
function touchModeDesc(mode) {
    if (mode === 'native') return t('settings.touchModeNativeDesc');
    if (mode === 'screen') return t('settings.touchScreenDesc');
    return t('settings.touchModeTrackpadDesc');
}

/** Why PyroWave is greyed out, by pyrowaveBlocker()'s answer. */
const PYROWAVE_REASON_KEYS = {
    transport: 'settings.pyrowaveNoTransport',
    browser: 'settings.pyrowaveNoBrowser',
    hdr: 'settings.pyrowaveNoHdr',
    host: 'settings.pyrowaveNoHost',
};

/**
 * Enhancer choices, in menu order after 'auto': Canvas2D resampling, then each
 * upscaler on WebGL2 and on WebGPU. Listed here rather than imported so the
 * settings page does not pull the renderers in. `gpu` marks the ones that need
 * WebGPU (grayed out without).
 */
const ENHANCER_CHOICES = [
    // Two plain presenters, for A/B against the upscalers: the Canvas2D path
    // the SDR 'off' case uses, and the <video> sink (WebCodecs frames written
    // to a MediaStreamTrackGenerator) the HDR HEVC case uses.
    { value: 'canvas2d', key: 'settings.algoCanvas2d', gpu: false },
    { value: 'video', key: 'settings.algoVideo', gpu: false },
    { value: 'smooth2d', key: 'settings.algoPerfSmooth2d', gpu: false },
    { value: 'gl-sgsr', key: 'settings.algoPerfGl', gpu: false },
    { value: 'sgsr', key: 'settings.algoPerfGpu', gpu: true },
    { value: 'gl-nis', key: 'settings.algoBalGl', gpu: false },
    { value: 'nis', key: 'settings.algoBalGpu', gpu: true },
    { value: 'gl-fsr1', key: 'settings.algoQualGl', gpu: false },
    { value: 'fsr1', key: 'settings.algoQualGpu', gpu: true },
    // MoonlightWeb's own upscaler (docs/design/upscaler-mwsr.md): FSR1's
    // sharpness for less than SGSR1's cost, in both flavours; 'auto' takes it
    // since v0.4.1 (BrowserDetect.pickAutoEnhancer).
    { value: 'gl-mwsr', key: 'settings.algoMwsrGl', gpu: false },
    { value: 'mwsr', key: 'settings.algoMwsrGpu', gpu: true },
    // Its quality mode, the kernel then the sharpening pass, chosen by hand to
    // be tried where the device would pick performance (Bruno, MWDBGQ,
    // 22/11/2026); like the rest of this list, debug builds only.
    { value: 'gl-mwsr-q', key: 'settings.algoMwsrQGl', gpu: false },
    { value: 'mwsr-q', key: 'settings.algoMwsrQGpu', gpu: true },
    // Its versions 2 and 3, Bruno's of 25/10/2026 (upscaler-mwsr.md §14.7):
    // the same kernel after P8.0's deblocking, at a fixed strength or one set
    // per frame from the QP in its header. WebGPU only; like every entry here
    // they exist in debug builds only, and 'auto' never picks them.
    { value: 'mwsr-db', key: 'settings.algoMwsrDbGpu', gpu: true },
    { value: 'mwsr-dbq', key: 'settings.algoMwsrDbqGpu', gpu: true },
];

/**
 * A debug build, or debug mode (--debug, or Admin → Advanced), as the server's
 * streaming settings say: the one signal the page and a launch both read.
 */
export function isDebugBuild(data) {
    return !!data && (data.debug_build === true || data.debug_mode === true);
}

/**
 * The upscaler a launch asks for (Bruno, MWRELALGO, 22/11/2026). A choice of
 * the list above is a debug build's own: a release build launches 'auto'
 * whatever is saved, a choice a debug build left behind included, and a debug
 * build launches its choice when the list has it, 'auto' otherwise.
 */
export function launchEnhancerAlgo(saved, debugBuild) {
    if (debugBuild !== true) return 'auto';
    return ENHANCER_CHOICES.some((c) => c.value === saved) ? saved : 'auto';
}

export class SettingsView {
    constructor(container, onClose) {
        this.container = container;
        this.onClose = onClose || (() => {});
        // Feedback: what GET /api/feedback answered, or null for no section.
        this._feedback = null;

        this._videoCodec = CODEC_AUTO;
        this._gamingMode = true;
        this._showPerformanceStats = false;
        this._streamBitrateMbps = 20;
        this._streamHeight = 1080;
        this._streamAspect = 'auto';
        // 0 = Auto: this screen's own refresh rate, measured at launch.
        this._streamFps = 0;
        this._hdrEnabled = false;
        this._chroma444 = false;
        this._muteHostAudio = true;
        // Which sound the stream carries (audioSourceOptions.js): 'all' (default,
        // as an OS behaves), 'focused' (Automatic: the app in focus, a game) or
        // 'app:<exe>'. The host says whether it can (Windows 11 native host);
        // elsewhere the choice is not shown (the MoonlightWeb Host section).
        this._audioSource = 'all';
        this._audioSourceSupported = false;
        // The apps with sound on the host, to pick one from.
        this._audioApps = [];
        // The app whose sound a running stream carries, as the host reports it
        // (GET /api/audio/focused), shown in the option: "Automatic (app in
        // focus) — huntgame.exe". Empty when no stream reports one.
        this._audioFocusApp = '';
        this._audioFocusTimer = null;
        // Send this device's microphone to the host (off by default): opened
        // only once the host said it can take it (audio/MicUplink.js), and how
        // it sounds (MIC_QUALITY: voice cleanup, or none at a higher bitrate).
        this._micEnabled = false;
        this._micChosen = false;
        /** @type {{id: string, label: string}|null} null follows the system */
        this._micDevice = loadMicDevice();
        this._micQuality = 'voice';
        this._quitAppOnStop = false;
        // The host's other screens off while this browser streams its virtual
        // display: true/false once chosen here, null before (util/OthersOff.js).
        this._othersOff = null;
        // Enter fullscreen at launch (off by default): asked on the launch
        // click, the only moment a browser lets a page go fullscreen.
        this._fullscreenOnStart = false;
        this._hideFsHandle = false;
        this._touchSensitivity = 2.2;
        this._mouseSensitivity = 1;
        // Invert the notched wheel (off by default). Per device, where a page
        // can tell the wheel from a trackpad: see stream/WheelSource.js.
        this._invertWheel = false;
        // Keyboard: Cmd ↔ Ctrl between a Mac and a PC, and every key to the
        // host in fullscreen. Both off by default, per browser.
        this._cmdCtrlSwap = false;
        this._fullscreenAllKeys = false;
        // The host's server.json, not this browser's: "keyboard_mapping"
        // shows the experimental Keyboard Mapping button (util/KeyMapping.js).
        this._keyboardMapping = false;
        this._touchPad = touchPadSettings();
        // What a finger does on the host (Touch input, issue #70): the relative
        // trackpad model (the default), Touch Screen Mode's absolute mouse, or
        // native touch — the host's own touch screen, on a host that takes it.
        /** @type {'trackpad' | 'screen' | 'native'} */
        this._touchMode = 'trackpad';
        // Allow tearing (default ON = present on decode). Only meaningful on
        // Chromium desktop (desynchronized canvas); forced off elsewhere, where
        // the render loop keeps its VSync pacing.
        this._tearing = SUPPORTS_CANVAS_TEARING;
        // Worker decode mode: 'auto' (= off, default), 'on' (explicit opt-in) or 'off'.
        this._videoWorker = 'auto';
        this._mediaTrackOnlyH264 = false;
        // Video enhancement (upscale/sharpen): 'off'|'on' + algo selector, see
        // ENHANCER_CHOICES ('auto' picks by platform).
        this._videoEnhancement = 'off';
        this._videoEnhancementAlgo = 'auto';
        this._debugBuild = false;
        // How the streamed size is chosen: 'auto' (the host's size brought
        // down to this screen), 'device' (this screen), 'custom' (the pair
        // below) or 'fixed' (the rung in _streamHeight) — see
        // util/StreamResolution.js.
        this._streamResolution = 'auto';
        this._customWidth = 1920;
        this._customHeight = 1080;
        // The bitrate follows the estimate (resolution × HDR) until the
        // slider is moved off it; then it is the user's, and it stays.
        this._bitrateAuto = true;
        // The preset (util/StreamPreset.js): 'performance', 'balanced',
        // 'quality' or 'custom' — Custom as soon as one of the settings it
        // holds (resolution, frame rate, bitrate, Enhancer, codec) is changed.
        // Custom until the settings are read: the values above are nobody's.
        this._preset = PRESET_CUSTOM;
        // The preset Custom was left from, whose share of the Auto bitrate it
        // keeps (util/StreamPreset.js bitratePresetOf); '' for none.
        this._bitratePresetLeft = '';
        // Custom's values, remembered when a preset was chosen over them, for
        // Custom to bring back (util/StreamPreset.js customMemoryOf); null for
        // none.
        this._customMemory = null;
        // Which virtual controller the host presents: 'auto' follows the pad we
        // detect, 'x360'/'ds4' force one. Shown only in debug builds — in
        // production the right behaviour is to guess correctly, and a visible
        // switch turns a detection bug into a question asked of the user.
        this._gamepadProfile = 'auto';
        // Power Saving mode (mobile only): forces the lightest pipeline.
        // _powerSaveBackup holds the values present before enabling, so unchecking
        // can restore the ones the user didn't manually change in the meantime.
        this._powerSave = false;
        this._powerSaveBackup = null;

        // Per-codec browser support map: { h264:bool, hevc:bool, av1:bool } or null
        this._codecSupport = null;
        // Whether a host this page knows codes PyroWave (its card says so:
        // util/PyrowaveCodec.js); null until the host list answers.
        this._pyrowaveHost = null;
        /** The server's video while several devices share a stream, else null. */
        this._multiSessionVideo = null;
        // What the hosts offer for the other screens ({inherited}), or null:
        // the box shows only where an admin allows it.
        this._othersOffOffer = null;

        // True when this browser holds a session worth ending — see
        // _checkSession(). False for the host machine's own browser, whichever
        // address it reached us under.
        this._canLogout = false;

        // Debounce timer to avoid rapid repeated saves
        this._saveTimer = null;

        // Privacy section. Everyone signed in sees what this machine reports;
        // only the machine itself may change the answer, so the switch and the
        // disclosure are two separate things. All false until _loadStatsConsent
        // runs, so a backend that will not answer yields no section at all
        // rather than one claiming the wrong state.
        this._statsLoaded = false;
        this._statsAvailable = false;
        this._statsGranted = false;
        this._statsWritable = false;

        // Update section: the host's cached release check (null = no answer),
        // the hosts it is judged against (HostUpdate.canSelfUpdate), and what
        // a running update shows — the same run the Hosts banner follows.
        this._updateLoaded = false;
        this._updateInfo = null;
        this._updateHosts = [];
        this._updateRun = null;
        this._updateWarmupTries = 0;
        this._updateRetryTimer = null;
        this._unsubUpdate = null;
        this._destroyed = false;
    }

    async start() {
        // Asked beside the rest, never in its way.
        const feedback = this._loadFeedback();
        await this._loadState();
        this._codecSupport = await this._checkCodecSupport();
        await this._loadPyrowaveHost();
        this._webgpuUsable = await this._checkWebGpuSupport();
        // The static half of the HDR gate (WebGPU adapter, 10-bit decoder); the
        // display half is asked live at every render.
        this._hdrCapability = await hdrClientCapability();
        // Whether a 4:4:4 stream (HEVC RExt / H.264 High 4:4:4) decodes here.
        this._chroma444Capability = await chroma444ClientCapability();
        this._canLogout = await this._checkSession();
        await this._loadStatsConsent();
        await this._loadUpdateState();
        await feedback;
        this.render();
        this.bindEvents();
        this._startAudioFocusPoll();
        this._unsubUpdate = hostUpdate.subscribe((view) => {
            this._updateRun = view;
            this._paintUpdateSection();
        });
        this._refreshUpdateState();
    }

    /**
     * The page opened on the host's cached answer; now ask it to look at the
     * releases afresh — the Update section is what someone opening Settings may
     * have come to read — and repaint the section with what it finds. Behind the
     * render, so the page never waits on GitHub. The host bounds how often the
     * look really happens; any failure keeps what is shown.
     */
    async _refreshUpdateState() {
        const info = await BackendClient.checkForUpdate({ fresh: true });
        if (this._destroyed || !info) return;
        this._updateInfo = info;
        this._paintUpdateSection();
    }

    /**
     * Ask the host whether a newer MoonlightWeb exists. The same cached answer
     * the Hosts banner reads, so asking costs the host nothing. An empty
     * `checked_at` means its first look at the releases is still in flight:
     * asked again shortly, a few times, rather than reporting "up to date".
     */
    async _loadUpdateState() {
        try {
            this._updateInfo = await BackendClient.checkForUpdate();
        } catch {
            this._updateInfo = null; // said as "could not check"
        }
        this._updateLoaded = true;
        if (this._updateInfo && !this._updateInfo.checked_at && this._updateWarmupTries < 3) {
            this._updateWarmupTries++;
            this._updateRetryTimer = setTimeout(async () => {
                this._updateRetryTimer = null;
                if (this._destroyed) return;
                await this._loadUpdateState();
                if (!this._destroyed) this._paintUpdateSection();
            }, 10000);
        }
    }

    /**
     * Update: whether this machine runs the latest MoonlightWeb, and when it
     * does not, the same Update button, bar and messages as the Hosts banner —
     * which a dismissed banner no longer offers, and this section always does.
     * Absent in a booth, whose visitors can do nothing about an update.
     */
    _renderUpdateSection() {
        if (BackendClient.adminLocked) return '';
        return `
                <div class="settings-section settings-section-update" id="settings-section-update">
                    <h3 class="settings-section-title">${escapeHtml(t('update.sectionTitle'))}</h3>
                    <div class="settings-update-body">${this._updateBodyHtml()}</div>
                </div>`;
    }

    _updateBodyHtml() {
        const run = this._updateRun;
        const info = this._updateInfo;
        const canUpdate = canSelfUpdate(info, this._updateHosts);
        const installed =
            info && info.current
                ? `<p class="setting-desc">${escapeHtml(t('update.installed', { version: info.current }))}</p>`
                : '';
        const button = canUpdate
            ? `<button class="btn btn-secondary settings-update-apply">${escapeHtml(t('update.updateNow'))}</button>`
            : '';

        if (run && run.state === 'progress') {
            return `
                <div class="update-banner">
                    <span class="update-banner-text">${escapeHtml(run.label)}</span>
                    <span class="update-banner-progress" role="progressbar"
                          aria-valuenow="0" aria-valuemin="0" aria-valuemax="100">
                        <span class="update-banner-progress-fill" style="width:0%"></span>
                    </span>
                </div>`;
        }
        if (run && run.state === 'failed') {
            const reason = run.message ? ` — ${escapeHtml(run.message)}` : '';
            return `
                <div class="update-banner">
                    <span class="update-banner-text">${escapeHtml(t('update.failed'))}${reason}</span>
                    <span class="update-banner-actions">${button}</span>
                </div>${installed}`;
        }
        if (!this._updateLoaded || (info && !info.checked_at)) {
            return `<p class="setting-desc">${escapeHtml(t('update.checking'))}</p>`;
        }
        if (!info) {
            return `<p class="setting-desc">${escapeHtml(t('update.checkFailed'))}</p>`;
        }
        if (!info.update_available) {
            const upToDate = t('update.upToDate', { version: info.current || '' });
            return `<p class="setting-desc">${escapeHtml(upToDate)}</p>`;
        }
        const notes = info.release_url
            ? `<a class="update-banner-notes" href="${escapeHtml(info.release_url)}"
                  target="_blank" rel="noopener noreferrer">${escapeHtml(t('update.releaseNotes'))}</a>`
            : '';
        const text = canUpdate
            ? t('update.available', { version: info.latest })
            : t('update.availableManual', { version: info.latest });
        return `
                <div class="update-banner">
                    <span class="update-banner-text">${escapeHtml(text)}</span>
                    <span class="update-banner-actions">${button}${notes}</span>
                </div>${installed}`;
    }

    /**
     * Repaint the section's body. While an update runs this is called on every
     * animation frame: the row is built once, and after that only the bar and
     * the words change.
     */
    _paintUpdateSection() {
        const body = this.container.querySelector('.settings-update-body');
        if (!body) return;
        const run = this._updateRun;
        if (!run || run.state !== 'progress') {
            body.innerHTML = this._updateBodyHtml();
            return;
        }
        let fill = /** @type {HTMLElement|null} */ (
            body.querySelector('.update-banner-progress-fill')
        );
        if (!fill) {
            body.innerHTML = this._updateBodyHtml();
            fill = /** @type {HTMLElement} */ (body.querySelector('.update-banner-progress-fill'));
        }
        const label = body.querySelector('.update-banner-text');
        if (label && label.textContent !== run.label) label.textContent = run.label;
        const pct = Math.max(0, Math.min(100, run.percent));
        fill.style.width = `${pct.toFixed(1)}%`;
        const track = body.querySelector('.update-banner-progress');
        if (track) track.setAttribute('aria-valuenow', String(Math.round(pct)));
    }

    /**
     * What this machine reports, and whether this browser may change it.
     *
     * Readable by any signed-in user — it is their streams being counted too,
     * and a disclosure only the owner can find is not a disclosure. Writable
     * only from the machine itself: the answer speaks for the machine, and a
     * guest on the LAN does not get to answer for its owner.
     *
     * Best-effort: no answer means no section. Better to say nothing than to
     * claim a state the backend has not confirmed.
     */
    async _loadStatsConsent() {
        try {
            const state = await BackendClient.getMetricsReporting();
            this._statsLoaded = !!state;
            this._statsAvailable = !!(state && state.available);
            this._statsGranted = !!(state && state.enabled);
            this._statsWritable = !!(state && state.writable);
        } catch (err) {
            console.warn('[Settings] statistics state unavailable:', err);
            this._statsLoaded = false;
        }
    }

    /**
     * Turn the census off, or back on. This is the means of refusal the
     * disclosure beside it promises, so the one thing it must never do is end
     * up showing a state the backend does not hold: on failure the box goes
     * back where it was rather than claiming a refusal that was not recorded.
     */
    async _setStatsConsent(checkbox) {
        const enabled = checkbox.checked;
        checkbox.disabled = true;
        try {
            await BackendClient.setMetricsReporting(enabled);
            this._statsGranted = enabled;
            Toast.success(enabled ? t('stats.turnedOn') : t('stats.turnedOff'));
        } catch (err) {
            console.warn('[Settings] could not save the statistics choice:', err);
            checkbox.checked = !enabled;
            Toast.error(t('stats.choiceSaveFailed'));
        } finally {
            checkbox.disabled = false;
        }
    }

    /**
     * "Buy me a coffee": what a coffee pays for, the link, and the one switch
     * that hides the button everywhere — the header's and the stream bar's
     * (util/supportNudge.js). The switch is unticked by default and lives in
     * this browser only, like the count behind the button. It shows from the
     * session the button is earned on, ticked or not: before that there is
     * nothing to hide. "Reset to defaults" leaves it alone: it is not a
     * streaming setting.
     */
    _renderSupportSection() {
        const hideToggle =
            goodSessionCount() >= SUPPORT_BUTTON_AT
                ? `
                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-support-hidden"
                                   ${isSupportHidden() ? 'checked' : ''} />
                            <span class="settings-checkbox-text">${escapeHtml(t('support.hideToggle'))}</span>
                        </label>
                    </div>`
                : '';
        return `
                <div class="settings-section" id="settings-section-support">
                    <h3 class="settings-section-title">${escapeHtml(t('support.title'))}</h3>
                    <p class="setting-desc">${escapeHtml(t('support.desc'))}</p>
                    <div class="settings-field">
                        <a class="btn btn-neutral settings-support-link" href="${SUPPORT_URL}"
                           target="_blank" rel="noopener noreferrer"
                           aria-label="${escapeHtml(t('support.action'))}">${BMC_FULL_LOGO}</a>
                    </div>${hideToggle}
                </div>`;
    }

    /**
     * The privacy block: what leaves this machine, and the switch that stops
     * it. Absent only when the backend would not say — claiming "nothing is
     * sent" without having asked would be the one unacceptable answer.
     *
     * Three shapes, and the middle one is the one that is easy to get wrong:
     *
     *   - no reporting credentials (anything self-compiled): a statement, since
     *     a switch that changes nothing would be a lie;
     *   - somebody else's browser: a statement too. A ticked box nobody can
     *     untick reads as a setting imposed on the reader, when it is in fact a
     *     fact about a machine that is not theirs. So they are told what that
     *     machine does, in a sentence, and why the answer is not theirs;
     *   - the machine itself: the switch.
     *
     * Nothing here is a consent gate for the reader. The census carries no
     * field that identifies anyone, it is emitted by the host and never by this
     * page, and this browser stores nothing for it — so a per-browser answer
     * would have to invent an identifier for a visitor in order to remember it,
     * which is the opposite of the point. See PrivacyNotice.js for the text.
     */
    _renderPrivacySection() {
        if (!this._statsLoaded) return '';

        let control;
        if (!this._statsAvailable) {
            control = `<p class="setting-desc">${t('stats.unavailable')}</p>`;
        } else if (!this._statsWritable) {
            control = `
                    <div class="settings-field">
                        <p class="setting-desc">${this._statsGranted ? t('stats.remoteOn') : t('stats.remoteOff')}</p>
                        <p class="setting-desc">${t('stats.ownerOnly')}</p>
                    </div>`;
        } else {
            control = `
                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-stats-consent"
                                   ${this._statsGranted ? 'checked' : ''} />
                            <span class="settings-checkbox-text">${t('stats.toggle')}</span>
                        </label>
                        <p class="setting-desc">${t('stats.toggleDesc')}</p>
                    </div>`;
        }

        return `
                <div class="settings-section" id="settings-section-privacy">
                    <h3 class="settings-section-title">${t('stats.settingsTitle')}</h3>
                    ${control}
                    ${noticeDetailsHtml()}
                </div>`;
    }

    /**
     * Does this browser hold a session it has any reason to end?
     *
     * Two conditions, and the second is the one that is easy to get wrong. The
     * browser must hold a session cookie at all (`has_session` — the host's own
     * loopback page is authenticated by its address and has nothing to end), and
     * it must not be the host machine's own browser (`is_host_machine`, true for
     * the loopback origin *and* for a host-key session reached through the public
     * domain). Signing the host out protects nothing — the credential is the
     * machine itself — and costs the admin access being used to click, dropping
     * it onto a PIN prompt on the very machine that owns the server. A LAN device
     * that unlocked admin with the password is not the host and keeps the button:
     * it is somebody else's computer, which is the whole point.
     *
     * Best-effort: on any failure the Log out section is simply not offered.
     */
    async _checkSession() {
        try {
            const status = await BackendClient.getAuthStatus();
            return status.has_session === true && status.is_host_machine !== true;
        } catch (err) {
            console.warn('[Settings] Could not read the auth status:', err);
            return false;
        }
    }

    /**
     * Does the host give this browser admin access? Its own answer
     * (/api/auth/status), asked once per visit to this page; no answer is a no.
     */
    async _adminAccessSaid() {
        this._authStatusAsked ??= Promise.resolve()
            .then(() => BackendClient.getAuthStatus())
            .catch(() => null);
        const status = await this._authStatusAsked;
        return status?.is_localhost === true;
    }

    async _loadState() {
        // 1. Try localStorage first (per-browser preferences)
        const stored = localStorage.getItem(STORAGE_KEY);
        if (stored) {
            try {
                const data = JSON.parse(stored);
                this._applySettings(data);
            } catch (err) {
                console.warn('[Settings] Failed to parse localStorage, falling back to server');
            }
        }

        // 2. Fetch server settings.
        //    media_track_only_h264 is a server-enforced constraint, not a user preference.
        //    Always use the server's value, overriding localStorage.
        //    On first visit (no localStorage), also load all defaults from the server.
        try {
            const data = await BackendClient.getStreamingSettings();
            this._mediaTrackOnlyH264 = data.media_track_only_h264 === true;
            // A debug build, or debug mode (--debug, or Admin → Advanced).
            this._debugBuild = isDebugBuild(data);
            // What the host can do, not a preference: always the server's.
            this._audioSourceSupported = data.audio_source_focused_supported === true;
            // Keyboard mapping, experimental: the host's file alone turns it on.
            this._keyboardMapping = data.keyboard_mapping === true;
            // The administrator's ceilings: what the controls below may offer.
            setStreamLimits(data);
            // Several devices on one stream (multi_session_enabled, issue #68):
            // the server's video for all of them, while the key is on.
            this._multiSessionVideo =
                data.multi_session_video && typeof data.multi_session_video === 'object'
                    ? data.multi_session_video
                    : null;
            // Where the host sees this browser, as a launch reads it: the
            // automatic bitrate takes the LAN rule there (util/AutoBitrate.js),
            // and the bitrate's line says which. A server that does not say:
            // neither, the Internet rule.
            this._viewerPath =
                data.viewer_lan === true ? 'lan' : data.viewer_lan === false ? 'internet' : null;

            if (!stored) {
                this._applySettings(data);
                await this._saveToStorage();
            }
        } catch (err) {
            if (!stored) {
                console.warn('[Settings] Failed to load streaming settings:', err);
            } else {
                console.warn('[Settings] Failed to fetch media_track_only_h264 from server:', err);
            }
        }
    }

    /** Apply a settings object to internal state (normalises field names). */
    _applySettings(raw) {
        // The server's default is HEVC on a first visit: it moves to Auto like
        // a stored one (util/CodecAuto.js), before the preset reads it.
        const given = { ...(raw || {}) };
        const codec = codecAfterAutoMigration(given.video_codec);
        if (codec !== undefined) given.video_codec = codec;
        // The preset first: a stored one puts its values over the settings it
        // holds, settings from before presets get theirs (util/StreamPreset.js)
        // — a first visit too, from the server's.
        const data = migratePreset(given);
        this._preset = currentPreset(data);
        this._bitratePresetLeft = isPreset(data.stream_bitrate_preset)
            ? data.stream_bitrate_preset
            : '';
        this._customMemory = customMemoryOf(data);
        this._videoCodec = data.video_codec || CODEC_AUTO;
        this._mediaTrackOnlyH264 = data.media_track_only_h264 === true;
        this._gamingMode = data.gaming_mode !== false;
        this._showPerformanceStats = data.show_performance_stats === true;
        const kbps = data.stream_bitrate || 20000;
        this._streamBitrateMbps = Math.round(kbps / 1000);
        // Auto unless the slider was moved off the estimate (see bindEvents):
        // a value stored without the flag is one from before it existed, and
        // was the estimate of its day.
        this._bitrateAuto = data.stream_bitrate_auto !== false;
        this._streamHeight = data.stream_height || 1080;
        const choice = readResolutionChoice(data);
        this._streamResolution = choice.mode;
        this._customWidth = choice.customWidth;
        this._customHeight = choice.customHeight;
        // The ratio is Auto for everyone since 0.3.1: a forced ratio was
        // harder to understand than the resolution choices above, which fix
        // the shape themselves. The mechanism stays for tests — the dropdown
        // exists in debug builds only, and only there is the stored choice
        // kept (render() and _saveToStorage() reset it everywhere else, and
        // app.js ignores a stored ratio that no debug build vouched for).
        this._streamAspect = ASPECT_VALUES.includes(data.stream_aspect)
            ? data.stream_aspect
            : 'auto';
        // A stored 0 is Auto and must survive the read; a settings object
        // from before Auto existed carries a rate of its own.
        this._streamFps = Number.isFinite(data.stream_fps) ? Math.max(0, data.stream_fps) : 0;
        this._hdrEnabled = data.hdr_enabled === true;
        this._chroma444 = data.chroma_444_enabled === true;
        this._muteHostAudio = data.mute_host_audio !== false;
        this._audioSource = normalizeAudioSource(data.audio_source);
        this._micEnabled = micRequested(data);
        this._micChosen = data.mic_chosen === true;
        this._micQuality = data.mic_quality === 'clean' ? 'clean' : 'voice';
        this._quitAppOnStop = data.quit_app_on_stop === true;
        this._othersOff = typeof data.others_off === 'boolean' ? data.others_off : null;
        this._fullscreenOnStart = data.fullscreen_on_start === true;
        this._hideFsHandle = data.hide_fs_handle === true;
        this._touchSensitivity =
            typeof data.touch_sensitivity === 'number' && data.touch_sensitivity > 0
                ? data.touch_sensitivity
                : 2.2;
        this._mouseSensitivity =
            typeof data.mouse_sensitivity === 'number' && data.mouse_sensitivity > 0
                ? data.mouse_sensitivity
                : 1;
        this._invertWheel = data.invert_wheel === true;
        this._cmdCtrlSwap = data.cmd_ctrl_swap === true;
        this._fullscreenAllKeys = data.fullscreen_all_keys === true;
        // A save from before the list holds only the old box, touch_screen.
        this._touchMode = touchModeOf(data);
        this._touchPad = touchPadSettings(data);
        // Allow tearing (default on): resolveTearing() owns the default, the
        // legacy keys and the "cannot tear anyway" gate — see BrowserDetect.
        this._tearing = resolveTearing(data);
        // Back-compat: older saves stored a boolean; map it onto the tri-state.
        const vw = data.video_worker;
        this._videoWorker =
            vw === true || vw === 'on' ? 'on' : vw === false || vw === 'off' ? 'off' : 'auto';
        this._videoEnhancement = data.video_enhancement === 'on' ? 'on' : 'off';
        const profile = data.gamepad_profile;
        this._gamepadProfile = profile === 'x360' || profile === 'ds4' ? profile : 'auto';
        const algo = data.video_enhancement_algo;
        this._videoEnhancementAlgo = ENHANCER_CHOICES.some((c) => c.value === algo) ? algo : 'auto';
        this._powerSave = data.power_save === true;
        this._powerSaveBackup =
            data.power_save_backup && typeof data.power_save_backup === 'object'
                ? data.power_save_backup
                : null;
    }

    /** See util/AutoBitrate.js (shared with the congestion-degradation ladder). */
    _aspectToNumber(aspect) {
        return aspectToNumber(aspect);
    }

    _computeAutoBitrate(height, aspect, chroma444, hdr, lan = false, preset = '') {
        return limitBitrateMbps(computeAutoBitrate(height, aspect, chroma444, hdr, lan, preset));
    }

    /**
     * Bring the choices in step with the administrator's ceilings
     * (util/StreamLimits.js), before the controls are drawn: a rung above
     * them becomes the largest one under them, a custom pair and a frame
     * rate come down to them, a bitrate too. Stored as such at the next save;
     * a launch holds to them either way.
     */
    _fitToStreamLimits() {
        if (!hasStreamLimits()) return;
        if (this._streamResolution === 'fixed' && !rungAllowed(this._streamHeight)) {
            const under = FIXED_HEIGHTS.filter((h) => rungAllowed(h));
            if (under.length) this._streamHeight = under[under.length - 1];
            else this._streamResolution = 'auto';
        }
        const most = customSizeMax(CUSTOM_SIZE_MAX);
        this._customWidth = Math.max(CUSTOM_SIZE_MIN, Math.min(this._customWidth, most.width));
        this._customHeight = Math.max(CUSTOM_SIZE_MIN, Math.min(this._customHeight, most.height));
        this._streamFps = limitFps(this._streamFps);
        this._streamBitrateMbps = limitBitrateMbps(this._streamBitrateMbps);
    }

    /**
     * Several devices on one stream (multi_session_enabled, issue #68): the
     * server sets the video for all of them (multi_session_video). This
     * device's own choices stay on screen, greyed, and count again once the
     * key is off; one line says what the server streams. What a device may
     * still lower stays live: a simpler codec, and HDR or 4:4:4 turned off
     * for itself, when the server streams them.
     */
    _lockToServerVideo() {
        const ms = this._multiSessionVideo;
        if (!ms) return;
        const root = this.container;
        const lock = (el) => {
            if (!el) return;
            el.disabled = true;
            el.closest('.settings-field')?.classList.add('settings-field-locked');
        };
        const say = (field, key, params) => {
            if (!field || field.querySelector('.settings-note-ms')) return;
            const note = document.createElement('div');
            note.className = 'settings-note settings-note-ms';
            note.textContent = t(key, params);
            field.append(note);
        };
        for (const sel of [
            '#settings-stream-height',
            '#settings-custom-width',
            '#settings-custom-height',
            '#settings-stream-aspect',
            '#settings-stream-fps',
            '#settings-stream-bitrate',
            '#settings-bitrate-back-to-auto',
            '#settings-mute-host',
            '#settings-audio-source',
        ])
            lock(root.querySelector(sel));
        for (const btn of root.querySelectorAll('.settings-preset-btn')) lock(btn);

        // HDR and 4:4:4: off for every device when the server streams neither;
        // otherwise a device may turn them off for itself.
        for (const [sel, on] of [
            ['#settings-hdr', ms.hdr_enabled === true],
            ['#settings-chroma-444', ms.chroma_444_enabled === true],
        ]) {
            const box = root.querySelector(sel);
            if (!box) continue;
            if (on) say(box.closest('.settings-field'), 'multiSession.onlyOff');
            else lock(box);
        }

        // The codec: the server's, or one simpler to decode; never the
        // browser's own (PyroWave), which the server does not take here.
        const rank = { h264: 0, hevc: 1, av1: 2 };
        const server = rank[ms.video_codec] !== undefined ? ms.video_codec : 'h264';
        const codec = root.querySelector('#settings-video-codec');
        if (codec) {
            for (const option of codec.querySelectorAll('option')) {
                const r = rank[option.value];
                if (option.value === CODEC_PYROWAVE || (r !== undefined && r > rank[server]))
                    option.disabled = true;
            }
            say(codec.closest('.settings-field'), 'multiSession.codecDown', {
                codec: CODEC_NAMES[server],
            });
        }
        say(
            root.querySelector('#settings-mute-host')?.closest('.settings-field'),
            'multiSession.setByServer',
        );
        say(
            root.querySelector('#settings-audio-source')?.closest('.settings-field'),
            'multiSession.setByServer',
        );

        // What the server streams, under the Video section.
        const section = root.querySelector('#settings-stream-height')?.closest('.settings-section');
        if (section && !section.querySelector('.settings-note-ms-video')) {
            const note = document.createElement('div');
            note.className = 'settings-note settings-note-ms-video';
            note.textContent = t('multiSession.videoNote', { video: serverVideoText(ms) });
            section.append(note);
        }
    }

    /** The line that says what the administrator holds streams to, or ''. */
    _streamLimitsNote() {
        if (!hasStreamLimits()) return '';
        const { fps, bitrateMbps, width, height } = streamLimits();
        const parts = [];
        if (width > 0 && height > 0) parts.push(width + '×' + height);
        else if (width > 0) parts.push(t('settings.adminLimitWidth', { width }));
        else if (height > 0) parts.push(t('settings.adminLimitHeight', { height }));
        if (fps > 0) parts.push(t('settings.fpsSuffix', { fps }));
        if (bitrateMbps > 0) parts.push(bitrateMbps + ' ' + t('settings.bitrateUnit'));
        return `<div class="settings-note">${this.esc(
            t('settings.adminLimits', { limits: parts.join(' · ') }),
        )}</div>`;
    }

    /**
     * The resolution choice as the controls show it: the one <select> carries
     * the fixed rungs (numeric values) and the three modes, the custom pair
     * has its own inputs. Falls back to the stored state without controls.
     */
    _readResolutionChoice() {
        const raw = this.container.querySelector('#settings-stream-height')?.value;
        let mode = this._streamResolution;
        let height = this._streamHeight;
        if (raw !== undefined) {
            const n = parseInt(raw, 10);
            if (!isNaN(n)) {
                mode = 'fixed';
                height = n;
            } else {
                mode = raw;
            }
        }
        const wRaw = this.container.querySelector('#settings-custom-width')?.value;
        const hRaw = this.container.querySelector('#settings-custom-height')?.value;
        const most = customSizeMax(CUSTOM_SIZE_MAX);
        return {
            mode,
            height,
            customWidth: Math.min(
                most.width,
                clampCustomSize(wRaw ?? this._customWidth, this._customWidth),
            ),
            customHeight: Math.min(
                most.height,
                clampCustomSize(hRaw ?? this._customHeight, this._customHeight),
            ),
        };
    }

    /**
     * The size and rate the stream will carry for this resolution choice at
     * this rate: what the pixel budget leaves of them, the half the viewer
     * named kept as named (util/StreamResolution.js). The size is the one the
     * choice stands for — this screen's, the custom pair, or the rung at the
     * ratio below. "auto" resolves to the host's own format at launch, which
     * is unknown here — aspectToNumber() reads it as the 16:9 baseline, which
     * is what the estimate wants.
     */
    _budgetedStream(choice, rate, rateNamed) {
        // No host here: what was learned from the one launched last.
        const budget = previewCeiling(
            {
                tv: IS_TV,
                handheld: IS_HANDHELD,
                lowMemory: IS_LOW_MEMORY,
                powerSave: this._powerSave,
            },
            undefined,
            tunnelHostId(),
        );
        // The presets' rules read the network as a launch from here would.
        const ref = bitrateReference(
            choice,
            undefined,
            IS_HANDHELD,
            IS_TV,
            autoMaxHeightFor(budget),
            { lan: this._viewerPath === 'lan' },
        );
        const aspect =
            choice.mode === 'fixed'
                ? this.container.querySelector('#settings-stream-aspect')?.value ||
                  this._streamAspect
                : ref.aspect;
        const size = { height: ref.height, aspect };
        if (!isAutoMode(choice.mode) && rateNamed) return { size, fps: rate };
        const bounded = fitPixelBudget(size, rate, {
            clientFps: measuredFps(),
            resolutionNamed: !isAutoMode(choice.mode),
            rateNamed,
            budget,
        });
        return {
            size: { ...bounded.size, aspect: bounded.size.aspect || aspect },
            fps: bounded.fps,
        };
    }

    /** The recommended bitrate, in Mbps, for what the controls show now. */
    _estimateBitrate() {
        const fps = parseInt(this.container.querySelector('#settings-stream-fps')?.value, 10);
        const chroma444 = this.container.querySelector('#settings-chroma-444')?.checked === true;
        const hdr = this.container.querySelector('#settings-hdr')?.checked ?? this._hdrEnabled;
        // The rate counts for the pixel budget only (the estimate has no
        // frame-rate term): Auto (0) is the rate this screen runs at — what
        // the stream will actually ask for — and 60 when none was measured.
        const chosen = isNaN(fps) ? this._streamFps : fps;
        const rate = chosen > 0 ? chosen : autoFps() || 60;
        // The estimate is for the size the pixel budget leaves at that rate,
        // since that is what the stream will carry — an estimate for a
        // 1440p120 the launch turns into 1080p120 recommends a bitrate for
        // pixels nobody ever sends.
        const bounded = this._budgetedStream(this._readResolutionChoice(), rate, chosen > 0);
        // The LAN rule where the host sees this browser on its own network,
        // and the preset's share, none under Power Saving: what a launch from
        // here will ask for (app.js _autoBitrateFor).
        return this._computeAutoBitrate(
            bounded.size.height,
            bounded.size.aspect,
            chroma444,
            hdr,
            this._viewerPath === 'lan',
            bitratePresetOf({ ...this._heldSettings(), power_save: this._powerSave }),
        );
    }

    /**
     * The line of the Auto frame rate: the rate the stream will really be
     * sent at for the resolution the controls show. That is this screen's,
     * under Auto's ceiling — said plainly when the panel runs faster: a
     * 165 Hz screen reading "Auto (165 FPS)" and then streaming 120 would be
     * a label that lies, and the 165 rung right below it is there for whoever
     * wants it — and less again where the pixel budget takes it down, a 4K
     * rung on a 120 Hz screen streaming at 60.
     */
    _autoFpsLabel() {
        const measured = autoFps();
        if (!measured) return t('settings.fpsAuto');
        const streamed = this._budgetedStream(this._readResolutionChoice(), measured, false).fps;
        if (streamed < measured) return t('settings.fpsAutoBudget', { fps: streamed });
        const panel = measuredFps();
        return panel > measured
            ? t('settings.fpsAutoCapped', { fps: measured, screen: panel })
            : t('settings.fpsAutoMeasured', { fps: measured });
    }

    /** Put the Auto frame rate's line in step with the resolution shown. */
    _syncAutoFpsLabel() {
        const option = this.container.querySelector('#settings-stream-fps option[value="0"]');
        if (option) option.textContent = this._autoFpsLabel();
        this._syncPresetNotes();
    }

    /** "· auto", and where the host sees this browser when the server said. */
    _bitrateAutoMark() {
        if (!this._bitrateAuto) return '';
        if (this._viewerPath === 'lan') return t('settings.bitrateAutoLan');
        if (this._viewerPath === 'internet') return t('settings.bitrateAutoInternet');
        return t('settings.bitrateAuto');
    }

    /**
     * The house (the host's own network) or the globe (the Internet) before
     * the bitrate, whether it is the estimate's or the user's: where this
     * browser stands decides what Auto gives. Nothing when the server did
     * not say.
     */
    _bitrateNetIcon() {
        if (this._viewerPath !== 'lan' && this._viewerPath !== 'internet') return '';
        const lan = this._viewerPath === 'lan';
        const label = this.esc(t(lan ? 'settings.bitrateNetLan' : 'settings.bitrateNetInternet'));
        const shape = lan
            ? '<path d="M3 11l9-7 9 7"/><path d="M5 10v10h14V10"/><path d="M10 20v-6h4v6"/>'
            : '<circle cx="12" cy="12" r="9"/><path d="M3 12h18"/>' +
              '<path d="M12 3c2.5 2.6 3.8 5.6 3.8 9s-1.3 6.4-3.8 9c-2.5-2.6-3.8-5.6-3.8-9s1.3-6.4 3.8-9z"/>';
        return (
            `<svg class="settings-bitrate-net" id="settings-bitrate-net" role="img" aria-label="${label}" ` +
            'viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" ' +
            `stroke-linecap="round" stroke-linejoin="round"><title>${label}</title>${shape}</svg>`
        );
    }

    /** Show whether the bitrate is the estimate's or the user's own. */
    _syncBitrateMark() {
        const mark = this.container.querySelector('#settings-bitrate-auto');
        if (mark) mark.textContent = this._bitrateAutoMark();
        // The way back to the estimate, offered only once it has been left:
        // a stray click on the track (a TV's cursor) was otherwise kept for
        // good, with nothing to undo it but a reset of every setting.
        const back = this.container.querySelector('#settings-bitrate-back-to-auto');
        if (back) back.hidden = this._bitrateAuto;
    }

    /**
     * Recompute the bitrate from current selects and sync the slider UI —
     * only while the bitrate is the estimate's: a value the user set stays
     * theirs whatever the resolution, frame rate or HDR become.
     */
    _applyAutoBitrate() {
        if (!this._bitrateAuto) return;
        const mbps = this._estimateBitrate();
        const slider = this.container.querySelector('#settings-stream-bitrate');
        const label = this.container.querySelector('#settings-bitrate-value');
        if (slider) slider.value = mbps;
        if (label) label.textContent = mbps;
        this._streamBitrateMbps = mbps;
    }

    /** The list's value for what is chosen. */
    _micValue() {
        if (!this._micEnabled) return MIC_OFF;
        return this._micDevice ? MIC_DEVICE_PREFIX + this._micDevice.id : MIC_SYSTEM;
    }

    /**
     * The list's options: off, the system's, then the named microphones. The one
     * picked earlier stays there when it is not listed (not plugged in, or no
     * name to compare with yet). Nothing named yet: the entry that asks for names.
     *
     * @param {{id: string, label: string}[]} named
     */
    _micListHtml(named) {
        const value = this._micValue();
        const option = (v, text) =>
            '<option value="' +
            escapeHtml(v) +
            '"' +
            (v === value ? ' selected' : '') +
            '>' +
            escapeHtml(text) +
            '</option>';
        const devices = [...named];
        const saved = this._micDevice;
        if (saved && !devices.some((d) => d.id === saved.id)) devices.push(saved);
        return [
            option(MIC_OFF, t('settings.micOff')),
            option(MIC_SYSTEM, t('settings.micSystem')),
            ...devices.map((d) => option(MIC_DEVICE_PREFIX + d.id, d.label || d.id)),
            ...(named.length === 0 ? [option(MIC_PICK, t('settings.micPick'))] : []),
        ].join('');
    }

    /** The named microphones into the list, as far as this site may see them. */
    async _fillMicList(list) {
        let named = [];
        try {
            named = namedMicrophones(await navigator.mediaDevices.enumerateDevices());
        } catch (e) {
            console.info('[Mic] could not list the microphones:', e && e.message);
        }
        list.innerHTML = this._micListHtml(named);
        return named;
    }

    /**
     * "Choose a microphone…": a browser names its microphones only once one has
     * been allowed, so one is opened for the time of the question. The viewer's
     * choice stands until they pick in the list that comes back.
     */
    async _askMicNames(list) {
        list.value = this._micValue();
        try {
            const stream = await navigator.mediaDevices.getUserMedia({ audio: true });
            stream.getTracks().forEach((track) => track.stop());
        } catch (e) {
            const denied = e && (e.name === 'NotAllowedError' || e.name === 'SecurityError');
            Toast.warning(t(denied ? 'stream.micDenied' : 'stream.micError'));
            return;
        }
        await this._fillMicList(list);
        try {
            list.showPicker();
        } catch (_e) {
            /* no picker, or the gesture is spent: the list is there to open */
        }
    }

    /** What the viewer just selected, kept. */
    _takeMicChoice(list) {
        const value = list.value;
        this._micChosen = true;
        this._micEnabled = value !== MIC_OFF;
        if (value === MIC_OFF) return;
        this._micDevice = value.startsWith(MIC_DEVICE_PREFIX)
            ? {
                  id: value.slice(MIC_DEVICE_PREFIX.length),
                  label: list.selectedOptions[0]?.textContent || '',
              }
            : null;
        saveMicDevice(this._micDevice);
    }

    /** Persist current internal state to localStorage (all clients)
     *  and to the server (the host's own page at localhost only — updates
     *  defaults for all browsers). */
    async _saveToStorage() {
        const settings = {
            video_codec: this._videoCodec,
            gaming_mode: this._gamingMode,
            show_performance_stats: this._showPerformanceStats,
            stream_bitrate: this._streamBitrateMbps * 1000,
            stream_bitrate_auto: this._bitrateAuto,
            stream_height: this._streamHeight,
            stream_resolution: this._streamResolution,
            stream_custom_width: this._customWidth,
            stream_custom_height: this._customHeight,
            stream_preset: this._preset,
            stream_bitrate_preset: this._bitratePresetLeft,
            // This browser's memory of Custom (the server ignores it).
            ...(this._customMemory ? { stream_custom: this._customMemory } : {}),
            // Auto, always, outside a debug build — see _applySettings. A
            // ratio a debug build forces is marked as such, which is what
            // app.js looks for before honouring a stored ratio at launch.
            stream_aspect: this._debugBuild ? this._streamAspect : 'auto',
            ...(this._debugBuild && this._streamAspect !== 'auto'
                ? { stream_aspect_forced: true }
                : {}),
            stream_fps: this._streamFps,
            hdr_enabled: this._hdrEnabled,
            chroma_444_enabled: this._chroma444,
            mute_host_audio: this._muteHostAudio,
            audio_source: this._audioSource,
            seamless_switching: true,
            touch_sensitivity: this._touchSensitivity,
            // Per device: it answers this device's mouse.
            mouse_sensitivity: this._mouseSensitivity,
            touch_mode: this._touchMode,
            // Still written, for a page from before the list: native touch is
            // Touch Screen Mode on a host that takes no touch.
            touch_screen: this._touchMode !== 'trackpad',
            tearing_enabled: this._tearing,
            // Marks the value above as a real choice rather than the old OFF
            // default (see resolveTearing). Only a browser that can actually
            // tear stamps it: elsewhere tearing_enabled is a forced false, not
            // a preference worth propagating to the other devices through the
            // server-side defaults.
            ...(SUPPORTS_CANVAS_TEARING ? { tearing_default_v2: true } : {}),
            video_worker: this._videoWorker,
            video_enhancement: this._videoEnhancement,
            video_enhancement_algo: this._videoEnhancementAlgo,
            // Per-device only (server ignores these unknown fields).
            invert_wheel: this._invertWheel,
            cmd_ctrl_swap: this._cmdCtrlSwap,
            fullscreen_all_keys: this._fullscreenAllKeys,
            hide_fs_handle: this._hideFsHandle,
            touch_pad_mode: this._touchPad.mode,
            touch_pad_scale: this._touchPad.scale,
            touch_pad_opacity: this._touchPad.opacity,
            touch_pad_vibrate: this._touchPad.vibrate,
            touch_pad_outside: this._touchPad.outside,
            // Where the viewer put the controls, per orientation.
            touch_pad_layout: this._touchPad.layout,
            // The pad the buttons are named after (labels only).
            touch_pad_style: this._touchPad.style,
            mic_enabled: this._micEnabled,
            mic_chosen: this._micChosen,
            mic_quality: this._micQuality,
            quit_app_on_stop: this._quitAppOnStop,
            // This browser's own choice, sent with each launch; absent until
            // chosen, so the server applies the PC's default.
            ...(typeof this._othersOff === 'boolean' ? { others_off: this._othersOff } : {}),
            fullscreen_on_start: this._fullscreenOnStart,
            power_save: this._powerSave,
            power_save_backup: this._powerSaveBackup,
            gamepad_profile: this._gamepadProfile,
        };
        localStorage.setItem(STORAGE_KEY, JSON.stringify(settings));

        // Persist to server from the host's own page at localhost, so
        // server.json is updated and all other clients get these defaults on
        // first visit. Only where the host gives this browser admin access,
        // which it gives nobody in booth mode: the address says nothing of it.
        const host = window.location.hostname;
        const onLoopback = host === 'localhost' || host === '127.0.0.1';
        if (onLoopback && (await this._adminAccessSaid())) {
            // PyroWave is a device's own choice (the one on Ethernet), never
            // the codec every other browser starts with: the server's default
            // keeps what it had.
            const shared = { ...settings };
            if (shared.video_codec === CODEC_PYROWAVE) delete shared.video_codec;
            // Nor is turning the host's screens off: each browser chooses it.
            delete shared.others_off;
            try {
                await BackendClient.saveStreamingSettings(shared);
            } catch (err) {
                console.warn('[Settings] Failed to save to server:', err);
            }
        }
    }

    /**
     * Test browser codec support via VideoDecoder.isConfigSupported() for H.264,
     * HEVC and AV1. Uses minimal codec strings (no bitstream description needed).
     *
     * Each codec is tested with a list of fallback codec strings. The codec is
     * marked supported if ANY string in its list returns supported=true.
     *
     * If VideoDecoder.isConfigSupported is not available (old browser), all
     * codecs are assumed supported (graceful fallback).
     */
    async _checkCodecSupport() {
        const support = { h264: false, hevc: false, av1: false };

        if (typeof VideoDecoder?.isConfigSupported !== 'function') {
            console.warn(
                '[Settings] VideoDecoder.isConfigSupported not available — ' +
                    'assuming all codecs supported',
            );
            support.h264 = true;
            support.hevc = true;
            support.av1 = true;
            return support;
        }

        // Test a list of codec strings, return true if ANY is supported.
        const testCodec = async (codecs) => {
            for (const codec of codecs) {
                try {
                    const result = await VideoDecoder.isConfigSupported({ codec });
                    if (result?.supported) return true;
                } catch (_) {
                    // Individual codec string rejected — try next fallback
                }
            }
            return false;
        };

        support.h264 = await testCodec([
            'avc1.64002A', // High 4.2
            'avc1.42001E', // Baseline 3.0
            'avc1.64001E', // High 3.0
        ]);
        support.hevc = await testCodec([
            'hev1.1.6.L153.B0', // hev1 used for actual streaming (Annex B fmt)
            'hvc1.1.6.L153.B0', // Main, High tier, Level 5.1
            'hvc1.1.6.L120.B0', // Main, High tier, Level 4.0
            'hvc1.1.2.L153.B0', // Main, Main tier, Level 5.1
        ]);
        support.av1 = await testCodec([
            'av01.0.08M.08', // Main, 1080p, 8-bit
            'av01.0.04M.08', // Main, 720p, 8-bit
            'av01.0.01M.08', // Main, 480p, 8-bit
        ]);

        console.log('[Settings] Browser codec support:', JSON.stringify(support));

        if (!support.h264) {
            console.error('[Settings] CRITICAL: H.264 not supported by this browser');
        }

        return support;
    }

    /**
     * Whether a host this page knows codes PyroWave: the menu offers it only
     * then. Unknown (null) when the list does not answer — the option stays
     * open, and the launch asks Auto of a host that cannot.
     */
    async _loadPyrowaveHost() {
        try {
            const data = await BackendClient.getHosts();
            this._pyrowaveHost = anyHostCodesPyrowave(data?.hosts);
            this._othersOffOffer = othersOffOffer(data?.hosts);
            this._updateHosts = (data?.hosts || []).map((h) => new Host(h));
        } catch {
            this._pyrowaveHost = null;
        }
    }

    /**
     * Why PyroWave cannot be chosen here ('transport' | 'browser' | 'hdr' |
     * 'host'), or null when it can (util/PyrowaveCodec.js).
     */
    _pyrowaveBlocker() {
        return pyrowaveBlocker({
            hostCodes: this._pyrowaveHost,
            hdr: this._hdrEnabled,
            mediaTrackOnly: this._mediaTrackOnlyH264 || this._powerSave,
        });
    }

    /**
     * Probe WebGPU usability for the Video Enhancement feature (consumed by the
     * UI graying in a later commit). Probes the adapter, NOT the device — the
     * device is created by the renderer at launch (Canvas2D fallback on failure).
     */
    async _checkWebGpuSupport() {
        try {
            if (!navigator.gpu) return false;
            const adapter = await navigator.gpu.requestAdapter();
            return !!adapter;
        } catch (_) {
            return false;
        }
    }

    /**
     * Return the effective codec to display in the dropdown, considering:
     * 1. MediaTrack transport forces H.264
     * 2. Browser codec support (preferred codec may be unsupported)
     * 3. Fallback chain: h264 > hevc > av1
     *
     * Does NOT modify this._videoCodec (user preference remains in storage).
     *
     * PyroWave shows as itself where it can be chosen (_pyrowaveBlocker), and
     * elsewhere as the codec its launch falls back to (util/PyrowaveCodec.js).
     */
    _getEffectiveCodec() {
        if (this._mediaTrackOnlyH264) return 'h264';
        if (this._videoCodec === CODEC_AUTO) return CODEC_AUTO;
        if (this._videoCodec === CODEC_PYROWAVE) {
            return this._pyrowaveBlocker()
                ? this._effectiveCodecFrom(PYROWAVE_FALLBACK)
                : CODEC_PYROWAVE;
        }
        return this._effectiveCodecFrom(this._videoCodec);
    }

    /** The fallback chain above, from @p codec (one of the browser's three). */
    _effectiveCodecFrom(codec) {
        // HDR has no H.264 path (H.264 HDR isn't decodable in practice): when HDR
        // is on, H.264 is excluded from selection / fallback entirely.
        const hdr = this._hdrEnabled;
        if (!this._codecSupport) {
            return hdr && codec === 'h264' ? 'hevc' : codec;
        }
        if (this._codecSupport[codec] && !(hdr && codec === 'h264')) {
            return codec;
        }
        if (hdr) {
            if (this._codecSupport.hevc) return 'hevc';
            if (this._codecSupport.av1) return 'av1';
            return 'hevc';
        }
        if (this._codecSupport.h264) return 'h264';
        if (this._codecSupport.hevc) return 'hevc';
        if (this._codecSupport.av1) return 'av1';
        return codec;
    }

    destroy() {
        this._destroyed = true;
        if (this._saveTimer) {
            clearTimeout(this._saveTimer);
            this._saveTimer = null;
        }
        if (this._updateRetryTimer) {
            clearTimeout(this._updateRetryTimer);
            this._updateRetryTimer = null;
        }
        if (this._unsubUpdate) this._unsubUpdate();
        this._unsubUpdate = null;
        this._stopPadWatch();
        if (this._audioFocusTimer) {
            clearInterval(this._audioFocusTimer);
            this._audioFocusTimer = null;
        }
    }

    // --- MoonlightWeb Host ---

    /**
     * This browser's choices that only a MoonlightWeb host acts on: the admin
     * page's section of the same name, on the viewer's side. Sunshine, Apollo
     * and Wolf ignore both, and among the Advanced settings they read as if
     * they did not. Same rule as the admin's section: each one is shown only
     * where a host can honour it, and the section only when it has one of them
     * to offer — so a Sunshine user no longer meets a greyed-out choice that
     * can never be theirs.
     */
    _renderNativeHostSection() {
        const audioSource = this._audioSourceSupported;
        const othersOff = !!this._othersOffOffer;
        if (!audioSource && !othersOff) return '';
        return `
                <div class="settings-section" id="settings-section-native-host">
                    <h3 class="settings-section-title">${t('admin.nativeHost')}</h3>
                    <p class="settings-section-desc">${t('settings.nativeHostDesc')}</p>
                    ${
                        audioSource
                            ? `
                    <div class="settings-field">
                        <label class="settings-label" for="settings-audio-source">
                            ${t('settings.audioSource')}
                        </label>
                        <span class="setting-desc">${t('settings.audioSourceDesc')}</span>
                        <select id="settings-audio-source" class="settings-select">
                            ${this._audioSourceOptionsHtml()}
                        </select>
                    </div>`
                            : ''
                    }
                    ${
                        othersOff
                            ? `
                    <div class="settings-field" id="settings-others-off-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-others-off"
                                ${othersOffChecked(this._othersOff, this._othersOffOffer) ? 'checked' : ''} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.othersOff')}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.othersOffDesc')}</span>
                    </div>`
                            : ''
                    }
                </div>`;
    }

    // --- Stream audio from ---

    /** The select's options as HTML, the choice selected. */
    _audioSourceOptionsHtml() {
        return audioSourceOptions({
            selected: this._audioSource,
            apps: this._audioApps,
            followed: this._audioFocusApp,
            allLabel: t('settings.audioSourceAll'),
            focusedLabel: t('settings.audioSourceFocused'),
        })
            .map(
                ({ value, label }) =>
                    `<option value="${escapeHtml(value)}" ${value === this._audioSource ? 'selected' : ''}>${escapeHtml(label)}</option>`,
            )
            .join('');
    }

    /**
     * Repaint the options in place (never a full render, which would move the
     * page), and never under the user's hand: an open list would close.
     */
    _paintAudioSourceOptions() {
        const select = this.container.querySelector('#settings-audio-source');
        if (!select || document.activeElement === select) return;
        select.innerHTML = this._audioSourceOptionsHtml();
    }

    /**
     * While Settings is open on a host that can do it: every 2 s in Automatic,
     * which app the running stream follows; every 10 s, which apps have sound.
     * A failed read keeps the last answer.
     */
    _startAudioFocusPoll() {
        if (!this._audioSourceSupported || this._audioFocusTimer) return;
        let ticks = 0;
        const tick = async () => {
            if (this._destroyed) return;
            const askApps = ticks++ % 5 === 0;
            try {
                const [focused, listed] = await Promise.all([
                    this._audioSource === 'focused' ? BackendClient.getAudioFocused() : null,
                    askApps ? BackendClient.getAudioApps() : null,
                ]);
                if (this._destroyed) return;
                const app =
                    this._audioSource === 'focused' && typeof focused?.app === 'string'
                        ? focused.app
                        : '';
                const apps = Array.isArray(listed?.apps) ? listed.apps : this._audioApps;
                if (app === this._audioFocusApp && apps === this._audioApps && !askApps) return;
                this._audioFocusApp = app;
                this._audioApps = apps;
                this._paintAudioSourceOptions();
            } catch {
                // The host is busy or gone: the next tick asks again.
            }
        };
        tick();
        this._audioFocusTimer = setInterval(tick, 2000);
    }

    // --- Controllers ---
    //
    // Every pad plugged into this browser, how MoonlightWeb reads it, and the
    // dialog to check or remap it. Mappings live in this browser only
    // (gamepadMappingsStore), so the list also offers to forget the saved
    // layouts of pads that are not plugged in right now.
    //
    // A wheel's, radio's or stick's row also has the HID passthrough's switch,
    // « As itself »: on, the stream sends the real device to the host instead
    // of an Xbox pad, when the host can (hid/HidPassthrough.js). The first
    // click opens Chrome's chooser narrowed to that model; Chrome then keeps
    // the permission of a device with a serial number, and the switch is a
    // plain switch, kept in this browser. When no native host this page knows
    // can take a device (a Mac, Windows without the driver, Sunshine only),
    // switching it on explains why and what to do instead (HidHelpDialog).

    _startPadWatch() {
        if (this._padWatch || !navigator.getGamepads) return;
        this._loadHidHelp();
        const tick = () => {
            this._renderPads();
            this._refreshHid();
        };
        this._padWatch = { timer: setInterval(tick, 500), tick };
        window.addEventListener('gamepadconnected', tick);
        window.addEventListener('gamepaddisconnected', tick);
        window.addEventListener(CHANGED_EVENT, tick);
        tick();
    }

    _stopPadWatch() {
        if (!this._padWatch) return;
        clearInterval(this._padWatch.timer);
        window.removeEventListener('gamepadconnected', this._padWatch.tick);
        window.removeEventListener('gamepaddisconnected', this._padWatch.tick);
        window.removeEventListener(CHANGED_EVENT, this._padWatch.tick);
        this._padWatch = null;
    }

    _renderPads() {
        const list = this.container.querySelector('.settings-pads');
        if (!list) return;
        const pads = connectedPads();
        const saved = listMappings();
        // HID passthrough: the devices this browser may open, and the switches.
        const allowed = this._hidAllowed || new Map();
        const wanted = navigator.hid ? loadForwarded() : new Set();
        const hidModel = (key, kind) => {
            const usb = navigator.hid && key.startsWith('usb:') ? key.slice(4) : null;
            return usb && (HID_KINDS.includes(kind) || allowed.has(usb)) ? usb : null;
        };
        const rows = pads.map((gp) => {
            const key = padKey(gp);
            const res = resolvePad(gp);
            return { gp, key, res, model: hidModel(key, res.kind) };
        });
        const present = new Set(rows.map((r) => r.key));
        const absent = saved.filter((m) => !present.has(m.key));
        // Allowed devices the Gamepad API does not show (yet: Chrome shows a
        // pad once a button is pressed) keep their switch on a row of their own.
        const hidOnly = Array.from(allowed).filter(([model]) => !present.has(`usb:${model}`));
        const sig =
            rows
                .map((r) =>
                    [r.key, r.res.source, r.res.kind, !!getMapping(r.key), r.model].join(':'),
                )
                .join('|') +
            '#' +
            absent.map((m) => m.key).join('|') +
            '#' +
            Array.from(allowed.keys()).join('|') +
            '#' +
            Array.from(wanted).join('|');
        if (sig === this._padSig) return;
        this._padSig = sig;

        const btn = (cls, key, label) =>
            `<button type="button" class="btn btn-secondary ${cls}" data-key="${escapeHtml(key)}">${escapeHtml(label)}</button>`;
        const hidSwitch = (model) => `
                    <label class="settings-pad-hid" title="${escapeHtml(t('settings.hidAsItselfDesc'))}">
                        <input type="checkbox" class="settings-hid-toggle" data-model="${escapeHtml(model)}" ${allowed.has(model) && wanted.has(model) ? 'checked' : ''}>
                        <span>${escapeHtml(t('settings.hidAsItself'))}</span>
                    </label>`;
        let html = rows.length
            ? rows
                  .map(
                      ({ gp, key, res, model }) => `
                <div class="settings-pad">
                    <span class="settings-pad-kind" title="${escapeHtml(t(`gamepad.remap.kind.${res.kind}`))}">${kindIconSvg(res.kind)}</span>
                    <span class="settings-pad-name">${escapeHtml(padName(gp))}</span>
                    ${res.kind === 'remote' ? '' : sourceBadge(res.source)}
                    ${model ? hidSwitch(model) : ''}
                    ${btn('settings-pad-test', key, t(res.kind === 'remote' ? 'settings.controllersRemote' : 'settings.controllersTest'))}
                    ${getMapping(key) ? btn('settings-pad-reset', key, t('settings.controllersReset')) : ''}
                </div>`,
                  )
                  .join('')
            : hidOnly.length
              ? ''
              : `<p class="setting-desc">${escapeHtml(t('settings.controllersNone'))}</p>`;
        html += hidOnly
            .map(
                ([model, name]) => `
                <div class="settings-pad">
                    <span class="settings-pad-name">${escapeHtml(name)}</span>
                    ${hidSwitch(model)}
                </div>`,
            )
            .join('');
        if (absent.length) {
            html += `<span class="setting-desc">${escapeHtml(t('settings.controllersSaved'))}</span>`;
            html += absent
                .map(
                    (m) => `
                <div class="settings-pad is-absent">
                    <span class="settings-pad-name">${escapeHtml(m.name || m.key)}</span>
                    ${sourceBadge('user')}
                    ${btn('settings-pad-reset', m.key, t('settings.controllersDelete'))}
                </div>`,
                )
                .join('');
        }
        list.innerHTML = html;
        list.querySelectorAll('.settings-pad-test').forEach((b) =>
            b.addEventListener('click', () =>
                new GamepadRemapDialog({
                    padKey: /** @type {HTMLElement} */ (b).dataset.key,
                    mode: 'auto',
                }).open(),
            ),
        );
        list.querySelectorAll('.settings-pad-reset').forEach((b) =>
            b.addEventListener('click', () =>
                removeMapping(/** @type {HTMLElement} */ (b).dataset.key),
            ),
        );
        list.querySelectorAll('.settings-hid-toggle').forEach((box) =>
            box.addEventListener('change', () =>
                this._toggleHid(/** @type {HTMLInputElement} */ (box)),
            ),
        );
    }

    /**
     * The game devices this browser may open, by vid:pid (one entry for a
     * device with several interfaces, like the G923's vendor one); the rows
     * follow when it changes.
     */
    async _refreshHid() {
        if (!navigator.hid) return;
        let devices = [];
        try {
            devices = (await navigator.hid.getDevices()).filter((d) => isGameDevice(d.collections));
        } catch {
            devices = [];
        }
        const next = new Map();
        for (const d of devices)
            if (!next.has(deviceKey(d))) next.set(deviceKey(d), d.productName || deviceKey(d));
        const sig = Array.from(next.keys()).sort().join('|');
        if (sig === this._hidSig) return;
        this._hidSig = sig;
        this._hidAllowed = next;
        this._renderPads();
    }

    /** Whether this page's hosts can take a device as itself (hidHelpFor). */
    async _loadHidHelp() {
        if (!navigator.hid) return;
        try {
            const data = await BackendClient.getHosts();
            this._hidHelp = hidHelpFor(data?.hosts);
        } catch {
            this._hidHelp = null; // unknown: the switch works, the stream decides
        }
    }

    /** « As itself » clicked: the chooser the first time, a plain switch after. */
    async _toggleHid(box) {
        const model = box.dataset.model;
        if (box.checked && this._hidHelp) {
            box.checked = false;
            openHidHelp(this._hidHelp);
            return;
        }
        if (box.checked && !this._hidAllowed?.has(model)) {
            const [vid, pid] = model.split(':').map((h) => parseInt(h, 16));
            // Still inside the click: Chrome opens its chooser only then.
            const chosen = await linkModel(navigator.hid, vid, pid);
            if (!chosen.length) box.checked = false;
            await this._refreshHid();
            return;
        }
        const keys = loadForwarded();
        if (box.checked) keys.add(model);
        else keys.delete(model);
        saveForwarded(keys);
        this._renderPads();
    }

    // --- Auto-save ---

    _autoSave() {
        if (this._saveTimer) {
            clearTimeout(this._saveTimer);
        }

        this._saveTimer = setTimeout(async () => {
            this._saveTimer = null;

            // When MediaTrack transport is forced, only H.264 is available.
            // Otherwise the preference, set when the menu changes: the menu
            // itself shows the effective codec, and reading it back here would
            // put a PyroWave chosen for another host, or an AV1 this browser
            // cannot decode, away at the next change of anything else.
            const codec = this._mediaTrackOnlyH264 ? 'h264' : this._videoCodec;
            const gamingMode =
                this.container.querySelector('#settings-gaming-mode')?.checked ?? this._gamingMode;
            const showPerf =
                this.container.querySelector('#settings-show-perf-stats')?.checked ??
                this._showPerformanceStats;
            const bitrateMbps =
                parseInt(this.container.querySelector('#settings-stream-bitrate')?.value, 10) ||
                this._streamBitrateMbps;
            const choice = this._readResolutionChoice();
            const height = choice.mode === 'fixed' ? choice.height : this._streamHeight;
            const aspect =
                this.container.querySelector('#settings-stream-aspect')?.value ||
                this._streamAspect;
            const fpsRaw = parseInt(
                this.container.querySelector('#settings-stream-fps')?.value,
                10,
            );
            // 0 is Auto, a choice like any other — never a missing value.
            const fps = Number.isNaN(fpsRaw) ? this._streamFps : fpsRaw;
            const hdr = this.container.querySelector('#settings-hdr')?.checked ?? this._hdrEnabled;
            const chroma444 =
                this.container.querySelector('#settings-chroma-444')?.checked ?? this._chroma444;
            const sensRaw = parseFloat(
                this.container.querySelector('#settings-sensitivity')?.value,
            );
            const sensitivity = isNaN(sensRaw) ? this._touchSensitivity : sensRaw;
            const mouseSensRaw = parseFloat(
                this.container.querySelector('#settings-mouse-sensitivity')?.value,
            );
            const mouseSensitivity = isNaN(mouseSensRaw) ? this._mouseSensitivity : mouseSensRaw;
            const invertWheel =
                this.container.querySelector('#settings-invert-wheel')?.checked ??
                this._invertWheel;
            const touchModeField = /** @type {HTMLSelectElement | null} */ (
                this.container.querySelector('#settings-touch-mode')
            );
            const touchMode = touchModeField
                ? touchModeOf({ touch_mode: touchModeField.value })
                : this._touchMode;
            const cmdCtrlSwap =
                this.container.querySelector('#settings-cmd-ctrl-swap')?.checked ??
                this._cmdCtrlSwap;
            const fullscreenAllKeys =
                this.container.querySelector('#settings-fullscreen-all-keys')?.checked ??
                this._fullscreenAllKeys;
            const tearing =
                this.container.querySelector('#settings-tearing')?.checked ?? this._tearing;
            const videoWorker =
                this.container.querySelector('#settings-video-worker')?.value ?? this._videoWorker;
            const veCheck = this.container.querySelector('#settings-video-enhancement');
            const videoEnhancement = veCheck
                ? veCheck.checked
                    ? 'on'
                    : 'off'
                : this._videoEnhancement;
            // The algo dropdown exists in debug builds only; production always
            // saves 'auto' (see render), so a value picked under a debug build
            // does not outlive it.
            const veAlgoEl = this.container.querySelector('#settings-video-enhancement-algo');
            const videoEnhancementAlgo = veAlgoEl ? veAlgoEl.value : 'auto';
            // Absent outside debug builds, where it keeps whatever it had —
            // which is 'auto' unless someone once ran a debug build here.
            const gpProfileEl = this.container.querySelector('#settings-gamepad-profile');
            const gamepadProfile = gpProfileEl ? gpProfileEl.value : this._gamepadProfile;
            const touchPad = this._readTouchPadSection();

            // Update internal state
            this._videoCodec = codec;
            this._gamingMode = gamingMode;
            this._showPerformanceStats = showPerf;
            this._streamBitrateMbps = bitrateMbps;
            this._streamHeight = isNaN(height) ? this._streamHeight : height;
            this._streamResolution = choice.mode;
            this._customWidth = choice.customWidth;
            this._customHeight = choice.customHeight;
            this._streamAspect = aspect;
            this._streamFps = fps;
            this._hdrEnabled = hdr;
            this._chroma444 = chroma444;
            this._touchSensitivity = sensitivity;
            this._mouseSensitivity = mouseSensitivity;
            this._invertWheel = invertWheel;
            this._cmdCtrlSwap = cmdCtrlSwap;
            this._fullscreenAllKeys = fullscreenAllKeys;
            this._touchMode = touchMode;
            this._tearing = tearing;
            this._videoWorker = videoWorker;
            this._videoEnhancement = videoEnhancement;
            this._videoEnhancementAlgo = videoEnhancementAlgo;
            this._gamepadProfile = gamepadProfile;
            this._touchPad = touchPad;

            // Save to localStorage and server (if localhost)
            await this._saveToStorage();

            Toast.success(t('settings.saved'));
        }, 300);
    }

    /** Reset all streaming preferences to their default values. */
    async _resetDefaults() {
        this._videoCodec = CODEC_AUTO;
        // Default preset leaves mouse gaming mode OFF (opt-in per user request).
        this._gamingMode = false;
        this._showPerformanceStats = false;
        this._streamHeight = 1080;
        this._streamResolution = 'auto';
        this._customWidth = 1920;
        this._customHeight = 1080;
        this._bitrateAuto = true;
        this._streamAspect = 'auto';
        this._streamFps = 0;
        this._hdrEnabled = false;
        this._chroma444 = false;
        this._muteHostAudio = true;
        this._micEnabled = false;
        this._micChosen = false;
        this._micDevice = null;
        saveMicDevice(null);
        this._micQuality = 'voice';
        this._audioSource = 'all';
        this._quitAppOnStop = false;
        // The host's other screens off while this browser streams its virtual
        // display: true/false once chosen here, null before (util/OthersOff.js).
        this._othersOff = null;
        this._fullscreenOnStart = false;
        this._hideFsHandle = false;
        this._touchSensitivity = 2.2;
        this._mouseSensitivity = 1;
        this._invertWheel = false;
        this._cmdCtrlSwap = false;
        this._fullscreenAllKeys = false;
        this._touchMode = 'trackpad';
        this._touchPad = touchPadSettings();
        this._tearing = SUPPORTS_CANVAS_TEARING;
        this._videoWorker = 'auto';
        // Off: the plain Canvas2D path is the fastest first impression (see
        // StreamView's renderer selection); the Enhancer is an opt-in.
        this._videoEnhancement = 'off';
        this._videoEnhancementAlgo = 'auto';
        this._powerSave = false;
        this._powerSaveBackup = null;
        // Bitrate follows the 1080p SDR 16:9 reference
        this._streamBitrateMbps = this._computeAutoBitrate(1080, '16:9', false, false);
        // Then the default preset's values over the settings it holds
        // (util/StreamPreset.js): Balanced turns the Enhancer above back on.
        this._takeHeld(choosePreset(this._heldSettings(), DEFAULT_PRESET));
        // Defaults remember no Custom.
        this._customMemory = null;

        await this._saveToStorage();

        // Re-render with defaults and re-bind the controls
        this.render();
        this.bindEvents();
        Toast.success(t('settings.settingsReset'));
    }

    /**
     * Bitrate used by Power Saving: the 720p SDR auto estimate for the
     * current aspect, reduced by 30% (rounded down) and floored at 2 Mbps.
     */
    _powerSaveBitrate() {
        const base = this._computeAutoBitrate(720, this._streamAspect, false, false);
        return Math.max(2, Math.floor(base * 0.7));
    }

    /**
     * Toggle Power Saving mode (mobile only). Enabling forces the lightest
     * pipeline (native video / UDP-first transport, H.264, no HDR, no
     * enhancement, no tearing, 720p / 60fps, reduced bitrate) and grays out
     * the forced controls. Resolution / FPS / bitrate stay editable.
     *
     * The pre-enable values are snapshotted; disabling restores each one ONLY
     * if it is still at its power-save default (i.e. the user didn't change it).
     */
    async _togglePowerSave(enabled) {
        if (enabled) {
            this._powerSaveBackup = {
                video_codec: this._videoCodec,
                hdr_enabled: this._hdrEnabled,
                chroma_444_enabled: this._chroma444,
                video_enhancement: this._videoEnhancement,
                tearing_enabled: this._tearing,
                stream_height: this._streamHeight,
                stream_resolution: this._streamResolution,
                stream_fps: this._streamFps,
                stream_bitrate_mbps: this._streamBitrateMbps,
                stream_preset: this._preset,
            };
            // Its values are nobody's preset: Custom, the row locked meanwhile.
            if (isPreset(this._preset)) this._bitratePresetLeft = this._preset;
            this._preset = PRESET_CUSTOM;
            this._videoCodec = 'h264';
            this._hdrEnabled = false;
            this._chroma444 = false;
            this._videoEnhancement = 'off';
            this._tearing = false;
            // A fixed 720p rung, whatever the choice was: "Same as your
            // device" on a phone is a 1080p-or-more stream, the opposite of
            // sparing its battery.
            this._streamHeight = 720;
            this._streamResolution = 'fixed';
            this._streamFps = 60;
            // Power-save default bitrate: the 720p60 SDR auto value cut by 30%
            // (floored) with a 2 Mbps floor, to spare mobile battery / data.
            this._streamBitrateMbps = this._powerSaveBitrate();
            this._powerSave = true;
        } else {
            const b = this._powerSaveBackup;
            if (b) {
                const psBitrate = this._powerSaveBitrate();
                // Restore each value only if untouched (still at the power-save default).
                if (this._videoCodec === 'h264') this._videoCodec = b.video_codec;
                if (this._hdrEnabled === false) this._hdrEnabled = b.hdr_enabled;
                if (this._chroma444 === false) this._chroma444 = b.chroma_444_enabled;
                if (this._videoEnhancement === 'off') this._videoEnhancement = b.video_enhancement;
                // Old backups stored the inverted vsync_enabled key — with
                // nothing to restore, fall back to the default (on wherever the
                // platform can tear) instead of leaving a stale off behind.
                if (this._tearing === false)
                    this._tearing =
                        b.tearing_enabled === undefined
                            ? SUPPORTS_CANVAS_TEARING
                            : b.tearing_enabled === true && SUPPORTS_CANVAS_TEARING;
                if (this._streamHeight === 720) this._streamHeight = b.stream_height;
                // The choice goes back with it — unless the user picked a
                // rung of their own meanwhile (the select then reads fixed,
                // and not 720 any more).
                if (
                    this._streamResolution === 'fixed' &&
                    this._streamHeight === b.stream_height &&
                    typeof b.stream_resolution === 'string'
                )
                    this._streamResolution = b.stream_resolution;
                if (this._streamFps === 60) this._streamFps = b.stream_fps;
                if (this._streamBitrateMbps === psBitrate)
                    this._streamBitrateMbps = b.stream_bitrate_mbps;
                // The preset of before, when its values all came back.
                const back = b.stream_preset;
                this._preset =
                    isPreset(back) && presetOf(this._heldSettings()) === back
                        ? back
                        : PRESET_CUSTOM;
            }
            this._powerSave = false;
            this._powerSaveBackup = null;
        }

        await this._saveToStorage();
        this.render();
        this.bindEvents();
        Toast.success(t('settings.saved'));
    }

    // --- Presets (util/StreamPreset.js) ---

    /** The settings a preset holds, and what comes with them, as the
     *  settings object util/StreamPreset.js works on. */
    _heldSettings() {
        return {
            stream_resolution: this._streamResolution,
            stream_height: this._streamHeight,
            stream_custom_width: this._customWidth,
            stream_custom_height: this._customHeight,
            stream_fps: this._streamFps,
            stream_bitrate_auto: this._bitrateAuto,
            stream_bitrate: this._streamBitrateMbps * 1000,
            video_enhancement: this._videoEnhancement,
            video_codec: this._videoCodec,
            stream_preset: this._preset,
            stream_bitrate_preset: this._bitratePresetLeft,
            stream_custom: this._customMemory,
        };
    }

    /** Take what _heldSettings gave, once a preset has been through it. */
    _takeHeld(s) {
        const choice = readResolutionChoice(s);
        this._streamResolution = choice.mode;
        this._streamHeight = s.stream_height || this._streamHeight;
        this._customWidth = choice.customWidth;
        this._customHeight = choice.customHeight;
        this._streamFps = Number.isFinite(s.stream_fps) ? Math.max(0, s.stream_fps) : 0;
        this._bitrateAuto = s.stream_bitrate_auto !== false;
        if (s.stream_bitrate > 0) this._streamBitrateMbps = Math.round(s.stream_bitrate / 1000);
        this._videoEnhancement = s.video_enhancement === 'on' ? 'on' : 'off';
        this._videoCodec = s.video_codec || CODEC_AUTO;
        this._preset = currentPreset(s);
        this._bitratePresetLeft = isPreset(s.stream_bitrate_preset) ? s.stream_bitrate_preset : '';
        this._customMemory = customMemoryOf(s);
    }

    /** This screen and network, as the presets' rules read them at a launch
     *  from here: the screen, a phone's or a TV's, the LAN or not, and the
     *  ceiling learned from the host launched last. */
    _here() {
        const budget = previewCeiling(
            {
                tv: IS_TV,
                handheld: IS_HANDHELD,
                lowMemory: IS_LOW_MEMORY,
                powerSave: this._powerSave,
            },
            undefined,
            tunnelHostId(),
        );
        return {
            screen: devicePixelSize(),
            touch: IS_HANDHELD,
            tv: IS_TV,
            lan: this._viewerPath === 'lan',
            maxHeight: IS_HANDHELD ? undefined : autoMaxHeightFor(budget),
        };
    }

    /** A preset's button: its values over the settings it holds, or —
     *  Custom — the values it remembers, else those of the moment
     *  (util/StreamPreset.js). */
    async _choosePreset(preset) {
        if (this._powerSave || preset === this._preset) return;
        this._takeHeld(choosePreset(this._heldSettings(), preset, this._here()));
        await this._saveToStorage();
        this.render();
        this.bindEvents();
        // bindEvents put the estimate of the new size on an automatic bitrate.
        this._autoSave();
    }

    /**
     * One of the settings a preset holds was changed by hand: the
     * preset is Custom now, the values of the moment kept. A rule of its own
     * (Performance's, Balanced's) has no entry in the Resolution list, so it
     * becomes the rung closest to what it streams here — unless the change IS
     * the resolution, which then is what was picked.
     * @param {boolean} [resolutionPicked]
     */
    _leavePreset(resolutionPicked = false) {
        if (this._preset === PRESET_CUSTOM) return;
        if (!resolutionPicked) {
            const was = this._streamResolution;
            const next = toCustom(this._heldSettings(), this._here());
            this._streamResolution = next.stream_resolution;
            this._streamHeight = next.stream_height;
            // A rung above the administrator's ceiling comes down under it.
            this._fitToStreamLimits();
            if (was !== this._streamResolution) this._syncResolutionField();
        }
        // Its share of the Auto bitrate stays (util/StreamPreset.js).
        this._bitratePresetLeft = this._preset;
        this._preset = PRESET_CUSTOM;
        this._syncPresetRow();
    }

    /** The Resolution list and its line, put in step with the state. */
    _syncResolutionField() {
        const select = /** @type {HTMLSelectElement|null} */ (
            this.container.querySelector('#settings-stream-height')
        );
        if (select)
            select.value =
                this._streamResolution === 'fixed'
                    ? String(this._streamHeight)
                    : this._streamResolution;
        const line = this.container.querySelector('#settings-resolution-desc');
        if (line) line.textContent = this._resolutionDesc();
        this._syncPresetNotes();
    }

    /** The line under the Resolution list: what the choice stands for here.
     *  A preset's own rule keeps the setting's own line: what the preset
     *  makes of it is the note below (_presetNote, 03/12/2026). */
    _resolutionDesc() {
        const mode = this._streamResolution;
        const device = devicePixelSize();
        const sizeText = device ? device.width + '×' + device.height : '?';
        if (mode === 'auto-perf' || mode === 'auto-balanced') return t('settings.resolutionDesc');
        // Quality's Auto says what the other presets say: its ceiling is the
        // preset note's "1440p max", not this screen's size (04/12/2026).
        if (mode === 'auto' && IS_TV) return t('settings.resolutionAutoDescTv', { size: sizeText });
        if (mode === 'device') return t('settings.resolutionDeviceDesc', { size: sizeText });
        if (mode === 'custom') {
            const most = customSizeMax(CUSTOM_SIZE_MAX);
            return t('settings.resolutionCustomDesc', {
                min: CUSTOM_SIZE_MIN,
                max: Math.max(most.width, most.height),
            });
        }
        return t('settings.resolutionDesc');
    }

    /** The line under the preset's buttons: what the choice gives here. */
    _presetDesc() {
        const p = this._preset;
        if (p === PRESET_CUSTOM) return t('settings.presetCustomDesc');
        if (IS_TV) return t('settings.presetTvDesc');
        if (p === 'performance')
            return t(
                this._viewerPath === 'lan'
                    ? 'settings.presetPerformanceDescLan'
                    : 'settings.presetPerformanceDescInternet',
            );
        if (p === 'balanced') {
            const box = presetBox('auto-balanced', this._here());
            const size = (box ? box.height : BALANCED_MIN_HEIGHT) + 'p';
            return t('settings.presetBalancedDesc', { size });
        }
        return t('settings.presetQualityDesc');
    }

    /**
     * The discreet line under a setting a preset holds ('resolution', 'fps',
     * 'bitrate', 'enhancement'): the preset, and the value it gives when the
     * field cannot show it (03/12/2026) — the largest size the
     * resolution's rule comes to on this screen and network, the frame rate
     * the pixel budget holds Auto to. '' under Custom.
     * @param {string} field
     */
    _presetNote(field) {
        if (!isPreset(this._preset)) return '';
        const name = t(PRESET_LABEL_KEYS[this._preset]);
        const value =
            field === 'resolution'
                ? this._presetSizeNote()
                : field === 'fps'
                  ? this._presetFpsNote()
                  : '';
        return value
            ? t('settings.presetNoteValue', { name, value })
            : t('settings.presetNote', { name });
    }

    /** "1080p max": the most lines the preset's resolution streams here, of
     *  a 16:9 host — the host's width is its own, so the lines are what
     *  compare from one preset to the next (04/12/2026). */
    _presetSizeNote() {
        const mode = this._streamResolution;
        const here = this._here();
        let lines = 0;
        if (mode === 'auto-perf' || mode === 'auto-balanced') {
            const box = presetBox(mode, here);
            lines = box ? box.height : presetFixedHeight(mode, IS_TV, here.lan);
        } else if (mode === 'auto') {
            const box = autoBox(here.screen, here.touch, IS_TV, here.maxHeight);
            lines = box
                ? pictureLines(box)
                : IS_TV
                  ? TV_AUTO_MAX_HEIGHT
                  : here.maxHeight > 0
                    ? here.maxHeight
                    : AUTO_MAX_HEIGHT;
        }
        return lines ? t('settings.presetNoteMax', { value: lines + 'p' }) : '';
    }

    /** "60 fps max" when the pixel budget holds Auto's rate under this
     *  screen's, '' otherwise. */
    _presetFpsNote() {
        const measured = autoFps();
        if (!measured) return '';
        const streamed = this._budgetedStream(this._readResolutionChoice(), measured, false).fps;
        return streamed < measured ? t('settings.presetNoteFpsMax', { fps: streamed }) : '';
    }

    /** The note's element under @p field, in place (render) */
    _presetNoteHtml(field) {
        const note = this._presetNote(field);
        return (
            `<span class="setting-desc setting-desc--preset" data-preset-note="${field}"` +
            `${note ? '' : ' hidden'}>${this.esc(note)}</span>`
        );
    }

    /** Every preset note put in step with the state. */
    _syncPresetNotes() {
        for (const el of this.container.querySelectorAll('[data-preset-note]')) {
            const note = this._presetNote(/** @type {HTMLElement} */ (el).dataset.presetNote);
            el.textContent = note;
            el.hidden = !note;
        }
    }

    /** The preset's buttons and line, put in step with the state. */
    _syncPresetRow() {
        for (const btn of this.container.querySelectorAll('.settings-preset-btn')) {
            const on = /** @type {HTMLElement} */ (btn).dataset.preset === this._preset;
            btn.classList.toggle('btn-secondary', !on);
            btn.setAttribute('aria-pressed', on ? 'true' : 'false');
        }
        const line = this.container.querySelector('#settings-preset-desc');
        if (line) line.textContent = this._presetDesc();
        this._syncPresetNotes();
    }

    /** The preset's row, first of the Video section: four buttons, the chosen
     *  one in the accent colour, and what it gives here. Locked, like the
     *  fields it forces, while Power Saving is on. */
    _presetRowHtml() {
        const locked = this._powerSave ? ' settings-field-locked' : '';
        const disabled = this._powerSave ? ' disabled' : '';
        const label = PRESET_LABEL_KEYS;
        const buttons = [...PRESETS, PRESET_CUSTOM]
            .map((p) => {
                const on = p === this._preset;
                return (
                    `<button type="button" class="btn btn-small settings-preset-btn${on ? '' : ' btn-secondary'}"` +
                    ` data-preset="${p}" aria-pressed="${on ? 'true' : 'false'}"${disabled}>` +
                    `${this.esc(t(label[p]))}</button>`
                );
            })
            .join('');
        return `
                    <div class="settings-field${locked}" id="settings-preset-field">
                        <span class="settings-label" id="settings-preset-label">${t('settings.preset')}</span>
                        <div class="settings-preset-buttons" role="group" aria-labelledby="settings-preset-label">
                            ${buttons}
                        </div>
                        <span class="setting-desc" id="settings-preset-desc">${this.esc(this._presetDesc())}</span>
                    </div>`;
    }

    // --- Rendering ---

    render() {
        // Power Saving forces (and grays out) HDR, VSync, codec and enhancement.
        // psDisabled disables the control; psLocked dims the whole field + adds a
        // lock icon so it's clearly read-only (not just subtly greyed).
        const psDisabled = this._powerSave ? ' disabled' : '';
        const psLocked = this._powerSave ? ' settings-field-locked' : '';

        // HDR is greyed out only on a client that could never show it: no WebGPU
        // (the one renderer with an HDR surface) or no 10-bit decoder. The
        // screen being in SDR right now is not that — Windows reports "HDR off"
        // exactly like a screen that has no HDR at all (matchMedia cannot tell
        // them apart), and greying the box there, forcing the saved preference
        // off with it, left no way to prepare HDR before switching the screen
        // over. So the box stays, with a note; the launch gate (app.js) streams
        // SDR while the screen is SDR, and a native host follows the screen
        // live whatever the box says.
        const displayHdr = supportsDisplayHdr();
        const hdrCap = this._hdrCapability || { webgpu: !!this._webgpuUsable, decode: true };
        const hdrAvailable = hdrCap.webgpu && hdrCap.decode;
        if (!hdrAvailable) this._hdrEnabled = false;
        const hdrDisabled = hdrAvailable ? psDisabled : ' disabled';
        const hdrLocked = hdrAvailable ? psLocked : ' settings-field-locked';
        const hdrChecked = this._hdrEnabled ? 'checked' : '';
        const hdrNote = !hdrAvailable
            ? `<div class="settings-note">${t('settings.hdrBrowserUnsupported')}</div>`
            : displayHdr
              ? ''
              : `<div class="settings-note">${t('settings.hdrDeviceSdr')}</div>`;

        // 4:4:4 arrives as HEVC RExt or H.264 High 4:4:4, and not every browser
        // decodes either: it depends on the browser and the GPU, so the probe
        // decides (Chrome on Windows decoded neither in 09/2026; Chrome 157 on
        // Windows with an RTX decodes HEVC 4:4:4). A stream asked for where
        // the probe says no fails three decodes and falls back to 4:2:0 three
        // seconds in. Greyed out and forced off there, like HDR; the launch
        // gate in app.js is the backstop for a preference saved on another
        // browser.
        const chromaCap = this._chroma444Capability || { decode: true };
        const chroma444Available = chromaCap.decode !== false;
        if (!chroma444Available) this._chroma444 = false;
        const chroma444Disabled = chroma444Available ? psDisabled : ' disabled';
        const chroma444Locked = chroma444Available ? psLocked : ' settings-field-locked';
        const chroma444Note = chroma444Available
            ? ''
            : `<div class="settings-note">${t('settings.chroma444BrowserUnsupported')}</div>`;

        // Allow tearing: only Chromium desktop can bypass VSync (desynchronized
        // canvas swapchain) — elsewhere the field is dimmed + locked (🔒),
        // unchecked, with the "(unavailable)" suffix. Power Saving also locks it.
        const tearingUnavailable = !SUPPORTS_CANVAS_TEARING;
        const tearingDisabled = tearingUnavailable || this._powerSave ? ' disabled' : '';
        const tearingLocked = tearingUnavailable ? ' settings-field-locked' : psLocked;
        const tearingChecked = this._tearing && !tearingUnavailable ? 'checked' : '';

        // Invert the mouse wheel: only where a page can tell a notched wheel
        // from a trackpad (Chrome, Edge and Safari on a Mac); elsewhere dimmed
        // + locked, unchecked, with the "(unavailable)" suffix.
        const wheelUnavailable = !wheelSourceSupport();
        const wheelDisabled = wheelUnavailable ? ' disabled' : '';
        const wheelLocked = wheelUnavailable ? ' settings-field-locked' : '';
        const wheelChecked = this._invertWheel && !wheelUnavailable ? 'checked' : '';

        // Codec options (explicit, no "Auto"). PyroWave last, for a device on
        // Ethernet: greyed out like an AV1 this browser cannot decode when no
        // host here codes it, this browser cannot decode it, HDR is ticked or
        // the transport is the <video> one — the option's title and, chosen,
        // the note under the menu say which (util/PyrowaveCodec.js).
        // Auto first, the default (util/CodecAuto.js): this browser's decoders
        // never grey it out, it picks among them at the launch.
        const codecs = [
            { value: CODEC_AUTO, label: t('settings.codecAuto') },
            { value: 'h264', label: t('settings.codecH264') },
            { value: 'hevc', label: t('settings.codecHevc') },
            { value: 'av1', label: t('settings.codecAv1') },
        ];
        const effectiveCodec = this._getEffectiveCodec();
        const pyrowaveBlocked = this._pyrowaveBlocker();
        const pyrowaveWhy = pyrowaveBlocked ? t(PYROWAVE_REASON_KEYS[pyrowaveBlocked]) : '';
        const pyrowaveLabel = !pyrowaveBlocked
            ? t('settings.codecPyrowave')
            : pyrowaveBlocked === 'hdr'
              ? t('settings.codecHdrUnavailable', { codec: 'PyroWave' })
              : t('settings.codecUnavailable', { codec: 'PyroWave' });
        const pyrowaveOption =
            `<option value="${CODEC_PYROWAVE}"` +
            (effectiveCodec === CODEC_PYROWAVE ? ' selected' : '') +
            (pyrowaveBlocked ? ` disabled title="${this.esc(pyrowaveWhy)}"` : '') +
            `>${this.esc(pyrowaveLabel)}</option>`;
        const codecOptions = codecs
            .map((c) => {
                const browserDisabled =
                    c.value !== CODEC_AUTO && this._codecSupport && !this._codecSupport[c.value];
                const mediaTrackDisabled = this._mediaTrackOnlyH264 && c.value !== 'h264';
                // H.264 has no usable HDR path: disable it while HDR is enabled.
                const hdrDisabledCodec = this._hdrEnabled && c.value === 'h264';
                const disabled = browserDisabled || mediaTrackDisabled || hdrDisabledCodec;
                const selected = c.value === effectiveCodec ? ' selected' : '';

                let label = c.label;
                if (hdrDisabledCodec) {
                    label = t('settings.codecHdrUnavailable', { codec: c.value.toUpperCase() });
                } else if (browserDisabled || mediaTrackDisabled) {
                    label = t('settings.codecUnavailable', { codec: c.value.toUpperCase() });
                }

                return `<option value="${c.value}"${selected}${disabled ? ' disabled' : ''}>${this.esc(label)}</option>`;
            })
            .join('');

        // Warning when codec preference is overridden due to browser support
        const codecChanged =
            this._codecSupport &&
            this._codecSupport[this._videoCodec] === false &&
            effectiveCodec !== this._videoCodec;
        let codecHintHtml = '';
        if (this._videoCodec === CODEC_PYROWAVE && !this._mediaTrackOnlyH264) {
            // Chosen: what it asks of the network, or why it cannot run here
            // and what streams instead.
            codecHintHtml = `<div class="settings-note">${this.esc(
                pyrowaveBlocked
                    ? t('settings.codecPyrowaveFallback', {
                          reason: pyrowaveWhy,
                          effective: effectiveCodec.toUpperCase(),
                      })
                    : t('settings.codecPyrowaveNote'),
            )}</div>`;
        } else if (codecChanged) {
            codecHintHtml = `<div class="settings-note">
                ${this.esc(
                    t('settings.codecFallback', {
                        selected: this._videoCodec.toUpperCase(),
                        effective: effectiveCodec.toUpperCase(),
                    }),
                )}
            </div>`;
        }

        // Critical warning when no codec is supported at all
        const noCodecSupported =
            this._codecSupport &&
            !this._codecSupport.h264 &&
            !this._codecSupport.hevc &&
            !this._codecSupport.av1;
        if (noCodecSupported) {
            codecHintHtml = `<div class="settings-status settings-status-pending u-mb-2">
                <strong>${t('settings.noCodecSupportedTitle')}</strong> ${t('settings.noCodecSupportedBody')}
            </div>`;
        }

        // Resolution options: the three choices that follow a screen or a
        // typed pair — Auto, this screen, custom — then the fixed rungs, the
        // largest first (short labels: "1080p"). See util/StreamResolution.js.
        this._fitToStreamLimits();
        const resolutionMode = this._streamResolution;
        // A preset's own rule (Performance's, Balanced's) has no entry of its
        // own in the list (Bruno, 11/11: D5): the list reads "Auto", its line
        // says the size the rule gives here. A hidden option holds the rule,
        // so that saving anything else keeps it; picking the visible "Auto"
        // is Auto's own rule, and Custom.
        const ruleOption =
            resolutionMode === 'auto-perf' || resolutionMode === 'auto-balanced'
                ? `<option value="${resolutionMode}" selected hidden>${this.esc(t('settings.resolutionAuto'))}</option>`
                : '';
        const modes = [
            { value: 'auto', label: t('settings.resolutionAuto') },
            { value: 'device', label: t('settings.resolutionDevice') },
            { value: 'custom', label: t('settings.resolutionCustom') },
        ].map((m) => ({ ...m, selected: resolutionMode === m.value }));
        // Only the rungs inside the administrator's ceiling.
        const heights = FIXED_HEIGHTS.filter((h) => rungAllowed(h))
            .reverse()
            .map((h) => ({
                value: String(h),
                label: h + 'p',
                selected: resolutionMode === 'fixed' && h === this._streamHeight,
            }));
        const heightOptions =
            ruleOption +
            modes
                .concat(heights)
                .map(
                    (h) =>
                        `<option value="${h.value}" ${h.selected ? 'selected' : ''}>${this.esc(h.label)}</option>`,
                )
                .join('');
        // One line under the select says what the choice stands for.
        const customMost = customSizeMax(CUSTOM_SIZE_MAX);
        const resolutionDesc = this._resolutionDesc();
        const customSizeHtml =
            resolutionMode === 'custom'
                ? `<div class="settings-size-row">
                            <label>${t('settings.resolutionWidth')}
                                <input type="number" id="settings-custom-width" class="settings-size-input"
                                    min="${CUSTOM_SIZE_MIN}" max="${customMost.width}" step="2" inputmode="numeric"
                                    value="${this._customWidth}" />
                            </label>
                            <label>${t('settings.resolutionHeight')}
                                <input type="number" id="settings-custom-height" class="settings-size-input"
                                    min="${CUSTOM_SIZE_MIN}" max="${customMost.height}" step="2" inputmode="numeric"
                                    value="${this._customHeight}" />
                            </label>
                        </div>`
                : '';

        // Aspect: Auto for everyone — the resolution choices above fix the
        // shape, and a forced ratio was the harder thing to understand. The
        // dropdown ("Auto", then the real screen formats, most common first)
        // exists in debug builds only, where the mechanism is kept for tests.
        if (!this._debugBuild) this._streamAspect = 'auto';
        const aspectOptions = [{ value: 'auto', label: t('settings.aspectAuto') }]
            .concat(SCREEN_ASPECTS.map((a) => ({ value: a.value, label: a.value })))
            .map(
                (a) =>
                    `<option value="${a.value}" ${a.value === this._streamAspect ? 'selected' : ''}>${this.esc(a.label)}</option>`,
            )
            .join('');
        const aspectHtml = this._debugBuild
            ? `
                    <div class="settings-field">
                        <label class="settings-label" for="settings-stream-aspect">
                            ${t('settings.streamAspect')}
                        </label>
                        <span class="setting-desc">${t('settings.streamAspectDesc')}</span>
                        <select id="settings-stream-aspect" class="settings-select">
                            ${aspectOptions}
                        </select>
                    </div>`
            : '';

        // FPS options. Auto first and default: the rate this very screen
        // refreshes at, which is also what the native host's virtual display
        // is created at — one streamed frame per refresh, neither judder nor
        // frames encoded for nothing. Its label names the rate Auto will
        // stream at when there is a measurement (_autoFpsLabel).
        const autoLabel = this._autoFpsLabel();
        // Only the rates under the administrator's ceiling, the ceiling itself
        // among them when it is not a rung of its own (a 50, a 100).
        const fpsCap = streamLimits().fps;
        const fpsValues = [15, 30, 60, 75, 90, 120, 144, 165, 240].filter(
            (f) => !(fpsCap > 0) || f <= fpsCap,
        );
        if (fpsCap > 0 && !fpsValues.includes(fpsCap) && fpsCap < 240) {
            fpsValues.push(fpsCap);
            fpsValues.sort((a, b) => a - b);
        }
        const fpsOptions = [
            `<option value="0" ${this._streamFps > 0 ? '' : 'selected'}>${this.esc(autoLabel)}</option>`,
        ]
            .concat(
                fpsValues.map(
                    (f) =>
                        `<option value="${f}" ${f === this._streamFps ? 'selected' : ''}>${this.esc(t('settings.fpsSuffix', { fps: f }))}</option>`,
                ),
            )
            .join('');

        // Video Enhancement (upscale/sharpen). In production the feature is one
        // checkbox and the algorithm is always 'auto' — the platform decides
        // (StreamView: FSR1 on a desktop, SGSR1 on a phone or tablet, WebGL2 in
        // SDR and WebGPU in HDR). The dropdown that picks an algorithm by hand
        // exists in debug builds only, where it is the way to compare them; the
        // WebGPU flavours are grayed out there when WebGPU is unavailable, like
        // the per-codec graying, and the WebGL2 ones stay.
        if (!this._debugBuild) this._videoEnhancementAlgo = 'auto';
        const webgpuUnavailable = !this._webgpuUsable;
        const veAlgos = [
            { value: 'auto', label: t('settings.algoAuto'), disabled: false },
            ...ENHANCER_CHOICES.map((c) => ({
                value: c.value,
                label: t(c.key),
                disabled: c.gpu && webgpuUnavailable,
            })),
        ];
        const veAlgoOptions = veAlgos
            .map(
                (a) =>
                    `<option value="${a.value}" ${a.value === this._videoEnhancementAlgo ? 'selected' : ''}${a.disabled ? ' disabled' : ''}>${this.esc(a.label)}</option>`,
            )
            .join('');

        // Gamepad profile — debug builds only. In production the auto-detection
        // IS the behaviour: a visible switch would turn "we guessed your pad
        // wrong" into a question the user has no way to answer. In debug it is
        // the only way to tell a detection bug from a mapping bug.
        // Hidden in debug too (13/10): nobody needed it since September. Kept
        // behind localStorage mw_gamepad_profile_menu = '1'; while hidden, the
        // profile stays 'auto' so a forced pad cannot outlive its menu.
        let showGamepadProfile = false;
        try {
            showGamepadProfile =
                this._debugBuild && localStorage.getItem('mw_gamepad_profile_menu') === '1';
        } catch {
            showGamepadProfile = false;
        }
        if (!showGamepadProfile) this._gamepadProfile = 'auto';
        const gamepadProfileHtml = showGamepadProfile
            ? `
                    <div class="settings-field">
                        <label class="settings-label" for="settings-gamepad-profile">
                            ${t('settings.gamepadProfile')}
                        </label>
                        <span class="setting-desc">${t('settings.gamepadProfileDesc')}</span>
                        <select id="settings-gamepad-profile" class="settings-select">
                            ${[
                                { value: 'auto', label: t('settings.gamepadProfileAuto') },
                                { value: 'x360', label: t('settings.gamepadProfileX360') },
                                { value: 'ds4', label: t('settings.gamepadProfileDs4') },
                            ]
                                .map(
                                    (p) =>
                                        `<option value="${p.value}" ${p.value === this._gamepadProfile ? 'selected' : ''}>${this.esc(p.label)}</option>`,
                                )
                                .join('')}
                        </select>
                    </div>`
            : '';
        // HDR + Enhancer: the stream is tone-mapped HDR→SDR in the renderer's
        // Pass 0, so FSR1/SGSR run on a normal SDR canvas. Show an informational
        // note while HDR is on (the tone-map costs a software AV1 decode).
        //
        // ⚠️ These three are declared BEFORE veAlgoHtml, which reads
        // veCheckboxDisabled. They used to come after: a `const` read before its
        // declaration is a TDZ throw, and veAlgoHtml only evaluates it in a
        // DEBUG build — so release was fine and every debug build died with
        // "Cannot access 'veCheckboxDisabled' before initialization", losing the
        // whole settings view. Found on 07/09/2026 on the Intel bench, where the
        // debug build is the only way to measure click-to-photon.
        const veLockedClass = this._powerSave ? ' settings-field-locked' : '';
        const veCheckboxDisabled = this._powerSave ? ' disabled' : '';
        const veChecked = this._videoEnhancement === 'on' ? 'checked' : '';

        const veNote =
            this._debugBuild && webgpuUnavailable
                ? `<div class="settings-note">${t('settings.webgpuUnavailable')}</div>`
                : '';
        const veAlgoHtml = this._debugBuild
            ? `<select id="settings-video-enhancement-algo" class="settings-select u-mt-2"${veCheckboxDisabled}>
                            ${veAlgoOptions}
                        </select>`
            : '';
        const veHdrNote = this._hdrEnabled
            ? `<div class="settings-note">${t('settings.videoEnhancementHdrNote')}</div>`
            : '';

        this.container.innerHTML = `
            <div class="settings-view" id="view-settings">
                <div class="settings-header">
                    <h2>${t('settings.title')}${titleVersionHtml()}</h2>
                    <button class="view-close-btn" id="btn-settings-close"
                            title="${this.esc(t('common.close'))}">&times;</button>
                </div>

                <!-- ── Video ─────────────────────────────────────────────── -->
                <div class="settings-section">
                    <h3 class="settings-section-title">${t('settings.video')}</h3>
                    ${this._presetRowHtml()}

                    <div class="settings-field">
                        <label class="settings-label" for="settings-stream-height">
                            ${t('settings.resolution')}
                        </label>
                        <span class="setting-desc" id="settings-resolution-desc">${this.esc(resolutionDesc)}</span>
                        ${this._presetNoteHtml('resolution')}
                        <select id="settings-stream-height" class="settings-select">
                            ${heightOptions}
                        </select>
                        ${customSizeHtml}
                    </div>
                    ${aspectHtml}

                    <div class="settings-field">
                        <label class="settings-label" for="settings-stream-fps">
                            ${t('settings.frameRate')}
                        </label>
                        <span class="setting-desc">${t('settings.frameRateDesc')}</span>
                        ${this._presetNoteHtml('fps')}
                        <select id="settings-stream-fps" class="settings-select">
                            ${fpsOptions}
                        </select>
                    </div>

                    <!-- HDR: requires HEVC (or AV1 HDR profile) and a display in an HDR
                         mode right now; otherwise greyed out, unchecked, with a one-line note. -->
                    <div class="settings-field${hdrLocked}">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-hdr"
                                ${hdrChecked}${hdrDisabled} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.hdr')}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.hdrDesc')}</span>
                        ${hdrNote}
                    </div>

                    <div class="settings-field">
                        <label class="settings-label" for="settings-stream-bitrate">
                            ${t('settings.bitrate')} ${this._bitrateNetIcon()}<strong id="settings-bitrate-value">${this._streamBitrateMbps}</strong> ${t('settings.bitrateUnit')}
                            <span id="settings-bitrate-auto" class="settings-bitrate-auto">${this.esc(this._bitrateAutoMark())}</span>
                        </label>
                        <span class="setting-desc">${t('settings.bitrateDesc')}</span>
                        ${this._presetNoteHtml('bitrate')}
                        <input type="range" id="settings-stream-bitrate"
                               class="settings-slider"
                               min="1" max="${bitrateSliderMax()}" step="1"
                               value="${this._streamBitrateMbps}" />
                        <div class="settings-slider-labels">
                            <span>1 Mbps</span>
                            <span>${bitrateSliderMax()} Mbps</span>
                        </div>
                        <button type="button" id="settings-bitrate-back-to-auto"
                                class="btn btn-secondary btn-small"${this._bitrateAuto ? ' hidden' : ''}>
                            ${t('settings.bitrateBackToAuto')}
                        </button>
                    </div>
                    ${this._streamLimitsNote()}
                </div>

                <!-- ── Advanced ────────────────────────────────────────────── -->
                <div class="settings-section">
                    <h3 class="settings-section-title">${t('settings.advanced')}</h3>

                    <div class="settings-field${veLockedClass}">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-video-enhancement"
                                ${veChecked}${veCheckboxDisabled} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.videoEnhancement')}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.videoEnhancementDesc')}</span>
                        ${this._presetNoteHtml('enhancement')}
                        ${veAlgoHtml}
                        ${veHdrNote}
                        ${veNote}
                    </div>

                    <div class="settings-field${psLocked}">
                        <label class="settings-label" for="settings-video-codec">
                            ${t('settings.videoCodec')}
                        </label>
                        <span class="setting-desc">${t('settings.videoCodecDesc')}</span>
                        ${this._presetNoteHtml('codec')}
                        <select id="settings-video-codec" class="settings-select"${psDisabled}>
                            ${codecOptions}${pyrowaveOption}
                        </select>
                        ${codecHintHtml}
                    </div>

                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-mute-host"
                                ${this._muteHostAudio ? 'checked' : ''} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.muteHost')}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.muteHostDesc')}</span>
                    </div>

                    <div class="settings-field${micSupported() ? '' : ' settings-field-locked'}">
                        <label class="settings-label" for="settings-mic-device">
                            ${t('settings.micDevice')}
                        </label>
                        <span class="setting-desc">${t(
                            micSupported() ? 'settings.micDeviceDesc' : 'settings.micUnsupported',
                        )}</span>
                        <select id="settings-mic-device" class="settings-select"
                                ${micSupported() ? '' : 'disabled'}>
                            ${this._micListHtml([])}
                        </select>
                        <select id="settings-mic-quality" class="settings-select u-mt-2"
                                aria-label="${t('settings.micQuality')}"
                                ${this._micEnabled && micSupported() ? '' : 'disabled'}>
                            <option value="voice" ${this._micQuality === 'voice' ? 'selected' : ''}>
                                ${t('settings.micQualityVoice')}
                            </option>
                            <option value="clean" ${this._micQuality === 'clean' ? 'selected' : ''}>
                                ${t('settings.micQualityClean')}
                            </option>
                        </select>
                    </div>

                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-quit-app-on-stop"
                                ${this._quitAppOnStop ? 'checked' : ''} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.quitAppOnStop')}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.quitAppOnStopDesc')}</span>
                    </div>

                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-fullscreen-on-start"
                                ${this._fullscreenOnStart ? 'checked' : ''} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.fullscreenOnStart')}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.fullscreenOnStartDesc')}</span>
                    </div>
                    <!-- Every device: out of fullscreen the stream starts with the
                         handle there too (#83); hidden, the header stays above
                         the picture. -->
                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-hide-fs-handle"
                                ${this._hideFsHandle ? 'checked' : ''} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.hideFsHandle')}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t(
                            IS_MOBILE_OR_TABLET
                                ? 'settings.hideFsHandleDesc'
                                : 'settings.hideFsHandleDescDesktop',
                        )}</span>
                    </div>

                    <!-- Allow tearing: disables VSync pacing + desynchronized
                         canvas. Dimmed + locked "(unavailable)" outside Chromium
                         desktop — Safari/Firefox ignore the flag and mobile
                         compositors always re-synchronize. -->
                    <div class="settings-field${tearingLocked}">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-tearing"
                                ${tearingChecked}${tearingDisabled} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.tearing')}${tearingUnavailable ? t('settings.unavailableSuffix') : ''}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.tearingDesc')}</span>
                    </div>

                    <div class="settings-field${chroma444Locked}">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-chroma-444"
                                ${this._chroma444 ? 'checked' : ''}${chroma444Disabled} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.chroma444')}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.chroma444Desc')}</span>
                        ${chroma444Note}
                    </div>
                    ${gamepadProfileHtml}

                    ${
                        !supportsGamingMode()
                            ? ''
                            : `
                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-gaming-mode"
                                ${this._gamingMode ? 'checked' : ''} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.gamingMode')}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.gamingModeDesc')}</span>
                    </div>

                    <div class="settings-field">
                        <label class="settings-label" for="settings-mouse-sensitivity">
                            ${t('settings.mouseSensitivity')} <strong id="settings-mouse-sensitivity-value">${this._mouseSensitivity.toFixed(2)}</strong>×
                        </label>
                        <span class="setting-desc">${t('settings.mouseSensitivityDesc')}</span>
                        <input type="range" id="settings-mouse-sensitivity"
                               class="settings-slider"
                               min="0.25" max="4" step="0.05"
                               value="${this._mouseSensitivity}" />
                        <div class="settings-slider-labels">
                            <span>0.25×</span>
                            <span>4×</span>
                        </div>
                    </div>

                    <div class="settings-field${wheelLocked}">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-invert-wheel"
                                ${wheelChecked}${wheelDisabled} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.invertWheel')}${wheelUnavailable ? t('settings.unavailableSuffix') : ''}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.invertWheelDesc')}</span>
                    </div>`
                    }

                    <!-- Hidden: too technical for the average user. Kept in the DOM
                         (display:none) as a debug override; defaults to 'auto'. -->
                    <div class="settings-field u-hidden">
                        <label class="settings-label" for="settings-video-worker">Decode on worker thread</label>
                        <select id="settings-video-worker" class="settings-select">
                            <option value="auto" ${this._videoWorker === 'auto' ? 'selected' : ''}>Auto (off)</option>
                            <option value="on" ${this._videoWorker === 'on' ? 'selected' : ''}>On</option>
                            <option value="off" ${this._videoWorker === 'off' ? 'selected' : ''}>Off</option>
                        </select>
                        <span class="setting-desc">Decodes &amp; renders video off the UI thread (OffscreenCanvas). <strong>Auto</strong> keeps it off: measured slower on macOS (22 ms) and no faster elsewhere. Falls back automatically if unsupported. DataChannel/WSS transports only.</span>
                    </div>

                    <!-- Finger input: on whatever has a touch screen, a touchscreen
                         PC included. Its fingers go through the same touch path
                         (StreamViewTouch) as a tablet's, and a Surface asked for
                         both modes, mouse and finger (issue #46). Not on a TV,
                         whose user agent reads like a phone's (IS_TOUCH_DEVICE). -->
                    ${
                        IS_TOUCH_DEVICE
                            ? `
                    <div class="settings-field">
                        <label class="settings-label" for="settings-touch-mode">${t('settings.touchMode')}</label>
                        <select id="settings-touch-mode" class="settings-select">
                            ${TOUCH_MODES.map(
                                (mode) =>
                                    `<option value="${mode}" ${mode === this._touchMode ? 'selected' : ''}>${touchModeLabel(mode)}</option>`,
                            ).join('')}
                        </select>
                        <span class="setting-desc" id="settings-touch-mode-desc">${touchModeDesc(this._touchMode)}</span>
                    </div>

                    <div class="settings-field">
                        <label class="settings-label" for="settings-sensitivity">
                            ${t('settings.pointerSensitivity')} <strong id="settings-sensitivity-value">${this._touchSensitivity.toFixed(1)}</strong>×
                        </label>
                        <span class="setting-desc">${t('settings.pointerSensitivityDesc')}</span>
                        <input type="range" id="settings-sensitivity"
                               class="settings-slider"
                               min="0.5" max="5" step="0.1"
                               value="${this._touchSensitivity}" />
                        <div class="settings-slider-labels">
                            <span>0.5×</span>
                            <span>5×</span>
                        </div>
                    </div>`
                            : ''
                    }

                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-show-perf-stats"
                                ${this._showPerformanceStats ? 'checked' : ''} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.showPerfStats')}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.showPerfStatsDesc')}</span>
                    </div>
                </div>

                <!-- ── MoonlightWeb Host ───────────────────────────────────── -->
                ${this._renderNativeHostSection()}

                <!-- ── Language ────────────────────────────────────────────── -->
                <div class="settings-section">
                    <h3 class="settings-section-title">${t('settings.language')}</h3>
                    <div class="settings-field">
                        <select id="settings-language" class="settings-select">
                            ${AVAILABLE_LANGUAGES.map(
                                (l) =>
                                    `<option value="${l.code}" ${l.code === getLanguage() ? 'selected' : ''}>${this.esc(l.label)}</option>`,
                            ).join('')}
                        </select>
                        <span class="setting-desc">${t('settings.languageDesc')}</span>
                    </div>
                </div>

                ${
                    IS_TOUCH_DEVICE
                        ? `
                <!-- ── Power Saving (mobile only, isolated above Reset) ──────── -->
                <div class="settings-section settings-section-powersave">
                    <h3 class="settings-section-title">${t('settings.powerSave')}</h3>
                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-power-save"
                                ${this._powerSave ? 'checked' : ''} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.powerSaveToggle')}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.powerSaveDesc')}</span>
                    </div>
                </div>`
                        : ''
                }

                <!-- ── Keyboard ────────────────────────────────────────────── -->
                ${this._renderKeyboardSection()}

                <!-- ── Controllers ─────────────────────────────────────────── -->
                <!-- Per browser: a layout belongs to the pad in this hand, not
                     to the machine, so nothing here is saved to the server. -->
                <div class="settings-section settings-section-controllers">
                    <h3 class="settings-section-title">${t('settings.controllers')}</h3>
                    <span class="setting-desc">${t('settings.controllersDesc')}</span>
                    <div class="settings-pads"></div>
                    <!-- The HID passthrough's switch sits on each wheel's,
                         radio's or stick's row; WebHID only (Chrome, Edge). -->
                    ${navigator.hid ? `<span class="setting-desc">${t('settings.hidDesc')}</span>` : ''}
                </div>

                <!-- ── On-screen controller ────────────────────────────────── -->
                ${this._renderTouchPadSection()}

                <!-- ── Privacy ─────────────────────────────────────────────── -->
                <!-- Here rather than in Admin: it concerns everyone who streams
                     through this machine, and Admin is a door most users never
                     open. The switch is still the owner's alone — shown to all,
                     operable from the machine itself. -->
                ${this._renderPrivacySection()}

                <!-- ── Update ──────────────────────────────────────────────── -->
                ${this._renderUpdateSection()}

                <!-- ── Buy me a coffee ─────────────────────────────────────── -->
                ${this._renderSupportSection()}
                ${this._renderFeedbackSection()}

                <!-- ── Reset ───────────────────────────────────────────────── -->
                <div class="settings-section">
                    <button class="btn btn-neutral" id="btn-settings-reset">
                        ${t('settings.resetDefaults')}
                    </button>
                    <span class="setting-desc">${t('settings.resetDefaultsDesc')}</span>
                </div>

                ${
                    this._canLogout
                        ? `
                <!-- ── Session (last action: it ends the visit) ───────────── -->
                <div class="settings-section settings-section-logout">
                    <h3 class="settings-section-title">${t('settings.session')}</h3>
                    <button class="btn btn-danger" id="btn-settings-logout">
                        ${t('settings.logout')}
                    </button>
                    <span class="setting-desc">${t('settings.logoutDesc')}</span>
                </div>`
                        : ''
                }

                <!-- ── In-stream controls (reference, nothing to set) ──────────
                     The same list the slide flashes over the stream at startup,
                     which auto-hides after 5s — this is where you read it when
                     it went by too fast. Kept truly last: it is the one section
                     with no control in it. -->
                <div class="settings-section settings-section-shortcuts">
                    <h3 class="settings-section-title">${escapeHtml(
                        shortcutsTitle(this._helpOpts()),
                    )}</h3>
                    <span class="setting-desc">${t('settings.shortcutsDesc')}</span>
                    ${shortcutsGridHtml(this._helpOpts())}
                </div>
            </div>
        `;
        this._lockToServerVideo();

        // Live bitrate label updates on slider input
        const slider = this.container.querySelector('#settings-stream-bitrate');
        const label = this.container.querySelector('#settings-bitrate-value');
        if (slider && label) {
            slider.addEventListener('input', () => {
                label.textContent = slider.value;
            });
        }

        // Live sensitivity label updates while dragging
        const sensSlider = this.container.querySelector('#settings-sensitivity');
        const sensLabel = this.container.querySelector('#settings-sensitivity-value');
        if (sensSlider && sensLabel) {
            sensSlider.addEventListener('input', () => {
                sensLabel.textContent = parseFloat(sensSlider.value).toFixed(1);
            });
        }
        const mouseSlider = this.container.querySelector('#settings-mouse-sensitivity');
        const mouseLabel = this.container.querySelector('#settings-mouse-sensitivity-value');
        if (mouseSlider && mouseLabel) {
            mouseSlider.addEventListener('input', () => {
                mouseLabel.textContent = parseFloat(mouseSlider.value).toFixed(2);
            });
        }

        this._mountViewModeSwitch();
        this._applyViewMode();
    }

    /** The Simple | Advanced buttons in the header, showing the page's mode. */
    _mountViewModeSwitch() {
        const header = this.container.querySelector('.settings-header');
        const old = header && header.querySelector('.view-mode-switch');
        if (old) old.remove();
        mountViewModeSwitch(header, readViewMode('settings'), (mode) => {
            writeViewMode('settings', mode);
            this._applyViewMode();
        });
    }

    /** Simple or Advanced, as this browser last chose for this page. */
    _applyViewMode() {
        applyViewMode(
            this.container.querySelector('.settings-view'),
            readViewMode('settings'),
            SETTINGS_ADVANCED_ROWS,
        );
    }

    /**
     * Feedback: the same section as Admin's, only where this server can send
     * it. The server answers its route to the host's own browser alone, so a
     * page opened from another machine has no section.
     */
    _renderFeedbackSection() {
        if (!this._feedback) return '';
        return `
                <div class="settings-section" id="settings-section-feedback">
                    <h3 class="settings-section-title">${t('feedback.title')}</h3>
                    <div class="settings-field">
                        <p class="setting-desc">${t('feedback.desc')}</p>
                        <button class="btn btn-secondary" id="btn-send-feedback">
                            ${t('feedback.open')}
                        </button>
                    </div>
                </div>`;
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

    /** What GET /api/feedback answers; any failure leaves the section out. */
    async _loadFeedback() {
        try {
            const f = await BackendClient.getFeedbackStatus();
            this._feedback = f && f.available === true ? f : null;
        } catch {
            this._feedback = null;
        }
    }

    /**
     * What the in-stream cheat-sheet should show on THIS device: the gestures
     * where there is touch and no keyboard to press a combo on, the key combos
     * otherwise — the same call the stream slide makes, so the settings page
     * can never teach a control the stream does not obey.
     */
    _helpOpts() {
        return {
            touch: IS_TOUCH_DEVICE,
            // Native touch falls back to Touch Screen Mode: its gestures stay listed.
            touchScreen: this._touchMode !== 'trackpad',
            nativeTouch: this._touchMode === 'native',
            touchPad: touchEnabled() && this._touchPad.mode !== 'never',
            isMac: /Mac/.test(navigator.platform),
            remote: RemoteNav.isActive(),
        };
    }

    /**
     * The Keyboard section: Cmd ↔ Ctrl between a Mac and a PC, and every key
     * to the host in fullscreen. Only where a keyboard and a mouse drive the
     * stream (not a phone, not a TV). The fullscreen switch only where the
     * browser can take the system keys (Keyboard Lock: Chrome, Edge).
     */
    _renderKeyboardSection() {
        if (IS_TV || !supportsGamingMode()) return '';
        const nav = /** @type {any} */ (navigator);
        const keyboardLock = !!(nav.keyboard && typeof nav.keyboard.lock === 'function');
        const allKeys = keyboardLock
            ? `
                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-fullscreen-all-keys"
                                ${this._fullscreenAllKeys ? 'checked' : ''} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.fullscreenAllKeys')}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.fullscreenAllKeysDesc')}</span>
                    </div>`
            : '';
        // Experimental, and only where the host's server.json asks for it.
        const mapping = this._keyboardMapping
            ? `
                    <div class="settings-field">
                        <button type="button" class="btn btn-secondary" id="btn-keyboard-mapping">
                            ${t('settings.keyboardMapping')}
                        </button>
                        <span class="setting-desc">${t('settings.keyboardMappingDesc')}</span>
                    </div>`
            : '';
        return `
                <div class="settings-section settings-section-keyboard">
                    <h3 class="settings-section-title">${t('settings.keyboard')}</h3>
                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-cmd-ctrl-swap"
                                ${this._cmdCtrlSwap ? 'checked' : ''} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.cmdCtrlSwap')}</strong>
                            </span>
                        </label>
                        <span class="setting-desc">${t('settings.cmdCtrlSwapDesc')}</span>
                    </div>${allKeys}${mapping}
                </div>`;
    }

    /**
     * Only on a screen with fingers the OS has switched on: elsewhere there is
     * no controller to set, and the saved values wait untouched.
     */
    _renderTouchPadSection() {
        if (!touchEnabled()) return '';
        const pad = this._touchPad;
        const option = (value, current, key) =>
            `<option value="${value}" ${value === current ? 'selected' : ''}>${t(key)}</option>`;
        return `
                <div class="settings-section settings-section-touch-pad">
                    <h3 class="settings-section-title">${t('settings.touchPad')}</h3>
                    <div class="settings-field">
                        <label class="settings-label" for="settings-touch-pad-mode">${t('settings.touchPadDisplay')}</label>
                        <select id="settings-touch-pad-mode" class="settings-select">
                            ${option('auto', pad.mode, 'settings.touchPadAuto')}
                            ${option('always', pad.mode, 'settings.touchPadAlways')}
                            ${option('never', pad.mode, 'settings.touchPadNever')}
                        </select>
                    </div>
                    <div class="settings-field settings-touch-pad-customize">
                        <div class="settings-touch-pad-customize-row">
                            <div class="settings-touch-pad-customize-text">
                                <span class="settings-label">${t('settings.touchPadCustomize')}</span>
                                <span id="settings-touch-pad-summary" class="setting-desc">${this._touchPadSummary()}</span>
                            </div>
                            <button type="button" id="settings-touch-pad-edit" class="btn btn-primary">
                                ${t('settings.touchPadCustomizeButton')}
                            </button>
                        </div>
                        <span class="setting-desc">${t('settings.touchPadCustomizeDesc')}</span>
                    </div>
                    <div class="settings-field">
                        <label class="settings-checkbox-label">
                            <input type="checkbox" id="settings-touch-pad-vibrate"
                                ${pad.vibrate ? 'checked' : ''} />
                            <span class="settings-checkbox-text">
                                <strong>${t('settings.touchPadVibration')}</strong>
                            </span>
                        </label>
                    </div>
                    <div class="settings-field">
                        <label class="settings-label" for="settings-touch-pad-outside">${t('settings.touchPadOutside')}</label>
                        <select id="settings-touch-pad-outside" class="settings-select">
                            ${option('mouse', pad.outside, 'settings.touchPadOutsideMouse')}
                            ${option('ignore', pad.outside, 'settings.touchPadOutsideIgnore')}
                        </select>
                    </div>
                </div>`;
    }

    /** What the section says, or what was saved when it is not on the page. */
    _readTouchPadSection() {
        const field = (name) => this.container.querySelector('#settings-touch-pad-' + name);
        if (!field('mode')) return this._touchPad;
        // Size, opacity, layout and style are the editor's: what it last handed back.
        return touchPadSettings({
            touch_pad_mode: field('mode').value,
            touch_pad_scale: this._touchPad.scale,
            touch_pad_opacity: this._touchPad.opacity,
            touch_pad_vibrate: field('vibrate').checked,
            touch_pad_outside: field('outside').value,
            touch_pad_layout: this._touchPad.layout,
            touch_pad_style: this._touchPad.style,
        });
    }

    /**
     * One line for what the editor holds: the pad style when it is not the
     * Xbox one, preset, size, opacity, moved controls.
     */
    _touchPadSummary() {
        const pad = this._touchPad;
        const preset =
            {
                left: 'settings.touchPadLayoutLeft',
                compact: 'settings.touchPadLayoutCompact',
            }[pad.layout.preset] || 'settings.touchPadLayoutDefault';
        const moved = ['landscape', 'portrait'].some(
            (o) => Object.keys((pad.layout && pad.layout[o]) || {}).length > 0,
        );
        const style = {
            ps: 'settings.touchPadStylePs',
            switch: 'settings.touchPadStyleSwitch',
        }[pad.style];
        return [
            ...(style ? [t(style)] : []),
            t(preset),
            t('settings.touchPadSummarySize', { size: Math.round(pad.scale * 100) }),
            t('settings.touchPadSummaryOpacity', { opacity: Math.round(pad.opacity * 100) }),
            ...(moved ? [t('settings.touchPadSummaryMoved')] : []),
        ].join(' · ');
    }

    _bindTouchPadSection() {
        const field = (name) => this.container.querySelector('#settings-touch-pad-' + name);
        if (!field('mode')) return;
        field('mode').addEventListener('change', () => {
            this._autoSave();
            // Debounced like the touch input list: the help below must not wait.
            this._touchPad = { ...this._touchPad, mode: field('mode').value };
            this._refreshShortcutsSection();
        });
        field('edit').addEventListener('click', () => this._openTouchPadLayoutEditor());
        for (const name of ['vibrate', 'outside']) {
            field(name).addEventListener('change', () => this._autoSave());
        }
    }

    /**
     * Preset, size, opacity and places, in one editor that draws the controller
     * as a stream does.
     */
    _openTouchPadLayoutEditor() {
        this._touchPadEditor = new TouchPadLayoutEditor(document.body, {
            layout: this._touchPad.layout,
            scale: this._touchPad.scale,
            opacity: this._touchPad.opacity,
            style: this._touchPad.style,
            onChange: (layout, look) => {
                this._touchPad = { ...this._touchPad, ...look, layout };
                const summary = this.container.querySelector('#settings-touch-pad-summary');
                if (summary) summary.textContent = this._touchPadSummary();
                this._autoSave();
            },
            onClosed: () => {
                this._touchPadEditor = null;
            },
        });
        this._touchPadEditor.open();
    }

    /** Rebuild the in-stream cheat-sheet in place, after a setting changed it. */
    _refreshShortcutsSection() {
        const section = this.container.querySelector('.settings-section-shortcuts');
        if (!section) return;
        const opts = this._helpOpts();
        const title = section.querySelector('.settings-section-title');
        if (title) title.textContent = shortcutsTitle(opts);
        const grid = section.querySelector('.shortcuts-slide-grid');
        if (grid) grid.outerHTML = shortcutsGridHtml(opts);
    }

    bindEvents() {
        const feedbackBtn = this.container.querySelector('#btn-send-feedback');
        if (feedbackBtn) feedbackBtn.addEventListener('click', () => this._openFeedback());

        // Update: the section's body is repainted as the run goes, so the
        // button is reached through its section rather than bound itself.
        const updateSection = this.container.querySelector('#settings-section-update');
        if (updateSection) {
            updateSection.addEventListener('click', (e) => {
                if (/** @type {Element} */ (e.target).closest('.settings-update-apply')) {
                    hostUpdate.start(this._updateInfo);
                }
            });
        }

        // Controllers: the list follows what is plugged in.
        this._padSig = '';
        this._startPadWatch();
        this._hidSig = null;
        this._renderPads();
        this._refreshHid();

        // Anonymous statistics: consent given, or withdrawn, on the spot.
        const statsChk = this.container.querySelector('#settings-stats-consent');
        if (statsChk) {
            statsChk.addEventListener('change', () => this._setStatsConsent(statsChk));
        }

        // Buy me a coffee: the link opens its own tab by itself (a plain link);
        // the switch hides the button everywhere, or brings it back.
        const supportChk = /** @type {HTMLInputElement|null} */ (
            this.container.querySelector('#settings-support-hidden')
        );
        if (supportChk)
            supportChk.addEventListener('change', () => setSupportHidden(supportChk.checked));

        // A codec picked is the preference at once (the menu shows only the
        // effective one, see _getEffectiveCodec); re-rendered for the note
        // under it, which PyroWave fills. The presets hold the codec: Custom
        // (03/12/2026).
        const codecSelect = this.container.querySelector('#settings-video-codec');
        if (codecSelect)
            codecSelect.addEventListener('change', () => {
                this._videoCodec = codecSelect.value;
                this._leavePreset();
                this.render();
                this.bindEvents();
                this._autoSave();
            });

        // The preset's buttons (util/StreamPreset.js).
        for (const btn of this.container.querySelectorAll('.settings-preset-btn')) {
            btn.addEventListener('click', () =>
                this._choosePreset(/** @type {HTMLElement} */ (btn).dataset.preset),
            );
        }

        // Resolution / FPS / HDR changes recompute the recommended bitrate
        // from the 1080p60 SDR reference before saving.
        const heightSelect = this.container.querySelector('#settings-stream-height');
        if (heightSelect)
            heightSelect.addEventListener('change', () => {
                // One of the preset's settings, picked by hand: Custom.
                this._leavePreset(true);
                // Any choice fixes the shape on its own: the ratio goes to
                // Auto with it (the debug-only dropdown follows on re-render).
                this._streamAspect = 'auto';
                this._applyAutoBitrate();
                this._syncAutoFpsLabel();
                const choice = this._readResolutionChoice();
                const custom = choice.mode === 'custom';
                const showing = !!this.container.querySelector('#settings-custom-width');
                this._autoSave();
                // The custom pair appears and disappears with its choice, and
                // the line under the select changes: re-render for both.
                if (custom !== showing || choice.mode !== this._streamResolution) {
                    this._streamResolution = choice.mode;
                    this._streamHeight =
                        choice.mode === 'fixed' ? choice.height : this._streamHeight;
                    this.render();
                    this.bindEvents();
                }
            });
        // The custom pair: pinned into its bounds and made even on commit
        // (change, not input — a user typing "1920" passes through 1, 19…).
        for (const id of ['#settings-custom-width', '#settings-custom-height']) {
            const input = this.container.querySelector(id);
            if (!input) continue;
            input.addEventListener('change', () => {
                this._leavePreset(true);
                const fallback = id.endsWith('width') ? this._customWidth : this._customHeight;
                const most =
                    customSizeMax(CUSTOM_SIZE_MAX)[id.endsWith('width') ? 'width' : 'height'];
                input.value = String(Math.min(most, clampCustomSize(input.value, fallback)) & ~1);
                this._applyAutoBitrate();
                this._syncAutoFpsLabel();
                this._autoSave();
            });
        }

        // Aspect: an ultrawide frame is more pixels at the same height, so the
        // recommended bitrate follows it too.
        const aspectSelect = this.container.querySelector('#settings-stream-aspect');
        if (aspectSelect)
            aspectSelect.addEventListener('change', () => {
                this._streamAspect = aspectSelect.value;
                this._applyAutoBitrate();
                this._syncAutoFpsLabel();
                this._autoSave();
            });

        const fpsSelect = /** @type {HTMLSelectElement|null} */ (
            this.container.querySelector('#settings-stream-fps')
        );
        if (fpsSelect)
            fpsSelect.addEventListener('change', () => {
                const fps = parseInt(fpsSelect.value, 10);
                if (!Number.isNaN(fps)) this._streamFps = fps;
                // One of the preset's settings: Custom, its rule of
                // resolution turned into the closest rung.
                this._leavePreset();
                this._applyAutoBitrate();
                this._autoSave();
            });

        const hdrCheck = this.container.querySelector('#settings-hdr');
        if (hdrCheck)
            hdrCheck.addEventListener('change', () => {
                this._hdrEnabled = hdrCheck.checked;
                // Re-render so the codec options and the enhancer HDR note update.
                this._applyAutoBitrate();
                this.render();
                this.bindEvents();
                this._autoSave();
            });

        // 4:4:4 goes through the estimate before saving, as HDR does (today
        // it adds nothing to it: measured, docs/wiki/16-Auto-Bitrate-Benchmarks.md).
        const chroma444Check = this.container.querySelector('#settings-chroma-444');
        if (chroma444Check)
            chroma444Check.addEventListener('change', () => {
                this._applyAutoBitrate();
                this._autoSave();
            });

        const quitAppCheck = this.container.querySelector('#settings-quit-app-on-stop');
        if (quitAppCheck)
            quitAppCheck.addEventListener('change', () => {
                this._quitAppOnStop = quitAppCheck.checked;
                this._autoSave();
            });

        const othersOffCheck = this.container.querySelector('#settings-others-off');
        if (othersOffCheck)
            othersOffCheck.addEventListener('change', () => {
                this._othersOff = othersOffCheck.checked;
                this._autoSave();
            });

        const fullscreenCheck = this.container.querySelector('#settings-fullscreen-on-start');
        if (fullscreenCheck)
            fullscreenCheck.addEventListener('change', () => {
                this._fullscreenOnStart = fullscreenCheck.checked;
                this._autoSave();
            });

        const fsHandleCheck = this.container.querySelector('#settings-hide-fs-handle');
        if (fsHandleCheck)
            fsHandleCheck.addEventListener('change', () => {
                this._hideFsHandle = fsHandleCheck.checked;
                this._autoSave();
            });

        const muteHostCheck = this.container.querySelector('#settings-mute-host');
        if (muteHostCheck)
            muteHostCheck.addEventListener('change', () => {
                this._muteHostAudio = muteHostCheck.checked;
                this._autoSave();
            });

        const audioSourceSelect = /** @type {HTMLSelectElement|null} */ (
            this.container.querySelector('#settings-audio-source')
        );
        if (audioSourceSelect)
            audioSourceSelect.addEventListener('change', () => {
                this._audioSource = normalizeAudioSource(audioSourceSelect.value);
                this._autoSave();
            });

        const micList = /** @type {HTMLSelectElement|null} */ (
            this.container.querySelector('#settings-mic-device')
        );
        const micQuality = /** @type {HTMLSelectElement|null} */ (
            this.container.querySelector('#settings-mic-quality')
        );
        if (micList && !micList.disabled) {
            micList.addEventListener('change', () => {
                if (micList.value === MIC_PICK) {
                    this._askMicNames(micList);
                    return;
                }
                this._takeMicChoice(micList);
                if (micQuality) micQuality.disabled = !this._micEnabled;
                this._autoSave();
            });
            // Names already allowed on this site show without a prompt.
            this._fillMicList(micList);
        }
        if (micQuality)
            micQuality.addEventListener('change', () => {
                this._micQuality = micQuality.value === 'clean' ? 'clean' : 'voice';
                this._autoSave();
            });

        const bitrateSlider = this.container.querySelector('#settings-stream-bitrate');
        if (bitrateSlider)
            bitrateSlider.addEventListener('change', () => {
                // One of the preset's settings: Custom (its rule of resolution
                // first, so that the estimate below is the rung's).
                this._leavePreset();
                // Moved off the estimate: the user's own, kept whatever the
                // resolution becomes. Put back ON the estimate: auto again,
                // and it follows once more.
                const value = parseInt(bitrateSlider.value, 10);
                this._bitrateAuto = !isNaN(value) && value === this._estimateBitrate();
                this._syncBitrateMark();
                this._autoSave();
            });

        const bitrateBack = this.container.querySelector('#settings-bitrate-back-to-auto');
        if (bitrateBack)
            bitrateBack.addEventListener('click', () => {
                this._bitrateAuto = true;
                this._applyAutoBitrate();
                this._syncBitrateMark();
                this._autoSave();
                // The button just hid itself: the focus goes to the slider.
                if (bitrateSlider) bitrateSlider.focus();
            });
        // An automatic bitrate is drawn as today's estimate, not the stored
        // one: a value saved by an older rule (20 Mbps at 1080p before v0.4.2)
        // or the first visit's default would read "Auto" over a number the
        // stream never asks for.
        this._applyAutoBitrate();

        const gamingCheck = this.container.querySelector('#settings-gaming-mode');
        if (gamingCheck) gamingCheck.addEventListener('change', () => this._autoSave());

        const touchModeSelect = /** @type {HTMLSelectElement | null} */ (
            this.container.querySelector('#settings-touch-mode')
        );
        if (touchModeSelect)
            touchModeSelect.addEventListener('change', () => {
                this._autoSave();
                // The touch input changes what a finger does, so the gesture
                // list below is no longer the right one, nor the description
                // under the list. The field is set here because _autoSave is
                // debounced — it would still hold the old value. Refreshed in
                // place rather than through render(), which would throw the
                // page back to the top mid-scroll.
                this._touchMode = touchModeOf({ touch_mode: touchModeSelect.value });
                const desc = this.container.querySelector('#settings-touch-mode-desc');
                if (desc) desc.textContent = touchModeDesc(this._touchMode);
                this._refreshShortcutsSection();
            });

        const perfCheck = this.container.querySelector('#settings-show-perf-stats');
        if (perfCheck) perfCheck.addEventListener('change', () => this._autoSave());

        const tearingCheck = this.container.querySelector('#settings-tearing');
        if (tearingCheck) tearingCheck.addEventListener('change', () => this._autoSave());

        const invertWheelCheck = this.container.querySelector('#settings-invert-wheel');
        if (invertWheelCheck) invertWheelCheck.addEventListener('change', () => this._autoSave());

        for (const id of ['#settings-cmd-ctrl-swap', '#settings-fullscreen-all-keys']) {
            const check = this.container.querySelector(id);
            if (check) check.addEventListener('change', () => this._autoSave());
        }
        this.container
            .querySelector('#btn-keyboard-mapping')
            ?.addEventListener('click', () => openKeyMappingDialog());

        const workerCheck = this.container.querySelector('#settings-video-worker');
        if (workerCheck) workerCheck.addEventListener('change', () => this._autoSave());

        const veSelect = /** @type {HTMLInputElement|null} */ (
            this.container.querySelector('#settings-video-enhancement')
        );
        if (veSelect)
            veSelect.addEventListener('change', () => {
                this._videoEnhancement = veSelect.checked ? 'on' : 'off';
                // One of the preset's settings: Custom.
                this._leavePreset();
                this._autoSave();
            });

        const veAlgoSelect = this.container.querySelector('#settings-video-enhancement-algo');
        if (veAlgoSelect) veAlgoSelect.addEventListener('change', () => this._autoSave());

        const sensSlider = this.container.querySelector('#settings-sensitivity');
        if (sensSlider) sensSlider.addEventListener('change', () => this._autoSave());
        const mouseSensSlider = this.container.querySelector('#settings-mouse-sensitivity');
        if (mouseSensSlider) mouseSensSlider.addEventListener('change', () => this._autoSave());
        this._bindTouchPadSection();

        // Language selector — changing it persists the choice and reloads.
        const langSelect = this.container.querySelector('#settings-language');
        if (langSelect) langSelect.addEventListener('change', () => setLanguage(langSelect.value));

        const powerSaveCheck = this.container.querySelector('#settings-power-save');
        if (powerSaveCheck)
            powerSaveCheck.addEventListener('change', () =>
                this._togglePowerSave(powerSaveCheck.checked),
            );

        const resetBtn = this.container.querySelector('#btn-settings-reset');
        if (resetBtn) resetBtn.addEventListener('click', () => this._resetDefaults());

        const logoutBtn = this.container.querySelector('#btn-settings-logout');
        if (logoutBtn) logoutBtn.addEventListener('click', () => this._logout(logoutBtn));

        const closeBtn = this.container.querySelector('#btn-settings-close');
        if (closeBtn) closeBtn.addEventListener('click', () => this.onClose());
    }

    /**
     * End this browser's session and go back to the PIN page.
     *
     * The reload is not cosmetic: the backend only checks the session cookie
     * when a WebSocket is upgraded, so a stream already running would survive
     * the logout. Reloading drops every open socket and re-enters the app
     * through _checkAuth(), which now finds no session.
     */
    async _logout(btn) {
        if (!(await confirmAction(t('settings.logoutConfirm')))) return;

        btn.disabled = true;
        try {
            await BackendClient.logout();
        } catch (err) {
            // The cookie may be gone anyway (expired, already revoked). Reload
            // regardless: if it is not, the login page is what comes back.
            console.warn('[Settings] Logout request failed:', err);
        }
        // No icon of a link straight to an app outlives the session: neither
        // this tab's mark nor the manifest the worker's cache holds (issue #63).
        endAppIcon();
        await forgetCachedAppLink();
        window.location.replace(window.location.pathname);
    }

    // --- Helpers ---

    esc(text) {
        return escapeHtml(text);
    }
}
