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
 * Fullscreen streaming overlay with WebCodecs video decoding and Canvas rendering.
 *
 * Receives raw H.264 Annex B frames over WebRTC DataChannel from the backend,
 * decodes them via WebCodecs VideoDecoder, and renders to a <canvas> element.
 * Captures keyboard/mouse events and sends them back as JSON over the input DC.
 */
import { WebRtcDataChannel } from '../api/WebRtcDataChannel.js';
import { WebRtcMedia } from '../api/WebRtcMedia.js';
import { DecoderErrorTrail } from '../stream/DecoderErrorTrail.js';
import { StallTest, parseStallTest } from '../stream/StallTest.js';
import { BackendClient } from '../api/BackendClient.js';
import { Toast } from './Toast.js';
import { StatsGraph } from './StatsGraph.js';
import { AudioPipeline } from '../audio/AudioPipeline.js';
import * as streamVolume from '../audio/streamVolume.js';
import { MicUplink, loadMicDevice, micSupported } from '../audio/MicUplink.js';
import { JitterController } from '../stream/JitterController.js';
import { TouchScreenPointer } from '../stream/TouchScreenPointer.js';
import { HostPointer, hostPointerWanted } from '../stream/HostPointer.js';
import { FramePacer, pacerTunables, pacingCapOf } from '../stream/FramePacer.js';
import {
    currentRefreshMilliHz,
    measureRefreshRate,
    onRefreshRateChange,
} from '../util/RefreshRate.js';
import { devicePixelSize } from '../util/StreamResolution.js';
import { hostScreenCaps } from '../util/HostLimit.js';
import { PeriodicStallDetector } from '../stream/PeriodicStallDetector.js';
import { GamepadManager } from '../stream/GamepadManager.js';
import { WHEEL_GESTURE_GAP_MS, WheelInverter, wheelSourceSupport } from '../stream/WheelSource.js';
import { PINCH_GAP_MS, PinchToWheel, chromePinchLog } from '../stream/PinchZoom.js';
import { PadNumberNotice } from '../stream/HostPadNumber.js';
import { HidPassthrough } from '../hid/HidPassthrough.js';
import { GamepadRemapDialog } from './GamepadRemapDialog.js';
import { padKey, padName } from '../stream/gamepadMapping.js';
import { armAudioPlayRetry } from '../util/audioAutoplay.js';
import {
    NO_LOCAL_CANDIDATE,
    NO_LOCAL_UDP,
    endsForNoLocalCandidate,
    endsForNoLocalUdp,
} from '../util/LocalUdp.js';
import {
    NalParser,
    splitNals,
    buildDescription,
    getCodecString,
    getPictureSize,
    toAvcc,
    H264_FALLBACK_CODEC_STRINGS,
    HEVC_FALLBACK_CODEC_STRINGS,
    HEVC_ANNEXB_CODEC_STRINGS,
    CODEC_H264,
    CODEC_HEVC,
    isHevcHdrProfile,
    isChroma444Profile,
} from '../util/Mp4Muxer.js';
import { SliceQpReader } from '../util/SliceQp.js';
import {
    findSequenceHeader,
    buildAv1DecoderConfigs,
    stripNonEssentialObus,
    isAv1HdrProfile,
    CODEC_AV1,
} from '../util/Av1Utils.js';

import {
    IS_TOUCH_DEVICE,
    IS_MOBILE,
    IS_MOBILE_OR_TABLET,
    IS_LOW_MEMORY,
    IS_TV,
    IS_ANDROID,
    IS_APPLE,
    IS_GECKO,
    IS_IOS,
    IS_STANDALONE,
    SUPPORTS_CANVAS_TEARING,
    decoderRidesOutGaps,
    decodesThroughGaps,
    hdrExtTonemapRoute,
    hdrFramesOpaque,
    mwsrGazeWanted,
    mwsrMapWanted,
    MWSR_SPLIT_VIEWS,
    mwsrSplitWanted,
    nextMwsrSplitView,
    noteDecoderCannotRideOut,
    noteDecoderRefusesReferenceRepairs,
    noteHdrFramesOpaque,
    pickAutoEnhancer,
    plainPresenterIsWebGpu,
    supportsDisplayHdr,
    supportsGamingMode,
    lockFreeLookWanted,
    drawsOnDecode,
} from '../util/BrowserDetect.js';
import { Av1Watch, noteAv1Failed, noteAv1Proven, noteHevcFailed } from '../util/CodecAuto.js';
import { hasVideoDecoder } from '../util/NoWebCodecs.js';
import * as RemoteNav from './RemoteNav.js';
import { StreamRemoteMenu } from './StreamRemoteMenu.js';
import { RemotePointer } from '../stream/RemotePointer.js';
import {
    createVideoRenderer,
    geckoPresentsOnPlainWebGl,
    iosPresentsOnPlainWebGl,
    NO_WEBGPU_ALGOS,
    plainPicture,
    presentsOnVsync,
    rendererAfterFailure,
} from '../stream/renderers/createRenderer.js';
import {
    RendererFallback,
    rememberedPlainRenderer,
    rememberPlainRenderer,
} from '../stream/RendererFallback.js';
import { tvPresentsThroughSink, videoSinkCtor } from '../stream/renderers/videoSink.js';
import {
    PipelineDiag,
    MainThreadProbe,
    formatDiag,
    formatMainThread,
} from '../stream/PipelineDiag.js';
import { shouldFlushAtKeyframe } from '../stream/DecodeQueuePolicy.js';
import { queueBrake } from '../stream/DecodeBrake.js';
import { DecodeDelay, DecodeQueueSignal } from '../stream/DecodeQueueSignal.js';
import { DecodeRateGovernor } from '../stream/DecodeRateGovernor.js';
import { SilentDecoderWatch } from '../stream/SilentDecoderWatch.js';
import { ByteRate } from '../stream/ByteRate.js';
import {
    ENHANCER_LADDER,
    EnhancerGovernor,
    ladderRung,
    rendererAlgo,
    rememberedRung,
    rememberRung,
} from '../stream/EnhancerGovernor.js';
import { drawCapFor } from '../stream/RenderPacing.js';
import { ContentAgeProbe } from '../stream/ContentAgeProbe.js';
import { FrameLog } from '../stream/FrameLog.js';
import { latencyHeadline } from '../stream/LatencyHeadline.js';
import {
    AudioStatsSampler,
    findAudioPlayout,
    findStreamAudioInbound,
} from '../stream/AudioStats.js';
import { cropToAnnounced } from '../stream/FrameCrop.js';
import { VsyncGrid } from '../stream/VsyncGrid.js';
import { CadenceStepper, autostepEnabled, stepMemory } from '../stream/CadenceStepper.js';
import { frameMatchesAsked } from '../stream/AutoCeilingMeter.js';
import { LatencyProbe } from '../stream/LatencyProbe.js';
import { InputUplink } from '../stream/InputUplink.js';
import { LINK_STALL_MS, LINK_STALL_PROBE_MS } from '../stream/CrashRelaunch.js';
import { t } from '../i18n/i18n.js';
import { VdGpuApartWatch, takeVdGpuApartNotice } from '../util/vdGpuApartNotice.js';

/** @typedef {import('../types/transport.js').StreamTransport} StreamTransport */
import { escapeHtml } from '../util/escapeHtml.js';
import { hostKeyEvent, swapApplies } from '../util/ShortcutSwap.js';
import { keyMapperFor, normalizeMappings, touchesCmdCtrl } from '../util/KeyMapping.js';
import { shortcutsGridHtml, shortcutsTitle } from '../util/shortcutsHelp.js';
import { Icons } from './icons.js';
import { ShareMenu } from './ShareMenu.js';
import { GuestPresence } from './SharePresence.js';
import { JoinedPeople } from './JoinedPeople.js';
import { idleEndBody, leftStreamText } from './MultiSessionText.js';
import { confirmAction, noticeDialog } from './ConfirmDialog.js';
import { openSupportPage, showSupportButton } from '../util/supportNudge.js';
import { BMC_LOGO } from './bmcLogo.js';
import { COMPACT_BAR_PX, fitStreamBrand, rowLimit } from './streamBrandFit.js';
import {
    gamingHelperLevel,
    FIT_FULL,
    FIT_KEYS,
    FIT_NO_FS_COMBO,
    FIT_NONE,
} from './gamingHelperFit.js';
import {
    barButton,
    placeGamepadButton,
    placeKeyboardButton,
    quitLabelKey,
} from './streamBarButtons.js';
import { canSuspendHost, suspendThroughRunBox } from './suspendHost.js';
import { canSendShortcuts, shortcutMessages, shortcutsHtml } from './hostShortcuts.js';
import { StreamViewKeyboard } from './StreamViewKeyboard.js';
import { StreamViewTouch } from './StreamViewTouch.js';
import { StreamViewTouchPad } from './StreamViewTouchPad.js';
import { StreamViewPen } from './StreamViewPen.js';
import { StreamViewNativeTouch } from './StreamViewNativeTouch.js';
import { StreamViewFullscreen } from './StreamViewFullscreen.js';
import { flushClientLog, refreshClientLog, serverDiag } from '../util/ClientLog.js';
import { scheduleErrorTrail } from '../util/ErrorTrail.js';
import { UltraPlayer, presentMode, ultraPlayerSupported } from '../stream/ultra/UltraPlayer.js';

// Set once the viewer has been told the microphone starts cut.
const MIC_HINT_KEY = 'mw-mic-hint-seen';

/**
 * A phone in portrait: the screen where the stats card, its breakdown open,
 * takes its compact form (_updateOverlay). The width is the one at which the
 * card's rows start to wrap (stream.css, max-width 600px).
 */
const STATS_COMPACT_QUERY = '(max-width: 600px) and (orientation: portrait)';
/** The card's margin to the screen's edge, as in stream.css. */
const STATS_EDGE_PX = 10;
/** The least height of the compact card: its summary, the latency, the graph. */
const STATS_COMPACT_MIN_PX = 160;

function statsCompactHere() {
    return !!window.matchMedia && window.matchMedia(STATS_COMPACT_QUERY).matches;
}

/**
 * Lane name → the i18n key the card already uses for that value. The graph
 * names its lanes with the very words of the rows it plots: two names for one
 * number would read as two measurements.
 */
const GRAPH_LABEL_KEYS = {
    latency: 'statLatency',
    framerate: 'statFramerate',
    bitrate: 'statBitrate',
    loss: 'statGraphLoss',
    avg: 'statGraphAvg',
};

/**
 * Whose mouse pointer the viewer sees, when the host hands the pointer over
 * instead of drawing it into the picture (native host, desktop mode).
 *
 * ── false: the host's exact bitmap ──────────────────────────────────────────
 *
 * Pixel-for-pixel what someone sitting at that machine sees. Faithful, and it
 * covers every pointer an application can invent — a paint program's brush, a
 * game's crosshair. The cost is that it looks foreign: a Windows arrow on a Mac
 * is visibly not the Mac's arrow, and it does not follow the viewer's own
 * accessibility settings (size, colour, contrast).
 *
 * ── true: the viewer's own pointer, restyled ────────────────────────────────
 *
 * The host also names the pointer when it is one of the standard system shapes
 * — arrow, I-beam, resize, hand — and this mode maps that name to the matching
 * CSS keyword. The viewer keeps their native pointer, at their own size and
 * theme, and it still changes shape with whatever is under it: an I-beam over
 * text, a resize arrow on a window edge.
 *
 * The limit is real: an application's custom cursor has no name, so it falls
 * back to the host's bitmap when there is one and to a plain arrow otherwise —
 * except during a drag, which keeps the pointer it started with rather than
 * changing hands halfway (see _pictureCursor).
 *
 * The bitmap path, in either mode, is resized to the scale the picture is drawn
 * at (see _scaledCursorCss). A system pointer cannot be: its size belongs to the
 * viewer's OS, which is rather the point of this mode.
 *
 * Neither is obviously right, which is why this is a switch and not a default.
 * Both are sent on every update, so flipping it needs only a page reload — the
 * host is never told which one the client picked.
 */
const CURSOR_USES_CLIENT_STYLE = false;

/**
 * Keeps "client now − the frame's backendTs" positive for DecodeDelay: the
 * backendTs is the host's steady clock in ms, far ahead of performance.now().
 * Only the excess over the minimum is read, so the shift cancels.
 */
const E2E_SHIFT = 2 ** 32;

/**
 * Frames per refresh a native host under cadence=deadline may send a canvas
 * that tears (VsyncGrid budgetFps) — the bench switch `mw_vsyncgrid_budget`,
 * 1 without it.
 */
function vsyncGridBudget() {
    try {
        const v = Number(localStorage.getItem('mw_vsyncgrid_budget'));
        return v > 0 && v <= 8 ? v : 1;
    } catch {
        return 1;
    }
}

/**
 * How wide the host's pointer should end up on a phone, in CSS pixels.
 *
 * A touch screen has no pointer of its own, so there the host draws the pointer
 * into the picture — and a picture 1920 pixels wide shown across a 390-pixel
 * phone shrinks a 32-pixel arrow to six. Six pixels is not a pointer, it is a
 * speck, and finding it is the oldest complaint about streaming to a phone.
 *
 * So the phone asks for a size instead of accepting the one it gets. This is
 * that size — the longer side of the pointer's actual ink, not of the 32-pixel
 * canvas Windows pads it into — and it was measured rather than reasoned: 28
 * was the first guess and it read as oversized on a real iPhone, a pointer that
 * covered what it was aiming at; 18 read right while the host still sized the
 * canvas, which put the arrow's ink at about 14, and became oversized again the
 * day the host started sizing the ink itself. So 14 it is, in ink. It is a
 * target and not a floor — the host will not shrink a pointer that is already
 * bigger, so zooming in walks the magnification back down to 1 on its own, and
 * past that the pointer is simply its real size.
 *
 * Phones only. A tablet's picture is large enough that the real pointer reads
 * fine, and blowing it up there would look like a bug.
 */
const PHONE_CURSOR_CSS_PX = 14;

/**
 * Phones and tablets: draw the pointer HERE, as an image moved from the finger,
 * instead of having the host composite it into the picture.
 *
 * A composited pointer is part of the video: it moves at the stream's rate and
 * arrives with the stream's latency, which on a slow host is a pointer that
 * trails the finger by a beat and steps rather than glides. Drawn here, it
 * moves the instant the finger does, exactly like the CSS cursor a desktop
 * client gets — the host only ever sends the shape, and its position ONCE,
 * to say where the pointer starts. It is never corrected from the host after
 * that: the finger sends absolute positions, so the host's pointer is
 * wherever the drawing is, and a word from the host can only be late (a
 * round trip old) or wrong — Desktop Duplication reported "hidden, at 0,0"
 * for the whole of a title-bar drag (17/09/2026), and a correction taken
 * from it sent the drawing, then the host's pointer and the window under it,
 * into the corner. False is the previous behaviour.
 */
const MOBILE_CURSOR_CLIENT_DRAWN = true;

/**
 * How long the mouse-gaming-mode reminder stays over the picture before it
 * fades — about the time the shortcuts slide gets at launch, long enough to
 * read four keys and a verb.
 */
const GAMING_HINT_SHOW_MS = 5000;

/**
 * How long a stream whose <video> the browser would not start waits for the
 * tap or click that starts it (webrtc-media). Past it, the stream goes on as
 * one that showed no video: a page left alone does not hold the host's
 * session, its encoder or a seat for ever.
 */
export const PLAY_WAIT_CAP_MS = 60000;

/** The no-video watchdog: a connected stream that showed nothing by then. */
const NO_VIDEO_MS = 15000;

/**
 * How long to wait for the host's first position before placing the pointer
 * in the middle of the picture anyway. A host that predates `cursorpos` sends
 * the shape and nothing else; without this the phone would have no pointer at
 * all against it — worse than one that starts in the wrong place and is then
 * only moved by the finger.
 */
const CLIENT_CURSOR_SEED_MS = 1000;

/**
 * The acceleration of the pointer we steer ourselves, as a function of finger
 * speed in CSS pixels per millisecond: the gain rises from 1 towards
 * CLIENT_CURSOR_ACCEL_MAX, reaching about two thirds of the way there at
 * CLIENT_CURSOR_ACCEL_SPEED. It stands in for the host's own "enhance pointer
 * precision", which a relative delta used to pick up and an absolute position
 * never does — without it a flick of the finger crossed a fraction of the
 * picture and the pointer read as slow.
 */
const CLIENT_CURSOR_ACCEL_MAX = 3;
const CLIENT_CURSOR_ACCEL_SPEED = 1.0;

/**
 * The ordinary arrow, for a host that says "there is a pointer" without having
 * shown it yet (see _pictureCursor) — a desktop client draws `default` there,
 * an image needs an image. Hotspot at the tip, top-left; ink 12×19.
 */
/**
 * How long after the viewer's own pointer moved a shape report from the host
 * still counts as an answer to that move. A round trip plus the host's own
 * cadence, with room to spare: shorter than this and a shape asked for by a
 * slow, deliberate move would be held back until the next one.
 */
const CLIENT_POINTER_FRESH_MS = 500;

const CLIENT_CURSOR_ARROW_SVG =
    'data:image/svg+xml;utf8,' +
    encodeURIComponent(
        '<svg xmlns="http://www.w3.org/2000/svg" width="12" height="19" viewBox="0 0 12 19">' +
            '<path d="M0.5 0.5v16.4l4.1-3.6 2.6 5.4 2.6-1.2-2.6-5.3h5.3z" fill="#000" stroke="#fff"/>' +
            '</svg>',
    );

/**
 * How often the native host must keep sending frames while nothing at all moves
 * on its screen — a floor in frames per second, asked for by the client. 0 means
 * "nothing in particular", and leaves the host its own.
 *
 * ── Why desktop mode asks for nothing ───────────────────────────────────────
 *
 * Because the host already reacts on its own, sooner than any floor could.
 * Desktop Duplication does not sample: AcquireNextFrame blocks inside Windows
 * and returns when the desktop is genuinely presented — 0.06 ms later, stamped
 * with the present's own clock. Anything changing on screen is therefore a
 * frame immediately, and the host then re-encodes that picture for a second at
 * six times the budget until it stops improving (its refinement burst).
 *
 * A floor on top of that would only carry on at the ordinary budget, after the
 * burst has already decided there was nothing left to add. So desktop mode says
 * 0, and the host keeps its own liveness floor — which is where a number that
 * depends on the capture technology belongs. If a platform ever lands whose
 * damage signal is less exact than DXGI's, that floor rises over there and no
 * client has to learn about it.
 *
 * ── Why gaming mode asks for 30 ─────────────────────────────────────────────
 *
 * There the pointer is drawn INTO the picture, so frames are the only channel
 * anything reaches the viewer through — and a still screen does not mean an
 * idle session, it means a paused game, a menu, a loading screen. A picture
 * refreshing twice a second under a hand that is moving reads as a connection
 * that dropped. The host clamps this to the frame rate the viewer chose, so
 * someone who set 20 fps still gets 20.
 *
 * A phone or tablet never reaches it: gaming mode is forced off on a touch
 * device (see the constructor), so they always ask for nothing — which is also
 * what a metered link and a battery would have asked for.
 */
const FRAME_FLOOR_GAMING_FPS = 30;

// Which MultiSeat hosts have already had their input notice this page, by uuid.
//
// Module-level on purpose: a quality change builds a *new* StreamView and
// retires the old one, and the notice is about the host, not about the view
// showing it. Per-instance, every degradation would re-pop it.
//
// Keyed rather than a single flag because the rights it talks about are granted
// per seat: having dismissed it on one MultiSeat machine says nothing about the
// next one, whose seats hand out their own permissions.
const multiSeatNoticeShown = new Set();

/** localStorage flag muting the MultiSeat input notice for one host. */
const multiSeatMuteKey = (uuid) => `mw_multiseat_input_notice:${uuid}`;

/**
 * What the application's own header says about this machine, read back out of
 * it rather than fetched again.
 *
 * The stream covers the shell completely, so the two things the header answers
 * at a glance — WHICH machine this is and which version it runs — stop being
 * answerable for as long as a session lasts, which is exactly the time somebody
 * with three machines is most likely to wonder. The stream's own bar has an
 * empty left half; this is what goes in it.
 *
 * Read from the shell's DOM on purpose. These strings are already on screen
 * (app.js writes both from /api/health), so this keeps one source of truth, no
 * second request, and no way for the two bars to disagree. Empty is a perfectly
 * good answer: the version has not arrived yet, or this browser was never told
 * the machine's name — the bar then simply carries less.
 */
function shellIdentity() {
    const read = (selector) => document.querySelector(selector)?.textContent?.trim() || '';
    return {
        name: read('.app-header #instance-menu .instance-name'),
        version: read('.app-header .version'),
    };
}

/**
 * Workaround for Chrome GPU compositor bug on Windows: the first HEVC
 * VideoFrame drawn to a Canvas2D via drawImage(VideoFrame) reads the NV12
 * UV plane from uninitialized GPU memory, producing a green image.
 *
 * Two-part fix:
 *   1. ALWAYS use createImageBitmap() for rendering (never drawImage with
 *      a VideoFrame directly).  This routes through the RGBA bitmap path
 *      which does not hit the buggy YUV compositor pipeline.
 *   2. For the first few NV12 frames, call frame.copyTo() before
 *      createImageBitmap() to force a low-level D3D11 GPU readback that
 *      fully reads both Y and UV planes into CPU memory.  This ensures
 *      the GPU texture data is fully resident before createImageBitmap
 *      reads it — some Windows GPU/driver combinations also have issues
 *      with createImageBitmap(VideoFrame) on NV12 HEVC textures.
 *
 * Alt-Tab (GPU context loss/restore) also fixes the green image — confirming
 * it's a compositor/driver initialization issue, not a decode problem.
 */

// Detached capture element that keeps the OS soft keyboard open while the view
// owning the focused one is torn down and replaced. Module-scoped: it belongs
// to no StreamView, which is exactly what makes it survive the swap.
// See StreamView.bridgeSoftKeyboard().
let kbdBridgeEl = null;
let kbdBridgeTimer = null;

/**
 * Sliding window statistics tracker.
 * Maintains a fixed-duration window of samples and provides min/max/avg.
 */
class SlidingStats {
    constructor(windowMs = 5000) {
        this._windowMs = windowMs;
        this._samples = []; // [{ time, value }]
    }

    addSample(value) {
        this._samples.push({ time: performance.now(), value });
        this._prune();
    }

    get count() {
        this._prune();
        return this._samples.length;
    }

    get min() {
        this._prune();
        if (this._samples.length === 0) return 0;
        let m = Infinity;
        for (const s of this._samples) {
            if (s.value < m) m = s.value;
        }
        return m;
    }

    get max() {
        this._prune();
        if (this._samples.length === 0) return 0;
        let m = -Infinity;
        for (const s of this._samples) {
            if (s.value > m) m = s.value;
        }
        return m;
    }

    get avg() {
        this._prune();
        if (this._samples.length === 0) return 0;
        let sum = 0;
        for (const s of this._samples) {
            sum += s.value;
        }
        return sum / this._samples.length;
    }

    /**
     * Value below which a fraction `p` of the window's samples fall — the p99
     * is the frame the viewer felt, which the average hides. A few hundred
     * samples at most, so the sort is nothing.
     */
    percentile(p) {
        this._prune();
        const n = this._samples.length;
        if (n === 0) return 0;
        const values = this._samples.map((s) => s.value).sort((a, b) => a - b);
        return values[Math.min(n - 1, Math.max(0, Math.ceil(p * n) - 1))];
    }

    _prune() {
        const cutoff = performance.now() - this._windowMs;
        this._samples = this._samples.filter((s) => s.time > cutoff);
    }
}

/**
 * The stream <video>'s poster: one transparent pixel. Without one, Android's
 * WebView draws its own grey "play" picture over a <video> that has no frame
 * yet — a huge blurred one behind the startup steps on a TV (Mi TV, 03/10/2026).
 */
export const BLANK_POSTER =
    'data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7';

/** The keys a remote's arrows arrive as, and the way each steers the pointer. */
const REMOTE_POINTER_DIRS = {
    ArrowUp: 'up',
    ArrowDown: 'down',
    ArrowLeft: 'left',
    ArrowRight: 'right',
};

/**
 * True for a mouse event the browser made up after a touch (Chromium says so
 * in sourceCapabilities). The touch handlers have already acted on that tap.
 * @param {MouseEvent & {sourceCapabilities?: {firesTouchEvents?: boolean}}} e
 */
export function firedByTouch(e) {
    return !!(e && e.sourceCapabilities && e.sourceCapabilities.firesTouchEvents);
}

/**
 * The split screen's button: which view, never which side the grid is on.
 * A lab control, in English like the debug menu.
 * @param {string} view BrowserDetect.MWSR_SPLIT_VIEWS
 * @returns {string}
 */
export function mwsrSplitLabel(view) {
    const n = MWSR_SPLIT_VIEWS.indexOf(view) + 1;
    const what = {
        'centre-twice': 'centre ×2',
        'left-twice': 'left half ×2',
        halves: 'left | right',
    };
    return `Split ${n}/${MWSR_SPLIT_VIEWS.length} · ${what[view]}`;
}

/**
 * How long before "visibilitychange hidden" a decoder error is still iOS
 * taking the decoder back: on an iPhone it often comes first, 44 to 107 ms
 * ahead of the event (Safari 26.5, 11/11, two spells of three).
 */
export const IOS_ERROR_BEFORE_HIDDEN_MS = 300;

export class StreamView {
    constructor(
        container,
        signalingUrl,
        host,
        videoCodec,
        gamingMode = true,
        upnpEnabled = true,
        upnpAvailable = true,
        transport = 'webrtc',
        transportMode = undefined,
        isRemote = false,
        showPerformanceStats = false,
        touchSensitivity = 2.0,
        tearing = false,
        videoWorker = 'auto',
        videoEnhancement = 'off',
        videoEnhancementAlgo = 'auto',
        yuv444 = false,
        hdrEnabled = false,
        touchScreen = false,
        audioTimeStretch = true,
        opts = {},
    ) {
        this.container = container;
        // ── Standby mode (seamless quality switching) ───────────────────────
        // A standby view connects, decodes and renders HIDDEN and MUTED next to
        // the live one; input/wake-lock/overlays stay off until activate() flips
        // it to the visible, controlling view (called on its first frame).
        this._standby = opts.standby === true;
        // "Quit the app when the stream stops" (settings). Off by default: on a
        // host whose app outlives the stream, Stop only disconnects, as in
        // Moonlight, and the app's card offers to resume or quit it.
        this._quitAppOnStop = opts.quitAppOnStop === true;
        // "Start streams in fullscreen" (settings) — see _applyFullscreenOnStart.
        this._fullscreenOnStart = opts.fullscreenOnStart === true;
        // "Hide the full-screen handle" (settings, phones and tablets) — see
        // _mountFsHandle. A three-finger tap still brings the header down.
        this._hideFsHandle = opts.hideFsHandle === true;
        // "Hide the header" (settings, off by default): out of fullscreen the
        // picture then fills the page — see _winBarWanted.
        this._hideHeader = opts.hideHeader === true;
        // Backend stream slot this view runs on (0 = /ws ports, 1 = /ws1) and
        // the uniqueid it launched with — quit() scopes its /quit with them so
        // retiring one leg of a dual stream never cancels the other.
        this._sessionSlot = typeof opts.sessionSlot === 'number' ? opts.sessionSlot : 0;
        this._slotUniqueId = opts.slotUniqueId || null;
        // What the host knows this stream by (/start's stream_id): the page
        // asks it how the stream ended once the link goes (_handOffLinkLoss).
        this.streamId = typeof opts.streamId === 'string' ? opts.streamId : '';
        // ── Player mode (invited guest) ─────────────────────────────────────
        // A player's view is the same stream pipeline with the owner's controls
        // taken away: Stop becomes Leave (their leaving must not end the game),
        // there is no Share menu and no seamless quality switch — changing
        // resolution means leaving and rejoining.
        this._playerMode = opts.playerMode === true;
        // A device that joined another device's stream (multi_session_enabled,
        // issue #68) sits on a guest's seat — it leaves, never stops — and has
        // the owner's bar and its own settings otherwise. _guestUi: an
        // invitation's guest, with only what its join screen gave it.
        this._joined = this._playerMode && opts.joined === true;
        this._guestUi = this._playerMode && !this._joined;
        // ── A TV on plain HTTP (issue #42) ──────────────────────────────────
        // Signed in by the code it showed, never paired with a PIN: no browser
        // key, so no MW-BIND (the host sends it an unsigned offer). It shares
        // nothing, and it never shows the support button.
        this._plainHttp = opts.plainHttp === true;
        this._shareToken = opts.shareToken || null;
        // The host codes PyroWave, this browser's codec for a wired LAN
        // (/start's ultra_codec): this page decodes it on its own thread
        // (_ultraMode).
        this._ultraAsked = opts.ultraCodec === 'pyrowave';
        // A guest gets SGSR1 with a promise attached: it is dropped for good if
        // it costs more than 8ms per frame, measured after a 10s warm-up. The
        // owner's adaptive ladder (a share of their own frame budget) would make
        // the answer depend on the visitor's link instead of on the GPU.
        this._enhancerProfile = this._guestUi
            ? { fixedBudgetMs: 8, warmupMs: 10000, noRecovery: true }
            : {};
        /** Called when the owner ended the shared session (backend notice). */
        this.onSessionEnded = opts.onSessionEnded || null;
        this._shareMenu = null;
        /** @type {GuestPresence|null} a guest's header count (issue #47) */
        this._presence = null;
        /** @type {JoinedPeople|null} a stream owner's People button (issue #68) */
        this._joinedPeople = null;
        this._shareExitOverlay = null;
        this._stallPopinOverlay = null;
        // A TV remote's menu (long press of OK), the press being held for it,
        // and when it last closed (see handleKeyUp).
        this._remoteMenu = null;
        this._okHold = null;
        this._remoteMenuClosedAt = 0;
        this._okHoldEndedAt = 0;
        // The menu's "Mouse": a remote's arrows steer the host's pointer and OK
        // clicks (RemotePointer). Remembered by the device.
        this._remotePointerOn = StreamView.readRemotePointerPref();
        /** @type {RemotePointer|null} */
        this._remotePointer = null;
        // Who keeps the pads from reaching the host: the remap dialog, the
        // remote's menu. Either may close while the other is still up.
        this._padHolds = new Set();
        // Audio time-stretch (WSOLA) — server-controlled kill switch.
        this._audioTimeStretch = audioTimeStretch !== false;
        // Mobile only: direct touch-screen input (absolute finger position) in
        // place of the relative trackpad model. Off by default — but always on
        // a TV: there the "touch" is the browser's own cursor (TV Bro, TCL)
        // tapping where it points, and the trackpad model clicked wherever the
        // host's pointer already was instead (03/10/2026, a Mi TV).
        this._touchScreen = touchScreen === true || IS_TV;
        // There the finger is the pointer, and the host's is hidden (issue
        // #61). Not on a TV: its remote steers the host's pointer and needs it.
        this._touchScreenPointer = new TouchScreenPointer(this._touchScreen && !IS_TV);
        // Native touch (issue #70): the fingers go to the host as touch, once
        // it says it takes touch (StreamViewNativeTouch.js). Touch Screen Mode
        // above stays on under it, for a host that takes none. Never on a TV.
        this._nativeTouch = opts.nativeTouch === true && !IS_TV;
        this._touchSupported = false;
        /** @type {import('../stream/TouchInput.js').NativeTouches | null} */
        this._nativeTouches = null;
        // Its Zoom button: on, the fingers zoom the picture here instead.
        this._nativeZoom = false;
        /** @type {HTMLButtonElement | null} */
        this._nativeZoomBtn = null;
        /** @type {Set<number>} */
        this._zoomFingers = new Set();
        /** @type {{ count: number, cx: number, cy: number, dist: number } | null} */
        this._zoomPrev = null;
        // iOS/iPadOS never grants the pointer lock: there a refusal is final,
        // and the mouse turns to relative look (A23). Elsewhere a refusal is
        // a moment (Chrome right after Escape), and the next click asks again.
        this._lockFreeLook = lockFreeLookWanted(IS_IOS);
        this._lockRefusalFinal = IS_IOS;
        // Where the refusal is final, it is known before any click
        // (IPADPRE = A, 26/11/2026): the first moves are lock-free look, and
        // the edge turns work from the start. The first click is still
        // the "click to capture": it is kept from the game, and it asks once
        // (_lockRefusalKnown). The button it pressed is let go the same way.
        this._captureClickOwed = false;
        this._captureDownKept = false;
        // A TV's taps come from its browser's cursor: one off the picture is
        // ignored (_tvTapOffPicture), not pinned to the nearest edge.
        this._tvCursor = IS_TV;
        // YUV 4:4:4 chroma negotiated by the backend (vs default 4:2:0). Used
        // only to annotate the codec in the stats overlay.
        this._yuv444 = yuv444 === true;
        // ... and, when it was asked for and not obtained, why not, in a few
        // words. A refused 4:4:4 used to look exactly like a 4:2:0 nobody asked
        // for: same overlay, same codec name, no notice anywhere.
        this._yuv444Declined = opts.chroma444Declined || null;
        // The codec was « Auto »'s to choose (util/CodecAuto.js): said in the overlay.
        this._codecAuto = opts.codecAuto === true;
        // HDR mode requested by the user. Actual HDR depends on both the
        // user's preference and Sunshine's negotiated format (HEVC Main10 /
        // AV1 10-bit). _hdrNegotiated is set after codec detection.
        this._hdrEnabled = hdrEnabled === true;
        this._hdrNegotiated = false;
        // Allow tearing: when true, VSync pacing is disabled — the canvas 2D
        // context is created with desynchronized=true and frames are presented
        // as soon as they are decoded (lower latency, possible tearing) on
        // transports that render through the canvas (DataChannel / WSS).
        // Only effective on Chromium desktop; ignored elsewhere.
        this._tearing = tearing === true;
        this.signalingUrl = signalingUrl;
        this.host = host;
        this.videoCodec = videoCodec || 'auto';
        this._transport = transport;
        this._transportMode = transportMode || transport;
        this._gamingMode = gamingMode;
        // Force gaming mode off where there is no mouse to capture (a phone, a
        // tablet without a trackpad). A touchscreen PC with one keeps it.
        if (!supportsGamingMode()) {
            this._gamingMode = false;
        }
        this._upnpEnabled = upnpEnabled;
        this._upnpAvailable = upnpAvailable;
        this._isRemote = isRemote;
        this._showPerfStats = showPerformanceStats;

        // ── OffscreenCanvas video worker ────────────────────────────────────
        // Moves WebCodecs decode + canvas rendering off the main UI thread.
        // Controlled by the "Decode on worker thread" setting, a tri-state.
        // The setting is hidden from the UI (kept as a debug override); the
        // effective default is 'auto', which means OFF:
        //   'auto' (default) → OFF everywhere. Measured 03/09/2026 against
        //     moonlight-qt: on macOS Chrome the worker cost a constant 22.8 ms
        //     between the frame's arrival on the main thread and decode() (the
        //     whole gap to moonlight-qt), and 10 ms of render instead of 4; on
        //     Windows it cost nothing but bought nothing either (0.1 ms handoff
        //     both ways). The main-thread pipeline also gets the desynchronized
        //     Canvas2D context, which the worker's OffscreenCanvas cannot use.
        //   'on' → explicit opt-in, kept for the case where the UI thread is
        //     too busy to decode (not seen yet). 'off' (or a legacy boolean)
        //     → explicit off.
        // Never used for the native RTP media transport (the browser renders the
        // <video> directly). Falls back to the main-thread pipeline automatically
        // if the worker cannot start.
        const workerMode =
            videoWorker === true ? 'on' : videoWorker === false ? 'off' : videoWorker || 'auto';
        const workerWanted = workerMode === 'on';
        this._useWorker = false;
        try {
            this._useWorker =
                workerWanted &&
                !this._ultraAsked &&
                !this._hdrEnabled &&
                transport !== 'webrtc-media' &&
                typeof Worker !== 'undefined' &&
                typeof OffscreenCanvas !== 'undefined' &&
                typeof HTMLCanvasElement !== 'undefined' &&
                typeof HTMLCanvasElement.prototype.transferControlToOffscreen === 'function';
        } catch (e) {
            this._useWorker = false;
        }
        this._videoWorker = null;
        // Renderer selection for the canvas path (DC/WSS; webrtc-media uses <video>).
        // Canvas2D is the default renderer; WebGPU is used only when something
        // needs its shaders: the Enhancer (SGSR/FSR1) or the HDR paths (tone-map
        // and the rgba16float canvas). Measured 03/09/2026 on the same stream:
        // the WebGPU pass-through cost 4 ms of render on Windows and 10 ms on
        // macOS (an onSubmittedWorkDone round trip to the GPU process, a p99 of
        // one full vsync), held the decoder's VideoFrames longer, and has no
        // equivalent of the desynchronized hint that lets Canvas2D bypass the
        // compositor. Canvas2D drew the same frames in 0.2–0.6 ms with zero
        // drops. createVideoRenderer still falls back to Canvas2D when WebGPU
        // is unavailable. Forwarded to the worker too (no localStorage there).
        //
        // The menu (debug builds) offers each upscaler in two flavours: on
        // WebGPU ('sgsr', 'nis', 'fsr1', 'mwsr') and on WebGL2 ('gl-sgsr',
        // 'gl-nis', 'gl-fsr1', 'gl-mwsr'), plus 'smooth2d' (Canvas2D
        // resampling at display size). None of the latter ask for WebGPU;
        // createVideoRenderer routes them. 'mwsr' is MoonlightWeb's own
        // (docs/design/upscaler-mwsr.md), the one 'auto' takes since v0.4.1.
        //
        // The production matrix ('auto' being the only value a release build
        // ever saves; decided 03/09/2026, MWSR in it since Bruno's 24/10/2026
        // on his device classes of 22/10, pickAutoEnhancer):
        //   SDR  Off  → Canvas2D            Auto → MWSR WebGL2 (PC, Mac,
        //             (WebGPU on an               Snapdragon, other phones)
        //              entry-level Mali)           MWSR WebGPU (iPhone, iPad)
        //                                          none (entry-level Mali)
        //   HDR  Off  → WebGPU              Auto → MWSR WebGPU
        // In SDR the WebGL2 flavour won the click-to-photon runs in a window
        // and keeps no WebGPU device alive, except on WebKit, whose WebGL2
        // upload costs milliseconds of main thread per frame; in HDR WebGPU
        // is the one renderer with an HDR surface, so everything moves there.
        // Display HDR capability — main thread only (matchMedia doesn't exist in
        // workers) and evaluated once at stream start (renderers can't hot-swap);
        // reflects the OS toggle too (Windows "HDR off" → matches false).
        const displayHdr = supportsDisplayHdr();
        this._displayHdr = displayHdr;
        const hdr = hdrEnabled === true;
        let algo = 'off'; // no upscaler
        let wantWebGpu = hdr; // every HDR path renders on WebGPU
        // Debug menu: the two plain presenters, chosen by hand to be measured
        // against the upscalers. 'canvas2d' is the SDR 'off' path whatever the
        // HDR setting (an SDR canvas: the browser tone-maps on import);
        // 'video' is the <video> sink, in SDR too.
        let forceCanvas2d = false;
        let forceVideo = false;
        // The debug menu's mwsr 2 and 3 ('mwsr-db', 'mwsr-dbq'): mwsr on
        // WebGPU with the deblocking of DeblockShader.js before it, at a fixed
        // strength or one per frame from its QP. Never 'auto', never a release
        // build (SettingsView keeps the menu to debug builds).
        let mwsrDeblock = null;
        if (videoEnhancement === 'on') {
            let sel = videoEnhancementAlgo || 'auto';
            if (sel === 'canvas2d') {
                forceCanvas2d = true;
                sel = 'off';
            } else if (sel === 'video') {
                forceVideo = true;
                sel = 'off';
            } else if (sel === 'mwsr-db' || sel === 'mwsr-dbq') {
                mwsrDeblock = sel === 'mwsr-db' ? 'fixed' : 'qp';
                sel = 'mwsr';
            }
            if (sel === 'auto') {
                // MWSR in the flavour this device class runs best, none on an
                // entry-level Mali (pickAutoEnhancer).
                //
                // A device of a gigabyte or less gets none: 'auto' is the
                // platform's call, and on that GPU class the answer is no. A
                // Mi TV's Mali-G31 (1.4 GB, 01/10/2026) lost its WebGL context
                // to SGSR, and presents no more than ~27 plain 720p frames a
                // second to begin with — a pass on top only costs frames.
                if (IS_LOW_MEMORY) {
                    console.log('[StreamView] Enhancer: none on a low-memory device');
                    sel = 'off';
                } else if (IS_TV && !hdr) {
                    // Its <video> presents every frame, a canvas a third fewer
                    // and a shader pass fewer still (see the TV sink below).
                    console.log(
                        '[StreamView] Enhancer: none on a TV — its <video> shows every frame',
                    );
                    sel = 'off';
                } else {
                    sel = pickAutoEnhancer({ hdr });
                    if (sel === 'off') {
                        console.log('[StreamView] Enhancer: none on an entry-level Mali');
                    }
                }
            }
            // HDR has no WebGL2 or Canvas2D presentation in Chrome (no HDR
            // surface for either), so with HDR on every upscaler runs in its
            // WebGPU flavour — the same algorithm, on the renderer that can
            // present the result. Smooth2D has no shader to move: it becomes
            // the plain WebGPU blit.
            if (hdr && NO_WEBGPU_ALGOS.includes(sel)) {
                const toGpu = {
                    'gl-sgsr': 'sgsr',
                    'gl-nis': 'nis',
                    'gl-fsr1': 'fsr1',
                    'gl-mwsr': 'mwsr',
                    // the quality mode's pass is not proven on an HDR
                    // picture: the kernel alone
                    'gl-mwsr-q': 'mwsr',
                };
                const moved = toGpu[sel] || 'off';
                console.log('[StreamView] HDR: enhancer ' + sel + ' → ' + moved + ' on WebGPU');
                sel = moved;
            }
            if (sel === 'off') {
                // Nothing to upscale with: HDR alone decides the renderer.
            } else if (NO_WEBGPU_ALGOS.includes(sel)) {
                wantWebGpu = false;
                algo = sel;
            } else {
                wantWebGpu = true;
                // (an HDR stream keeps the kernel alone, as above)
                if (sel === 'mwsr-q' && hdr) sel = 'mwsr';
                algo =
                    sel === 'nis' || sel === 'fsr1' || sel === 'mwsr' || sel === 'mwsr-q'
                        ? sel
                        : 'sgsr';
            }
        }
        // An entry-level Mali presents on WebGPU with no pass as well, the
        // Enhancer on or off (plainPresenterIsWebGpu); not on a TV, whose
        // <video> sink presents every frame, nor on a device of a gigabyte or
        // less, where no bench has seen it.
        if (
            algo === 'off' &&
            !wantWebGpu &&
            !forceCanvas2d &&
            !IS_TV &&
            !IS_LOW_MEMORY &&
            plainPresenterIsWebGpu()
        ) {
            console.log('[StreamView] Presenter: WebGPU on an entry-level Mali');
            wantWebGpu = true;
        }
        // Whether the user enabled the Enhancer (used to flag it OFF in the overlay
        // when the stream lands on webrtc-media, where it can't be applied).
        this._videoEnhancementRequested =
            videoEnhancement === 'on' && !forceCanvas2d && !forceVideo;
        if (forceCanvas2d) wantWebGpu = false;
        this._wantWebGpu = wantWebGpu;
        // Dev override (no UI): also force the Canvas2D path for comparison.
        let devCanvas2d = false;
        try {
            devCanvas2d = localStorage.getItem('mw_force_2d') === '1';
            if (devCanvas2d) this._wantWebGpu = false;
        } catch (e) {}

        // A TV presents through the <video> sink, fed on decode: see
        // tvPresentsThroughSink. DataChannel/WSS only, as every sink (below).
        const tvSink = tvPresentsThroughSink({ tv: IS_TV, hdr, algo, forceCanvas2d, devCanvas2d });

        // HDR routing (DataChannel/WSS only). Two things decide it: whether the
        // user asked for the Enhancer, and what this browser gives us to work
        // with. The Enhancer needs the frames in the shader pipeline, which the
        // <video> sink bypasses — so the sink (true HDR, no shader) wins when no
        // enhancer was asked for, and a tone-map (HDR→SDR on the canvas, shaders
        // intact) takes over when one was, or when there is no sink here.
        //
        // The tone-map itself comes in two feeds. The readback one (frame.copyTo)
        // gets the raw PQ planes, but copyTo only works on software-decoded
        // frames and Chrome has a software decoder for AV1 (dav1d), not HEVC.
        // The external-texture one works on any codec, but only on a browser
        // that does NOT tone-map on import (WebKit, which hands back raw PQ —
        // that is the washed-out grey iOS picture this path fixes).
        //
        // The outcomes:
        //  - enhancer off + HDR display + a sink → 'sink': the <video> element
        //    presents the frames natively. Hardware decode, true HDR.
        //  - HDR display + AV1 → 'linear': rgba16float canvas in extended
        //    tone-mapping mode, PQ → scene light, 1.0 = reference white; the
        //    enhancer runs in HDR on the float intermediates. True HDR.
        //  - SDR display + AV1 → 'tonemap': ACES HDR→SDR in the renderer's
        //    Pass 0 from the readback, then the enhancer on an SDR canvas.
        //  - WebKit, any codec → 'tonemap-ext': the same ACES Pass 0, fed by
        //    importExternalTexture instead. Enhancer intact.
        //  - anything else → 'browser': plain blit, the browser's own tone-map
        //    on import. The least good picture, and the only one left.
        // A browser seen handing its AV1 HDR frames opaque has no readback
        // (hdrFramesOpaque, found on the first frame: _relaunchWithoutReadback).
        // Dev: mw_hdr_tonemap = '1' forces 'tonemap' on an HDR display (to
        // compare), '0' disables the readback altogether; mw_hdr_ext_tonemap
        // '1'/'0' forces or disables the external-texture tone-map.
        let hdrMode = 'none';
        if ((forceVideo || tvSink) && transport !== 'webrtc-media') {
            hdrMode = videoSinkCtor() ? 'sink' : 'none';
        } else if (forceCanvas2d) {
            hdrMode = hdr ? 'browser' : 'none';
        } else if (hdr && transport !== 'webrtc-media') {
            let readback = videoCodec === 'av1' && !!navigator.gpu;
            let forceTonemap = false;
            try {
                const dev = localStorage.getItem('mw_hdr_tonemap');
                if (dev === '1') forceTonemap = true;
                else if (dev === '0') readback = false;
            } catch (e) {}
            if (readback && hdrFramesOpaque()) {
                readback = false;
                console.log(
                    '[StreamView] HDR: this browser hands its AV1 HDR frames opaque — no readback',
                );
            }
            const extTonemap = hdrExtTonemapRoute();
            // A sink only earns its keep on an HDR display: on an SDR one it
            // presents the same tone-mapped picture with no enhancer left.
            const sinkHdr = displayHdr && !!videoSinkCtor();
            if (readback && (forceTonemap || !displayHdr)) hdrMode = 'tonemap';
            else if (algo === 'off' && sinkHdr) hdrMode = 'sink';
            else if (readback) hdrMode = 'linear';
            else if (extTonemap) hdrMode = 'tonemap-ext';
            else if (sinkHdr) hdrMode = 'sink';
            else hdrMode = 'browser';
        }
        this._hdrMode = hdrMode;
        this._hdrTonemap = hdrMode === 'tonemap';
        this._hdrLinear = hdrMode === 'linear';
        // Same ACES tone-map, fed by the external texture instead of a readback:
        // no software decoder needed, so the enhancer survives on any codec.
        this._hdrExtTonemap = hdrMode === 'tonemap-ext';
        this._useVideoSink = hdrMode === 'sink';
        // The TV's sink (above), fed on decode (startRenderLoop) and on the main
        // thread: a <video> is a DOM element the video worker cannot reach.
        this._tvSink = tvSink && this._useVideoSink;
        if (this._tvSink && this._useWorker) {
            console.log('[StreamView] TV: <video> sink on the main thread, not the video worker');
            this._useWorker = false;
        }
        // Either readback path: the decoder must be software (see configureDecoder).
        this._hdrYuv = this._hdrTonemap || this._hdrLinear;
        // The <video> sink has no shader stage: an enhancer asked for there is
        // dropped, and said so, rather than silently swapped for a tone-map that
        // would throw the HDR away.
        this._enhancerBlockedByHdr = false;
        this._forceVideoSink = forceVideo || this._tvSink;
        if (hdrMode === 'sink' && algo !== 'off') {
            console.log(
                '[StreamView] HDR: ' +
                    videoCodec +
                    ' has no software decode here — <video> sink, enhancer ' +
                    algo +
                    ' off',
            );
            this._enhancerBlockedByHdr = true;
            algo = 'off';
        } else if (hdrMode === 'tonemap-ext') {
            console.log(
                '[StreamView] HDR: this browser does not tone-map on import — ' +
                    'ACES from the external texture, enhancer ' +
                    algo,
            );
        } else if (hdrMode === 'browser') {
            console.warn(
                '[StreamView] HDR: ' +
                    (forceCanvas2d
                        ? 'Canvas2D forced'
                        : videoCodec + ' has no software decode here and the display is SDR') +
                    ' — the browser tone-maps on import',
            );
        }
        this._videoEnhancementAlgo = algo;
        // What the WebGPU renderer is told for mwsr 2 / 3 (null: plain mwsr or none).
        this._mwsrDeblock = algo === 'mwsr' ? mwsrDeblock : null;
        // Firefox: the plain picture on WebGL2, its 2D canvas copies each
        // frame on the main thread (geckoPresentsOnPlainWebGl). iOS: the same,
        // its 2D canvas blurs under the pinch zoom (iosPresentsOnPlainWebGl).
        const plainChoice = {
            gecko: IS_GECKO,
            ios: IS_IOS,
            hdr: this._hdrMode !== 'none',
            algo,
            webgpu: this._wantWebGpu,
            sink: this._useVideoSink || this._forceVideoSink,
            forceCanvas2d,
            devCanvas2d,
        };
        this._plainWebGl =
            geckoPresentsOnPlainWebGl(plainChoice) || iosPresentsOnPlainWebGl(plainChoice);
        // The plain picture on the main-thread canvas path: the one the
        // renderer fallback may move between Canvas2D and WebGL2 when its draw
        // stops fitting a frame (RendererFallback), and the one a previous
        // session's verdict applies to.
        this._plainPicture =
            plainPicture({
                hdr: this._hdrMode !== 'none',
                algo,
                webgpu: this._wantWebGpu,
                sink: this._useVideoSink || this._forceVideoSink,
                forceCanvas2d,
                devCanvas2d,
            }) &&
            !this._ultraAsked &&
            transport !== 'webrtc-media';
        const plainKind = this._plainPicture ? rememberedPlainRenderer() : null;
        if (plainKind && plainKind !== (this._plainWebGl ? 'webgl' : 'canvas2d')) {
            console.log(
                '[StreamView] Renderer: ' + plainKind + ', where this device settled last time',
            );
        }
        if (plainKind) this._plainWebGl = plainKind === 'webgl';
        /** @type {RendererFallback|null} made with the main-thread renderer */
        this._rendererFallback = null;
        this._swappingRenderer = false;
        /** The renderer that gave up and was replaced (_checkRendererFailed). */
        this._failedRenderer = null;
        /** A renderer's fresh canvas, put in place at its first draw. */
        this._nextCanvas = null;
        this._workerLastDecoded = 0;

        // Backend timestamp tracking for stale frame detection.
        // WebRTC SCTP unordered delivery (ordered=false) can reassemble frames
        // out of order.  An older frame arriving after a newer one would
        // overwrite current canvas content with stale pixels ("ghosting").
        // We track the maximum backend timestamp seen and drop frames whose
        // timestamp is behind it, unless they are bootstrapping keyframes.
        this._maxBackendTs = undefined;

        /** Callback invoked after quit() completes cleanup. Used by MoonlightApp
         *  to restore the underlying main view (apps/hosts). */
        this.onQuit = null;

        /** Callback invoked when the transport fails to establish a connection
         *  (ICE failure / closed before ever connecting). MoonlightApp relaunches
         *  with the next transport in the priority chain. Receives a reason string. */
        this.onConnectionFailed = null;
        /** Callback invoked when the link goes AFTER it connected, in place of
         *  ending the stream at once (_handOffLinkLoss). MoonlightApp asks the
         *  host how the stream ended: it starts it again when the worker
         *  crashed, and calls _linkLostDefault() for everything else. */
        this.onLinkLost = null;
        /** Callback invoked when nothing has come over the link for a moment
         *  while it still counts as up (_checkLinkStall): MoonlightApp asks
         *  the host whether the worker crashed, rather than wait for ICE. */
        this.onLinkStall = null;
        /** Callback invoked once, at the first picture shown by the live view
         *  (not a standby's): MoonlightApp notes that the transport it came
         *  by works (_noteRungCarried). */
        this.onLive = null;
        // When anything last came over the link, and when the host was last
        // asked about a stall (_checkLinkStall).
        this._lastRxAt = 0;
        this._lastStallProbeAt = -Infinity;
        /** Callback invoked on SUSTAINED network congestion (IDR storms, backend
         *  SCTP backpressure drops, PLI storms). MoonlightApp reacts by
         *  relaunching the stream with a degraded session-only profile
         *  (bitrate −30% steps, media transport, 60 fps cap). */
        this.onCongestion = null;
        // Congestion monitor: sliding window of congestion signals — see
        // _recordCongestionEvent().
        this._congEvents = [];
        this._congFiredAt = 0;
        this._lastBpDrops = 0; // cumulative backend backpressure drops (stats msg)
        /** @type {{n: number, maxMs: number, lastMs: number} | null} link freezes the host saw (stats msg) */
        this._linkFreezes = null;
        // How much later frames arrive than at the session's best, from the
        // link report below (-1 until one is made): the queue in the transport,
        // measured on the frames themselves. Shown as a leg of the latency.
        this._linkOwdRiseMs = -1;
        // The same with the host's own share taken out, as the native host
        // sends it back in its stats (-1 until it does, and on other hosts).
        this._hostLinkQueueMs = -1;
        this._lastPliCount = 0; // cumulative PLIs sent (media mode getStats)
        /** True once the transport has connected at least once (DCs open / media
         *  playing). Distinguishes a connection failure (→ chain fallback) from a
         *  mid-stream disconnect (→ normal quit). */
        this._everConnected = false;
        /** Guard so onConnectionFailed fires at most once per session. */
        this._connectionFailureReported = false;

        // ── UPnP status ─────────────────────────────────────────────────────
        // UPnP toasts intentionally suppressed: they have no value during a
        // streaming session and only clutter the UI. The UPnP state is visible
        // in the Admin/Settings UI before the stream starts, where the user can
        // act on it. During streaming, the toast is pure distraction.
        // Cast to the shared transport surface: the two classes have different
        // capabilities and every call site guards the members it needs. See
        // js/types/transport.d.ts.
        if (this._transport === 'webrtc-media') {
            this.webrtc = /** @type {StreamTransport} */ (new WebRtcMedia(signalingUrl));
        } else if (this._transport === 'wss') {
            // Legacy WSS mode: direct WebSocket passthrough via StreamRelay,
            // without any WebRTC PeerConnection or DataChannels.
            this.webrtc = /** @type {StreamTransport} */ (
                new WebRtcDataChannel(signalingUrl, {
                    wssMode: true,
                    wssFragmented: false,
                })
            );
        } else {
            this.webrtc = /** @type {StreamTransport} */ (new WebRtcDataChannel(signalingUrl));
        }
        // Browser-driven transport fallback: ICE failures surface as errors so
        // MoonlightApp can relaunch with the next transport (no in-session WS
        // reroute). WebRtcMedia ignores this flag (no in-session WS fallback).
        this.webrtc._chainFallback = true;
        // A share-link guest was never paired with this host, nor was a TV on
        // plain HTTP: no MW-BIND.
        this.webrtc._unpairedGuest = this._playerMode || this._plainHttp;

        // The viewer's microphone, when the host took it (/start's `mic`): it
        // answers the stream's audio section, or rides the WSS socket. A
        // standby leg holds it back until activate(), or the host would hear
        // the voice twice.
        /** @type {MicUplink|null} */
        this._mic = null;
        /** @type {HTMLButtonElement|null} */
        this._micBtn = null;
        if (opts.mic === true && micSupported()) {
            this._mic = new MicUplink({
                held: this._standby,
                quality: opts.micQuality,
                device: loadMicDevice(),
            });
            this._mic.onStateChange = (state) => this._onMicState(state);
            this._mic.onDeviceMissing = () => Toast.warning(t('stream.micDeviceMissing'));
            this.webrtc.mic = this._mic;
        }

        // Ride out a gap rather than demand a keyframe — only when the HOST
        // confirmed its encoder is really intra-refreshing (opts.intraRefresh
        // comes from the /start reply). Suppressing keyframe requests against a
        // stream with no refresh wave would leave the picture corrupt for good,
        // so the client's own wish is never enough on its own.
        if (opts.intraRefresh === true && 'rideOutLoss' in this.webrtc) {
            this.webrtc.rideOutLoss = true;
            console.log('[StreamView] Loss recovery: riding out the refresh wave');
        } else if (opts.nativeHost === true && !decoderRidesOutGaps()) {
            // Never asked for here (BackendClient): this platform's decoder
            // fails on a delta whose reference is missing, so a stall on the
            // link costs a keyframe instead.
            console.log(
                "[StreamView] Loss recovery: keyframes (this platform's decoder cannot ride out a gap)",
            );
        }
        // Debug builds only: force the virtual pad the host presents instead of
        // letting it follow the controller we detect. 'auto' everywhere else —
        // see the gamepad profile note in SettingsView.
        this._gamepadProfile = opts.gamepadProfile || 'auto';
        // Share-link guests: one controller only (the one picked on the join
        // page), and a header button to check or remap it — only when the
        // invitation lets them play with a gamepad at all.
        this._gamepadAllowed = opts.gamepadAllowed === true;
        // Whether this viewer's mouse reaches the host at all. A guest without
        // keyboard and mouse keeps their own pointer over the picture, in
        // desktop and gaming mode alike: hiding it leaves them nothing to see
        // where their mouse is, and taking the lock gains them nothing. From
        // the invitation at first, then from the host as the owner changes it
        // (`inputcaps`).
        this._mouseAllowed = !this._playerMode || opts.keyboardMouseAllowed === true;
        this._padKey = opts.padKey || null;
        // The on-screen controller's settings (StreamViewTouchPad._touchPadPref).
        this._touchPadPrefs = opts.touchPad || null;
        // A guest's choice between it and a real pad, kept for their next visit.
        this._touchPadRemember = opts.onTouchPadMode || null;
        // Click-to-photon probe (debug builds, Windows host): the launch reply
        // says whether the host raises its flag on every click. Only then is
        // the measuring side installed — see stream/LatencyProbe.js.
        this._latencyFlag = opts.latencyFlag === true;
        this._latencyProbe = null;
        // Content-age probe (bench, plan framerate-hote): reads the time the
        // bench page codes into its band back off each drawn picture — see
        // stream/ContentAgeProbe.js. Idle until `mwContentAge.start()`.
        this._contentAge = new ContentAgeProbe({
            renderer: () => this._renderer,
            sendPing: (seq, ts) => {
                if (this.webrtc) this.webrtc.send({ type: 'ping', seq, ts });
            },
            results: (window.mwContentAgeResults = window.mwContentAgeResults || []),
        });
        // Standby views measure nothing; the visible one owns the console handle.
        if (!this._standby) window.mwContentAge = this._contentAge;
        // Each drawn frame's age on the host's clock (stream/FrameLog.js):
        // the measured end-to-end the latency breakdown shows beside its sum
        // of legs, and the per-frame log a bench fetches (`mwFrameLog.csv()`).
        this._frameLog = new FrameLog();
        this._e2eMeasuredStats = new SlidingStats(2000);
        // The last draw and that frame's age, and the last frame in: what the
        // card's headline reads a freeze from (stream/LatencyHeadline.js).
        this._lastDrawnAt = 0;
        this._lastDrawnE2e = NaN;
        this._lastFrameInAt = 0;
        if (!this._standby) window.mwFrameLog = this._frameLog;
        // This screen's refresh grid, for a native host that aims each frame at
        // one refresh (cadence=deadline, plan framerate-hote §13) — see
        // stream/VsyncGrid.js. Idle until a pong says the host wants it.
        this._vsyncGrid = new VsyncGrid({
            send: (msg) => {
                if (this.webrtc) this.webrtc.send(msg);
            },
            sendPing: (seq, ts) => {
                if (this.webrtc) this.webrtc.send({ type: 'ping', seq, ts });
            },
            tearing: () => this._tearing,
            budgetFactor: vsyncGridBudget(),
        });
        if (!this._standby) window.mwVsyncGrid = this._vsyncGrid;
        // How long an input takes to reach the host (stream/InputUplink.js,
        // plan radios T7): splits each click of the probe, and benches the way
        // up alone (`mwUplink.run()`). Idle until one of them asks.
        this._inputUplink = new InputUplink({
            send: (msg) => {
                if (this.webrtc) this.webrtc.send(msg);
            },
            sendPing: (seq, ts) => {
                if (this.webrtc) this.webrtc.send({ type: 'ping', seq, ts });
            },
            bufferedAmount: () => {
                const dc =
                    this.webrtc && this.webrtc.dataChannels && this.webrtc.dataChannels.input;
                return dc ? dc.bufferedAmount : 0;
            },
            results: (window.mwUplinkResults = window.mwUplinkResults || []),
        });
        if (!this._standby) window.mwUplink = this._inputUplink;
        // "Auto" with detection (stream/CadenceStepper.js): a native host's
        // stream may run above this screen's rate while what it shows gets
        // younger. Built by the first stats that carry the host's cadence, and
        // only for a rate left to Auto — see _noteHostCadence. Off on a TV.
        this._autostep = opts.fpsAuto === true && autostepEnabled(IS_TV);
        this._stepper = null;
        // Does this stream prove the rung of Auto's ceiling it runs at? The app
        // hands the live view a meter (stream/AutoCeilingSession.js), fed here.
        /** @type {import('../stream/AutoCeilingMeter.js').AutoCeilingMeter|null} */
        this.autoCeilingMeter = null;
        /** @type {(() => boolean)|null} a transition is under way */
        this.autoCeilingIdle = null;
        /** @type {(() => boolean)|null} this stream tries a rung not yet held */
        this.autoCeilingOnTrial = null;
        /** The most a step of the cadence may reach, pixels a second; 0: no bound. */
        this.autoCeilingMaxPixelRate = 0;
        /** @type {(() => {size: string, trial: boolean}|null)|null} the stats card's line */
        this.autoCeilingLine = null;
        this._hostPresentsFps = 0;
        this._decodeRateCap = 0;
        // Native host: mouse motion goes out on `pointerrawupdate` — every
        // report the device makes, not the one-per-display-frame sum that
        // `mousemove` delivers. Decided in _bindPointerRaw; while it is on, the
        // mousemove handlers keep their cursor bookkeeping and stop sending.
        this._nativeHost = opts.nativeHost === true;
        /** @type {PadNumberNotice | null} the native host's word on pad numbers */
        this._padNumber = null;
        // The virtual display and the apps opened before the stream on two
        // GPUs (util/vdGpuApartNotice.js): watched only when the host says so.
        this._vdGpuApart = opts.vdGpuApart || null;
        this._vdGpuApartWatch = this._vdGpuApart ? new VdGpuApartWatch() : null;
        // This browser is streaming the very machine it runs on ("Stream
        // anyway" past the self-stream warning). Every key the host injects
        // then lands in this window again — see handleKeyDown/handleKeyUp.
        this._selfStream = opts.selfStream === true;
        // The screen this view paints on, as the native host knows it: frames
        // wait for its vsync unless tearing is on, and /start carried its
        // measured refresh. A vsync client gets a stream cadence that divides
        // its refresh; when the window changes screen mid-stream the new rate
        // goes out as `clientrefresh` — see _startRefreshWatch. /start could
        // only say the setting: the renderer, once made, may wait for the
        // vsync anyway, and the host is then told — see _notePresentation.
        this._clientVsync = !this._tearing;
        this._sentClientRefresh = opts.clientRefreshMilliHz || 0;
        this._offRefreshChange = null;
        // This screen's size in device pixels, for a resolution choice that
        // follows it (Auto on the native host, "Match my screen"): a change —
        // rotation, another monitor, another scale — goes up to the app as
        // onClientScreenChanged, which relaunches at the new size.
        this._offScreenChange = null;
        this._screenSizeSeen = null;
        this.onClientScreenChanged = null;
        // The Settings button of the bar: the app opens its window (_wireLiveView).
        this.onLiveSettings = null;
        // The host heals a lost frame with a delta (NVENC reference
        // invalidation, /start says so): after a gap this view names the
        // frames it missed and keeps decoding, instead of discarding deltas
        // until a keyframe — see handleVideoFrame. Not on a device that takes
        // no such repairs (an Apple one), whatever the host says.
        this._refInvalidation = decodesThroughGaps(opts.refInvalidation);
        // The size the native host streams, then each `displayformat`'s: a
        // decoded AV1 frame padded past it is cut back to it at the decoder's
        // output (stream/FrameCrop.js). Null for every other host.
        this._frameSize =
            opts.frameSize && opts.frameSize.width > 0 && opts.frameSize.height > 0
                ? { width: opts.frameSize.width, height: opts.frameSize.height }
                : null;
        // The native host's own screen and what this launch asked of it, the
        // screen then following each `displayformat`: the stats card says
        // "host limit" beside the resolution when that screen is what held
        // the stream down (util/HostLimit.js). Null for every other host.
        this._hostScreen =
            opts.hostScreen && opts.hostScreen.display && opts.hostScreen.asked
                ? { display: { ...opts.hostScreen.display }, asked: opts.hostScreen.asked }
                : null;
        // "NVENC" / "AMF" / "oneVPL" — which silicon block encodes this stream.
        // Empty for every other host. Shown in the latency detail, not in the
        // always-visible block: it is a "why is it this fast" answer, and the
        // compact card has no room to spare on a phone.
        this._nativeEncoderLabel = typeof opts.nativeEncoder === 'string' ? opts.nativeEncoder : '';
        // The card this stream was launched from: a screen on the native host,
        // an app ("Desktop", a game) on the others. Shown under the machine in
        // the latency detail.
        this._screenLabel = typeof opts.screenName === 'string' ? opts.screenName : '';
        if ('healsByInvalidation' in this.webrtc) {
            // Recovery is this view's gap handler from here on: the transport's
            // own keyframe requests (incomplete, stale, silence) stand down.
            this.webrtc.healsByInvalidation = this._refInvalidation;
            // And the ride-out watchdog counts frames of the wave the host
            // described, instead of guessing 2.5 s.
            this.webrtc.rideOutFrames = opts.intraRefreshFrames | 0;
        }
        // Debug: drop one delta every N frames on purpose (localStorage
        // mw_drop_test = N), to exercise the gap paths on a link that never
        // loses anything.
        this._dropTestEvery = 0;
        try {
            this._dropTestEvery = Number(localStorage.getItem('mw_drop_test') || 0) | 0;
        } catch (e) {
            /* storage unavailable */
        }
        // Debug: a stall of the link played by the page (localStorage
        // mw_stall_test = "everyMs,holdMs"), to meet the burst after a stall
        // on a link that never stalls. See StallTest.
        this._stallTest = null;
        this._stallReleasing = false;
        try {
            const cfg = parseStallTest(localStorage.getItem('mw_stall_test'));
            if (cfg) {
                this._stallTest = new StallTest(cfg);
                console.warn(
                    '[StreamView] stall test: holding the frames ' +
                        cfg.holdMs +
                        ' ms every ' +
                        cfg.everyMs +
                        ' ms',
                );
            }
        } catch (e) {
            /* storage unavailable */
        }
        this._rawPointer = false;
        this._lastRawPointerMs = 0; // last pointerrawupdate seen — see _rawPointerLive
        this._mediaRectWarned = false; // one line when the media rect fell back
        this.pointerLocked = false;
        // One-shot keydown listener waiting to ask for the mouse — see
        // _armPointerCapture. Null when nothing is waiting.
        this._pointerCaptureArmed = null;
        // ── Host pointer, drawn by US ──────────────────────────────────────
        // The native host can hand over the pointer's shape instead of burning
        // it into the picture. Drawn as the CSS cursor of the video element,
        // which means the viewer's own compositor draws it, at the viewer's own
        // refresh rate — so the pointer stays perfectly smooth even when the
        // stream is at 2 fps because nothing on screen is moving.
        //
        // Base64 PNG as it arrived, plus its hotspot. Null when the host is the
        // one drawing (gaming mode) or the pointer is hidden.
        this._hostCursorPng = null;
        this._hostCursorHotspot = [0, 0];
        // The host's name for a standard pointer, as a CSS keyword. Empty for
        // an application's own artwork — see CURSOR_USES_CLIENT_STYLE.
        this._hostCursorKind = '';
        // What the bitmap must be multiplied by to be in the FRAME's pixels
        // rather than the host desktop's — see _pictureScale. 1 until the host
        // says otherwise, which is also the right answer for a host that never
        // sends it.
        this._hostCursorScale = 1;
        // Whether the host has handed the pointer over at all. Until it says so
        // the picture cursor stays hidden, which is what every non-native host
        // needs: they burn their pointer into the frame.
        this._hostDrawsCursor = false;
        // Whether there IS a pointer on the streamed display right now. Separate
        // from the image: see _pictureCursor.
        this._hostCursorVisible = false;
        // When the viewer's own pointer last moved. A shape that lands long
        // after it stopped belongs to someone else's pointer — see the
        // 'cursor' message.
        this._lastClientMoveMs = 0;
        // The pointer latched for the duration of a drag, and the bitmap
        // rebuilt at the picture's scale. See _pictureCursor and _scaledCursor.
        this._dragCursor = null;
        this._scaledCursor = null;
        this._scaledCursorPending = null;
        // The hidden pointer has two spellings, and which one is in use flips
        // every time the tab comes back. See _hiddenCursor / _applyLocalCursor.
        this._hideCursorAlt = false;
        this._hiddenCursorAltCss = null;
        this._cursorForcePending = false;
        // The pointer a touch screen draws for itself (MOBILE_CURSOR_CLIENT_DRAWN).
        // Where WE think it is, in frame pixels — placed once from the host's
        // first word (or seeded), then moved only by the finger. Null until
        // then: before that there is nothing to draw anywhere.
        this._clientCursorPos = null;
        this._clientCursorSeedTimer = null;
        // When the finger last steered the pointer, for its speed.
        this._clientCursorSteerAt = 0;
        // The decoded shape: its bitmap size and the extent of its ink, which is
        // what the phone sizes the pointer on (see PHONE_CURSOR_CSS_PX).
        this._clientCursorImg = null;
        // The host's pointer drawn where the host has it, for a page whose
        // mouse is captured on a shared feed or that has no mouse on the host
        // (stream/HostPointer.js): its place, its decoded shape, and what the
        // host was last told about it.
        this._hostPointer = new HostPointer();
        this._hostPointerImg = null;
        this._sentCursorFollow = null;
        /** Gaming mode focus state: true when pointer lock is active (cursor captured).
         *  false initially (cursor visible, absolute mouse tracking).
         *  Set to true on first click, reset when pointer lock is lost. */
        this._mouseFocused = false;
        // Last known pointer position in client coordinates (updated on every
        // mousemove). Used to re-evaluate the local cursor hide/show decision
        // when the window regains focus without the pointer moving — otherwise
        // the local arrow stays visible over the host cursor (double cursor).
        this._lastMouseClientX = undefined;
        this._lastMouseClientY = undefined;
        // Per-session "closed" flag: the user can dismiss the stats card with
        // its × button; it stays hidden after.
        this._statsClosed = false;

        // Audio transport: on WebRTC transports (webrtc / webrtc-media) audio is a
        // native RTP Opus track decoded by the browser (jitter buffer + in-band
        // FEC + PLC) and played through an <audio> element — no AudioPipeline.
        // Only WSS (no PeerConnection, so no RTP track) keeps the AudioPipeline
        // (WASM/WebCodecs Opus decode + worklet jitter buffer).
        this._nativeAudio = this._transport === 'webrtc' || this._transport === 'webrtc-media';
        this.audioPipeline = this._nativeAudio
            ? null
            : new AudioPipeline({ timeStretch: this._audioTimeStretch });
        this._audioLogged = false;

        // WebCodecs
        this.decoder = null;
        this.decoderConfigured = false;
        this.decoderConfiguring = false;
        this.nalParser = new NalParser();
        this._sliceQp = null; // mwsr 3's QP reader (SliceQp.js), made on its first frame
        this.frameQueue = [];
        this.pendingFrames = []; // frames buffered before decoder config
        this.frameCount = 0;
        this.renderRunning = false;
        this._drawsInFlight = 0; // Draws not yet retired (see RenderPacing)
        this._immediateRender = false; // Tearing on: draw is driven by decoder output, not rAF
        this._renderer = null; // VideoRenderer (Canvas2D / WebGPU); owns the context
        this._activeRendererKind = null; // 'canvas2d' | 'webgpu' (for the overlay)
        this._rendererHdrActive = false; // true once a renderer reports an HDR canvas
        this._resizeObserver = null; // tracks the DOM output size (device px)
        this._outW = 0;
        this._outH = 0;
        // Cached _mediaRect() measurement — see _mediaRect for why the layout
        // read must not happen per input event. Invalidated by
        // _setupMediaRectInvalidation; the TTL only backstops unobserved shifts.
        this._mediaRectCache = null;
        this._mediaRectListeners = null;
        this.MEDIA_RECT_TTL_MS = 250;
        // Recycled buffer for HEVC RGBA copyTo — avoids per-frame allocation
        this._rgbaBuffer = null;
        this._rgbaBufferSize = 0;

        // Note: frame reordering via a reorder buffer was removed after causing
        // excessive IDR request flooding (every SCTP gap triggered a skip+IDR).
        // The backend's stale-buffered-keyframe detection is sufficient for the
        // green-image fix. Frames are processed in arrival order.

        // Stats
        // networkLost: frames the backend sent that never arrived (frameId gaps).
        // Denominator for the loss rate is the frameId span, tracked separately
        // because `received` counts only what the pipeline actually got.
        this.stats = {
            received: 0,
            decoded: 0,
            rendered: 0,
            dropped: 0,
            networkLost: 0,
            // Decoder rebuilds after an error (see _handleDecoderError).
            recoveries: 0,
        };
        // When the current decoder recovery began (performance.now), 0 when
        // none is in progress: the first decoded frame closes it with a line
        // saying how long the picture was gone.
        this._recoveryStartedPerf = 0;
        this._recoveryDroppedBefore = 0;
        this._firstFrameId = -1;

        // Overlay stats
        this._overlayEl = null;
        // Inner wrapper holding the stats markup: rebuilt on every tick, unlike
        // the card itself and its × button.
        this._statsBodyEl = null;
        // The breakdown's own wrapper, next to it.
        this._statsMoreEl = null;
        this._overlayInterval = null;
        // Latency breakdown: hidden until the card is hovered (mouse) or
        // tapped (touch).
        this._latencyDetail = false;
        // Mouse-gaming-mode exit reminder (discreet, draggable, top-center).
        this._gamingOverlay = null;
        // Whether it floats over the picture (fullscreen) rather than sitting
        // in the header, and the timer that fades it out when it does.
        this._gamingFloating = null;
        this._gamingFadeTimer = null;
        this._resolution = ''; // "1920x1080" — set once on first frame
        this._codec = this.videoCodec; // Same as videoCodec
        this._transport = transport; // "webrtc" or "wss"
        this._totalBytes = 0; // Cumulative video bytes for bitrate
        this._startTime = performance.now(); // Stream start time
        // The card's bitrate: the last 2 s, like the framerate next to it.
        this._byteRate = new ByteRate(2000);
        this._fpsTimestamps = []; // performance.now() per decoded frame
        // A decoder that takes chunks and gives no picture back, read off the
        // two counters on the overlay's tick — see _checkSilentDecoder.
        this._silentWatch = new SilentDecoderWatch();

        // ── Stats overlay ───────────────────────────────────────────────────
        // Latency is the sum of independently measured legs (moonlight-qt
        // style): each leg is timed within a single clock domain, so no
        // cross-machine clock offset is ever needed. (The previous
        // steady_clock→performance.now() offset approach displayed the offset
        // estimation error as a constant — the overlay froze on a wrong value
        // until the next offset re-blend.)
        this._hostRttStats = new SlidingStats(5000); // backend ↔ Sunshine one-way (ms)
        this._browserRttStats = new SlidingStats(5000); // browser ↔ backend RTT (ms)
        this._decodeLatencyStats = new SlidingStats(5000); // backend pipeline latency (ms)
        this._hostProcStats = new SlidingStats(5000); // Sunshine capture→encode (RTP ext, ms)
        // Browser-side pipeline, split into its three stages so the breakdown
        // says *where* the client time goes (a slow GPU draw and a saturated
        // decode queue are the same number otherwise).
        this._clientArriveStats = new SlidingStats(2000); // last fragment → decode() submit
        this._clientDecodeStats = new SlidingStats(2000); // decode() submit → decoder output
        this._clientQueueStats = new SlidingStats(2000); // decoder output → draw start
        this._clientRenderStats = new SlidingStats(2000); // draw start → draw done
        // The same client stages with their tail (p95/p99), as the worker posts
        // them with its counters; null on the main-thread path, whose windows
        // above answer percentile() directly.
        this._clientStages = null;
        // Host-side stages of the native engine (present → acquire → convert →
        // encode → queue → send), µs, from the backend's stats message. Only a
        // host that stamps its frames sends them; kept a few seconds then aged out.
        this._hostStages = null;
        this._hostStagesAt = 0;
        // The native host's present → last byte, as ONE leg. It replaces the
        // Sunshine + server pair in the total: those two overlap on the native
        // path (both contain the encode), and summing them counted it twice.
        this._hostTotalStats = new SlidingStats(5000);
        this._chunkSubmitTimes = new Map(); // chunk timestamp (µs) → { perf, backendTs }
        this._pingSeq = 0;
        this._pingInterval = null;

        // ── Pipeline diagnostics ────────────────────────────────────────────
        // The three legs above say how long each stage took; these say why they
        // move (arrival cadence, queue depths, draw submit-vs-wait, drop causes).
        // Filled here on the main-thread path; the worker path fills its own and
        // posts a snapshot with the counters, kept in _workerDiag.
        this._diag = new PipelineDiag(2000);
        // What the decoder had just been fed, for the line logged with its error.
        this._decoderTrail = new DecoderErrorTrail();
        this._workerDiag = null;
        // Enhancer ladder, created with the renderer when it runs an enhancer
        // pass — WebGPU or WebGL2 (the worker path owns its own instance and
        // reports its verdicts).
        this._governor = null;
        this._enhancerDegraded = false;
        // …and whether the last frame was copied at 1:1, the pass idle
        // (VideoRenderer.passthrough; the worker posts it with its counters).
        this._enhancerPassthrough = false;
        // The setting is the ladder's ceiling; the pass a session starts with
        // may be lower, where the ladder settled last time on this device
        // (EnhancerGovernor's memory) — a phone that could not decode and
        // enhance within a frame is not handed the same pair again. An invited
        // player's ladder has its own fixed rule and starts at the setting.
        this._enhancerCeiling = this._videoEnhancementAlgo;
        this._enhancerStart = null;
        {
            const ceiling = ladderRung(this._enhancerCeiling);
            const kind = this._enhancerCeiling.startsWith('gl-') ? 'webgl' : 'webgpu';
            const start =
                !this._guestUi && ceiling !== 'off' ? rememberedRung(kind, ceiling) : null;
            if (start) {
                this._enhancerStart = start;
                this._videoEnhancementAlgo = rendererAlgo(start.rung, kind);
                this._enhancerDegraded = true;
                console.log(
                    '[StreamView] Enhancer starts at ' +
                        this._videoEnhancementAlgo +
                        ' (setting ' +
                        this._enhancerCeiling +
                        '): it did not fit a frame last time',
                );
            }
        }
        // Presented (actually drawn) frames vs decoded ones: the fps readout
        // counts decoded frames, so a pipeline dropping a third of them at the
        // render stage still reads 60.
        this._presentedFps = 0;
        this._lastRenderedCount = 0;
        this._lastDropCount = 0;
        this._lastDropSampleMs = 0;
        this._dropsPerSec = 0;
        this._lastDiagLogMs = 0;
        // The raw observation line (and its 1/s console trace) is a debugging
        // aid, not a user-facing readout: off unless mw_perf_diag = '1' or the
        // server runs with verbose logs. The counters themselves keep running
        // — the enhancer ladder feeds on them.
        this._perfDiag = serverDiag.verbose;
        try {
            if (localStorage.getItem('mw_perf_diag') === '1') this._perfDiag = true;
        } catch (e) {}
        // What the main thread does besides streaming — input sent, event-loop
        // lag, long tasks. Exists only under the same flag: it runs a timer.
        this._mainThreadProbe = this._perfDiag ? new MainThreadProbe(2000) : null;
        if (this._mainThreadProbe) this._mainThreadProbe.start();

        // ── webrtc-media native stats (getStats polling) ──────────────────────
        // RTP media track frames bypass the JS decoder, so fps/bitrate/latency
        // must be read from RTCPeerConnection.getStats() instead of the
        // WebCodecs pipeline counters used by the DataChannel transports.
        this._mediaStatsTimer = null;
        // ── Audio playout buffer (both WebRTC transports) ─────────────────────
        // The audio rides an RTP track on either transport, so the browser's
        // NetEq owns its buffer: this is how far the sound sits behind the
        // picture, over and above the network. Read from getStats once a
        // second (interval delta of jitterBufferDelay / jitterBufferEmittedCount,
        // both cumulative) and shown in the latency breakdown — never added to
        // the video total, the two paths are independent by design (no video
        // frame ever waits for audio).
        this._audioStatsTimer = null;
        this._audioJbMs = -1;
        this._audioJbAt = 0;
        // The rest of what NetEq does with the sound — its floor, the arrival
        // jitter, the samples it made up — kept per second for the bench
        // (`mwAudio.csv()`, stream/AudioStats.js) and shown under the buffer.
        this._audioStats = new AudioStatsSampler();
        if (!this._standby) window.mwAudio = this._audioStats;
        this._mediaFps = 0;
        this._mediaBitrateMbps = 0;
        // Per-tick latency samples, one window per stage (network RTT/2, jitter
        // buffer, decode) so the browser-side legs are broken down like the
        // WebCodecs path. A sliding window instead of a sticky "last good
        // value": if the poll stops producing samples the display goes back to
        // '--' instead of freezing.
        this._mediaNetStats = new SlidingStats(3000);
        this._mediaJitterStats = new SlidingStats(3000);
        this._mediaDecodeStats = new SlidingStats(3000);
        this._lastInboundBytes = 0;
        this._lastInboundFrames = 0;
        this._lastInboundStatsTime = 0;
        // Interval deltas for the latency estimate (jitterBufferDelay and
        // totalDecodeTime are cumulative since stream start — the cumulative
        // average lags reality more and more as the session ages).
        this._lastJbDelay = 0;
        this._lastJbEmitted = 0;
        this._lastDecodeTime = -1;
        this._lastDecodedForLatency = 0;

        // ── Adaptive jitter buffer (webrtc-media only, behind mw_jitter_auto) ──
        // Sits at 0 on a clean link (= current behavior); grows only when jitter/
        // loss/freezes appear, which also reactivates the backend NACK (neutralized
        // at target=0). Control law lives in JitterController; we feed it raw stats.
        this._jitterAuto = false;
        try {
            this._jitterAuto = localStorage.getItem('mw_jitter_auto') === '1';
        } catch (e) {}
        this._jitterController = new JitterController();

        // ── Adaptive presentation reserve (DataChannel paths, mw_pacing) ──────
        // The DC/WebCodecs pipeline has no dejitter buffer at all: it presents on
        // decode and drops to the freshest frame, so link jitter turns straight
        // into "repeat + skip" judder. FramePacer rebuilds the reserve from the
        // backendTs capture stamps. webrtc-media does NOT use it — there the
        // browser's own buffer does the job (see _jitterAuto above).
        //
        // OFF by default — the project rule is freshest-frame-first: latency
        // wins over smoothness, the newest decoded frame is presented and older
        // ones are dropped. The pacer is the opposite trade by design: on real
        // Wi-Fi, power-save delivers frames in 20-40ms bursts, so the p95 late
        // tail — and therefore the reserve — legitimately sits near the 25ms
        // cap. That is not the control-law bug (fixed in FramePacer.noteUnderrun,
        // which pinned the cap even on near-clean links); it is what absorbing
        // that jitter costs. Opt in with `mw_pacing=1` where smoothness matters
        // more than the added frame of latency. Read once per stream start, so
        // a flag change needs a stream relaunch to take.
        this._pacingEnabled = false;
        // The reserve's cap, a lab key (`mw_pacing_max`, ms): the T48jitter
        // bench (issue #48) weighs 30, 50 and 80 ms against a link that stalls
        // four times a second. Unset, the pacer's own cap.
        this._pacingMax = null;
        try {
            if (localStorage.getItem('mw_pacing') === '1')
                this._pacingEnabled = this._transport !== 'webrtc-media';
            this._pacingMax = pacingCapOf(localStorage.getItem('mw_pacing_max'));
        } catch (e) {}
        this._framePacer = this._pacingEnabled
            ? new FramePacer(pacerTunables(this._pacingMax))
            : null;
        this._pacerStats = null; // last snapshot (worker mode posts it with the counters)
        this._pacingTimer = null;
        this._pacingDue = 0;

        // ── Periodic link-stall detection (all transports, all platforms) ─────
        // Fed at frame arrival below, so it runs whatever the pacer and the
        // worker are doing. Only the *advice* is Apple-specific (AWDL), and the
        // user can silence it for good — see _notePeriodicStall.
        this._stallDetector = new PeriodicStallDetector();
        this._stallNoticeShown = false;

        // Gamepad bridge (Xbox/PlayStation) — created lazily on first connect.
        this._gamepadManager = null;
        this._gamepadDialog = null;
        this._padBtn = null;

        // Forward stats/pong messages from backend to the stats overlay system.
        // Set before setupWebRtc() so it's active when connect() is called.
        this.webrtc.onStats = (msg) => this._handleStatsMessage(msg);

        // Session taken over by another device → graceful cyberpunk exit.
        this.webrtc.onTakeover = () => this._handleTakeover();

        // Device access revoked by the admin → same forced-exit path.
        this.webrtc.onRevoked = () => this._handleRevoked();

        // The owner stopped the session a player was invited to.
        this.webrtc.onSessionEnded = (notice) => this._handleSessionEnded(notice);

        // The host ended the stream on purpose (the app was closed there).
        this.webrtc.onHostEnded = () => this._handleHostEnded();

        // The host side failed under the stream (Sunshine crashed, its encoder
        // hung) — not this link.
        this.webrtc.onHostLost = () => this._handleHostLost();

        // Physical keys currently held down (e.code → keyup payload). Used to
        // release everything when the window loses focus: the OS can steal focus
        // mid-press (e.g. the Windows key opens the local Start menu), so the
        // keyup never reaches us and the host keeps the key — turning a later
        // "e" into Win+E, etc. We synthesize the missing keyups on blur/hidden.
        this._heldPhysKeys = new Map();
        // Apple keyboards swallow the keyup of any key pressed while Cmd is
        // held (see the meta-tap branch in handleKeyDown). An instance field
        // rather than the module constant, so tests can drive both platforms.
        // Deliberately NOT the `isMac` of the control-combo block further down:
        // that one reads navigator.platform and must keep answering "no" on
        // iPad, where the Q/X/Z/M combo still takes Shift as third modifier.
        this._appleKeyboard = IS_APPLE;
        // Cmd ↔ Ctrl between a Mac and a PC (util/ShortcutSwap.js), the viewer's
        // setting, decided once: a key held must come back up as it went down.
        // The viewer's own list (util/KeyMapping.js, experimental): given only
        // when the host's server.json turns it on. One that moves Cmd or Ctrl
        // itself takes the swap's place for those keys.
        const keyMappings = opts.keyMappings
            ? normalizeMappings({ mappings: opts.keyMappings }, (code) =>
                  Object.hasOwn(StreamView.WINDOWS_VK_BY_CODE, code),
              )
            : null;
        this._cmdCtrlSwap =
            swapApplies(opts.cmdCtrlSwap === true, IS_APPLE, host?.hostOs) &&
            !touchesCmdCtrl(keyMappings);
        // Null without a list: the keys then go exactly as they always did.
        this._keyMapper = keyMapperFor({
            swap: this._cmdCtrlSwap,
            mappings: keyMappings,
            vk: (code) => StreamView.codeToWindowsVk(code),
        });
        // e.code of the keys that branch already released. Their keyup is
        // normally never delivered, but letting go of Cmd first un-swallows it
        // — the token turns that late release into a no-op instead of an
        // unmatched key-up on the host.
        this._metaTapCodes = new Set();
        // e.code of a Cmd pressed with nothing else since: its release is a
        // Windows key tapped alone on the host, unless handleKeyUp says it
        // was not (see _tapCtrlUnderMeta).
        this._metaAloneCode = null;
        // e.code of the modifiers sendDesktopSwitch() released on the host to
        // clear the way for its synthetic chord. The user is still physically
        // holding them, so their real keyup is still coming — and would land on
        // the host as a release with no press behind it.
        this._swallowKeyUpCodes = new Set();
        // Mouse buttons currently held (1-based, as sent to the host). Same
        // reason as above, plus it feeds the held-input heartbeat below.
        this._heldMouseButtons = new Set();
        // Held-input heartbeat: see _sendInputState(). Repeats our held state
        // to the host so it can release everything when we go silent — a link
        // stall delays a RELEASE whose press already landed, and the host would
        // otherwise see the key down for the whole stall (typematic turns one
        // "r" into forty).
        this._inputStateInterval = null;
        // Whether the last beat carried anything. It buys the CLOSING beat:
        // one empty state after a burst, so the host hears "nothing is held"
        // once instead of only ever hearing what is.
        this._lastBeatHadState = false;

        // ── Clipboard bridge state ─────────────────────────────────────────
        // Enabled by a backend 'clipboardcaps' message, sent only when the
        // streamed host is the backend machine (shared clipboard).
        this._clipboardEnabled = false;
        // Swallowed Ctrl/Cmd+V keydown waiting for its native 'paste' event
        // ({ code, keydownMsg, injectCtrl, timer }).
        this._pendingPasteKey = null;
        // e.code of a V key whose keyup must be swallowed (the backend
        // already injected the complete paste chord).
        this._suppressPasteKeyUpCode = null;
        // Host clipboard text waiting for a user gesture to be written
        // locally (Safari requires a gesture for clipboard.writeText,
        // Firefox a <5s-old one; Chrome writes immediately).
        this._pendingClipboardWrite = null;

        // Bound handlers
        this._onKeyDown = (e) => this.handleKeyDown(e);
        this._onKeyUp = (e) => this.handleKeyUp(e);
        this._onKeyPress = (e) => this.handleKeyPress(e);
        // A dead key went out and its composition is still to come (true), and
        // the keystroke after it, held back for the character the browser
        // composes (see _deferComposedKey).
        this._deadPending = false;
        this._composedKey = null;
        this._onPaste = (e) => this.handlePaste(e);
        this._onPointerDownFlush = () => this._flushPendingClipboard();
        this._onWindowBlur = () => {
            this._stopEdgeTurn();
            this._releaseAllPhysKeys();
            this._penLift();
            this._nativeTouchCancel();
        };
        // Regaining window focus (Alt-Tab back from another app) may leave the
        // pointer over the streamed picture without a mousemove — re-apply the
        // cursor hide so the local arrow doesn't double the host cursor.
        this._onWindowFocus = () => this._refreshLocalCursorOnFocus();
        this._onMouseMove = (e) => this.handleMouseMove(e);
        this._onMouseDown = (e) => this.handleMouseDown(e);
        this._onMouseUp = (e) => this.handleMouseUp(e);
        this._onWheel = (e) => this.handleWheel(e);
        this._onGesture = (e) => this.handleGesture(e);
        this._onPointerLockChange = () => this.handlePointerLockChange();
        this._onPointerLockError = () => this._handlePointerLockError();
        this._onContextMenu = (e) => e.preventDefault();

        // ── Touch event handlers (mobile) ─────────────────────────────────
        // Without the pen's touches either, when the pen goes to the host as a
        // pen: an event that was the pen's alone never reaches them.
        // The pen's touches first, then native touch's fingers (#70): what is
        // left is the gestures'.
        this._onTouchStart = (e) => {
            const p = this._touchesBesidePen(e);
            const t = p && this._touchesBesideNative(p);
            if (t) this.handleTouchStart(this._touchesBesidePad(t));
        };
        this._onTouchMove = (e) => {
            const p = this._touchesBesidePen(e);
            const t = p && this._touchesBesideNative(p);
            if (t) this.handleTouchMove(this._touchesBesidePad(t));
        };
        this._onTouchEnd = (e) => {
            const p = this._touchesBesidePen(e);
            const t = p && this._touchesBesideNative(p);
            if (t) this.handleTouchEnd(this._touchesBesidePad(t));
        };

        // Touch state — laptop-trackpad model: relative cursor deltas,
        // tap = left click, two-finger tap = right click, two-finger drag =
        // scroll (or pinch = zoom), three-finger drag = pan the zoomed view.
        // Touch-screen mode swaps the one-finger drag for a real touchscreen
        // scroll (see StreamViewTouch.handleTouchMove).
        this._touchActive = false;
        this._touchStartX = 0;
        this._touchStartY = 0;
        this._touchLastX = 0;
        this._touchLastY = 0;
        this._touchStartTime = 0;
        this._touchFingerCount = 0;
        this._touchTapThreshold = 10; // px max distance for a tap (vs drag)
        this._touchTapTimeThreshold = 300; // ms max duration for a tap
        this._touchHadTwoFingers = false; // true if 2 fingers were active during the current touch sequence
        this._touchMaxFingers = 0; // max simultaneous fingers in the current sequence (1/2/3)
        this._touchMoved = false; // true once the primary finger moved past the tap threshold
        this._touchDragging = false; // true while a long-press drag holds the left button down
        this._touchScrollAnchored = false; // touch-screen scroll: cursor already posted under the finger
        this._touchLongPressTimer = null; // timer that engages drag after a still hold
        this._touchLongPressMs = 450; // ms hold (still) before a drag engages
        this._uiTouchX = 0; // start position of a tap on stream UI (buttons / stats card)
        this._uiTouchY = 0;
        // Pinch-zoom state (mobile): scale + pan applied to the streamed display only.
        this._zoom = 1; // current display scale (1..8)
        this._panX = 0; // pan offset in CSS px (applied before scale)
        this._panY = 0;
        this._panSamples = []; // recent {t, x, y} centroid samples (3-finger pan flick)
        this._panMomentumRaf = null; // rAF id for the inertial pan glide loop
        // Display state inherited from the view this one replaces (quality /
        // transport switch). Applied on the first decoded frame — the pan clamp
        // needs the real frame size. See restoreViewState().
        this._pendingViewState = null;
        this._pinchPrevDist = 0; // previous finger spacing during a multi-finger gesture
        this._pinchPrevCx = null; // previous centroid (of all touches)
        this._pinchPrevCy = null;
        this._twoFingerMode = null; // locked gesture for the current 2-finger sequence: 'zoom' | 'scroll'
        // Three-finger horizontal swipe at base zoom → host desktop switch.
        // Accumulated over the gesture (a single frame's delta is a few px),
        // and latched so one swipe moves exactly one desktop.
        this._threeFingerDx = 0;
        this._threeFingerDy = 0;
        this._threeFingerSwitched = false;
        this._lastMoveFingerCount = 0; // finger count of the last touchmove (reseed trackers on change)
        // Scroll (two-finger drag, or one finger in touch-screen mode): both axes,
        // amplified, with an inertial (momentum) glide after release.
        this._scrollScale = 4; // finger px → wheel delta units (faster scroll)
        // One finger on a touch screen is the content itself: amplifying it like
        // a trackpad would fling the page. ~1.5 keeps it near 1:1 with the finger.
        this._touchScrollScale = 1.5;
        this._scrollAccum = 0; // fractional vertical wheel-delta carry between frames
        this._scrollAccumX = 0; // same, horizontal
        // Same carry for the trackpad cursor. Without it a slow drag moved
        // nothing at all: each touchmove's delta is a fraction of a host pixel,
        // and rounding every one of them independently threw the whole gesture
        // away. See handleTouchMove().
        this._moveAccumX = 0;
        this._moveAccumY = 0;
        this._scrollSamples = []; // recent {t, x, y} centroid samples (flick velocity)
        // Same carry for the desktop wheel: a notch is 120 host units and a
        // browser delta rarely lands on a whole one. See handleWheel().
        this._wheelAccum = 0;
        this._wheelAccumX = 0;
        // Invert the notched wheel (Settings, per device), and leave the
        // trackpad as it scrolls here: only where a page can tell one from the
        // other, see stream/WheelSource.js.
        const wheelSource = opts.invertWheel === true ? wheelSourceSupport() : null;
        this._wheelInverter = wheelSource ? new WheelInverter(wheelSource) : null;
        this._wheelFlushTimer = 0;
        // A trackpad pinch zooms on the host as Ctrl+wheel: the pinch under
        // way ({ctrl, gesture, scale, timer}) and its fraction of a notch. See
        // stream/PinchZoom.js.
        this._pinch = null;
        this._pinchWheel = new PinchToWheel();
        this._gestureBound = false;
        this._scrollMomentumRaf = null; // rAF id for the inertial glide loop
        // Trackpad acceleration factor (CSS px → host deltas), user-configurable in Settings.
        this._touchSensitivity =
            typeof touchSensitivity === 'number' && touchSensitivity > 0 ? touchSensitivity : 2.0;
        // Mouse sensitivity (Settings, 1 = the counts the mouse reported). The
        // scaled motion keeps its fractions from one report to the next: at
        // 0.5, two one-count moves are one count, not zero.
        this._mouseSensitivity =
            typeof opts.mouseSensitivity === 'number' && opts.mouseSensitivity > 0
                ? opts.mouseSensitivity
                : 1;
        this._mouseCarryX = 0;
        this._mouseCarryY = 0;

        // Virtual keyboard (touch devices): hidden capture element + toggle button.
        this._kbdBtn = null;
        this._kbdCapture = null;
        this._kbdVisible = false;
        // The soft keyboard was seen taking room during this focus (#62).
        this._kbdSeenOpen = false;
        this._kbdBlurAt = 0; // timestamp of last capture blur
        this._onViewportResize = null; // VisualViewport handler (keyboard push-up)
        // A Mac's invisible key field, where its dead keys compose (see
        // _buildKeyField); null everywhere else.
        this._keyField = null;
        this._onKeyFieldPointerUp = null;

        // The owner's Buy me a coffee button in the bar (_mountSupportButton).
        this._supportBtn = null;

        // Mobile fullscreen button state
        this._mobileFsBtn = null;
        // Stream volume control (desktop header, left of the Fullscreen button).
        this._volumeCtl = null;

        // Mobile orientation tracking (see StreamViewFullscreen). _lastLandscape
        // is the orientation we last ACTED on: rotation signals arrive before
        // screen.orientation has settled, so the re-check probes diff against it.
        this._orientationMql = null;
        this._screenOrientation = null;
        this._onOrientationChange = null;
        this._lastLandscape = null;
        this._orientationSyncTimers = null;
        this._orientationSyncRaf = null;

        // CSS fallback fullscreen (when Fullscreen API fails, e.g. iOS canvas)
        this._cssFullscreen = false;
        // Native fullscreen on a phone or a tablet, which has the same way back
        // to the header (#62), and when it began (StreamViewFullscreen).
        this._touchFullscreen = false;
        // Native fullscreen on a computer: the header is gone there too, and
        // the handle and the combo bring it down (StreamViewFullscreen).
        this._deskFullscreen = false;
        this._touchFsEnteredAt = 0;
        // Set by the page's own exits, so the browser's are told apart (#62).
        this._fsExitAsked = false;
        // A portrait read held back while iOS settles a new fullscreen.
        this._orientationSettleTimer = null;
        // Its way back to the header (#62): the handle at the top, the header
        // brought down over the picture, and the timer that puts it away.
        /** @type {HTMLButtonElement | null} */
        this._fsHandleEl = null;
        /** @type {ReturnType<typeof setTimeout> | null} */
        this._fsBarTimer = null;
        // Its slide back up: the timer that ends it if its end is never
        // reported, and what stops listening for that end.
        /** @type {ReturnType<typeof setTimeout> | null} */
        this._fsBarOutTimer = null;
        /** @type {(() => void) | null} */
        this._fsBarOutStop = null;
        this._fsBarWired = false;
        // A mouse over the brought-down header holds it (_watchFsBarMouse).
        /** @type {HTMLElement | null} */
        this._fsBarMouseHeader = null;
        this._fsBarMouseIn = false;
        // Out of fullscreen too, the handle and not the header by default
        // (#83, StreamViewFullscreen._syncWinBar), and whether the handle's
        // last press was a slide, not a tap.
        this._winBar = false;
        this._fsHandleSlid = false;

        // Keyboard Lock (Chrome/Edge): while in native fullscreen, lock the
        // Escape key so it is delivered to our handler (and forwarded to the
        // host as VK_ESCAPE) instead of exiting fullscreen. Fullscreen is then
        // left only via the keyboard combo. Synced on every fullscreenchange.
        this._keyboardLocked = false;
        // Every key to the host in fullscreen, desktop mode included (the
        // viewer's option): without it only Escape is kept there.
        this._fullscreenAllKeys = opts.fullscreenAllKeys === true;
        // The header's middle (Fullscreen button, volume) is laid out again on
        // the way out, on every platform: a stream that started fullscreen
        // ("Start streams in fullscreen") hid both, and on a desktop nothing
        // else brought them back (issue #35).
        this._onFsChangeLock = () => {
            this._stopEdgeTurn();
            this._syncKeyboardLock();
            this._syncDeskFullscreen();
            this._updateMobileFsButtonVisibility();
        };
        // Transient on-screen hint element (reused for the fullscreen-exit tip).
        this._transientHintEl = null;
        this._transientHintTimer = null;

        // Visibility change: when returning from Alt-Tab, force browser to
        // re-composite all layers.  On Chrome Windows, the GPU compositor may
        // cache a corrupt layer (green tint from NV12→RGB bug in Canvas2D).
        // Invalidation via will-change toggle forces a fresh composite.
        this._onVisibilityChange = () => {
            // Going to background can swallow keyups — release everything so no
            // modifier stays stuck on the host.
            if (document.visibilityState === 'hidden') {
                this._stopEdgeTurn();
                this._releaseAllPhysKeys();
                this._penLift();
                this._nativeTouchCancel();
                this._touchPadLetGo();
                this._noteHiddenAfterError(performance.now());
            }
            if (document.visibilityState === 'visible' && !this._quitting) {
                this._resyncAfterHidden();
                // Coming back to the tab may leave the pointer over the picture
                // without a mousemove — re-hide the local cursor (double cursor).
                this._refreshLocalCursorOnFocus();
                const header = /** @type {HTMLElement} */ (
                    document.querySelector('.stream-header')
                );
                if (header) {
                    // Toggle will-change to force layer re-compositing
                    header.style.willChange = 'transform, opacity';
                    requestAnimationFrame(() => {
                        header.style.willChange = '';
                    });
                }
            }
        };

        // beforeunload: fire-and-forget quit when tab/window is closed
        this._onBeforeUnload = () => {
            if (this._quitting) return;
            // A player closing their tab only frees their own slot — the
            // owner's game and their invitation both survive it.
            if (this._playerMode) {
                navigator.sendBeacon(
                    '/api/share/player/leave',
                    new Blob(['{}'], { type: 'application/json' }),
                );
                return;
            }
            // The owner's: each stream's own quit ticket, signed as it started,
            // since a closing page cannot wait for the host's challenge.
            for (const body of BackendClient.quitBeaconBodies(this.host.uuid))
                navigator.sendBeacon(
                    `/api/hosts/${this.host.uuid}/quit`,
                    new Blob([JSON.stringify(body)], { type: 'application/json' }),
                );
        };

        // pagehide: iOS/WebKit rarely fires beforeunload (tab close, app close),
        // so the quit beacon must also be sent here. Sent even when
        // event.persisted is true (bfcache): the stream cannot survive a page
        // freeze, so a restored page would resume in a dead state anyway.
        this._onPageHide = () => {
            this._stopEdgeTurn();
            this._nativeTouchCancel();
            this._onBeforeUnload();
        };

        // Reference validity: false after a gap/error, true once a keyframe is decoded.
        // Delta frames are dropped when false to avoid corrupted output.
        this._referenceValid = true;
        // Last seen frameId for gap detection (frameId is optional per transport).
        this._lastFrameId = -1;

        // Decoder queue backpressure: a saturated decodeQueueSize is tolerated
        // for QUEUE_STALL_MS (transient bursts: TCP delivery on WSS, keyframe
        // decode cost on mobile) before deltas are dropped; the decoder is only
        // reset after QUEUE_RESET_MS of sustained saturation.
        this.DECODE_QUEUE_MAX = 8;
        this.QUEUE_STALL_MS = 200;
        this.QUEUE_RESET_MS = 1000;
        this._queueStallStart = 0;
        this._lastQueueFlushMs = -Infinity; // see DecodeQueuePolicy
        // Asks a native host for fewer frames when the decoder keeps a queue
        // it never empties (DecodeRateGovernor). Created on the first stats
        // tick that knows the rate to climb back to: the launch's setting, or
        // the fastest arrival seen when the launch did not say.
        this._streamFps = opts.streamFps > 0 ? opts.streamFps : 0;
        this._peakArrivalFps = 0;
        this._rateGovernor = null;
        // Tells a native host the moment a second frame waits at the decoder,
        // and when it no longer does (DecodeQueueSignal): a host streaming at
        // its own display's rate skips presents on it. Native host only.
        this._queueSignal = new DecodeQueueSignal();
        // Bench (plan framerate-hote): what the signal counts. decodeQueueSize
        // sees only what waits IN FRONT of the decoder; a hardware decoder
        // holds several more (8 frames measured behind a depth of 2 on
        // DualRTX's iGPU). 'pending' counts every frame given to decode() and
        // not yet out of it; 'delay' measures how long the oldest of them has
        // waited beyond a usual decode (DecodeDelay).
        this._queueSignalMode = '';
        try {
            this._queueSignalMode = localStorage.getItem('mw_decodequeue') || '';
        } catch (e) {}
        // 'delay30': the usual decode looked for over 30 s rather than 2 — a
        // decoder that stays saturated makes a short window's minimum its
        // queue, and the credit then stops holding it back.
        this._decodeDelay = new DecodeDelay(this._queueSignalMode === 'delay30' ? 30000 : 2000);
        // 'e2e': the same excess, counted from the frame's capture on the host
        // (backendTs) rather than from decode(): it also sees a queue in the
        // transport, or in front of the main thread — the N95's, which the
        // decoder-side signals missed. The clocks' offset cancels in the
        // excess over the minimum; 10 s of history.
        this._e2eDelay = new DecodeDelay(10000);
        // Last config applied to the decoder, re-applied after a queue flush.
        this._activeDecoderCfg = null;
        // Last EncodedVideoChunk timestamp (µs) — enforces monotonicity.
        this._lastChunkTs = -1;

        // IDR request state: if no keyframe arrives after buffering many frames
        // without decoder config, we ask the backend to request an IDR from Sunshine.
        // This is a safety net for the rare race where the initial IDR is lost.
        this._idrRequested = false;
        this._idrTimeout = null;
        // Timestamp of the last requestidr sent — drives the 1s retry in _requestIdr().
        this._lastIdrRequestMs = 0;
        // Terminal decoder failure (codec unusable in this browser): all
        // further video processing is skipped, an error overlay is shown.
        this._fatalDecodeError = false;

        // Proactive IDR scheduling: after the VideoDecoder is first configured,
        // request a clean keyframe to overwrite any green/corrupted first decode.
        // Only fires once per stream session (set true after scheduling).
        this._proactiveIdrScheduled = false;

        // Shortcuts slide auto-hide timer (5s after first frame)
        this._shortcutsTimeout = null;

        // Decoder recovery guard: prevents re-entrant recovery when the error
        // callback fires during setupDecoder() (called from within recovery).
        this._decoderRecovering = false;
        // Recovery attempt counter + limit: prevents infinite recovery loops if
        // the bitstream is fundamentally corrupted (e.g., persistent packet loss).
        this._recoveryAttempts = 0;
        this.MAX_RECOVERY_ATTEMPTS = 10;

        // Guard flag to prevent re-entrant quit() calls
        this._quitting = false;

        // Set when the session was taken over by another device, so the generic
        // disconnect path (onClose) stays silent — _handleTakeover() owns the exit.
        this._takenOver = false;

        // HEVC fallback: set to true when the browser does not support HEVC decoding
        // (e.g. Windows Chrome). The onQuit callback should detect this and re-launch
        // with H.264 forced via MoonlightApp.launchApp(host, app, 'h264').
        this._codecFallbackRequested = false;
        // Target {codec, hdr} for the next launch attempt, set by
        // _requestCodecFallback() following the HEVC HDR → AV1 HDR → HEVC SDR →
        // H.264 SDR chain. Read by MoonlightApp._onStreamingQuit().
        this._codecFallback = null;

        // Platform flag: Chrome Windows — gates the HEVC NV12 RGBA copyTo path
        // (green-tint workaround). Set by _logPlatformInfo() before first frame.
        this._isChromeWindowsHevc = false;

        // Annex B mode: true when the decoder was configured WITHOUT a description.
        // In this mode, EncodedVideoChunk data uses Annex B format (start codes)
        // instead of AVCC (length prefixes).  Chromium's keyframe validator
        // (AnalyzeAnnexB) only parses Annex B — without this, HEVC keyframes
        // are falsely rejected on Chrome/Edge.
        this._noDescription = false;

        this.render();

        // Show step 1 immediately (before WebRTC connection)
        this._updateStartupStep(1);

        // Hide the "click to capture" hint in normal mode (no pointer lock)
        if (!this._gamingMode && this.hintEl) {
            this.hintEl.style.display = 'none';
        }

        // Pre-flight: non-blocking connectivity check for diagnostics.
        // Runs in parallel with the WS connection — results help diagnose
        // cases where HTTPS works but WSS doesn't (proxy, antivirus, TLS).
        this._preflightConnectivityCheck();

        // Platform / feature detection — helps diagnose iOS WebKit issues
        // where WebCodecs or Canvas rendering may behave differently.
        this._logPlatformInfo();

        this.setupWebRtc();
        // Standby: no input until promote — a hidden view must never swallow
        // the keyboard/mouse of the live one. bindEvents() runs in activate().
        if (!this._standby) this.bindEvents();
        this.startRenderLoop();
        // Native-audio transports decode via the browser <audio> element; only
        // WSS needs the AudioPipeline.
        if (!this._nativeAudio) this.initAudioAsync();
    }

    // --- Connectivity pre-flight (non-blocking diagnostic) ------------------

    /**
     * Non-blocking HTTP(S) health check that runs in parallel with the
     * WebSocket connection attempt.  Logs the result to help diagnose
     * network issues when HTTPS works but WSS does not.
     *
     * Common failure patterns:
     *   - Timeout (5s) → firewall blocking port 443
     *   - TypeError (Failed to fetch) → DNS resolution failure or TLS cert error
     *   - OK + WS fails → proxy/antivirus intercepting WS upgrade specifically
     */
    async _preflightConnectivityCheck() {
        try {
            const controller = new AbortController();
            const timeoutId = setTimeout(() => controller.abort(), 5000);

            const resp = await fetch('/api/health', { signal: controller.signal });
            clearTimeout(timeoutId);

            if (resp.ok) {
                console.log(
                    '[PreFlight] HTTPS /api/health OK (status=' +
                        resp.status +
                        ') — server is reachable',
                );
            } else {
                console.warn(
                    '[PreFlight] HTTPS /api/health returned ' +
                        resp.status +
                        ' — unexpected status',
                );
            }
        } catch (err) {
            if (err.name === 'AbortError') {
                console.warn(
                    '[PreFlight] HTTPS /api/health timed out (5s) — ' +
                        'possible firewall blocking port 443',
                );
            } else {
                console.warn(
                    '[PreFlight] HTTPS /api/health failed: "' +
                        err.message +
                        '" — possible DNS or TLS issue',
                );
            }
        }
    }

    // --- Platform / feature detection ---------------------------------------

    /** Log browser platform and WebCodecs feature availability for diagnostics.
     *  Helps identify iOS WebKit limitations (createImageBitmap, AudioWorklet). */
    _logPlatformInfo() {
        const ua = navigator.userAgent || '';
        const isIOS = /iPad|iPhone|iPod/.test(ua) || (/Mac/.test(ua) && 'ontouchend' in document);
        const isSafari = /Safari\//.test(ua) && !/Chrome\//.test(ua);
        const hasVideoDecoder = typeof VideoDecoder !== 'undefined';
        const hasIsConfigSupported =
            hasVideoDecoder && typeof VideoDecoder.isConfigSupported === 'function';
        const hasCreateImageBitmap = typeof createImageBitmap !== 'undefined';
        const hasAudioWorklet = typeof AudioWorkletNode !== 'undefined';
        const hasCanvas2D = typeof CanvasRenderingContext2D !== 'undefined';
        const hasIsContextLost =
            hasCanvas2D && typeof CanvasRenderingContext2D.prototype.isContextLost === 'function';

        if (!hasIsContextLost) {
            console.warn(
                '[Platform] CanvasRenderingContext2D.isContextLost() is NOT supported ' +
                    '— Safari/WebKit limitation. Context loss detection disabled.',
            );
        }

        // Detect Chrome on Windows — the HEVC NV12 RGBA copyTo path
        // (green-tint workaround for Chrome Windows D3D11 compositor) is
        // only safe on Windows. Chrome macOS/iOS has a stride bug in
        // frame.copyTo({ format: 'RGBA' }) that causes 4x horizontal stretch.
        const _isChromeWin =
            /Chrome\//.test(ua) && /Windows/.test(ua) && !/Edg\//.test(ua) && !/OPR\//.test(ua);
        this._isChromeWindowsHevc = _isChromeWin;

        console.log(
            '[Platform] iOS=' +
                isIOS +
                ' Safari=' +
                isSafari +
                ' VideoDecoder=' +
                hasVideoDecoder +
                ' isConfigSupported=' +
                hasIsConfigSupported +
                ' createImageBitmap=' +
                hasCreateImageBitmap +
                ' AudioWorklet=' +
                hasAudioWorklet +
                ' Canvas2D=' +
                hasCanvas2D +
                ' isContextLost=' +
                hasIsContextLost +
                ' ChromeWinHEVC=' +
                _isChromeWin +
                ' UA: ' +
                ua.substring(0, 120),
        );

        if (isIOS || isSafari) {
            console.log(
                '[Platform] Running on Apple platform — ' +
                    'createImageBitmap(VideoFrame) requires iOS 17+ / Safari 17+. ' +
                    'If the screen is black, the Canvas2DRenderer fallback chain ' +
                    'should handle this automatically.',
            );
        }
    }

    // =========================================================================
    // Audio Pipeline
    // =========================================================================

    /**
     * Initialise the AudioPipeline asynchronously.
     *
     * Safe to call from the constructor — non-blocking.  Audio starts silently
     * until the worklet module loads (usually <100ms).
     */
    async initAudioAsync() {
        const ok = await this.audioPipeline.init();
        if (ok) {
            console.log('[StreamView] AudioPipeline ready');
            // Resume if the context was suspended (autoplay policy).
            // StreamView is created after a user click, so this usually succeeds.
            if (this.audioPipeline.context && this.audioPipeline.context.state === 'suspended') {
                await this.audioPipeline.resume();
            }
        } else {
            console.warn('[StreamView] AudioPipeline init failed — audio will be silent');
        }
    }

    /**
     * Handle an incoming Opus audio packet from the transport (DataChannel /
     * media-DC / WSS). Decoding to PCM happens inside AudioPipeline (WebCodecs).
     * @param {Uint8Array} sample - One raw Opus packet.
     */
    handleAudioSample(sample) {
        if (this._quitting) return;

        if (!this._audioLogged) {
            console.log(
                '[StreamView] Audio sample received, size=' +
                    sample.length +
                    ', writing to pipeline...',
            );
            this._audioLogged = true;
        }

        // Write to AudioPipeline (init may not be complete yet — safe to drop)
        // Standby: swallow samples — the live view owns the speakers until
        // promote (AudioPipeline has no gain control; not feeding it mutes it).
        if (this.audioPipeline && this.audioPipeline.ready && !this._standby) {
            this.audioPipeline.write(sample);
        }
    }

    // =========================================================================
    // DOM rendering
    // =========================================================================

    render() {
        // Remove any stale #stream-view left over from a previous session whose
        // teardown hasn't completed (e.g. relaunch/resume while the prior view is
        // still tearing down). Two containers would each carry their own
        // #stream-startup-overlay, and getElementById('stream-view') below would
        // resolve to the OLD one — leaving a step-2-stuck overlay visible on top
        // while the live overlay (this._startupOverlay) advances unseen.
        // A STANDBY view must NOT sweep: the live view it will replace is still
        // playing — the two coexist until promote.
        if (!this._standby) {
            document.querySelectorAll('#stream-view').forEach((stale) => stale.remove());
        }

        const el = document.createElement('div');
        el.id = 'stream-view';
        el.className = 'stream-overlay';
        // Every element lookup below is scoped to this root (el.querySelector),
        // so a hidden standby view resolves its OWN children even while the
        // live view's identically-id'd elements are still in the document.
        this._rootEl = el;
        if (this._standby) {
            // Hidden, not display:none — decode/render must keep presenting so
            // the promote can swap on an already-flowing surface.
            el.style.visibility = 'hidden';
        }
        const shell = shellIdentity();
        // The eye test's split screen: a lab key, and its button only with it.
        this._mwsrSplit = mwsrSplitWanted();
        el.innerHTML = `
            <div class="stream-header">
                <div class="stream-brand" aria-hidden="true">
                    ${
                        // The shell's own classes, and its own nesting: the name
                        // sits inside .instance-menu because that is where its
                        // padding and its right to shrink come from. No caret and
                        // no button — the switcher is a control, and this bar
                        // carries the information, not the control. The machine
                        // comes first: it is what the bar is there to say.
                        shell.name
                            ? `<span class="instance-menu"><span class="instance-name">${escapeHtml(
                                  shell.name,
                              )}</span></span>`
                            : ''
                    }
                    <span class="stream-brand-title">MoonlightWeb</span>
                    ${shell.version ? `<span class="version">${escapeHtml(shell.version)}</span>` : ''}
                </div>
                ${
                    // Wolf's console is reached with Ctrl+Alt+Shift+W, which a
                    // browser can swallow before it ever leaves the page. A
                    // native button is the only reliable way back, so it is
                    // offered wherever that console exists.
                    this._hasConsoleHotkey()
                        ? `<button class="btn btn-secondary stream-console-btn stream-ctl-prestart"
                                   id="btn-stream-console"
                                   title="${escapeHtml(t('stream.consoleHint'))}">${escapeHtml(
                                       t('stream.console'),
                                   )}</button>`
                        : ''
                }
                <button class="btn stream-quit-btn" id="btn-stream-quit">${t(
                    quitLabelKey({
                        playerMode: this._playerMode,
                        joined: this._joined,
                        compact: IS_MOBILE_OR_TABLET,
                    }),
                )}</button>
            </div>
            <div class="stream-canvas-area">
                <canvas id="stream-canvas" class="stream-canvas"></canvas>
                <video id="stream-video" class="stream-video" autoplay muted playsinline poster="${BLANK_POSTER}"></video>
                <audio id="stream-audio" autoplay playsinline></audio>
                <div id="stream-latency-mark" class="stream-latency-mark" hidden></div>
                <div id="stream-input-layer" class="stream-input-layer"></div>
                <img id="stream-client-cursor" class="stream-client-cursor" alt="" hidden>
                <img id="stream-host-pointer" class="stream-client-cursor" alt="" hidden>
                <div class="stream-click-hint" id="stream-hint">
                    ${t('stream.clickToCapture')}
                </div>
                <div class="stream-input-gate" id="stream-input-gate" role="status" hidden>
                    <span id="stream-input-gate-text"></span>
                    <button type="button" class="stream-input-gate-release"
                            id="stream-input-gate-release" hidden></button>
                </div>
                ${
                    this._mwsrSplit
                        ? `<button type="button" class="stream-mwsr-split" id="btn-mwsr-split"
                                   title="Ctrl+Alt+Shift+G">${mwsrSplitLabel(this._mwsrSplit.view)}</button>`
                        : ''
                }
            </div>
        `;
        document.getElementById('app').appendChild(el);

        // Stream owns the screen: hide the underlying app (header/content/footer)
        // so zoom/pan or the iOS keyboard can never reveal it behind the stream.
        document.body.classList.add('streaming-active');

        // Keep the device awake while streaming (prevents iPhone screen lock /
        // PC sleep after the idle timeout). Re-acquired on visibility change.
        // Standby: the live view already holds one — acquired on activate().
        if (!this._standby) this._acquireWakeLock();

        // Whole-surface input element: touch events are captured on the full
        // overlay (trackpad model), not just the canvas/video rectangle.
        this.streamEl = el;

        this.canvasArea = /** @type {HTMLElement} */ (el.querySelector('.stream-canvas-area'));
        this.canvas = /** @type {HTMLCanvasElement} */ (el.querySelector('#stream-canvas'));
        // Default GPU-accelerated 2D context — matches Mac Chrome behavior.
        // Mac Chrome handles NV12→RGBA correctly via Metal; Windows Chrome
        // should do the same via D3D11.
        // The Canvas2DRenderer owns the context now — it is created later, once
        // platform detection (_isChromeWindowsHevc) has run: the main-thread
        // renderer in setupWebRtc.onOpen, the worker renderer in _initVideoWorker.
        // render() must NOT touch the canvas here: a 2D context or a size set on
        // it would prevent transferControlToOffscreen() in worker mode.
        // Prevent browser default touch behaviors (scroll, zoom, pull-to-refresh)
        // on the WHOLE overlay — touches must never scroll/move <video>/<canvas>.
        this.streamEl.style.touchAction = 'none';
        this.streamEl.style.overscrollBehavior = 'none';
        this.canvas.style.touchAction = 'none';
        // Track the DOM output size for the renderer (WebGPU scales to it; the
        // worker has no DOM, so the size is forwarded as a 'resize' message).
        this._setupOutputSizeObserver();
        this._setupMediaRectInvalidation();
        // Video element for native RTP media track mode (webrtc-media)
        this.videoEl = /** @type {HTMLVideoElement} */ (el.querySelector('#stream-video'));
        // The header out of the way from the start, a handle to bring it (#83).
        this._syncWinBar();
        // A stream that starts fullscreen has the handle at once.
        this._syncDeskFullscreen();
        // The video never receives pointer/touch events directly: input is
        // handled by the overlay (touch) and canvas (mouse). This also blocks
        // iOS gestures that would drag or zoom the <video> element.
        this.videoEl.style.touchAction = 'none';
        this.videoEl.style.pointerEvents = 'none';
        if (this._transport === 'webrtc-media') {
            this.canvas.style.display = 'none';
            this.videoEl.style.display = 'block';
            // Minimize playout delay for real-time streaming
            if ('playoutDelayHint' in this.videoEl) {
                this.videoEl.playoutDelayHint = 0;
            }
            // Pass video element to WebRtcMedia for media track rendering
            if (this.webrtc && typeof this.webrtc.setVideoElement === 'function') {
                this.webrtc.setVideoElement(this.videoEl);
            }
        }

        // Native RTP Opus audio track target (webrtc / webrtc-media). The browser
        // decodes Opus (jitter buffer + FEC + PLC) and plays it through this
        // <audio> element. Wired before setupWebRtc() → connect() so ontrack finds
        // it. Unused on WSS (which decodes via the AudioPipeline).
        this.audioEl = /** @type {HTMLAudioElement} */ (el.querySelector('#stream-audio'));
        if (this.audioEl) {
            this.audioEl.style.display = 'none';
            // Standby: muted until promote (no double audio with the live view).
            if (this._standby) this.audioEl.muted = true;
            if (this._nativeAudio && this.webrtc) this.webrtc.audioElement = this.audioEl;
        }

        // Transparent input-capture layer covering the whole canvas/video area.
        // All mouse/wheel events bind here (not the canvas) so input works in
        // every transport: in webrtc-media the canvas is hidden and the <video>
        // has pointer-events:none, so without this layer the mouse was dead.
        // Sitting on top of <video> also fixes iOS Safari swallowing touches
        // over the video element.
        this.inputEl = /** @type {HTMLElement} */ (el.querySelector('#stream-input-layer'));
        this.inputEl.style.touchAction = 'none';
        // The split screen's button, above the input layer: nothing of a press
        // on it reaches the host, and it takes no focus (a Space for the host
        // would press it again).
        const splitBtn = el.querySelector('#btn-mwsr-split');
        if (splitBtn) {
            for (const type of [
                'pointerdown',
                'mousedown',
                'mouseup',
                'dblclick',
                'contextmenu',
                'wheel',
            ])
                splitBtn.addEventListener(type, (e) => {
                    e.stopPropagation();
                    if (type === 'mousedown' || type === 'contextmenu') e.preventDefault();
                });
            splitBtn.addEventListener('click', (e) => {
                e.stopPropagation();
                this._cycleMwsrSplit();
            });
        }
        // The pointer a touch screen draws for itself — see MOBILE_CURSOR_CLIENT_DRAWN.
        this._clientCursorEl = /** @type {HTMLImageElement} */ (
            el.querySelector('#stream-client-cursor')
        );
        // The host's pointer, where the host has it (stream/HostPointer.js).
        this._hostPointerEl = /** @type {HTMLImageElement} */ (
            el.querySelector('#stream-host-pointer')
        );
        if (this._latencyFlag) this._initLatencyProbe(el);

        // statusEl kept for backward compatibility — setStatus() is now a no-op
        this.statusEl = null;
        this.hintEl = /** @type {HTMLElement} */ (el.querySelector('#stream-hint'));
        this._inputGateEl = /** @type {HTMLElement} */ (el.querySelector('#stream-input-gate'));
        this._inputGateTextEl = /** @type {HTMLElement} */ (
            el.querySelector('#stream-input-gate-text')
        );
        this._inputGateReleaseEl = /** @type {HTMLButtonElement} */ (
            el.querySelector('#stream-input-gate-release')
        );
        if (this._inputGateReleaseEl) {
            // The strip floats over the picture, so each of these would
            // otherwise ALSO read as a gesture on the host's desktop — which,
            // while the gate is closed, is precisely the gesture that goes
            // nowhere. stopPropagation is enough for that: the trackpad
            // handlers sit on an ancestor and never see what stops here.
            //
            // What must NOT happen is preventDefault on touchstart. iOS Safari
            // takes that as "this touch is not a tap" and never synthesises the
            // click, so the button lit up under Bruno's finger on 07/09 and did
            // nothing at all. Hence the act on pointerup, which owes nothing to
            // that synthesis, with click kept for a keyboard's Enter/Space.
            for (const type of ['pointerdown', 'mousedown', 'mouseup', 'touchstart', 'touchend']) {
                this._inputGateReleaseEl.addEventListener(type, (e) => e.stopPropagation(), {
                    passive: false,
                });
            }
            const press = (e) => {
                e.stopPropagation();
                // Guarded rather than deduplicated: the button disables itself
                // on the first press, so a click arriving behind a pointerup
                // finds it already spent.
                if (this._inputGateReleaseEl.disabled) return;
                this._releaseInputBlock();
            };
            this._inputGateReleaseEl.addEventListener('pointerup', press);
            this._inputGateReleaseEl.addEventListener('click', press);
        }

        const consoleBtn = /** @type {HTMLElement} */ (el.querySelector('#btn-stream-console'));
        if (consoleBtn) {
            // The console takes over the stream in place: no navigation, no
            // teardown, just the keystroke Wolf is listening for.
            consoleBtn.onclick = () => this.sendConsoleHotkey();
        }

        /** @type {HTMLElement} */ (el.querySelector('#btn-stream-quit')).onclick = () =>
            this._handleManualQuit();

        // ── Share menu (owner only) ────────────────────────────────────────
        // Not mounted here: the Share button — like the keyboard and Wolf
        // console buttons — only shows up once the stream is really on screen
        // (_revealStreamControls, called from _markFirstFrame). A standby view
        // never mounts one either: it is invisible and about to replace the
        // live one, so activate() reveals its controls when it is promoted, or
        // the owner would lose the button (and with it every way to manage
        // their players) on a quality switch. A player has nothing to share.

        // ── Streaming stats overlay (top-center card, elegant styling) ─────
        this._overlayEl = document.createElement('div');
        this._overlayEl.id = 'stream-stats-overlay';
        this._overlayEl.className = 'stream-stats-overlay';
        // The stats markup is rebuilt twice a second, so it gets its own child
        // wrapper and the × button is appended once, next to it. A × living
        // inside the rebuilt markup was a moving target on touch: handleTouchEnd
        // clicks the element captured at touchstart, and a tick landing between
        // touchstart and touchend had already detached that node — the click
        // went nowhere (card stays open, × just blinks as it is re-rendered).
        this._statsBodyEl = document.createElement('div');
        this._statsBodyEl.className = 'stats-content';
        this._overlayEl.appendChild(this._statsBodyEl);
        // What the latency breakdown opens, in a wrapper of its own: on a
        // phone in portrait it is the part that scrolls, above the graph
        // (_updateOverlay, .stats-compact).
        this._statsMoreEl = document.createElement('div');
        this._statsMoreEl.className = 'stats-more';
        this._overlayEl.appendChild(this._statsMoreEl);
        this._overlayEl.appendChild(this._makeOverlayCloseBtn());
        // The last minute of every value above, drawn under them when the
        // breakdown is open. A SIBLING of the stats markup, not a child: that
        // markup is replaced wholesale twice a second, and a canvas inside it
        // would be destroyed — with its bitmap — on every tick.
        this._statsGraph = new StatsGraph();
        this._statsGraphEl = document.createElement('canvas');
        this._statsGraphEl.className = 'stats-graph';
        this._statsGraphEl.style.display = 'none';
        this._overlayEl.appendChild(this._statsGraphEl);
        this._bindStatsGraphHover(this._statsGraphEl);
        // Hidden until the first frame: there is nothing to measure yet, and
        // the centered startup overlay already reports the connection
        // progress. The CSS carries no display of its own, so without this the
        // empty card flashes on screen the moment the view is rendered.
        this._overlayEl.style.display = 'none';
        this._rootEl.appendChild(this._overlayEl);

        // The stats card can sit over the game; let the user drag it out of the
        // way. Position is intentionally not persisted so it resets to the
        // default (under the header, see _positionStatsOverlay) on every new
        // streaming session.
        this._makeStatsDraggable(this._overlayEl);
        // × hides the stats card for the rest of the session.
        this._overlayEl.addEventListener('click', (e) => {
            if (!(/** @type {Element} */ (e.target).closest('.overlay-close-btn'))) return;
            e.stopPropagation();
            e.preventDefault();
            this._closeOverlayEl(this._overlayEl);
        });
        this._bindLatencyDetailReveal(this._overlayEl);

        // ── Mouse-gaming-mode exit reminder (top-center, draggable) ────────
        // Discreet card that only appears once gaming mode has captured the
        // mouse. It reminds the single combo that frees the cursor, releases
        // the full keyboard lock and leaves fullscreen. Devices without a
        // mouse never use gaming mode, so it is never built there.
        if (supportsGamingMode()) {
            this._gamingOverlay = document.createElement('div');
            this._gamingOverlay.id = 'stream-gaming-overlay';
            this._gamingOverlay.className = 'stream-gaming-overlay';
            this._buildGamingOverlayContent();
            this._rootEl.appendChild(this._gamingOverlay);
            this._makeStatsDraggable(this._gamingOverlay);
        }

        // ── Cyberpunk "signal acquired" reveal ─────────────────────────────
        // Full-screen one-shot boot animation played the instant the first
        // frame arrives (see _playStreamReveal, triggered from step 3): a cyan
        // scan-beam sweep + RGB-glitch + HUD corner brackets that converge,
        // "materializing" the streamed screen. pointer-events:none so Stop
        // stays clickable; removes itself after ~1s.
        this._revealEl = document.createElement('div');
        this._revealEl.id = 'stream-reveal';
        this._revealEl.className = 'stream-reveal';
        this._revealEl.setAttribute('aria-hidden', 'true');
        this._revealEl.innerHTML =
            '<div class="reveal-grid"></div>' +
            '<div class="reveal-beam"></div>' +
            '<div class="reveal-glitch"></div>' +
            '<div class="reveal-brackets">' +
            '<span class="rb tl"></span><span class="rb tr"></span>' +
            '<span class="rb bl"></span><span class="rb br"></span>' +
            '</div>' +
            '<div class="reveal-text">' +
            t('stream.signalAcquired') +
            '</div>';
        this._revealEl.style.display = 'none';
        // Append to the canvas area (not the whole overlay) so the reveal only
        // covers the streamed image, leaving the header/letterbox untouched.
        this.canvasArea.appendChild(this._revealEl);

        // Start overlay update timer (every 500ms). The silent-decoder check,
        // the renderer fallback and the pipeline governors ride on it: they
        // read the same counters, whether the stats show or not.
        this._overlayInterval = setInterval(() => {
            this._checkSilentDecoder();
            this._checkRendererFailed();
            this._checkRendererCost();
            this._runPipelineGovernors(performance.now());
            this._updateOverlay();
        }, 500);

        // ── Keyboard shortcuts slide ────────────────────────────────────────
        this._shortcutsSlide = document.createElement('div');
        this._shortcutsSlide.id = 'stream-shortcuts-slide';
        this._shortcutsSlide.className = 'stream-shortcuts-slide';
        this._shortcutsSlide.style.display = 'none';
        this._buildShortcutsSlideContent();
        // Click/tap to dismiss the shortcuts/gesture hint immediately.
        // Use pointerdown/touchstart with stopPropagation: a plain 'click'
        // never fires on touch because handleTouchStart() preventDefaults the
        // bubbled touchstart on streamEl, suppressing the synthetic click.
        const dismiss = (e) => {
            e.stopPropagation();
            e.preventDefault();
            this._hideShortcutsSlide();
        };
        this._shortcutsSlide.addEventListener('pointerdown', dismiss);
        this._shortcutsSlide.addEventListener('touchstart', dismiss, { passive: false });
        this._rootEl.appendChild(this._shortcutsSlide);

        // ── Startup overlay (centered 3-step status) ───────────────────────
        this._startupOverlay = document.createElement('div');
        this._startupOverlay.id = 'stream-startup-overlay';
        this._startupOverlay.className = 'stream-startup-overlay';
        this._startupOverlay.innerHTML = [
            '<div class="startup-loader" aria-hidden="true">',
            '  <div class="startup-loader-ring"></div>',
            '</div>',
            '<div class="startup-step active" data-step="1">',
            '  <span class="startup-step-dot"></span>',
            '  <span class="startup-step-label">' + t('stream.connecting') + '</span>',
            '</div>',
            '<div class="startup-step" data-step="2">',
            '  <span class="startup-step-dot"></span>',
            '  <span class="startup-step-label">' + t('stream.startingVideo') + '</span>',
            '</div>',
            '<div class="startup-step" data-step="3">',
            '  <span class="startup-step-dot"></span>',
            '  <span class="startup-step-label">' + t('stream.streamReady') + '</span>',
            '</div>',
        ].join('');
        this._rootEl.appendChild(this._startupOverlay);

        // ── Header fullscreen button (desktop: always; mobile: landscape) ──
        this._mobileFsBtn = document.createElement('button');
        this._mobileFsBtn.id = 'btn-stream-fs';
        this._mobileFsBtn.className = 'btn-stream-fs';
        // In mouse gaming mode, advertise the fullscreen toggle combo right
        // on the button — mirrors the gaming-mode exit reminder (Z combo). The
        // button is only ever shown out of fullscreen, where the header is visible.
        this._mobileFsBtn.innerHTML =
            Icons.fullscreen +
            '<span class="fs-label">' +
            t('stream.fullscreen') +
            '</span>' +
            (this._gamingMode ? this._fsComboKeysHtml() : '');
        this._mobileFsBtn.title = t('stream.enterFullscreen');
        this._mobileFsBtn.addEventListener('click', (e) => {
            e.stopPropagation();
            // Same behaviour as the keyboard combo: toggle real browser
            // fullscreen of the stream (header hidden via :fullscreen CSS).
            this.toggleFullscreen();
        });
        // Scope to THIS view's own header (this._rootEl), never the global first
        // match: a hidden standby view is appended after the live one, so
        // document.querySelector('.stream-header') would resolve to the LIVE
        // view's header and inject this view's buttons there. On promote the old
        // view's teardown removes its whole #stream-view root — carrying the
        // now-active view's misplaced keyboard/fullscreen buttons away with it
        // (two keyboards during the swap, then none until a manual restart).
        const header = /** @type {HTMLElement} */ (this._rootEl.querySelector('.stream-header'));
        if (header) {
            // Insert before the quit button (first child)
            header.insertBefore(this._mobileFsBtn, header.firstChild);
        }
        this._buildVolumeControl(header);
        // Initial state: desktop = visible, mobile = landscape only
        this._updateMobileFsButtonVisibility();

        // ── Virtual keyboard (touch devices only) ──────────────────────────
        if (IS_TOUCH_DEVICE) {
            // Hidden capture element: focusing it opens the OS soft keyboard.
            // Key/text events are read here and forwarded to the host.
            // contenteditable (not <textarea>): a real form field makes iOS
            // Safari show its AutoFill accessory bar (passwords/cards/keyboard
            // switcher). A contenteditable element opens the soft keyboard with
            // none of that bar.
            this._kbdCapture = document.createElement('div');
            this._kbdCapture.id = 'stream-kbd-capture';
            this._kbdCapture.className = 'stream-kbd-capture';
            this._kbdCapture.setAttribute('contenteditable', 'true');
            this._kbdCapture.setAttribute('inputmode', 'text');
            this._kbdCapture.setAttribute('autocorrect', 'off');
            this._kbdCapture.setAttribute('autocapitalize', 'off');
            this._kbdCapture.setAttribute('spellcheck', 'false');
            this._kbdCapture.setAttribute('aria-hidden', 'true');
            // Out of the tab order: removes iOS's prev/next field-navigation
            // chevrons from the keyboard accessory bar (still programmatically
            // focusable via .focus()).
            this._kbdCapture.setAttribute('tabindex', '-1');
            this._rootEl.appendChild(this._kbdCapture);
            this._setupKeyboardCapture();

            // Header toggle button: keyboard glyph + tiny up arrow.
            this._kbdBtn = document.createElement('button');
            this._kbdBtn.id = 'btn-stream-keyboard';
            this._kbdBtn.className = 'btn-stream-kbd stream-ctl-prestart';
            this._kbdBtn.innerHTML = Icons.keyboard;
            this._kbdBtn.title = t('stream.showKeyboard');
            // A guest invited to watch has no keyboard to open: the keys would
            // reach nothing. Shown again if the owner hands them input.
            this._kbdBtn.hidden = !this._mouseAllowed;
            this._kbdBtn.addEventListener('click', (e) => {
                e.stopPropagation();
                this._toggleVirtualKeyboard();
            });
            // Right of the gamepad button, before Share and Stop: on its own on
            // the left it pushed the mark on the bar right.
            if (header) placeKeyboardButton(header, this._kbdBtn);

            // Special-keys bar shown above the soft keyboard (Win/Esc/Tab/
            // modifiers/Del + arrows). Latching modifiers carry into the next key.
            this._buildKbToolbar();

            // VisualViewport: shrink the overlay so the stream stays fully
            // visible above the soft keyboard (push-up, esp. portrait).
            if (window.visualViewport) {
                this._onViewportResize = () => this._handleViewportResize();
                window.visualViewport.addEventListener('resize', this._onViewportResize);
                window.visualViewport.addEventListener('scroll', this._onViewportResize);
            }

            // Hard scroll lock: the stream view never scrolls — any document
            // scroll (iOS auto-scroll to a focused field, rubber-banding) is
            // snapped straight back to the top.
            this._onWindowScroll = () => {
                if (window.scrollX || window.scrollY) window.scrollTo(0, 0);
            };
            window.addEventListener('scroll', this._onWindowScroll, { passive: true });
            // Both handlers above only react to a change. A page that arrived
            // already offset (see _handleViewportResize) never sends one, so
            // settle it once now.
            if (window.scrollX || window.scrollY) window.scrollTo(0, 0);
            if (this._onViewportResize) this._handleViewportResize();

            // Keep the soft keyboard open: while it is visible, prevent any tap
            // outside the capture (stream area, dark band under the resized
            // overlay, toolbar gaps/keys) from blurring the contenteditable.
            // Header controls (Stop / Fullscreen / Keyboard toggle) are excluded
            // so they still work. Capture phase + passive:false so preventDefault
            // runs before the browser moves focus, without stopping propagation
            // (the trackpad touch handlers still run).
            this._onDocKeepFocus = (e) => {
                if (!this._kbdVisible) return;
                const t = e.target;
                if (t === this._kbdCapture) return;
                if (t && t.closest && t.closest('.stream-header, .stream-fs-handle')) return;
                // Same exemption for the input-gate strip: its button is the
                // only way out of a session where nothing else responds, and
                // preventDefault here would swallow the tap that opens it.
                if (t && t.closest && t.closest('.stream-input-gate')) return;
                e.preventDefault();
            };
            document.addEventListener('touchstart', this._onDocKeepFocus, {
                capture: true,
                passive: false,
            });
            document.addEventListener('mousedown', this._onDocKeepFocus, { capture: true });
        }
    }

    // =========================================================================
    // WebCodecs VideoDecoder
    // =========================================================================

    // ── OffscreenCanvas video worker (opt-in) ───────────────────────────────
    // Create the worker, transfer the canvas, and start the decode+render
    // pipeline off the main thread. Called from setupWebRtc once platform
    // detection (_isChromeWindowsHevc) has run. Falls back to the main-thread
    // path if the Worker cannot be created (before the canvas is transferred).
    _initVideoWorker() {
        try {
            const worker = new Worker(new URL('../stream/VideoDecodeWorker.js', import.meta.url), {
                type: 'module',
            });
            // Transfer only AFTER the worker exists, so a construction failure
            // leaves the canvas intact for the main-thread fallback below.
            const offscreen = this.canvas.transferControlToOffscreen();
            worker.onmessage = (e) => this._onWorkerMessage(e.data);
            worker.onerror = (err) => {
                console.error('[StreamView] Video worker error:', err.message || err);
            };
            worker.postMessage(
                {
                    type: 'init',
                    canvas: offscreen,
                    videoCodec: this.videoCodec,
                    isChromeWindowsHevc: this._isChromeWindowsHevc,
                    transport: this._transport,
                    tearing: this._tearing,
                    webgpu: this._wantWebGpu,
                    algo: this._videoEnhancementAlgo,
                    ceiling: this._enhancerCeiling,
                    enhancerProfile: this._governorProfile(),
                    // 4:4:4 negotiated: mwsr reconstructs the chroma too.
                    yuv444: this._yuv444,
                    hdr: this._hdrEnabled,
                    pacing: this._pacingEnabled,
                    pacingMax: this._pacingMax,
                    frameSize: this._frameSize,
                    // mwsr's gaze zone (a lab key, phones and tablets only).
                    gazeZone: mwsrGazeWanted(),
                    // mwsr's zones from the native host (a lab key, asked at /start).
                    zoneMap: mwsrMapWanted(),
                    // mwsr 2 / 3's deblocking (the debug menu's), null otherwise.
                    deblock: this._mwsrDeblock,
                },
                [offscreen],
            );
            this._videoWorker = worker;
            // Forward the measured output size (worker has no DOM / ResizeObserver).
            this._applyOutputSize();
            console.log('[StreamView] Video worker started (OffscreenCanvas)');
        } catch (e) {
            console.error('[StreamView] Video worker init failed, using main thread:', e.message);
            this._useWorker = false;
            this._videoWorker = null;
            // Recover the main-thread render path (canvas not transferred yet).
            createVideoRenderer(this.canvas, {
                desynchronized: this._tearing,
                videoCodec: this.videoCodec,
                isChromeWindowsHevc: this._isChromeWindowsHevc,
                webgpu: this._wantWebGpu,
                algo: this._videoEnhancementAlgo,
                ceiling: this._enhancerCeiling,
                yuv444: this._yuv444,
                gazeZone: mwsrGazeWanted(),
                zoneMap: mwsrMapWanted(),
                mwsrSplit: this._mwsrSplit,
                deblock: this._mwsrDeblock,
                plainWebGl: this._plainWebGl,
                hdr: (this._useVideoSink && this._hdrEnabled) || this._hdrLinear,
                hdrTonemap: this._hdrTonemap,
                hdrLinear: this._hdrLinear,
                hdrExtTonemap: this._hdrExtTonemap,
                forceVideo: this._forceVideoSink,
                videoEl: this._useVideoSink ? this.videoEl : null,
            }).then((r) => {
                this._renderer = r;
                this._contentAge.attach(r);
                this._activeRendererKind = r.kind;
                this._notePresentation(r.kind);
                this._rendererHdrActive = !!r.hdrActive;
                this._createEnhancerGovernor(r);
                this._watchRendererCost(r);
                this._applyRendererSink(r);
                this._applyOutputSize();
                this.setupDecoder();
                this.startRenderLoop();
            });
        }
    }

    // Handle messages from the video worker (mirrors the main-thread side
    // effects that must stay on the UI thread: IDR requests, codec fallback,
    // status/overlay updates).
    _onWorkerMessage(m) {
        switch (m.type) {
            case 'requestidr':
                this._requestIdr(m.reason || 'worker');
                break;
            case 'rendererinfo':
                // Worker reports which renderer it created (for the stats overlay).
                this._activeRendererKind = m.kind;
                this._notePresentation(m.kind);
                this._rendererHdrActive = !!m.hdr;
                break;
            case 'codecfallback':
                // HEVC unsupported in this browser → re-launch with H.264.
                this._handleHevcFallback();
                break;
            case 'firstframe':
                console.log(
                    '[StreamView] firstframe received from worker, ' +
                        'alreadyRendered=' +
                        !!this._firstFrameRendered +
                        ' resolution=' +
                        (m.resolution || '?'),
                );
                if (m.resolution) this._resolution = m.resolution;
                // Always run _markFirstFrame, even if a previous path already
                // flipped _firstFrameRendered: the overlay teardown inside is
                // idempotent and must never be skipped, otherwise it stays
                // stuck on step 2 while the stream plays.
                this._markFirstFrame();
                break;
            case 'status':
                this.setStatus(m.state, m.msg);
                break;
            case 'counters': {
                // Approximate decode fps: push one timestamp per newly decoded frame
                // into the sliding window the overlay already uses.
                const dDecoded = m.decoded - this._workerLastDecoded;
                this._workerLastDecoded = m.decoded;
                const now = performance.now();
                for (let i = 0; i < dDecoded && i < 240; i++) this._fpsTimestamps.push(now);
                this.stats.received = m.received;
                this.stats.decoded = m.decoded;
                this.stats.rendered = m.rendered;
                this.stats.dropped = m.dropped;
                this.stats.recoveries = m.recoveries || 0;
                if (m.resolution && m.resolution !== this._resolution)
                    this._resolution = m.resolution;
                this._enhancerPassthrough = !!m.passthrough;
                // Client pipeline stages measured inside the worker (its own
                // clock), already averaged over its 2s window.
                if (m.clientDecodeMs > 0) this._clientDecodeStats.addSample(m.clientDecodeMs);
                if (m.clientQueueMs > 0) this._clientQueueStats.addSample(m.clientQueueMs);
                if (m.clientRenderMs > 0) this._clientRenderStats.addSample(m.clientRenderMs);
                // …and their tails, plus the main→worker hop, for the breakdown.
                if (m.clientStages) {
                    this._clientStages = m.clientStages;
                    const arrive = m.clientStages.arrive;
                    if (arrive && arrive.n > 0) this._clientArriveStats.addSample(arrive.avg);
                }
                // Worker-side pipeline observations (queues, draw split, drop
                // causes) — the overlay/console read the last snapshot posted.
                if (m.diag) this._workerDiag = m.diag;
                // Reserve the worker's pacer is currently holding (overlay only).
                if (m.pacer) this._pacerStats = m.pacer;
                break;
            }
            case 'enhancer':
                // The worker's governor stepped the enhancer up or down. The
                // user's setting is untouched — only what runs right now, and
                // what the overlay names.
                this._noteEnhancerStep(m.algo);
                this._videoEnhancementAlgo = m.algo;
                this._enhancerDegraded = !!m.degraded;
                this._rememberEnhancer(m.kind, ladderRung(m.algo), m.recoverAfterMs);
                break;
            case 'fatal':
                this._fatalDecodeError = true;
                this.setStatus('error', m.msg);
                break;
            case 'freezeframe':
                if (this._onFreezeFrame) this._onFreezeFrame(m.bitmap || null);
                else if (m.bitmap) m.bitmap.close();
                break;
            case 'probe-frame':
                // The worker presented a frame while a click-to-photon
                // measurement was on; sample the placeholder canvas now.
                if (this._latencyProbe) this._latencyProbe.onFramePresented();
                break;
        }
    }

    setupDecoder() {
        if (this.decoder) {
            console.log('[StreamView] Closing existing decoder');
            try {
                this.decoder.close();
            } catch (e) {}
            this.decoder = null;
        }
        this.decoderConfigured = false;
        this.decoderConfiguring = false;

        // No WebCodecs in this browser: there is no decoder to make. Said to
        // the transport chain at once, which goes to the browser's own WebRTC
        // video where one is left.
        if (!hasVideoDecoder()) {
            console.error('[StreamView] No VideoDecoder in this browser');
            if (this._reportConnectionFailed('decoder_unsupported')) return;
            this.setStatus('error', 'Codec not supported by browser');
            this.quit();
            return;
        }

        console.log('[StreamView] Creating new VideoDecoder');
        this.decoder = new VideoDecoder({
            output: (frame) => {
                // Log only the first decoded frame: per-frame logging floods
                // the console at 60fps and costs CPU on mobile.
                if (!this._firstDecoderOutputLogged) {
                    this._firstDecoderOutputLogged = true;
                    console.log(
                        '[StreamView] First decoded frame: ' +
                            (frame.displayWidth || frame.codedWidth) +
                            'x' +
                            (frame.displayHeight || frame.codedHeight) +
                            ' format=' +
                            (frame.format || 'null'),
                    );
                }
                if (this._checkOpaqueHdrFrame(frame)) {
                    frame.close();
                    return;
                }
                // AV1 padded past the picture: cut to the host's size, before
                // anything reads the frame (stream/FrameCrop.js).
                if (this.videoCodec === CODEC_AV1) frame = cropToAnnounced(frame, this._frameSize);
                this.onDecodedFrame(frame);
            },
            error: (err) => this._onDecoderError(err),
        });
        console.log('[StreamView] VideoDecoder created, state=' + this.decoder.state);
    }

    /**
     * The decoder threw. On a hidden page that is iOS taking the hardware
     * decoder back as the app goes to the background (Chrome and Safari on
     * an iPhone, "Decoder failure" a few hundred ms after "visibility hidden",
     * every one of the 13 in the prod log of 07-11/11): the stream did nothing
     * wrong. It is logged as what it is, and the decoder is rebuilt without
     * spending one of the recovery attempts meant for a broken stream — once
     * per spell in the background: a desktop tab keeps decoding while hidden,
     * and a decoder that keeps failing there is a broken stream again.
     */
    _onDecoderError(err) {
        const hidden = typeof document !== 'undefined' && document.visibilityState === 'hidden';
        const forgiven = hidden && !this._hiddenLossForgiven;
        if (forgiven) this._hiddenLossForgiven = true;
        if (hidden) {
            console.warn(
                '[StreamView] VideoDecoder lost while the page is hidden: ' +
                    (err && err.message) +
                    ' — rebuilt, a keyframe asked for when the page is back',
            );
        } else {
            console.error('[StreamView] VideoDecoder error:', err && err.message, err);
            if (err && err.code) console.error('[StreamView] Error code:', err.code);
        }
        console.warn(
            '[StreamView] ' + this._decoderTrail.line(err, performance.now(), this.videoCodec),
        );
        const before = this._recoveryAttempts;
        this._handleDecoderError(err, { hidden: forgiven });
        // Counted while the page still looked visible: the "hidden" that may
        // follow within IOS_ERROR_BEFORE_HIDDEN_MS gives it back.
        this._countedErrorAt = this._recoveryAttempts > before ? performance.now() : -1;
    }

    /**
     * The page went hidden at @p nowMs. A decoder error counted just before
     * it was iOS taking the decoder back (see IOS_ERROR_BEFORE_HIDDEN_MS):
     * its attempt is given back, and it takes this spell's one pardon, as
     * an error after the event would have. Returns whether it did.
     */
    _noteHiddenAfterError(nowMs) {
        const at = this._countedErrorAt;
        if (typeof at !== 'number' || at < 0) return false;
        this._countedErrorAt = -1;
        if (nowMs - at > IOS_ERROR_BEFORE_HIDDEN_MS || this._hiddenLossForgiven) return false;
        this._hiddenLossForgiven = true;
        // A frame decoded since has already reset the count.
        if (this._recoveryAttempts > 0) this._recoveryAttempts--;
        console.warn(
            '[StreamView] The decoder error ' +
                Math.round(nowMs - at) +
                ' ms before the page went hidden was iOS taking the decoder back — attempt given back',
        );
        return true;
    }

    /**
     * Recover from a VideoDecoder error by creating a new decoder and
     * requesting an IDR (keyframe) from the backend.
     *
     * The VideoDecoder is single-use: once it enters 'closed' state due to
     * a decoding error, it cannot be re-opened.  We must:
     *   1. Close the broken decoder.
     *   2. Create a new VideoDecoder via setupDecoder().
     *   3. Reset the NAL parser so SPS/PPS are re-extracted from the next
     *      keyframe.
     *   4. Clear pending frames — they reference corrupted/lost reference
     *      frames and cannot be decoded by the new decoder.
     *   5. Request an IDR from the backend so Sunshine sends a fresh keyframe.
     *
     * After recovery, the next keyframe triggers configureDecoder() which
     * reconfigures the new decoder and resumes normal playback.
     *
     * `opts.hidden`: the error came while the page was hidden (see
     * _onDecoderError) — the decoder is rebuilt the same way, but the
     * attempt is not counted.
     */
    _handleDecoderError(err, opts = {}) {
        // Guard: prevent recovery during quit (or the manual-quit animation)
        if (this._quitting || this._manualQuitting) return;
        // Guard: prevent re-entrant recovery (error callback may fire during
        // setupDecoder(), which would loop back to this method)
        if (this._decoderRecovering) return;
        this._diag.noteRecovery('reset');
        // Guard: limit total recovery attempts to avoid infinite loops on
        // a fundamentally broken connection. A decoder the system took back
        // from a hidden page says nothing about the stream.
        if (!opts.hidden) this._recoveryAttempts++;

        // Decode capability failure: the config passed isConfigSupported() but the
        // browser cannot actually decode it (e.g. Android Chrome with HEVC Main10
        // HDR — hardware advertises support but decoding errors every frame). If no
        // frame ever decoded after a few attempts and a fallback step exists, switch
        // codec/HDR instead of looping recovery until exhaustion. Checked BEFORE the
        // AV1 dead-end below so AV1 HDR can still fall back to HEVC SDR.
        if (this.stats.decoded === 0 && this._recoveryAttempts >= 3) {
            const target = this._computeCodecFallbackTarget();
            if (target) {
                console.warn(
                    '[StreamView] Decoder never produced a frame after ' +
                        this._recoveryAttempts +
                        ' attempts — triggering codec fallback',
                );
                this._requestCodecFallback();
                return;
            }
        }

        // AV1 decoder that NEVER produced a frame: the browser's AV1 decode is
        // broken despite isConfigSupported=true (WebKit bug in early Safari 18).
        // Retrying forever just spams IDR requests — fail with a clear message.
        // Reached only when no fallback step remains (e.g. AV1 SDR last resort).
        if (this.videoCodec === 'av1' && this.stats.decoded === 0 && this._recoveryAttempts >= 3) {
            console.error(
                '[StreamView] AV1 decoder never produced a frame after ' +
                    this._recoveryAttempts +
                    ' attempts — AV1 decoding is broken in this browser',
            );
            if (this._reportConnectionFailed('decoder_unsupported')) return;
            this._fatalDecodeError = true;
            if (this.decoder) {
                try {
                    this.decoder.close();
                } catch (e) {
                    /* ignore */
                }
                this.decoder = null;
            }
            this.decoderConfigured = false;
            this.pendingFrames = [];
            this.setStatus(
                'error',
                'AV1 decoding failed in this browser — select H.264 or HEVC in Settings',
            );
            return;
        }

        if (this._recoveryAttempts > this.MAX_RECOVERY_ATTEMPTS) {
            console.error(
                '[StreamView] Max recovery attempts (' +
                    this.MAX_RECOVERY_ATTEMPTS +
                    ') reached, giving up',
            );
            // Never decoded a single frame → WebCodecs is unusable here; a
            // native media transport may still work — advance the chain.
            if (this.stats.decoded === 0 && this._reportConnectionFailed('decoder_unsupported'))
                return;
            this.setStatus('error', 'Max recovery attempts exceeded');
            return;
        }
        this._decoderRecovering = true;

        console.warn(
            '[StreamView] Starting decoder recovery (' +
                this._recoveryAttempts +
                '/' +
                this.MAX_RECOVERY_ATTEMPTS +
                ') from: ' +
                (err ? err.message : 'unknown'),
        );

        // 1. Close the broken decoder
        if (this.decoder) {
            try {
                this.decoder.close();
            } catch (e) {
                /* ignore */
            }
            this.decoder = null;
        }
        this.decoderConfigured = false;
        this.decoderConfiguring = false;
        // Decoder error invalidates the reference: drop deltas until next keyframe.
        this._referenceValid = false;

        // 2. Clear frame queue — frames output by the old decoder are invalid
        //    once the decoder is closed
        for (const frame of this.frameQueue) {
            try {
                frame.close();
            } catch (e) {
                /* ignore */
            }
        }
        this.frameQueue = [];
        // The recovery gap is not network jitter: re-priming keeps the pacer
        // from reading it as one and pinning the reserve at MAX, and keeps the
        // stall detector from scoring the decoder's own hiccup as a link event.
        this._clearPacingTimer();
        if (this._framePacer) this._framePacer.reset();
        this._stallDetector.reset();

        // 3. Clear pending frames — they reference lost/corrupted reference
        //    frames and would produce more errors on the new decoder
        this.pendingFrames = [];

        // 4. Reset NAL parser to force re-extraction of SPS/PPS from the
        //    next keyframe
        this.nalParser.reset();

        // 5. Create a new decoder. Timed from here to the first frame it
        //    outputs: that is how long the picture was frozen, and the
        //    frames dropped meanwhile say what the recovery cost.
        if (!this._recoveryStartedPerf) {
            this._recoveryStartedPerf = performance.now();
            this._recoveryDroppedBefore = this.stats.dropped;
            this.stats.recoveries++;
        }
        this.setupDecoder();

        // 6. Request an IDR so Sunshine sends a clean keyframe
        this._requestIdr('decoder error');

        this.setStatus('connecting', 'Recovering...');

        this._decoderRecovering = false;
    }

    // Request an IDR from Sunshine via the backend. Level-triggered with a
    // 1s retry: a one-shot flag deadlocks the stream forever if the recovery
    // keyframe is lost or the backend 300ms throttle swallows a request
    // (frozen-stream bug on mobile WSS).
    _requestIdr(reason) {
        if (!this.webrtc) return;
        const now = performance.now();
        if (this._idrRequested && now - this._lastIdrRequestMs < 1000) return;
        this._idrRequested = true;
        this._lastIdrRequestMs = now;
        console.log('[StreamView] Requesting IDR (' + reason + ')');
        this._diag.noteRecovery('idr');
        // The reason goes along for the host's log: a guest that keeps asking
        // is otherwise a list of requests with no why (12/10, an H.264 guest
        // of the shared feed asking every second).
        this.webrtc.send({ type: 'requestidr', reason });
        this._recordCongestionEvent('sv:' + reason);
    }

    /**
     * Congestion monitor. Records one congestion signal — an IDR request
     * actually sent, a batch of backend backpressure drops, or receiver PLIs —
     * and fires onCongestion() when signals are SUSTAINED: ≥4 events within a
     * 20s window. The first 10s of the stream are ignored (startup recovery
     * traffic), and a 15s cooldown separates two detections — long enough for
     * the relaunched degraded stream to prove itself, short enough that a
     * still-congested stream escalates to the next ladder step quickly.
     */
    _recordCongestionEvent(reason) {
        if (!this.onCongestion || this._quitting || this._manualQuitting) return;
        const now = performance.now();
        if (now - this._startTime < 10000) return;
        // Every recorded signal (not just sustained detections) is reported so
        // the app can measure quiet time for the automatic quality upgrade.
        if (typeof this.onCongestionSignal === 'function') this.onCongestionSignal();
        this._congEvents.push(now);
        while (this._congEvents.length > 0 && now - this._congEvents[0] > 20000) {
            this._congEvents.shift();
        }
        if (this._congEvents.length >= 4 && now - this._congFiredAt > 15000) {
            this._congFiredAt = now;
            this._congEvents.length = 0;
            console.warn('[StreamView] Sustained congestion detected (last: ' + reason + ')');
            if (this.autoCeilingMeter) this.autoCeilingMeter.noteCongestion();
            this.onCongestion();
        }
    }

    configureDecoder() {
        if (this._quitting) return;
        // No WebCodecs: setupDecoder() has already handed the failure on.
        if (!hasVideoDecoder()) return;
        if (this.decoderConfigured || this.decoderConfiguring || !this.nalParser.isReady()) {
            return;
        }
        this.decoderConfiguring = true;
        const codecType = this.nalParser.codec;

        const desc = buildDescription(this.nalParser);
        if (!desc) {
            console.warn('[StreamView] Failed to build codec description');
            this.decoderConfiguring = false;
            return;
        }

        const codec = getCodecString(this.nalParser);
        if (!codec) {
            console.error('[StreamView] Could not determine codec string');
            this.decoderConfiguring = false;
            this.setStatus('error', 'Unknown codec');
            return;
        }

        // Detect HDR: true if the stream is 10-bit. HEVC: hvc1.2.x = Main10, and
        // RExt (hvc1.4.x) only when the SPS says 10-bit — 8-bit 4:4:4 is RExt
        // too and is SDR. AV1: av01.x.x.10 = 10-bit (HDR).
        const isHdr = isHevcHdrProfile(codec, this.nalParser.sps) || isAv1HdrProfile(codec);
        this._hdrNegotiated = isHdr;

        console.log(
            '[StreamView] Configuring VideoDecoder: codec=' +
                codec +
                ' descLen=' +
                desc.length +
                ' codecType=' +
                this.nalParser.codec +
                ' hdr=' +
                isHdr,
        );

        if (!VideoDecoder.isConfigSupported) {
            console.error('[StreamView] WebCodecs VideoDecoder not available');
            this.decoderConfiguring = false;
            this.setStatus('error', 'WebCodecs not supported');
            return;
        }

        const applyConfig = (cfg, noDescription = false, hw = true) => {
            // `hw` is what the probe in tryCodecs found out: a hardware decoder
            // is asked for only when isConfigSupported said one exists.
            const _doConfigure = (config, hwAccel) => {
                let cfgToUse;
                if (this._hdrYuv) {
                    // The HDR readback paths (ACES tone-map, or the linear HDR
                    // canvas) need CPU-readable frames: hardware decoders output
                    // opaque frames (format=null) on which VideoFrame.copyTo /
                    // allocationSize are unsupported. Force a software decoder so
                    // the YUV planes can be read back.
                    cfgToUse = { ...config, hardwareAcceleration: 'prefer-software' };
                } else if (hwAccel) {
                    cfgToUse = { ...config, hardwareAcceleration: 'prefer-hardware' };
                } else {
                    cfgToUse = config;
                }
                try {
                    this.decoder.configure(cfgToUse);
                    this.decoderConfigured = true;
                    this.decoderConfiguring = false;
                    this._noDescription = noDescription;
                    // Kept for _flushDecodeQueue: reset() unconfigures the decoder.
                    this._activeDecoderCfg = cfgToUse;
                    console.log(
                        '[StreamView] VideoDecoder configured: codec=' +
                            cfgToUse.codec +
                            ' hwAccel=' +
                            (cfgToUse.hardwareAcceleration || 'none') +
                            ', dequeuing ' +
                            this.pendingFrames.length +
                            ' pending frames',
                    );
                    this.flushPendingFrames();

                    // Proactive IDR after initial decoder configuration.
                    // The first decoded frame from a freshly configured decoder may
                    // contain green/corrupted pixels because the decoder's internal
                    // buffers (reference frames, MV predictors) are uninitialized.
                    // We request an IDR ~250ms after config so Sunshine sends a clean
                    // keyframe that overwrites any corrupted first-frame output.
                    if (!this._proactiveIdrScheduled) {
                        this._proactiveIdrScheduled = true;
                        setTimeout(() => {
                            if (!this._quitting && this.webrtc) {
                                console.log(
                                    '[StreamView] Proactive IDR after initial decoder config',
                                );
                                this.webrtc.send({ type: 'requestidr' });
                            }
                        }, 250);
                    }

                    return true;
                } catch (e) {
                    console.error('[StreamView] decoder.configure() failed:', e.message, e);
                    this.decoderConfiguring = false;
                    // Re-throw NotSupportedError to trigger HW fallback
                    if (hwAccel && e.name === 'NotSupportedError') {
                        throw e;
                    }
                    return false;
                }
            };

            try {
                // Phase 1: try with hardware acceleration
                return _doConfigure(cfg, hw);
            } catch (hwErr) {
                // Phase 2: fallback to software when prefer-hardware is not supported
                console.warn(
                    '[GPU] prefer-hardware rejected (' +
                        hwErr.message +
                        '), falling back to software',
                );
                return _doConfigure(cfg, false);
            }
        };

        const tryCodecs = (configs, index, onExhausted) => {
            if (index >= configs.length) {
                onExhausted();
                return;
            }

            const cfg = configs[index];
            const noDescription = cfg._noDescription === true;
            const next = () => tryCodecs(configs, index + 1, onExhausted);
            // Probe what _doConfigure will actually configure, preference
            // included. configure() does not throw for a preference the browser
            // cannot honour — the decoder fails asynchronously with "Unsupported
            // configuration", which reads as a decoder error and not as a
            // config to change: the recovery loop reconfigured the same
            // prefer-hardware ten times on a Linux Chrome without VA-API, then
            // gave the whole transport up (decoder_unsupported → the media
            // transport, which has no client-drawn cursor — issue #15). Two
            // cases the plain config hid:
            //   • the readback paths force prefer-software, and e.g. Chrome has
            //     no software HEVC;
            //   • prefer-hardware on a machine with no hardware decoder, where
            //     the plain config probes "supported" through its software one.
            // So the preference is probed, and when hardware is refused the
            // same codec is tried in software BEFORE moving to the next codec.
            if (this._hdrYuv) {
                VideoDecoder.isConfigSupported({ ...cfg, hardwareAcceleration: 'prefer-software' })
                    .then((result) => {
                        if (!result.supported) {
                            console.warn(
                                '[StreamView] Config NOT supported: codec=' +
                                    cfg.codec +
                                    ', trying next',
                            );
                            next();
                        } else if (!applyConfig(cfg, noDescription, false)) next();
                    })
                    .catch((err) => {
                        console.error(
                            '[StreamView] isConfigSupported error for codec=' + cfg.codec + ':',
                            err.message,
                            err,
                        );
                        next();
                    });
                return;
            }
            VideoDecoder.isConfigSupported({ ...cfg, hardwareAcceleration: 'prefer-hardware' })
                .then((hwResult) => {
                    if (hwResult.supported) {
                        if (!applyConfig(cfg, noDescription, true)) next();
                        return;
                    }
                    console.warn(
                        '[GPU] prefer-hardware not supported for codec=' +
                            cfg.codec +
                            ', probing software',
                    );
                    return VideoDecoder.isConfigSupported(cfg).then((result) => {
                        if (result.supported) {
                            if (!applyConfig(cfg, noDescription, false)) next();
                        } else {
                            console.warn(
                                '[StreamView] Config NOT supported: codec=' +
                                    cfg.codec +
                                    ', trying next',
                            );
                            next();
                        }
                    });
                })
                .catch((err) => {
                    console.error(
                        '[StreamView] isConfigSupported error for codec=' + cfg.codec + ':',
                        err.message,
                        err,
                    );
                    tryCodecs(configs, index + 1, onExhausted);
                });
        };

        // The size the host really encodes, read from the SPS: Edge's hardware
        // HEVC decoder crops every frame to the configured size (issue #23,
        // see getPictureSize). 1080p only when the SPS cannot be read.
        const pic = getPictureSize(this.nalParser);
        const codedSize = pic
            ? { codedWidth: pic.width, codedHeight: pic.height }
            : { codedWidth: 1920, codedHeight: 1080 };
        const shared = { ...codedSize, optimizeForLatency: true };

        // Decoder color space: HDR (BT.2020 + PQ) or SDR (BT.709).
        // HDR is detected from the codec string (HEVC Main10 / AV1 10-bit).
        // HDR content uses ST 2084 (PQ) transfer, BT.2020 color primaries,
        // and either YCbCr (matrix: 'bt2020ncl') or RGB (full range).
        const vColor = isHdr
            ? {
                  colorSpace: {
                      primaries: 'bt2020',
                      transfer: 'pq',
                      matrix: 'bt2020-ncl',
                      fullRange: false,
                  },
              }
            : {
                  colorSpace: {
                      primaries: 'bt709',
                      transfer: 'bt709',
                      matrix: 'bt709',
                      fullRange: false,
                  },
              };

        // Build configs: for HEVC, try Annex B (no description) first.
        // Chromium's keyframe validator (AnalyzeAnnexB) only parses start-code
        // format — without Annex B, HEVC keyframes are falsely rejected on
        // Chrome/Edge.  Non-Chromium browsers fall back to AVCC + description.
        const configsToTry = [];
        let fallbacks =
            codecType === CODEC_HEVC ? HEVC_FALLBACK_CODEC_STRINGS : H264_FALLBACK_CODEC_STRINGS;
        // HDR (10-bit) stream: never fall back to an 8-bit Main profile codec
        // string. An 8-bit decoder configures fine for a 10-bit bitstream but then
        // throws "Decoding error" on every frame (observed on Android Chrome, which
        // has no HEVC Main10 WebCodecs support) → infinite recovery spiral. Keep only
        // Main10 profiles; if none are supported, the chain exhausts and degrades
        // gracefully to an H.264 re-launch via _handleHevcFallback().
        let annexbStrings = HEVC_ANNEXB_CODEC_STRINGS;
        if (isHdr && codecType === CODEC_HEVC) {
            fallbacks = fallbacks.filter((c) => isHevcHdrProfile(c));
            annexbStrings = annexbStrings.filter((c) => isHevcHdrProfile(c));
        }
        // A 4:4:4 stream, the same way: a 4:2:0 profile configures fine and
        // then fails every frame, three errors make a codec fallback, and the
        // viewer ends in H.264 4:2:0 without a word (25/09/2026, an SDR HEVC
        // RExt stream on Chrome with an AMD iGPU). Only the stream's own
        // profile is tried; refused, the chain goes to the fallback at once.
        if (isChroma444Profile(codec)) {
            fallbacks = fallbacks.filter((c) => isChroma444Profile(c));
            annexbStrings = annexbStrings.filter((c) => isChroma444Profile(c));
        }
        // Chrome WebCodecs has historically rejected HEVC configs that include
        // an explicit colorSpace. We attempt it as the primary config for HEVC
        // too; if Chrome rejects it, the fallback chain skips to the next
        // config (without colorSpace) automatically.
        const colorConfig = {
            codec: codec,
            description: desc.buffer,
            ...shared,
            ...vColor,
        };

        // ── HEVC Annex B phase (no description) ──
        // Chromium keyframe validator only handles start codes.  Try Annex B
        // configs first; if all fail, fall back to AVCC with description.
        if (codecType === CODEC_HEVC) {
            const annexBCfgs = [];
            const hev1Primary = codec.replace(/^hvc1/, 'hev1');
            annexBCfgs.push({ codec: hev1Primary, ...shared, ...vColor, _noDescription: true });
            annexBCfgs.push({ codec: hev1Primary, ...shared, _noDescription: true });
            for (const fb of annexbStrings) {
                if (fb === hev1Primary) continue;
                annexBCfgs.push({ codec: fb, ...shared, ...vColor, _noDescription: true });
                annexBCfgs.push({ codec: fb, ...shared, _noDescription: true });
            }

            tryCodecs(annexBCfgs, 0, () => {
                this._tryHevcAvccConfigs(codec, desc, fallbacks, shared, vColor);
            });
            return;
        }

        // H.264 path: AVCC with description (no Annex B needed)
        configsToTry.push(colorConfig);

        for (const fbCodec of fallbacks) {
            if (fbCodec === codec) continue;
            // With colorSpace (works on Chrome desktop)
            configsToTry.push({
                codec: fbCodec,
                description: desc.buffer,
                ...codedSize,
                optimizeForLatency: true,
                ...vColor,
            });
            // Without colorSpace (Safari iOS does not support colorSpace in configure())
            configsToTry.push({
                codec: fbCodec,
                description: desc.buffer,
                ...codedSize,
                optimizeForLatency: true,
            });
        }

        // ── Additional fallback variants for H.264 ─────────────────────────
        // Safari iOS (WebKit) may reject configs with optimizeForLatency (Chrome
        // proprietary extension) or with explicit colorSpace (BT.709 in our configs).
        // These variants strip one variable at a time, mirroring the HEVC fallback
        // chain above.
        if (codecType === CODEC_H264) {
            // Variant A: no optimizeForLatency (not supported by Safari WebCodecs)
            configsToTry.push({
                codec: codec,
                description: desc.buffer,
                ...codedSize,
            });
            // Variant B: no optimizeForLatency, no codedWidth/codedHeight
            configsToTry.push({
                codec: codec,
                description: desc.buffer,
            });
            // Variant C: use Uint8Array directly (some Safari versions reject
            // ArrayBuffer-based description)
            configsToTry.push({
                codec: codec,
                description: desc,
                ...codedSize,
                optimizeForLatency: true,
            });
            // Last resort: bare codec string, no description at all.
            // Safari iOS may auto-detect the H.264 config from the bitstream.
            configsToTry.push({
                codec: codec,
                optimizeForLatency: true,
            });
            configsToTry.push({
                codec: codec,
            });
        }

        tryCodecs(configsToTry, 0, () => {
            // A High 4:4:4 stream nothing here decodes: avc3 below is Baseline,
            // 4:2:0 — the same trap as a Main string for HEVC RExt. The way out
            // is H.264 without 4:4:4 (_computeCodecFallbackTarget).
            if (isChroma444Profile(codec)) {
                console.warn('[StreamView] No decoder for H.264 High 4:4:4 — H.264 4:2:0 fallback');
                this.decoderConfiguring = false;
                this._requestCodecFallback();
                return;
            }
            // All avc1 configs exhausted — try avc3 (in-band SPS/PPS).
            // Some browsers/devices prefer avc3 over avc1 for hardware decoding.
            console.warn('[GPU] All avc1 configs rejected, trying avc3 (in-band SPS/PPS)');
            const avc3Configs = [
                { codec: 'avc3.42E01E', ...shared, ...vColor, optimizeForLatency: true },
                { codec: 'avc3.42E01E', ...shared, optimizeForLatency: true },
                { codec: 'avc3.42E01E', ...shared },
            ];
            tryCodecs(avc3Configs, 0, () => {
                console.error('[StreamView] All H.264 configs (including avc3) rejected');
                this.decoderConfiguring = false;
                this.setStatus('error', 'Codec not supported by browser');
            });
        });
    }

    /**
     * Phase B for HEVC: try AVCC configs with codec description.
     * Called when all Annex B (no-description) configs were exhausted.
     * On total exhaustion, triggers H.264 fallback via _handleHevcFallback().
     */
    _tryHevcAvccConfigs(codec, desc, fallbacks, shared, vColor) {
        const cfgs = [];

        cfgs.push({ codec, description: desc.buffer, ...shared, ...vColor });
        cfgs.push({ codec, description: desc.buffer, ...shared });

        for (const fb of fallbacks) {
            if (fb === codec) continue;
            cfgs.push({ codec: fb, description: desc.buffer, ...shared, ...vColor });
            cfgs.push({ codec: fb, description: desc.buffer, ...shared });
        }

        cfgs.push({ codec, description: desc, ...shared });
        cfgs.push({ codec, description: desc.buffer, optimizeForLatency: true });
        cfgs.push({
            codec,
            description: desc.buffer,
            codedWidth: shared.codedWidth,
            codedHeight: shared.codedHeight,
        });
        cfgs.push({ codec, description: desc.buffer });
        cfgs.push({ codec, ...shared });
        cfgs.push({ codec, optimizeForLatency: true });

        const tryNext = (idx) => {
            if (idx >= cfgs.length) {
                console.warn('[StreamView] Phase B exhausted, H.264 fallback');
                this.decoderConfiguring = false;
                this._handleHevcFallback();
                return;
            }
            const cfg = cfgs[idx];
            VideoDecoder.isConfigSupported(cfg)
                .then((r) => {
                    if (r.supported) {
                        try {
                            this.decoder.configure(cfg);
                            this.decoderConfigured = true;
                            this.decoderConfiguring = false;
                            this._noDescription = false;
                            console.log('[StreamView] Phase B OK: ' + cfg.codec);
                            this.flushPendingFrames();
                        } catch (e) {
                            console.error('[StreamView] Phase B configure() fail:', e.message);
                            this.decoderConfiguring = false;
                            // configure() throw leaves decoder in unknown state — abort
                            this._handleHevcFallback();
                        }
                    } else {
                        tryNext(idx + 1);
                    }
                })
                .catch((err) => {
                    console.error('[StreamView] Phase B isConfigSupported error:', err.message);
                    tryNext(idx + 1);
                });
        };
        tryNext(0);
    }

    /**
     * Handle HEVC decoder fallback when the browser does not support HEVC decoding.
     *
     * On Windows Chrome, VideoDecoder.isConfigSupported() returns false for all
     * HEVC configurations because Chrome lacks the HEVC codec entirely (unlike
     * Edge which licenses it from Microsoft).
     *
     * This method:
     *   1. Sets _codecFallbackRequested so MoonlightApp can detect the fallback
     *      and re-launch with H.264 forced.
     *   2. Sends a diagnostic message via the DataChannel for backend logging.
     *   3. Calls quit() to stop the current stream — the onQuit callback in
     *      MoonlightApp._onStreamingQuit() will detect _codecFallbackRequested
     *      and automatically re-launch with H.264.
     */
    _handleHevcFallback() {
        this._requestCodecFallback();
    }

    /**
     * Request the next codec/HDR step when the current decode config is
     * unsupported by the browser. Fallback chain:
     *
     *   HEVC HDR → AV1 HDR → HEVC SDR → H.264 SDR → (give up)
     *
     * The chosen target is stored in this._codecFallback; MoonlightApp's
     * _onStreamingQuit() reads it and re-launches with the forced codec/HDR.
     * When no step remains (already H.264 SDR), the stream errors out normally.
     */
    _requestCodecFallback() {
        // Guard: only request the fallback once (decoder errors fire repeatedly).
        // _manualQuitting: Stop pressed — a fallback flag set now would make
        // _onStreamingQuit() relaunch the session the user just stopped.
        if (this._codecFallbackRequested || this._quitting || this._manualQuitting) return;
        this.decoderConfiguring = false;

        const target = this._computeCodecFallbackTarget();

        if (!target) {
            // Already H.264 SDR — nothing left to try with WebCodecs. A native
            // media transport (<video> RTP) decodes through the browser's normal
            // media stack and may still work (e.g. GPU-less boxes / browsers
            // without WebCodecs H.264): hand off to the transport chain first.
            this._codecFallback = null;
            this._codecFallbackRequested = false;
            console.error('[StreamView] Codec fallback exhausted (H.264 SDR unsupported)');
            if (this._reportConnectionFailed('decoder_unsupported')) return;
            this.setStatus('error', 'Codec not supported by browser');
            this.quit();
            return;
        }

        const cur = (this.videoCodec === 'auto' ? 'hevc' : this.videoCodec).toLowerCase();
        this._codecFallback = target;
        this._codecFallbackRequested = true;
        // An 8-bit 4:2:0 HEVC this browser could not decode: the browser keeps
        // the verdict, and Auto asks it H.264 from the next launch on
        // (CodecAuto.hevcFailedHere). Not an HDR or a 4:4:4 HEVC, which fail
        // where plain HEVC may still decode.
        if (cur === 'hevc' && !this._hdrEnabled && !this._yuv444 && target.codec === 'h264')
            noteHevcFailed();
        // The same for an 8-bit AV1, which Auto asks where HEVC failed: H.264
        // from the next launch on (CodecAuto.av1FailedHere).
        if (cur === 'av1' && !this._hdrEnabled && !this._yuv444 && target.codec === 'h264')
            noteAv1Failed();

        console.warn(
            `[StreamView] Codec fallback: ${cur}${this._hdrEnabled ? ' HDR' : ''} → ` +
                `${target.codec}${target.hdr ? ' HDR' : ' SDR'}`,
        );

        // Best-effort diagnostic for backend logging (stream is about to stop).
        try {
            if (this.webrtc && typeof this.webrtc.send === 'function') {
                this.webrtc.send({
                    type: 'codec_fallback',
                    from: cur,
                    to: target.codec,
                    hdr: target.hdr,
                });
            }
        } catch (e) {
            // Ignore send errors — the stream is about to be torn down
        }

        // Quit the stream. MoonlightApp._onStreamingQuit() will detect
        // _codecFallback and re-launch with the next codec/HDR step.
        this.quit();
    }

    /**
     * A guest on the native host's shared feed: the feed goes H.264 for
     * everyone (another guest's browser decodes no HEVC) and the one this page
     * watches ends in a moment. Back in, in H.264, exactly as this page's own
     * codec fallback comes back — the app relaunches it on the quit.
     */
    _followFeedCodec(codec) {
        if (codec !== 'h264' || !this._playerMode) return;
        if (this._codecFallbackRequested || this._quitting || this._manualQuitting) return;
        const cur = (this.videoCodec === 'auto' ? 'hevc' : this.videoCodec).toLowerCase();
        if (cur === 'h264') return;
        console.warn('[StreamView] The shared feed goes H.264 — rejoining in it');
        this._codecFallback = { codec: 'h264', hdr: false };
        this._codecFallbackRequested = true;
        this.quit();
    }

    /**
     * A decoder gone silent: chunks keep going in, no picture comes out, and
     * WebCodecs says nothing (SilentDecoderWatch). Checked on the overlay's
     * tick, for the main thread's decoder and the worker's alike.
     *
     * On a stream that rides losses out, that is this device's decoder failing
     * under the refresh wave — the Freebox Player POP's does, for good, a few
     * seconds in. On keyframes already, from a host that heals a loss by a
     * reference repair, the repairs are what is left: the same box falls
     * silent every 2.5 s under AMF's long-term references at 30 fps. Either
     * way the device keeps the verdict and the session comes back, the same
     * app in the same codec, relaunched the way a codec fallback is — at most
     * twice, one verdict each. Not a guest: the feed is the owner's, and it
     * would come back the same. Elsewhere, the ordinary recovery: a new
     * decoder and a keyframe on the main thread; the worker's is asked for one.
     */
    _checkSilentDecoder(now = performance.now()) {
        if (this._quitting || this._manualQuitting || this._codecFallbackRequested) return;
        if (this._decoderRecovering || this._standby) return;
        // A hidden page may be decoding nothing on purpose: count from its return.
        if (typeof document !== 'undefined' && document.hidden) {
            this._silentWatch.reset();
            return;
        }
        const silence = this._silentWatch.observe(
            this.stats.received,
            this.stats.decoded,
            now,
            this.stats.recoveries || 0,
        );
        if (!silence) return;
        // A decoder that failed in the stretch (an error, a recovery still
        // under way) or never gave a picture is broken, not silent: the stream
        // is not to blame, and no verdict is kept. A Mi TV whose decoder said
        // "Decoding error" to everything until a reboot blamed the wave and
        // the repairs that way (01/10/2026).
        const broken =
            this.stats.decoded === 0 || silence.faults > 0 || !!this._recoveryStartedPerf;
        const ridingOut = !broken && !!(this.webrtc && this.webrtc.rideOutLoss);
        const repaired = !broken && !ridingOut && this._refInvalidation === true;
        console.warn(
            '[StreamView] Decoder went silent: ' +
                silence.chunks +
                ' chunks in, no picture for ' +
                Math.round(silence.ms) +
                ' ms' +
                (broken ? ' — a failing decoder, no verdict' : '') +
                (ridingOut ? ' — under the refresh wave' : '') +
                (repaired ? " — under the host's reference repairs" : ''),
        );
        if (this.autoCeilingMeter) this.autoCeilingMeter.noteSick('decoder_silent', true);
        if (ridingOut) noteDecoderCannotRideOut();
        if (repaired) noteDecoderRefusesReferenceRepairs();
        if ((ridingOut || repaired) && !this._playerMode) {
            this._relaunchOnKeyframes();
        } else if (this._videoWorker) {
            this._requestIdr('decoder silent');
        } else {
            this._handleDecoderError(new Error('Decoder went silent'));
        }
    }

    /** The same app, in the same codec, launched again: see _checkSilentDecoder. */
    _relaunchOnKeyframes() {
        if (this._codecFallbackRequested || this._quitting || this._manualQuitting) return;
        const codec = (this.videoCodec === 'auto' ? 'hevc' : this.videoCodec).toLowerCase();
        this._codecFallback = { codec, hdr: !!this._hdrEnabled, reason: 'silent-decoder' };
        this._codecFallbackRequested = true;
        this.quit();
    }

    /**
     * The first frame of an HDR readback route (_hdrYuv), looked at once: an
     * opaque one (format null) is an HDR frame with nothing to read back, the
     * decoder having run in hardware whatever it was asked. The 8-bit frame of
     * a host that kept SDR goes through the import as any SDR frame does, and
     * is left alone: its transfer is neither PQ nor HLG.
     * @param {VideoFrame} frame
     * @returns {boolean} true when the session is on its way back without it
     */
    _checkOpaqueHdrFrame(frame) {
        if (!this._hdrYuv || this._opaqueHdrChecked) return false;
        this._opaqueHdrChecked = true;
        const transfer = frame.colorSpace && frame.colorSpace.transfer;
        if (frame.format || (transfer !== 'pq' && transfer !== 'hlg')) return false;
        return this._relaunchWithoutReadback();
    }

    /**
     * No readback in this browser: the verdict kept (hdrFramesOpaque), and the
     * session back on a route without one, relaunched as a codec fallback is.
     * Where that route imports the frame for the tone-map (WebKit), in HEVC:
     * WebKit breaks the chroma of the AV1 10-bit frame it imports and takes an
     * HEVC one right (26/10/2026). Elsewhere in AV1 again, on the <video> sink
     * of an HDR display (true HDR, no enhancer) or the browser's own tone-map.
     * A guest keeps the verdict and stays: the feed is the owner's.
     * @returns {boolean} whether the session is relaunched
     */
    _relaunchWithoutReadback() {
        if (this._codecFallbackRequested || this._quitting || this._manualQuitting) return false;
        noteHdrFramesOpaque();
        if (this._playerMode) return false;
        const codec = hdrExtTonemapRoute() ? 'hevc' : 'av1';
        console.warn(
            '[StreamView] HDR: the decoder hands opaque frames, nothing to read back — ' +
                'relaunching in ' +
                codec +
                ' HDR without the readback',
        );
        this._codecFallback = { codec, hdr: true, reason: 'opaque-hdr-frames' };
        this._codecFallbackRequested = true;
        this.quit();
        return true;
    }

    /**
     * Compute the next {codec, hdr} step in the fallback chain from the current
     * codec + HDR state, or null when nothing remains (already H.264 SDR).
     *
     *   HEVC HDR → AV1 HDR → HEVC SDR → H.264 SDR → null
     */
    _computeCodecFallbackTarget() {
        // Negotiated codec ('auto' implies an HDR-capable codec → treat as HEVC).
        const cur = (this.videoCodec === 'auto' ? 'hevc' : this.videoCodec).toLowerCase();
        const hdr = this._hdrEnabled;

        if (hdr) {
            // HEVC HDR → AV1 HDR ; any other HDR codec (AV1 HDR, …) → HEVC SDR.
            return cur === 'hevc' ? { codec: 'av1', hdr: true } : { codec: 'hevc', hdr: false };
        }
        if (cur === 'hevc' || cur === 'av1') {
            return { codec: 'h264', hdr: false };
        }
        // H.264 High 4:4:4 → H.264 4:2:0: the relaunch drops 4:4:4 (launchApp).
        if (cur === 'h264' && this._yuv444) return { codec: 'h264', hdr: false };
        return null;
    }

    flushPendingFrames() {
        // After decoder configure, a keyframe MUST be the first frame fed.
        // Delta frames can arrive before the keyframe (SCTP unordered delivery
        // over high-latency links, e.g. remote UPnP). Feeding a delta first
        // produces green/garbage output — the green-image bug.
        if (this.pendingFrames.length > 1 && !this.pendingFrames[0].isKeyframe) {
            const keyIdx = this.pendingFrames.findIndex((e) => e.isKeyframe);
            if (keyIdx > 0) {
                // Delta arrived before the keyframe (SCTP reordering): move the
                // keyframe to the front so the decoder is fed it first.
                const [keyframe] = this.pendingFrames.splice(keyIdx, 1);
                this.pendingFrames.unshift(keyframe);
            }
        }
        while (this.pendingFrames.length > 0) {
            const entry = this.pendingFrames.shift();
            this.decodeFrame(
                entry.data,
                entry.isKeyframe,
                entry.backendTs,
                entry.arrivalAbs,
                entry.zones,
            );
        }
    }

    decodeFrame(data, isKeyframe, backendTs, arrivalAbs = 0, zones = null) {
        if (!this.decoderConfigured) {
            // Buffer until decoder is ready (limit to avoid OOM)
            if (this.pendingFrames.length < 120) {
                this.pendingFrames.push({ data, isKeyframe, backendTs, arrivalAbs, zones });
            }
            return;
        }

        // Belt-and-suspenders: decoder was nulled during cleanup but a frame
        // slipped past the decoderConfigured check (re-entrant event processing).
        if (!this.decoder) {
            console.warn('[StreamView] decodeFrame: decoder is null, dropping frame');
            return;
        }

        // VideoDecoder is single-use: once closed by an async error, it stays
        // closed.  Detect this early and trigger recovery rather than flooding
        // the console with "Cannot call 'decode' on a closed codec".
        if (this.decoder.state === 'closed') {
            console.warn('[StreamView] Decoder is closed, triggering recovery');
            this._handleDecoderError(new Error('Decoder state is closed'));
            return;
        }

        // Drop delta frames when the reference picture is invalid (gap or decoder error).
        // Keyframes always pass through — they restore the reference.
        if (!isKeyframe && !this._referenceValid) {
            this.stats.dropped++;
            this._diag.noteDrop('backpressure');
            // Retry while waiting — the original request may have been lost.
            this._requestIdr('reference invalid');
            return;
        }

        this._diag.noteDecodeQueue(this.decoder.decodeQueueSize);

        // Decoder queue backpressure: transient saturation is absorbed by
        // decoding through (instant delta-dropping caused a perpetual
        // IDR/stutter cycle on mobile WSS). Only SUSTAINED saturation drops
        // deltas + requests an IDR; a decoder reset needs an even longer stall.
        if (!isKeyframe && this.decoder.decodeQueueSize >= this.DECODE_QUEUE_MAX) {
            const now = performance.now();
            if (this._queueStallStart === 0) this._queueStallStart = now;
            const saturatedMs = now - this._queueStallStart;
            if (saturatedMs > this.QUEUE_RESET_MS) {
                console.warn(
                    '[StreamView] Decode queue stalled >' +
                        this.QUEUE_RESET_MS +
                        'ms (queueSize=' +
                        this.decoder.decodeQueueSize +
                        ') — resetting decoder',
                );
                this._queueStallStart = 0;
                this._handleDecoderError(new Error('Decode queue stalled'));
                return;
            }
            if (saturatedMs > this.QUEUE_STALL_MS) {
                this.stats.dropped++;
                this._diag.noteDrop('backpressure');
                this._referenceValid = false;
                this._requestIdr('decode queue overflow');
                return;
            }
            // Transient burst: fall through and decode, the queue absorbs it.
        } else {
            this._queueStallStart = 0;
        }

        // Timestamp from the backend capture clock (ms → µs) when available —
        // reflects real frame pacing instead of a synthetic 60fps clock.
        // Monotonicity is enforced (WebCodecs dislikes duplicate timestamps).
        let timestamp =
            backendTs !== undefined && backendTs > 0 ? backendTs * 1000 : this.frameCount * 16667;
        if (timestamp <= this._lastChunkTs) timestamp = this._lastChunkTs + 1;
        this._lastChunkTs = timestamp;
        this.frameCount++;

        const type = isKeyframe ? 'key' : 'delta';

        // Convert Annex B (start codes) to the expected output format.
        //   _noDescription=true  → Annex B (start codes), all NALs kept
        //   _noDescription=false → AVCC (length prefixes), VPS/SPS/PPS stripped
        const useAnnexB = this._noDescription && this.nalParser.codec === CODEC_HEVC;
        const avccData = toAvcc(data, this.decoderConfigured, this.nalParser.codec, useAnnexB);

        // Debug: catch empty AVCC data (all NALs stripped, including the IRAP)
        if (avccData.length === 0) {
            console.error(
                '[StreamView] EMPTY AVCC DATA for ' +
                    type +
                    ' frame #' +
                    this.frameCount +
                    ' — stripParams=' +
                    this.decoderConfigured +
                    ' codec=' +
                    this.nalParser.codec +
                    ' inputSize=' +
                    data.length,
            );
            // Check if all NALs were stripped: split and log types
            const nals = splitNals(data);
            const types = nals.map((n) => {
                if (n.length >= 2 && this.nalParser.codec === CODEC_HEVC) return (n[0] >> 1) & 0x3f;
                return n.length >= 1 ? n[0] & 0x1f : -1;
            });
            console.error('[StreamView] NAL types in empty-avcc frame:', types.join(', '));
        }

        // A keyframe behind a saturated queue recovers nothing: it would wait
        // its turn after every stale frame already submitted, and the latency
        // they built up stays. Flush them — the keyframe needs none of them.
        // When they are worth it, that is: see DecodeQueuePolicy for the loop a
        // flush per keyframe made at 120fps.
        if (
            isKeyframe &&
            shouldFlushAtKeyframe({
                queued: this.decoder.decodeQueueSize,
                arrivalMs: this._diag.arrivalAvgMs,
                sinceLastFlushMs: performance.now() - this._lastQueueFlushMs,
            })
        ) {
            this._flushDecodeQueue();
        }

        try {
            const chunk = new EncodedVideoChunk({
                type: type,
                timestamp: timestamp,
                duration: 16667,
                data: avccData,
            });
            // The frame's size: the picture's motion, for the gaze zone of mwsr.
            if (this._renderer) this._renderer.noteEncodedFrame(avccData.length, isKeyframe);
            // mwsr 3: the frame's QP, from its first slice header (nothing read otherwise).
            if (this._renderer && this._renderer.wantsFrameQp)
                this._renderer.noteFrameQp(timestamp, this._frameQp(data));
            // mwsr's zones from the native host, kept by the chunk's timestamp.
            if (zones && this._renderer && this._renderer.wantsFrameZones)
                this._renderer.noteFrameZones(timestamp, zones);
            this._trackChunkSubmit(timestamp, backendTs, {
                arrived: arrivalAbs > 0 ? arrivalAbs - performance.timeOrigin : 0,
                bytes: avccData.length,
                key: isKeyframe,
            });
            if (arrivalAbs > 0) {
                const arriveMs = performance.timeOrigin + performance.now() - arrivalAbs;
                if (arriveMs >= 0 && arriveMs < 5000) this._clientArriveStats.addSample(arriveMs);
            }
            if (this._decoderTrail)
                this._decoderTrail.noteDecode(isKeyframe, this.decoder.decodeQueueSize);
            this.decoder.decode(chunk);
            this.stats.received++;
            this._tellDecodeQueue();
            // Keyframe successfully submitted: reference is valid again.
            // Also restart the saturation clock — the stale value would count
            // the recovery wait as queue stall and trigger an instant reset.
            if (isKeyframe) {
                this._referenceValid = true;
                this._idrRequested = false;
                this._queueStallStart = 0;
            }
        } catch (err) {
            console.error('[StreamView] decode() error:', err.message, err);
            this.stats.dropped++;
            this._handleDecoderError(err);
        }
    }

    /**
     * The QP of a frame for mwsr 3 (SliceQp.js), from its Annex B access unit;
     * the reader made on first use, per codec.
     * @param {Uint8Array} annexB
     * @returns {number|null}
     */
    _frameQp(annexB) {
        const codec = this.nalParser.codec;
        if (!this._sliceQp || this._sliceQp.codec !== codec) {
            this._sliceQp = new SliceQpReader(codec);
        }
        return this._sliceQp.read(annexB);
    }

    /**
     * Record the decode() submit time of a chunk for the client pipeline
     * latency measurement, plus its capture stamp for the presentation pacer.
     * Entries are consumed in onDecodedFrame; frames the decoder never outputs
     * (drops, decoder reset) would leak, so the map is cleared when it grows
     * past a burst-sized bound.
     *
     * backendTs is carried explicitly rather than recovered from the chunk
     * timestamp: the H.264/HEVC path derives that timestamp from backendTs but
     * nudges it to stay monotonic, and AV1 makes it up (frameCount * 16667).
     */
    /** @param {{arrived?: number, bytes?: number, key?: boolean}} [frame] for the frame log */
    _trackChunkSubmit(timestamp, backendTs, frame = null) {
        if (this._chunkSubmitTimes.size > 240) this._chunkSubmitTimes.clear();
        this._chunkSubmitTimes.set(timestamp, {
            perf: performance.now(),
            backendTs: backendTs || 0,
            frame,
        });
    }

    /**
     * Throw away every chunk the decoder has not decoded yet. reset() is the
     * only WebCodecs call that empties the decode queue; it also unconfigures
     * the decoder, so the active config is applied again right away. The caller
     * must submit a keyframe next.
     * @returns {boolean} false when nothing could be flushed
     */
    _flushDecodeQueue() {
        if (!this.decoder || !this._activeDecoderCfg) return false;
        const queued = this.decoder.decodeQueueSize;
        try {
            this.decoder.reset();
            this.decoder.configure(this._activeDecoderCfg);
        } catch (e) {
            console.warn('[StreamView] Decode queue flush failed: ' + e.message);
            return false;
        }
        this._chunkSubmitTimes.clear();
        this.stats.dropped += queued;
        this._diag.noteDrop('backpressure', queued);
        this._diag.noteRecovery('flush');
        this._lastQueueFlushMs = performance.now();
        console.warn('[StreamView] Decode queue flushed at the keyframe: ' + queued + ' stale');
        this._tellDecodeQueue();
        return true;
    }

    /** Tell a native host where the decode queue stands (DecodeQueueSignal). */
    _tellDecodeQueue() {
        if (!this._nativeHost || !this.decoder) return;
        const now = performance.now();
        let depth = this.decoder.decodeQueueSize;
        // The detection's net: a queue that holds above this screen's rate.
        if (this._stepper) this._stepper.noteDecodeQueue(depth, now);
        if (this._queueSignalMode === 'pending') {
            depth = this._chunkSubmitTimes.size;
        } else if (this._queueSignalMode === 'e2e') {
            let oldestE2e = 0;
            for (const [ts, e] of this._chunkSubmitTimes) {
                if (now - e.perf >= 1000) {
                    this._chunkSubmitTimes.delete(ts);
                    continue;
                }
                if (e.backendTs > 0) oldestE2e = now - e.backendTs + E2E_SHIFT;
                break;
            }
            depth = this._e2eDelay.depth(oldestE2e, this._diag.arrivalAvgMs);
        } else if (
            this._queueSignalMode === 'delay' ||
            this._queueSignalMode === 'delay30' ||
            this._queueSignalMode === 'mixed'
        ) {
            // The oldest frame still in the decoder: the map keeps decode()
            // order and loses each entry at its output. One gone for longer
            // than any decode takes was dropped by the decoder, not queued.
            let oldestAge = 0;
            for (const [ts, e] of this._chunkSubmitTimes) {
                if (now - e.perf < 1000) {
                    oldestAge = now - e.perf;
                    break;
                }
                this._chunkSubmitTimes.delete(ts);
            }
            depth = this._decodeDelay.depth(oldestAge, this._diag.arrivalAvgMs);
            // 'mixed': a delay, or three frames in the decoder — a count for a
            // decoder that gives a picture back only when the next one comes,
            // with one frame of room for one that keeps two in flight.
            if (this._queueSignalMode === 'mixed')
                depth = Math.max(depth, this._chunkSubmitTimes.size - 1);
        }
        const msg = this._queueSignal.observe(depth, now);
        if (msg) this._sendToHost(msg);
    }

    onDecodedFrame(frame) {
        this.stats.decoded++;
        this._tellDecodeQueue();

        // A successful decode means we've recovered — reset the counter
        this._recoveryAttempts = 0;
        if (this._recoveryStartedPerf) {
            console.warn(
                '[StreamView] Decoder recovered in ' +
                    Math.round(performance.now() - this._recoveryStartedPerf) +
                    ' ms, ' +
                    (this.stats.dropped - this._recoveryDroppedBefore) +
                    ' frames dropped meanwhile (recovery ' +
                    this.stats.recoveries +
                    ')',
            );
            this._recoveryStartedPerf = 0;
        }

        // FPS tracking: record decode timestamp (2s sliding window in _updateOverlay)
        this._fpsTimestamps.push(performance.now());

        // Capture resolution from frame dimensions. Kept out of the first-frame
        // block below: on some decoders (e.g. iOS Safari/HEVC) the very first
        // frame reports 0×0, which would otherwise leave the overlay stuck on
        // "?". Retry until a valid size is seen, and pick up resolution changes.
        const fw = frame.displayWidth || frame.codedWidth || 0;
        if (fw > 0) {
            const res = fw + '×' + (frame.displayHeight || frame.codedHeight || 0);
            if (res !== this._resolution) this._resolution = res;
        }

        // ── Client pipeline latency ─────────────────────────────────────────
        // Pair the decoder output with its decode() submit time (same clock,
        // matched via the chunk timestamp — works for real backendTs-derived
        // timestamps and AV1's synthetic ones alike). This closes the first
        // stage (decode queue + decode); the frame carries its output time so
        // _pumpRender can close the queue and render stages too.
        const submit = this._chunkSubmitTimes.get(frame.timestamp);
        const outPerf = performance.now();
        let backendTs = 0;
        if (submit !== undefined) {
            this._chunkSubmitTimes.delete(frame.timestamp);
            const decodeMs = outPerf - submit.perf;
            if (decodeMs >= 0 && decodeMs < 5000) this._clientDecodeStats.addSample(decodeMs);
            this._decodeDelay.noteLatency(decodeMs, outPerf);
            if (submit.backendTs > 0)
                this._e2eDelay.noteLatency(outPerf - submit.backendTs + E2E_SHIFT, outPerf);
            frame._mwDecodedPerf = outPerf;
            frame._mwLog = submit.frame;
            backendTs = submit.backendTs;
        }
        // The frame's host stamp for what measures its age: AV1 hands its
        // pacer a zero (synthetic chunk timestamps, presented on decode), not
        // its stamp, which rides with the frame's log entry. The detection,
        // the content-age probe and the frame log read it there; the pacer
        // and the vsync grid keep the zero.
        const hostTs = backendTs || (submit && submit.frame && submit.frame.hostTs) || 0;
        frame._mwHostTs = hostTs;
        if (this._contentAge.running) this._contentAge.onDecoded(frame, hostTs);
        // The vsync grid's ready time: decoded, on vsync — the render loop
        // draws the freshest frame at the refresh. Drawn, when tearing (below).
        frame._mwBackendTs = backendTs;
        if (!this._immediateRender && this._vsyncGrid.running)
            this._vsyncGrid.noteReady(backendTs, outPerf);

        // Presentation deadline (see FramePacer). Timed from the decoder output
        // rather than network arrival on purpose: decode time varies too, and it
        // is the cadence reaching the screen that has to be smooth.
        frame._mwPresentAt = this._framePacer
            ? this._framePacer.schedule(backendTs, outPerf)
            : outPerf;

        // Limit queue depth to prevent unbounded memory growth.
        // Drop the NEW frame instead of closing an old one — the old frame
        // may still be rendering in the renderer's draw() (async + not awaited).
        // Closing it mid-render zeroes its NV12 buffer → green screen on Chrome.
        // With a reserve, frames legitimately wait their turn, so the cap has to
        // clear the deepest reserve (25ms = 3 frames @120fps) plus arrival bunching.
        const queueCap = this._framePacer ? 6 : 3;
        // Tearing pumps on decode, nowhere else. Frames decoded before the
        // renderer was there (an HDR one compiles its pipelines while dav1d
        // already decodes) fill the queue with no pump to empty it, and every
        // frame after them was dropped here, before the pump below: a black
        // screen for good, one AV1 HDR launch in two (26/10/2026). The pump
        // trims what waits — a queued frame is not being drawn — and draws.
        if (this.frameQueue.length >= queueCap && this._immediateRender) this._pumpRender();
        if (this.frameQueue.length >= queueCap) {
            frame.close();
            this.stats.dropped++;
            this._diag.noteDrop('queueFull');
            return;
        }

        this.frameQueue.push(frame);

        // VSync off (option A): present as soon as the frame is decoded instead of
        // waiting for the next rAF — shaves up to one refresh interval of latency.
        // Bounded by the in-flight cap. VSync on keeps the rAF-paced loop.
        if (this._immediateRender) this._pumpRender();

        // Update status on first frame
        if (!this._firstFrameRendered) {
            console.log('[StreamView] FIRST DECODED FRAME! Setting status to Live');
            this._markFirstFrame();
        }
    }

    /**
     * Show a still image over this view's canvas/video until it decodes its own
     * first frame — the outgoing stream's last frame, handed over by a relaunch
     * whose successor has not produced anything yet.
     *
     * Sunshine only encodes on damage: on a still host screen a decoder that
     * lost its reference gets no IDR however many are requested, so the empty
     * canvas (black) can stand for as long as nobody touches the host. That
     * frozen frame IS what the host screen currently looks like, which makes it
     * a far better placeholder than black — and unlike the relaunch loader it
     * covers, it lets pointer events through to the input layer, so moving the
     * mouse (the thing that unsticks the host) still works.
     */
    showStalePoster(img) {
        if (!img || !this.canvasArea || this._firstFrameRendered) return;
        this._clearStalePoster();
        img.className = 'stream-stale-poster';
        img.setAttribute('aria-hidden', 'true');
        this._stalePoster = img;
        this.canvasArea.appendChild(img);
    }

    _clearStalePoster() {
        if (!this._stalePoster) return;
        this._stalePoster.remove();
        this._stalePoster = null;
    }

    /**
     * First decoded/presented frame of this stream instance: flip the status to
     * Live, reveal the stats overlay, tear down the startup overlay and show
     * the shortcuts slide. The overlay work is idempotent (safe to re-run);
     * the onFirstFrame callback fires exactly once. Used by the relaunch
     * freeze-frame bridge (and later by the seamless stream switcher).
     */
    _markFirstFrame() {
        const first = !this._firstFrameRendered;
        this._firstFrameRendered = true;
        // A tap started the picture, if one was waited for.
        this._endPlayWait();
        // Whatever this view was showing in place of a picture is now stale.
        this._clearStalePoster();
        this.setStatus('live', 'Live');
        // Zoom/pan inherited from the replaced view: apply before the frame is
        // revealed, now that its real size is known.
        if (this._pendingViewState) {
            const pending = this._pendingViewState;
            this._pendingViewState = null;
            this._applyViewState(pending);
        }
        // Its size is known: upright, it can take its seat above the controller.
        this._seatPictureOnTouchPad?.();
        if (!this._standby) {
            // Show stats overlay (only if enabled in settings)
            if (this._overlayEl && this._showPerfStats && !this._statsClosed)
                this._overlayEl.style.display = '';
            // Mark startup step 3 ("Stream ready!") and hide overlay after 1.5s
            this._updateStartupStep(3);
            setTimeout(() => this._hideStartupOverlay(), 500);
            // There is a picture now: the header can grow its real controls.
            this._revealStreamControls();
            // After the reveal: the controls it adds can change the bar's height.
            this._positionStatsOverlay();
            // Show keyboard shortcuts slide (5s auto-hide). Not over native
            // touch (#70): its fingers are the host's, with no gesture to learn.
            if (!this._nativeTouch) this._showShortcutsSlide();
            if (first) this._maybeShowMultiSeatInputNotice();
        }
        // The picture's real size is only known now, and the host's pointer is
        // drawn at its scale. A shape that arrived before this frame was sized
        // against an unknown picture (see _pictureWidth); rebuild it, or a
        // pointer nobody has moved keeps that size until the viewer moves it.
        if (first) this._applyHostCursor();
        // There is a picture to take the mouse into now — see
        // _autoCapturePointer. Not on a standby view: it is not the one the
        // viewer is looking at, and activate() takes the lock over for it.
        if (first && !this._standby) this._autoCapturePointer();
        if (first && typeof this.onFirstFrame === 'function') {
            try {
                this.onFirstFrame();
            } catch (e) {
                console.warn('[StreamView] onFirstFrame callback failed:', e);
            }
        }
        if (first && !this._standby && typeof this.onLive === 'function') {
            try {
                this.onLive();
            } catch (e) {
                console.warn('[StreamView] onLive callback failed:', e);
            }
        }
    }

    /**
     * Promote a standby view to the live, controlling one (seamless quality
     * switching): reveal the root, attach input, unmute audio, start gamepad
     * polling and take the wake lock. The caller (MoonlightApp) swaps
     * visibility/ownership and retires the previous view.
     */
    activate() {
        if (!this._standby) return;
        this._standby = false;
        // The console handle follows the visible view.
        if (this._latencyProbe) window.mwLatency = this._latencyProbe;
        window.mwContentAge = this._contentAge;
        window.mwFrameLog = this._frameLog;
        window.mwAudio = this._audioStats;
        window.mwVsyncGrid = this._vsyncGrid;
        if (this._rootEl) this._rootEl.style.visibility = '';
        // This leg is the live stream now, so it needs the full header — the
        // owner's Share menu above all: the retiring view takes its own away
        // with its DOM. Unconditional: a promoted view IS the live one, and a
        // header amputated of its controls is exactly the bug the scoping
        // comment in render() warns about.
        this._revealStreamControls();
        this._acquireWakeLock();
        this.bindEvents();
        if (this._gamepadManager) this._gamepadManager.start();
        // The live leg's microphone goes with it; this one sends from now on.
        if (this._mic) this._mic.release();
        // Unmuting an element the browser only let play BECAUSE it was muted
        // pauses it, unless the unmute happens on a user activation — and an
        // automatic quality degradation has none. Restart it, with the same
        // gesture retry as the ontrack path if that restart is refused too.
        // The level may have been changed on the live view since this one was
        // built in the background.
        this._applyVolume();
        if (this.audioEl) {
            this.audioEl.muted = false;
            if (this.audioEl.paused) {
                const p = this.audioEl.play();
                if (p && p.catch) {
                    p.catch((e) => {
                        console.warn('[StreamView] audio play() after unmute failed:', e.message);
                        armAudioPlayRetry(this.audioEl);
                    });
                }
            }
        }
        // Startup overlay was never shown on a standby view — drop it outright.
        this._hideStartupOverlay();
        if (this._firstFrameRendered) {
            if (this._overlayEl && this._showPerfStats && !this._statsClosed)
                this._overlayEl.style.display = '';
            this._positionStatsOverlay();
        }
        // Desktop gaming mode: best-effort pointer-lock re-acquisition. The
        // retiring view still holds the lock at promote time and loses it when
        // its input layer is removed; grab it the moment it is released.
        // Chromium usually honors the relock (sticky activation from earlier
        // gameplay clicks); if it refuses, the "click to capture" hint covers.
        if (this._gamingMode && this.inputEl) {
            if (!document.pointerLockElement) {
                this._autoCapturePointer();
            } else {
                const onChange = () => {
                    document.removeEventListener('pointerlockchange', onChange);
                    if (!document.pointerLockElement) this._autoCapturePointer();
                };
                document.addEventListener('pointerlockchange', onChange);
                setTimeout(() => document.removeEventListener('pointerlockchange', onChange), 3000);
            }
        }
    }

    /**
     * Reveal the header controls that only make sense once the stream is
     * actually on screen: the soft-keyboard toggle, the Share menu and the
     * Wolf console. Until the first decoded frame the header carries Stop
     * alone — a keyboard or a share link over an empty canvas has nothing to
     * act on, and Stop is the only thing the user can usefully press.
     *
     * Idempotent: every caller may fire more than once (the worker's
     * 'firstframe' message re-enters _markFirstFrame on purpose).
     */
    _revealStreamControls() {
        if (!this._rootEl) return;
        // Scoped to THIS view's root, never the document: a hidden standby view
        // coexists with the live one and they share element ids.
        const consoleBtn = this._rootEl.querySelector('#btn-stream-console');
        if (consoleBtn) consoleBtn.classList.remove('stream-ctl-prestart');
        if (this._kbdBtn) this._kbdBtn.classList.remove('stream-ctl-prestart');
        this._mountGamepadButton();
        this._mountTouchPad();
        this._mountMicButton();
        this._mountShareMenu();
        this._mountGuestPresence();
        this._mountJoinedPeople();
        this._mountSupportButton();
        this._mountSuspendButton();
        this._mountShortcutsButton();
        this._mountLiveSettingsButton();
        this._mountStatsButton();
        // The buttons above now sit on the bar: the mark gives up what no
        // longer fits beside them (streamBrandFit.js).
        this._positionGamingOverlay();
    }

    /**
     * Where devices may join a stream, the People button of whoever started
     * this one: what the devices that join it may do. Never on a device that
     * joined, never on a TV on plain HTTP; the server answers for the rest
     * (JoinedPeople.mount). Idempotent.
     */
    _mountJoinedPeople() {
        if (this._playerMode || this._plainHttp || this._joinedPeople || !this._rootEl) return;
        if (!BackendClient.multiSession || !this.host?.uuid) return;
        const header = /** @type {HTMLElement} */ (this._rootEl.querySelector('.stream-header'));
        if (!header) return;
        const quitBtn = /** @type {HTMLElement} */ (this._rootEl.querySelector('#btn-stream-quit'));
        const people = new JoinedPeople(header, quitBtn, this.host.uuid);
        this._joinedPeople = people;
        people.mount().then((mounted) => {
            if (!mounted && this._joinedPeople === people) this._joinedPeople = null;
            // The People button comes later than the others: fit the mark again.
            else if (mounted && this._joinedPeople === people) this._positionGamingOverlay();
        });
    }

    /**
     * A guest's count of who is on this stream, the owner's Share button's
     * counterpart: names on hover, a toast for each arrival and departure
     * (issue #47). Guests only. Idempotent.
     */
    _mountGuestPresence() {
        if (!this._playerMode || this._presence || !this._rootEl) return;
        const header = /** @type {HTMLElement} */ (this._rootEl.querySelector('.stream-header'));
        if (!header) return;
        const quitBtn = /** @type {HTMLElement} */ (this._rootEl.querySelector('#btn-stream-quit'));
        this._presence = new GuestPresence(header, quitBtn);
        this._presence.mount();
    }

    /**
     * The owner's "Buy me a coffee" button, first of the bar's right-hand
     * controls — the same button as the header's, once this browser has
     * streamed enough for it (util/supportNudge.js decides, and Settings can
     * hide it for good). The official cup alone, white outline and yellow
     * coffee, with no button around it: over a game, anything more draws the
     * eye. CSS drops it from a small screen, and it gives way to the mark on
     * its left where the bar is tight (streamBrandFit.js).
     *
     * A <button>, not a link: this overlay is a trackpad, and its touch layer
     * lets only buttons through. It opens the page in a new tab, so the stream
     * keeps running in this one. Never for an invitation's guest, never in
     * booth mode, never on a phone or a tablet. Idempotent.
     */
    _mountSupportButton() {
        if (
            this._supportBtn ||
            this._guestUi ||
            this._plainHttp ||
            BackendClient.adminLocked ||
            // A phone or a tablet, at any size: a finger over a game is too
            // near the cup, and the app's own menu still carries it.
            IS_MOBILE_OR_TABLET ||
            !this._rootEl
        )
            return;
        const brand = this._rootEl.querySelector('.stream-header .stream-brand');
        if (!brand || !showSupportButton()) return;
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'stream-support-btn';
        btn.innerHTML = BMC_LOGO;
        btn.title = t('support.tooltip');
        btn.setAttribute('aria-label', t('support.action'));
        btn.addEventListener('click', (e) => {
            e.stopPropagation();
            openSupportPage();
        });
        // Right after the mark: the controls that follow (Console, keyboard,
        // Share…) all go in before Stop, so this one stays leftmost.
        brand.after(btn);
        this._supportBtn = btn;
    }

    /**
     * A share guest's controller button: check the pad, remap it, or switch
     * to another one. An invitation's guests only — the owner, and a device
     * that joined, map every pad from Settings — and only when the invitation
     * allows a gamepad. Idempotent.
     */
    _mountGamepadButton() {
        if (!this._guestUi || !this._gamepadAllowed || this._padBtn || !this._rootEl) return;
        const header = /** @type {HTMLElement | null} */ (
            this._rootEl.querySelector('.stream-header')
        );
        if (!header) return;
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.id = 'btn-stream-pad';
        btn.className = 'btn-stream-pad';
        btn.innerHTML = Icons.gamepad;
        btn.title = t('stream.gamepadButton');
        btn.setAttribute('aria-label', t('stream.gamepadButton'));
        btn.addEventListener('click', (e) => {
            e.stopPropagation();
            // With no real pad, a guest's button is the on-screen controller.
            if (this._padButtonTogglesTouchPad()) return;
            // The on-screen controller is no pad the dialog can show.
            const gm = this._gamepadManager;
            this._openGamepadDialog((!gm?.hasVirtual() && gm?.forwardedKey()) || this._padKey);
        });
        placeGamepadButton(header, btn);
        this._padBtn = btn;
    }

    /**
     * The microphone's mute button, when the host took the viewer's
     * microphone. Muting sends silence rather than dropping the track, so the
     * host's virtual microphone stays where the apps found it.
     *
     * Right of the speaker, between it and the Fullscreen button, wherever
     * that button is laid out (_positionGamingOverlay docks it there); where
     * it is not — a phone held upright — it waits before Stop, so a viewer
     * can always mute. Idempotent.
     */
    _mountMicButton() {
        if (!this._mic || this._micBtn || !this._rootEl) return;
        const header = this._rootEl.querySelector('.stream-header');
        const quitBtn = this._rootEl.querySelector('#btn-stream-quit');
        if (!header) return;
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.id = 'btn-stream-mic';
        btn.className = 'btn-stream-pad btn-stream-mic';
        btn.addEventListener('click', (e) => {
            e.stopPropagation();
            this._toggleMicSaid();
            this._syncMicButton();
            // Space in the game would toggle it again.
            btn.blur();
        });
        // After the volume in the tab order, as on screen.
        const after = this._volumeCtl || this._mobileFsBtn;
        if (after && after.parentElement === header) after.after(btn);
        else header.insertBefore(btn, quitBtn || null);
        this._micBtn = btn;
        this._syncMicButton();
        this._positionGamingOverlay();
        this._showMicHintOnce();
    }

    /**
     * It starts cut, which a viewer who left the default has no reason to guess:
     * said once on this browser, at the first stream that offers it.
     */
    _showMicHintOnce() {
        if (this._standby) return;
        try {
            if (localStorage.getItem(MIC_HINT_KEY)) return;
            localStorage.setItem(MIC_HINT_KEY, '1');
        } catch (_e) {
            /* a blocked storage would say it at every stream: not said at all */
            return;
        }
        const combo = /Mac/.test(navigator.platform) ? 'Cmd+Option+Ctrl+P' : 'Ctrl+Alt+Shift+P';
        Toast.info(t('stream.micStartsOff', { combo }));
    }

    /**
     * Opens or cuts the microphone, from the button or the shortcut. Said on
     * screen once it really changed: in fullscreen the button is out of sight,
     * and a refusal has its own message.
     */
    _toggleMicSaid() {
        const mic = this._mic;
        if (!mic) return;
        const before = mic.state === 'live';
        mic.toggleMuted().then(() => {
            const now = mic.state === 'live';
            if (now !== before) {
                Toast.info(t(now ? 'stream.micOn' : 'stream.micOff'), { durationMs: 1500 });
            }
        });
    }

    /**
     * The button as the microphone stands. Lit only once it really sends: not
     * while the permission prompt is up. Still clickable after a refusal, as
     * the viewer may have allowed it in the browser since.
     */
    _syncMicButton() {
        const btn = this._micBtn;
        if (!btn || !this._mic) return;
        const state = this._mic.state;
        const off = state !== 'live';
        btn.innerHTML = off ? Icons.micOff : Icons.mic;
        btn.classList.toggle('is-off', off);
        const label =
            state === 'denied'
                ? t('stream.micDenied')
                : state === 'error'
                  ? t('stream.micError')
                  : off
                    ? t('stream.micUnmute')
                    : t('stream.micMute');
        btn.title = label;
        btn.setAttribute('aria-label', label);
        btn.setAttribute('aria-pressed', off ? 'true' : 'false');
    }

    /**
     * The host refused the microphone under the running stream (issue #69):
     * the track stops, so the browser's indicator goes out, the button goes,
     * and the shortcut has nothing left to open. A line of the log, as at a
     * launch (app.js), not a banner: the button going is what the viewer sees.
     *
     * @param {string} why - the host's reason
     */
    _micRefusedByHost(why) {
        const mic = this._mic;
        if (!mic) return;
        this._mic = null;
        // The transport keeps its reference: a closed one never opens again
        // (MicUplink.close), and it may be between prepare() and attach().
        mic.close();
        if (this._micBtn) {
            this._micBtn.remove();
            this._micBtn = null;
            this._positionGamingOverlay();
        }
        if (!this._standby) console.info('[Mic] Not sent:', why || '(no reason given)');
    }

    /** @param {string} state - MicUplink.state */
    _onMicState(state) {
        this._syncMicButton();
        // A standby leg's own refusal would only repeat the live one's.
        if ((state === 'denied' || state === 'error') && !this._standby) {
            Toast.warning(t(state === 'denied' ? 'stream.micDenied' : 'stream.micError'));
        }
    }

    /**
     * The controller dialog over the stream. The pad stops reaching the host
     * while it is open (mapping "A" must not press A in the game), and a guest
     * who picks another pad in it switches the one forwarded.
     */
    _openGamepadDialog(key) {
        if (this._gamepadDialog && this._gamepadDialog.isOpen) return;
        const gm = this._gamepadManager;
        this._gamepadDialog = new GamepadRemapDialog({
            container: this._rootEl || document.body,
            padKey: key || null,
            mode: 'auto',
            touchPad: this._touchPadDialogEntry(),
            onOpen: () => this._holdPads('remap'),
            onClose: () => {
                this._releasePads('remap');
                if (this._padBtn) this._padBtn.classList.remove('is-attention');
            },
            onPadChange: (k) => {
                if (!this._playerMode) return;
                this._padKey = k;
                // Picking a real pad is putting the on-screen one away.
                if (gm?.hasVirtual()) {
                    this._unplugTouchPad();
                    if (this._touchPadRemember) this._touchPadRemember('auto');
                }
                if (gm) gm.setPreferredPad(k);
            },
        });
        this._gamepadDialog.open();
    }

    /**
     * Grow the owner's Share menu in this view's own header. Idempotent, and a
     * no-op for an invitation's guest (nothing to share), for a device that
     * joined below the full level or joined a booth's stream (the host refuses
     * it the board), or when the backend has session sharing switched off —
     * mount() then answers false and the button never appears. Outside a
     * booth, a device that joined at the full level shares the host it joined,
     * as its owner does.
     */
    _mountShareMenu() {
        if (this._guestUi || this._plainHttp || this._shareMenu || !this._rootEl) return;
        if (
            this._joined &&
            (BackendClient.adminLocked || !(this._gamepadAllowed && this._mouseAllowed))
        )
            return;
        const header = /** @type {HTMLElement} */ (this._rootEl.querySelector('.stream-header'));
        const quitBtn = /** @type {HTMLElement} */ (this._rootEl.querySelector('#btn-stream-quit'));
        if (!header || !quitBtn) return;
        // Sharing on a native co-op host (Wolf) is deferred. The join is wired
        // backend-side, but the flow it needs — the owner must first start
        // co-op in the host's own UI, and only then does a link mean anything —
        // is confusing enough that the button stays hidden until the product
        // model is settled. Gate on the declared capability, not the product
        // name: the day this comes back, it comes back for every co-op backend.
        if (this.host?.supportsLobbies === true) return;
        // Booth mode (--noadmin) lets no guest in, unless the owner set
        // share_in_booth_mode (issue #40).
        if (BackendClient.adminLocked && !BackendClient.boothShare) return;
        const menu = new ShareMenu(header, quitBtn, this.host);
        // Once the People button is on, it says when a device joins: one toast.
        menu.joinedAnnounced = () => !!(this._joinedPeople && this._joinedPeople.btn);
        this._shareMenu = menu;
        menu.mount().then((mounted) => {
            if (!mounted && this._shareMenu === menu) this._shareMenu = null;
        });
    }

    /**
     * True while at least one player slot is shared or streaming. The quality
     * ladder asks before switching legs: a share is a promise to other people,
     * and re-launching under them for a few megabits is not worth it.
     */
    hasActiveShare() {
        return !!(this._shareMenu && this._shareMenu.hasActiveShare());
    }

    // ── Display state carried across a stream replacement ──────────────────

    /**
     * Snapshot of the purely local display state a quality/transport switch
     * must not throw away: pinch zoom + its pan offset, whether the soft
     * keyboard was open, and the overlay cards the user dismissed. Nothing here
     * is negotiated with the host, so the successor can adopt it verbatim.
     */
    captureViewState() {
        return {
            zoom: this._zoom,
            panX: this._panX,
            panY: this._panY,
            kbdVisible: this._kbdVisible === true,
            statsClosed: this._statsClosed === true,
            statsShown: this._statsShown(),
            touchPad: this._touchPadSnapshot(),
        };
    }

    /**
     * Adopt a captureViewState() snapshot from the view being replaced. The pan
     * clamp reads the decoded frame size, so on a view that has not presented
     * anything yet the restore is deferred to its first frame.
     */
    restoreViewState(state) {
        if (!state) return;
        // A dismissal is a decision about the session, not about one leg: the
        // successor must not bring back a card the user already closed. Applied
        // ahead of the deferral below — the overlays tick on their own timer,
        // independently of frames.
        this._adoptOverlayDismissals(state);
        this._adoptTouchPad(state.touchPad);
        if (!this._firstFrameRendered) {
            this._pendingViewState = state;
            return;
        }
        this._pendingViewState = null;
        this._applyViewState(state);
    }

    /** Carry the stats card to this view: closed by its ×, or shown by hand. */
    _adoptOverlayDismissals(s) {
        if (s.statsShown) {
            this._showPerfStats = true;
            this._statsClosed = false;
        }
        if (s.statsClosed) {
            this._statsClosed = true;
            if (this._overlayEl) this._overlayEl.style.display = 'none';
        }
        this._syncStatsButton();
    }

    _applyViewState(s) {
        this._zoom = Math.min(8, Math.max(1, Number(s.zoom) || 1));
        this._panX = Number(s.panX) || 0;
        this._panY = Number(s.panY) || 0;
        if (this._zoom <= 1.001) {
            this._zoom = 1;
            this._panX = 0;
            this._panY = 0;
        }
        // Keyboard first: it shrinks the stream area, and the pan clamp below
        // measures that area.
        if (s.kbdVisible && this._kbdCapture) {
            // Claims the focus back from the bridge (see bridgeSoftKeyboard), so
            // the OS keyboard never sees a moment without a focused editable.
            this._showVirtualKeyboard();
            // No visualViewport resize fires when the keyboard never actually
            // closed, so this view has yet to make room for it.
            this._handleViewportResize();
        }
        StreamView.releaseSoftKeyboard();

        // Re-clamps the pan against THIS stream's frame size — a degradation
        // step often lands on a lower resolution than the outgoing stream.
        this._applyZoomTransform();
        if (this._outputZoomScale() !== this._lastOutputZoomScale) this._applyOutputSize();
    }

    /**
     * Keep the OS soft keyboard open across a stream replacement.
     *
     * The keyboard closes the instant focus leaves an editable element, and a
     * relaunch blurs + removes the outgoing view's capture long before the
     * successor exists. Park the focus on a standalone contenteditable owned by
     * no view; the successor claims it back in _applyViewState(). Best effort —
     * a browser that refuses the programmatic focus just closes the keyboard,
     * exactly as it did before.
     */
    static bridgeSoftKeyboard() {
        if (!IS_TOUCH_DEVICE) return;
        // Already bridged (a relaunch that failed and advanced the transport
        // chain): keep the SAME element — tearing it down to build another one
        // is the one moment where focus would leave an editable.
        if (kbdBridgeEl) {
            StreamView._armBridgeTimer();
            return;
        }
        const el = document.createElement('div');
        el.id = 'stream-kbd-bridge';
        el.className = 'stream-kbd-capture';
        el.setAttribute('contenteditable', 'true');
        el.setAttribute('inputmode', 'text');
        el.setAttribute('autocorrect', 'off');
        el.setAttribute('autocapitalize', 'off');
        el.setAttribute('spellcheck', 'false');
        el.setAttribute('aria-hidden', 'true');
        el.setAttribute('tabindex', '-1');
        (document.getElementById('app') || document.body).appendChild(el);
        try {
            el.focus({ preventScroll: true });
        } catch (e) {
            el.focus();
        }
        kbdBridgeEl = el;
        StreamView._armBridgeTimer();
    }

    /** Failsafe: a bridge nobody claims (relaunch failed, user quit) must not
     *  hold the keyboard open over the apps view forever. */
    static _armBridgeTimer() {
        if (kbdBridgeTimer) clearTimeout(kbdBridgeTimer);
        kbdBridgeTimer = setTimeout(() => StreamView.releaseSoftKeyboard(), 20000);
    }

    /** Drop the keyboard bridge. A no-op when none is up; blurring an element
     *  that already handed its focus over does not close the keyboard. */
    static releaseSoftKeyboard() {
        if (kbdBridgeTimer) {
            clearTimeout(kbdBridgeTimer);
            kbdBridgeTimer = null;
        }
        if (kbdBridgeEl) {
            kbdBridgeEl.blur();
            kbdBridgeEl.remove();
            kbdBridgeEl = null;
        }
    }

    // Swap the visible surface to match the active renderer: the VideoElement
    // (HDR) renderer presents on <video>, every canvas renderer on <canvas>.
    // Decode + the rAF render loop still run on the main thread (draw() writes
    // each frame to the renderer's sink), so this only toggles visibility.
    _applyRendererSink(r) {
        if (!r) return;
        if (r.kind === 'video-element') {
            if (this.canvas) this.canvas.style.display = 'none';
            if (this.videoEl) this.videoEl.style.display = 'block';
        } else {
            if (this.videoEl && this._transport !== 'webrtc-media')
                this.videoEl.style.display = 'none';
            if (this.canvas) this.canvas.style.display = '';
        }
    }

    /** The plain picture's main-thread renderer: watch what its draw costs. */
    _watchRendererCost(r) {
        this._rendererFallback =
            this._plainPicture && !this._useWorker && (r.kind === 'canvas2d' || r.kind === 'webgl')
                ? new RendererFallback(r.kind)
                : null;
    }

    /**
     * Feed RendererFallback on the 500 ms tick, whether the stats card shows
     * or not, and carry out its verdict.
     */
    _checkRendererCost() {
        const f = this._rendererFallback;
        if (!f || !this._renderer || this._quitting || this._swappingRenderer) return;
        if (!this._firstFrameRendered || this._standby) return;
        const d = this._diag.snapshot();
        const step = f.update({
            submitMs: d.renderSubmitMs,
            arrivalMs: d.arrivalAvgMs,
            now: performance.now(),
        });
        if (!step) return;
        const ms = (v) => v.toFixed(1) + ' ms';
        const from = this._renderer.kind;
        if (step.action === 'keep') {
            console.log(
                '[StreamView] Renderer: ' +
                    step.kind +
                    ' draws in ' +
                    ms(step.toMs) +
                    ', ' +
                    ms(step.fromMs) +
                    ' before — kept, and remembered on this device',
            );
            rememberPlainRenderer(step.kind);
            return;
        }
        console.log(
            '[StreamView] Renderer: ' +
                from +
                ' draws cost ' +
                ms(step.action === 'switch' ? step.fromMs : step.toMs) +
                ' a frame, frames arrive every ' +
                ms(step.budgetMs) +
                (step.action === 'switch'
                    ? ' — trying ' + step.kind
                    : ', no better than ' + ms(step.fromMs) + ' — back to ' + step.kind),
        );
        this._swapPlainRenderer(step.kind);
    }

    /**
     * Put the plain picture on the other renderer. A canvas keeps the first
     * context it was given, so the new renderer gets a fresh copy of the
     * element, which takes the old one's place at its first draw
     * (_showNextCanvas). Until then the old renderer keeps drawing.
     * @param {'canvas2d'|'webgl'} kind
     */
    async _swapPlainRenderer(kind) {
        this._swappingRenderer = true;
        const el = /** @type {HTMLCanvasElement} */ (this.canvas.cloneNode(false));
        let r = null;
        try {
            r = await createVideoRenderer(el, {
                desynchronized: this._tearing,
                videoCodec: this.videoCodec,
                isChromeWindowsHevc: this._isChromeWindowsHevc,
                webgpu: false,
                algo: 'off',
                ceiling: 'off',
                gazeZone: mwsrGazeWanted(),
                plainWebGl: kind === 'webgl',
            });
        } catch (e) {
            console.warn('[StreamView] Renderer: ' + kind + ' did not start: ' + e.message);
        }
        this._swappingRenderer = false;
        // WebGL2 refused: createVideoRenderer answered with Canvas2D instead.
        if (r && r.kind !== kind) {
            r.dispose();
            r = null;
        }
        if (!r || this._quitting || !this.renderRunning) {
            if (r) r.dispose();
            if (!r && this._rendererFallback) {
                this._rendererFallback.abandon();
                console.log('[StreamView] Renderer: no ' + kind + ' here, staying put');
            }
            return;
        }
        this._takeOverRenderer(r, el);
    }

    /**
     * A renderer that gave up (VideoRenderer.failed: a WebGPU renderer no
     * frame could reach, whose device did not come back, or whose pass uses a
     * pipeline the device refused) hands the picture
     * over, on the 500 ms tick and once. The main-thread path only: the
     * worker's canvas stays the worker's, its renderer gives up all the same
     * and says so in the console.
     */
    _checkRendererFailed() {
        const r = this._renderer;
        if (!r || !r.failed || r === this._failedRenderer) return;
        if (this._quitting || this._swappingRenderer) return;
        this._failedRenderer = r;
        if (this.autoCeilingMeter) this.autoCeilingMeter.noteSick('renderer_failed', true);
        this._replaceFailedRenderer();
    }

    /**
     * Move the picture off the renderer that gave up (rendererAfterFailure):
     * the pass it ran onto its WebGL2 twin, the plain copy where the setting
     * has no pass, Canvas2D where WebGL2 refuses, rather than black. The new
     * renderer gets a fresh copy of the canvas, as in _swapPlainRenderer, and
     * the ladder starts again from the rung the old one stood on.
     */
    async _replaceFailedRenderer() {
        const from = this._renderer.kind;
        const next = rendererAfterFailure({
            ceiling: ladderRung(this._enhancerCeiling),
            pass: ladderRung(this._videoEnhancementAlgo),
            plainWebGl: this._plainWebGl,
        });
        this._swappingRenderer = true;
        const el = /** @type {HTMLCanvasElement} */ (this.canvas.cloneNode(false));
        let r = null;
        try {
            r = await createVideoRenderer(el, {
                desynchronized: this._tearing,
                videoCodec: this.videoCodec,
                isChromeWindowsHevc: this._isChromeWindowsHevc,
                webgpu: false,
                yuv444: this._yuv444,
                gazeZone: mwsrGazeWanted(),
                ...next,
            });
        } catch (e) {
            console.warn(
                '[StreamView] Renderer: nothing took over from ' + from + ': ' + e.message,
            );
        }
        this._swappingRenderer = false;
        if (!r || this._quitting || !this.renderRunning) {
            if (r) r.dispose();
            return;
        }
        console.warn(
            '[StreamView] Renderer: ' +
                from +
                ' gave up, the picture goes on ' +
                r.kind +
                (r.kind === 'webgl' && next.algo !== 'off' ? ' (' + next.algo + ')' : ''),
        );
        const gov = this._governor;
        this._enhancerStart =
            gov && gov.degraded ? { rung: gov.level, recoverAfterMs: gov.recoverAfterMs } : null;
        if (next.ceiling !== 'off') this._enhancerCeiling = next.ceiling;
        this._videoEnhancementAlgo = r.kind === 'webgl' ? next.algo : 'off';
        this._wantWebGpu = false;
        this._takeOverRenderer(r, el);
        this._enhancerDegraded = !!(this._governor && this._governor.degraded);
    }

    /**
     * A renderer made on a fresh copy of the canvas (`el`) takes the old one's
     * place: it draws from the next frame on, and its canvas goes on the page
     * at its first picture (_showNextCanvas). Until then the old renderer's
     * canvas stays.
     */
    _takeOverRenderer(r, el) {
        const old = this._renderer;
        this._renderer = r;
        this._nextCanvas = el;
        this._activeRendererKind = r.kind;
        this._notePresentation(r.kind);
        this._rendererHdrActive = !!r.hdrActive;
        this._governor = null;
        this._createEnhancerGovernor(r);
        this._contentAge.attach(r);
        this._applyOutputSize();
        // A draw of the old renderer may still be finishing.
        setTimeout(() => old.dispose(), 1000);
    }

    /** The swapped renderer's canvas, in place of the old one (see _pumpRender). */
    _showNextCanvas() {
        const el = this._nextCanvas;
        this._nextCanvas = null;
        if (!this.canvas || !el) return;
        // The touch zoom may have moved the old one since it was copied.
        el.style.cssText = this.canvas.style.cssText;
        this.canvas.replaceWith(el);
        this.canvas = el;
        this._invalidateMediaRect();
    }

    /**
     * Best-effort snapshot of the last presented frame, used to bridge a
     * transport relaunch with a frozen image instead of a black loader.
     * Returns a detached <canvas>, or null when nothing was presented yet or
     * the surface cannot be read back (worker mode: the placeholder canvas
     * whose control was transferred to an OffscreenCanvas is not drawable).
     */
    captureLastFrame() {
        try {
            if (!this._firstFrameRendered) return null;
            const video = this._videoIsDisplay() ? this.videoEl : null;
            const src = video || this.canvas;
            if (!src) return null;
            const w = video ? video.videoWidth : src.width;
            const h = video ? video.videoHeight : src.height;
            if (!(w > 0 && h > 0)) return null;
            const c = document.createElement('canvas');
            c.width = w;
            c.height = h;
            c.getContext('2d').drawImage(src, 0, 0, w, h);
            return c;
        } catch (e) {
            console.warn('[StreamView] captureLastFrame failed:', e);
            return null;
        }
    }

    /**
     * Async variant of captureLastFrame that also works in video-worker mode
     * by asking the worker to snapshot its OffscreenCanvas. Bounded at 400ms
     * so a wedged worker never delays a relaunch; resolves null when nothing
     * usable can be read back (including an all-black snapshot, which some
     * contexts return after presenting).
     */
    async captureLastFrameAsync() {
        const sync = this.captureLastFrame();
        if (sync || !this._useWorker || !this._videoWorker || !this._firstFrameRendered) {
            return sync;
        }
        return new Promise((resolve) => {
            const timer = setTimeout(() => {
                this._onFreezeFrame = null;
                resolve(null);
            }, 400);
            this._onFreezeFrame = (bitmap) => {
                clearTimeout(timer);
                this._onFreezeFrame = null;
                if (!bitmap) return resolve(null);
                try {
                    const c = document.createElement('canvas');
                    c.width = bitmap.width;
                    c.height = bitmap.height;
                    const ctx = c.getContext('2d');
                    ctx.drawImage(bitmap, 0, 0);
                    bitmap.close();
                    // Blank-snapshot detection on a coarse downsample: an
                    // all-black bridge frame would read as a broken stream —
                    // fall back to the regular loader instead.
                    const probe = document.createElement('canvas');
                    probe.width = 16;
                    probe.height = 9;
                    const pctx = probe.getContext('2d', { willReadFrequently: true });
                    pctx.drawImage(c, 0, 0, 16, 9);
                    const px = pctx.getImageData(0, 0, 16, 9).data;
                    let lit = false;
                    for (let i = 0; i < px.length; i += 4) {
                        if (px[i + 3] > 0 && px[i] + px[i + 1] + px[i + 2] > 24) {
                            lit = true;
                            break;
                        }
                    }
                    resolve(lit ? c : null);
                } catch (e) {
                    resolve(null);
                }
            };
            this._videoWorker.postMessage({ type: 'capture' });
        });
    }

    /** Height in pixels of the incoming video, 0 when unknown. Used by the
     *  degradation ladder when the user setting is "Same as Host" (height 0). */
    currentFrameHeight() {
        try {
            const m = /×(\d+)/.exec(this._resolution || '');
            if (m) return parseInt(m[1], 10) || 0;
            if (this._videoIsDisplay() || this._transport === 'webrtc-media')
                return (this.videoEl && this.videoEl.videoHeight) || 0;
            return (this.canvas && this.canvas.height) || 0;
        } catch (e) {
            return 0;
        }
    }

    startRenderLoop() {
        if (this.renderRunning) return;
        // Media track mode: video is rendered natively via <video>, no canvas loop needed.
        if (this._transport === 'webrtc-media') return;
        // Worker mode: the worker owns the OffscreenCanvas and its render loop.
        if (this._useWorker) return;
        this.renderRunning = true;

        // Tearing on (option A): rendering is driven by decoder output (onDecodedFrame
        // → _pumpRender) for lower latency. The rAF loop then only handles context-loss
        // detection. Tearing off (default): the rAF loop paces rendering to the
        // display refresh (VSync).
        //
        // A TV's <video> sink is fed on decode too: the compositor paces the
        // element on its own vsync, so nothing tears, and the page's rAF —
        // ~35 a second on a Freebox under a 50 fps stream — no longer caps it.
        //
        // Android phones and tablets draw on decode as well; an Android TV
        // keeps the rule above.
        this._immediateRender = drawsOnDecode({
            tearing: this._tearing,
            tvSink: this._tvSink === true,
            android: IS_ANDROID,
            tv: IS_TV,
        });

        const loop = (now) => {
            if (!this.renderRunning) return;

            // Renderer is created asynchronously (in onOpen / worker fallback) —
            // skip ticks until it exists. Frames arrive only after that.
            if (!this._renderer) {
                requestAnimationFrame(loop);
                return;
            }

            // Detect Canvas2D context loss (GPU driver crash, Alt-Tab on some GPUs).
            // When lost, the canvas is permanently blank — recreate the context.
            if (this._renderer.isContextLost()) {
                console.warn('[StreamView] Canvas2D context lost, recreating...');
                this._renderer.recreateContext();
                // Force re-composite all overlay layers by briefly toggling transform
                const header = /** @type {HTMLElement} */ (
                    document.querySelector('.stream-header')
                );
                if (header) {
                    header.style.transform = 'translateZ(0)';
                    requestAnimationFrame(() => {
                        header.style.transform = '';
                    });
                }
            }

            // VSync on: rAF paces the rendering. VSync off: decoder output drives it.
            if (!this._immediateRender) this._pumpRender();

            requestAnimationFrame(loop);
        };

        requestAnimationFrame(loop);
    }

    /**
     * Render the freshest queued frame, bounded by the in-flight draw cap.
     * Called once per rAF (VSync on) or once per decoded frame (VSync off).
     *
     * Up to MAX_DRAWS_IN_FLIGHT draws overlap (see RenderPacing) so a GPU round
     * trip longer than the frame interval stops forcing a drop. Renderers that
     * cannot take concurrent frames — Canvas2D on any path that awaits before
     * touching the canvas, e.g. the Chrome Windows HEVC NV12 createImageBitmap /
     * copyTo race — report serialDrawsOnly and get a cap of 1 instead. Bursts
     * (DC mode) drop all but the freshest frame to keep latency low.
     */
    /**
     * Wake _pumpRender when the head frame comes due (immediate mode only — the
     * rAF loop is its own heartbeat). Presentation is FIFO, so only the head's
     * deadline governs and a single pending timer is enough. (Deadlines are NOT
     * monotonic: a frame arriving past the whole reserve gets "now", which can
     * precede the deadline of the frame ahead of it — it waits its turn, and the
     * back-to-back pair that results is the underrun the pacer reacts to.)
     * Re-arm only for an earlier deadline — a trim that drops the head makes one.
     */
    _armPacingTimer(delayMs) {
        const due = performance.now() + delayMs;
        if (this._pacingTimer !== null && this._pacingTimer !== undefined) {
            if (this._pacingDue <= due) return;
            clearTimeout(this._pacingTimer);
        }
        this._pacingDue = due;
        this._pacingTimer = setTimeout(
            () => {
                this._pacingTimer = null;
                // Just pump — an empty queue here means the head was already
                // presented by a pump that ran at/past the deadline, not that the
                // reserve ran dry. Real underruns are detected in schedule()
                // (excess > reserve); bumping here would grow the reserve on
                // phantom evidence. See the worker's armPacingTimer for the full
                // argument.
                this._pumpRender();
            },
            Math.max(0, delayMs),
        );
    }

    _clearPacingTimer() {
        if (this._pacingTimer) {
            clearTimeout(this._pacingTimer);
            this._pacingTimer = null;
        }
    }

    _pumpRender() {
        if (!this.renderRunning || !this._renderer) return;

        // Presentation pacing — how many decoded frames may sit in the queue.
        //
        // The reserve (keep one frame back, present the OLDEST queued frame)
        // smooths over a frame arriving a few ms late, avoiding the "repeat +
        // skip" judder of drop-to-freshest. But at a sustained framerate near
        // the display refresh — exactly what a moving mouse produces — the
        // reserve stays permanently occupied and adds a full refresh interval to
        // the render queue (~8ms at rest -> ~22ms in motion on a 60Hz panel).
        //
        // Only keep the reserve where the browser can otherwise fall back to
        // immediate mode (Chromium desktop) for low latency and VSync smoothness
        // is a sensible default. Everywhere else — iOS/Safari, Firefox, mobile,
        // where immediate mode is a no-op (SUPPORTS_CANVAS_TEARING === false) —
        // present the FRESHEST frame, the only lever those platforms have to
        // shed the reserve latency. At low framerates the queue rarely holds two
        // frames, so this matches the reserve behaviour there anyway.
        //
        // With the adaptive pacer on (mw_pacing), the reserve stops being a fixed
        // frame count: FramePacer sizes it in milliseconds from the measured
        // jitter and stamps every frame with a deadline. The queue is then only
        // trimmed to its memory bound — a queued frame is early, not stale — and
        // the head is held until it comes due. That subsumes the fixed reserve
        // below, including the framerate-near-refresh case it costs latency in.
        //
        // A host that aims its frames at this screen's refreshes (VsyncGrid)
        // never lands one on the boundary the reserve is there to absorb: no
        // reserve then, on any path. One that sends them as they come — the
        // link too uneven to aim through — leaves it in place.
        const paced = !!this._framePacer;
        const useReserve =
            !paced && SUPPORTS_CANVAS_TEARING && !this._immediateRender && !this._vsyncGrid.aimed;
        const maxQueued = paced ? 6 : useReserve ? 2 : 1;

        // Queue depth BEFORE any trim: a depth above the reserve means the draw
        // is not keeping up with the decoder.
        this._diag.noteFrameQueue(this.frameQueue.length);

        while (this.frameQueue.length > maxQueued) {
            const old = this.frameQueue.shift();
            old.close();
            this.stats.dropped++;
            this._diag.noteDrop('stale');
        }

        if (paced && this.frameQueue.length > 0) {
            const wait = this.frameQueue[0]._mwPresentAt - performance.now();
            if (wait > 0) {
                // The rAF loop re-pumps within a refresh, which is wakeup enough.
                // Immediate mode has no such heartbeat — it only pumps on decode
                // and on draw completion — so it has to arm its own.
                if (this._immediateRender) this._armPacingTimer(wait);
                return;
            }
        }

        // At the in-flight cap: the queue is trimmed above and the draw's
        // finally() re-pumps in immediate mode, the next rAF does so otherwise.
        if (this._drawsInFlight >= drawCapFor(this._renderer)) return;
        if (this.frameQueue.length === 0) return;

        this._drawsInFlight++;
        const inFlight = this._drawsInFlight;
        const frame = this.frameQueue.shift();

        // Fire-and-forget with guard: the renderer resizes the canvas to the frame,
        // draws and closes it; stats stay here. Read the decode time before the
        // draw — the renderer closes the VideoFrame.
        const decodedPerf = frame._mwDecodedPerf;
        const frameBackendTs = frame._mwBackendTs;
        const frameHostTs = frame._mwHostTs;
        const frameLog = frame._mwLog;
        // A swapped renderer's canvas goes on the page in the same task as its
        // first picture, so the page never composites it empty.
        if (this._nextCanvas) this._showNextCanvas();
        const drawStart = performance.now();
        // Queue stage: how long the decoded frame waited for its turn to draw
        // (vsync pacing in rAF mode, renderer busy in immediate mode).
        if (decodedPerf !== undefined) {
            const queueMs = drawStart - decodedPerf;
            if (queueMs >= 0 && queueMs < 5000) this._clientQueueStats.addSample(queueMs);
        }
        // A PyroWave frame the player presented itself (B2.1): already on its
        // way to the screen, only the bookkeeping is left.
        const presented = frame.presented === true;
        const drawn = presented ? Promise.resolve() : this._renderer.draw(frame);
        drawn
            .then(() => {
                this.stats.rendered++;
                // Render stage: the GPU/canvas draw itself, same clock.
                const renderMs = performance.now() - drawStart;
                // A canvas that tears shows the frame as it is drawn: that is
                // when it is ready, for the vsync grid.
                if (this._immediateRender && this._vsyncGrid.running)
                    this._vsyncGrid.noteReady(frameBackendTs, drawStart + renderMs);
                // …and what the detection measures: capture → painted.
                if (this._stepper) this._stepper.notePainted(frameHostTs, drawStart + renderMs);
                // …and the frame's whole way, on the host's clock.
                const e2e = this._frameLog.noteDrawn({
                    backendTs: frameHostTs,
                    drawnMs: drawStart + renderMs,
                    arrivedMs: frameLog ? frameLog.arrived : 0,
                    decodedMs: decodedPerf,
                    drawStartMs: drawStart,
                    bytes: frameLog ? frameLog.bytes : 0,
                    key: frameLog ? frameLog.key : false,
                });
                if (e2e === e2e) this._e2eMeasuredStats.addSample(e2e);
                this._lastDrawnAt = drawStart + renderMs;
                this._lastDrawnE2e = e2e;
                if (renderMs >= 0 && renderMs < 5000) this._clientRenderStats.addSample(renderMs);
                // …and how that time splits between our work and waiting on the
                // GPU/compositor, which is what tells back-pressure from cost.
                if (!presented)
                    this._diag.noteDraw(this._renderer && this._renderer.lastDraw, inFlight);
                // Click-to-photon probe: a presented frame is a chance to spot
                // the host's flag. One null check when no measurement is on.
                if (this._latencyProbe) this._latencyProbe.onFramePresented();
            })
            .finally(() => {
                this._drawsInFlight--;
                // Immediate mode: drain a frame that arrived while we were drawing.
                if (this._immediateRender && this.frameQueue.length > 0) this._pumpRender();
            });
    }

    stopRenderLoop() {
        this.renderRunning = false;
    }

    // Observe the canvas area and feed the output size (CSS box × dPR) to the
    // renderer. Canvas2D ignores it (no-op); WebGPU uses it as its backing res.
    _setupOutputSizeObserver() {
        if (typeof ResizeObserver === 'undefined' || !this.canvasArea) return;
        const apply = () => {
            const rect = this.canvasArea.getBoundingClientRect();
            const dpr = window.devicePixelRatio || 1;
            const w = Math.max(1, Math.round(rect.width * dpr));
            const h = Math.max(1, Math.round(rect.height * dpr));
            if (w === this._outW && h === this._outH) return;
            this._outW = w;
            this._outH = h;
            this._applyOutputSize();
        };
        this._resizeObserver = new ResizeObserver(() => {
            // The area moved or resized — both invalidate the cached media rect,
            // so drop it before apply()'s unchanged-size early return.
            this._invalidateMediaRect();
            apply();
            // The host's pointer is drawn at the picture's scale, and the
            // picture just changed size. Every mousemove recomputes it anyway,
            // but a pointer sitting still through a resize would otherwise keep
            // its old size until the viewer moved it — which reads as the
            // resize not having worked.
            this._applyHostCursor();
        });
        this._resizeObserver.observe(this.canvasArea);
        apply(); // initial measure
    }

    // Drop the cached media rect whenever the viewport or the element's position
    // may have changed without the ResizeObserver firing. getBoundingClientRect
    // is viewport-relative, so a scroll alone shifts it; on iOS the visual
    // viewport also moves independently as the URL bar collapses.
    _setupMediaRectInvalidation() {
        if (this._mediaRectListeners) return;
        const onChange = () => {
            this._invalidateMediaRect();
            // A window reshaped or a fullscreen left may bring the header back
            // or put it away (#83).
            this._syncWinBar();
            // The picture moved on the glass; the pointer drawn over it must too,
            // and the fullscreen handle that sits above it (#62).
            this._placeClientCursor();
            this._placeFsHandle();
        };
        const opts = { passive: true, capture: true };
        /** @type {Array<[EventTarget, string, AddEventListenerOptions|undefined]>} */
        const targets = [
            [window, 'resize', undefined],
            [window, 'orientationchange', undefined],
            [window, 'scroll', opts],
            [document, 'fullscreenchange', undefined],
            [document, 'webkitfullscreenchange', undefined],
        ];
        if (window.visualViewport) {
            targets.push([window.visualViewport, 'resize', undefined]);
            targets.push([window.visualViewport, 'scroll', undefined]);
        }
        for (const [target, type, o] of targets) {
            try {
                target.addEventListener(type, onChange, o);
            } catch (e) {}
        }
        this._mediaRectListeners = { onChange, targets };
    }

    _teardownMediaRectInvalidation() {
        if (!this._mediaRectListeners) return;
        const { onChange, targets } = this._mediaRectListeners;
        for (const [target, type, o] of targets) {
            try {
                target.removeEventListener(type, onChange, o);
            } catch (e) {}
        }
        this._mediaRectListeners = null;
        this._invalidateMediaRect();
    }

    // Quantized zoom factor folded into the output size so the WebGPU enhancer
    // renders its backing at the *zoomed* device resolution (a box-sized canvas
    // CSS-scaled by pinch-zoom would otherwise blur). Quantized (ceil) so GPU
    // textures aren't reallocated on every pinch frame; the renderer clamps the
    // result to its max texture dimension. No effect on Canvas2D (ignores it).
    _outputZoomScale() {
        return Math.max(1, Math.ceil(this._zoom || 1));
    }

    // Push the current output size to the active renderer (main) or worker.
    // Re-called when the renderer/worker is created (size measured earlier) and
    // whenever the zoom step changes.
    _applyOutputSize() {
        if (this._outW <= 0 || this._outH <= 0) return;
        const s = this._outputZoomScale();
        this._lastOutputZoomScale = s;
        const w = this._outW * s,
            h = this._outH * s;
        if (this._useWorker) {
            if (this._videoWorker) {
                this._videoWorker.postMessage({ type: 'resize', outW: w, outH: h });
            }
        } else if (this._renderer) {
            this._renderer.setOutputSize(w, h);
        }
    }

    /** Report a connection failure to MoonlightApp (transport chain fallback).
     *  Returns true if the failure was handed off (caller should stop its own
     *  error/quit handling); false if there is no handler. Fires at most once. */
    _reportConnectionFailed(reason) {
        // The user already pressed Stop (exit animation running, quit() on its
        // way) — swallow the failure instead of handing it to the transport
        // chain, which would relaunch the session the user just stopped.
        if (this._manualQuitting || this._quitting) return true;
        if (this._connectionFailureReported) return true; // already handed off
        if (typeof this.onConnectionFailed !== 'function') return false;
        this._connectionFailureReported = true;
        console.warn('[StreamView] Connection failed before established:', reason);
        const cb = this.onConnectionFailed;
        this.onConnectionFailed = null;
        // Defer so the current event handler unwinds before teardown/relaunch.
        setTimeout(() => cb(reason), 0);
        return true;
    }

    /**
     * Arm the no-video watchdog (NO_VIDEO_MS), unless the stream already waits
     * for the tap that starts its <video> (_onVideoPlayRefused), whose own
     * cap then stands in for it.
     */
    _armNoVideoWatchdog() {
        if (this._noVideoTimer) clearTimeout(this._noVideoTimer);
        this._noVideoTimer = null;
        if (this._playWaitTimer) return;
        this._noVideoTimer = setTimeout(() => {
            this._noVideoTimer = null;
            this._noVideo(NO_VIDEO_MS / 1000 + 's after connect');
        }, NO_VIDEO_MS);
    }

    /**
     * No picture ever came on a transport that connected: the decode/render
     * path is the one at fault. Handed to the transport chain (decoder_unsupported
     * when WebCodecs decoded nothing, no_video otherwise), or the stream ends.
     * @param {string} why - for the log line.
     */
    _noVideo(why) {
        if (this._firstFrameRendered || this._quitting || this._manualQuitting) return;
        const webcodecs = this._transport !== 'webrtc-media';
        const reason = webcodecs && this.stats.decoded === 0 ? 'decoder_unsupported' : 'no_video';
        console.error('[StreamView] No video ' + why + ' (' + reason + ')');
        if (this._reportConnectionFailed(reason)) return;
        this.setStatus('error', 'No video received');
        this.quit();
    }

    /**
     * The browser would not start the <video> on its own (webrtc-media; its
     * autoplay rule): it waits for a tap, a click or a key, which the
     * transport replays it on. Said on the startup screen, and the no-video
     * watchdog waits with it, up to PLAY_WAIT_CAP_MS after the refusal.
     */
    _onVideoPlayRefused() {
        if (this._firstFrameRendered || this._quitting || this._manualQuitting) return;
        if (this._playWaitTimer) return;
        console.warn('[StreamView] The browser waits for a tap or a click to show the picture');
        if (this._noVideoTimer) clearTimeout(this._noVideoTimer);
        this._noVideoTimer = null;
        this._showPlayHint(true);
        this._playWaitTimer = setTimeout(() => {
            this._playWaitTimer = null;
            this._showPlayHint(false);
            if (this.webrtc && typeof this.webrtc.dropVideoRetry === 'function')
                this.webrtc.dropVideoRetry();
            this._noVideo('after ' + PLAY_WAIT_CAP_MS / 1000 + ' s without a tap or a click');
        }, PLAY_WAIT_CAP_MS);
    }

    /** The wait for that tap ends: the picture came, or the stream ends. */
    _endPlayWait() {
        if (this._playWaitTimer) clearTimeout(this._playWaitTimer);
        this._playWaitTimer = null;
        this._showPlayHint(false);
    }

    /** The startup screen's line asking for the tap that starts the picture. */
    _showPlayHint(on) {
        const overlay = this._startupOverlay;
        if (!overlay) return;
        let el = overlay.querySelector('.startup-hint');
        if (on && !el) {
            el = document.createElement('div');
            el.className = 'startup-hint';
            el.setAttribute('role', 'status');
            el.textContent = t('stream.tapToShowPicture');
            overlay.appendChild(el);
        }
        if (el) el.hidden = !on;
    }

    /**
     * The link went after it had connected: hand the ending to MoonlightApp
     * (onLinkLost), which asks the host how the stream ended before anything
     * shows. Once: a transport error comes with its close. Returns false when
     * there is nobody to hand it to, and the stream ends at once as it did.
     */
    _handOffLinkLoss(err) {
        if (!this._linkLossHandedOff) {
            if (!this._everConnected || this._takenOver) return false;
            if (typeof this.onLinkLost !== 'function') return false;
            this._linkLossHandedOff = true;
            this.connected = false;
            const cb = this.onLinkLost;
            // Deferred, as _reportConnectionFailed: the transport is still in
            // its _onError, whose onClose and close() come next.
            setTimeout(() => cb(), 0);
        }
        // Its banner waits with the rest of the ending (_linkLostDefault).
        if (err) this._linkLostError = true;
        return true;
    }

    /**
     * Nothing has come over the link for LINK_STALL_MS (frames, the host's
     * stats every second, pongs) while it still counts as up: ask MoonlightApp
     * to check with the host (onLinkStall), at most every LINK_STALL_PROBE_MS.
     * A worker that crashed takes the link down with it, and ICE needs some
     * 8 s to say so; the host knows within a tenth of a second.
     */
    _checkLinkStall(now = performance.now()) {
        if (!this._firstFrameRendered || this._standby || this._quitting) return;
        if (this._manualQuitting || this._takenOver || this._linkLossHandedOff) return;
        if (typeof this.onLinkStall !== 'function' || !(this._lastRxAt > 0)) return;
        if (now - this._lastRxAt < LINK_STALL_MS) return;
        if (now - this._lastStallProbeAt < LINK_STALL_PROBE_MS) return;
        this._lastStallProbeAt = now;
        this.onLinkStall();
    }

    /** How a lost link has always ended: the banners, then quit() in 3 s. */
    _linkLostDefault() {
        if (this._quitting || this._manualQuitting || this._takenOver) return;
        if (this._linkLostError) Toast.error(t('stream.webrtcError'));
        this.connected = false;
        this.setStatus('disconnected', 'Disconnected');
        Toast.error(t('stream.streamDisconnected'));
        setTimeout(() => this.quit(), 3000);
    }

    // =========================================================================
    // WebRTC DataChannel (replaces legacy WebSocket binary transport)
    // =========================================================================

    setupWebRtc() {
        this.webrtc.onOpen = () => {
            // _manualQuitting: Stop pressed while connecting — don't spin up the
            // decoder/renderer, quit() is about to tear everything down.
            if (this._quitting || this._manualQuitting) return;
            this.connected = true;
            // Transport established at least once → past the connection-failure
            // window. Later failures are mid-stream disconnects, not fallbacks.
            this._everConnected = true;
            this.setStatus('connecting', 'Waiting for stream...');
            this._updateStartupStep(2);

            // No-video watchdog: transport up but nothing ever rendered — the
            // decode/render path is broken on this transport (not the network),
            // e.g. WebCodecs can't decode on a GPU-less box while the native
            // <video> path would. Hand it to the transport chain instead of
            // sitting on the "Waiting for stream" overlay forever.
            this._armNoVideoWatchdog();

            // Start ping timer for browser-side RTT measurement.
            // Sends a ping every 2s on the input DC; backend echoes back a pong.
            if (this._pingInterval) clearInterval(this._pingInterval);
            this._pingInterval = setInterval(() => {
                if (this._quitting) return;
                const seq = this._pingSeq++;
                this.webrtc.send({ type: 'ping', seq, ts: performance.now() });
            }, 2000);
            if (this._stallWatch) clearInterval(this._stallWatch);
            this._stallWatch = setInterval(() => this._checkLinkStall(), 250);

            // Held-input heartbeat (see _sendInputState). The first beat is
            // forced — even with nothing held — because it doubles as the
            // capability handshake that arms the host-side watchdog.
            if (this._inputStateInterval) clearInterval(this._inputStateInterval);
            this._sendInputState(true);
            // Claim the pointer as soon as the channel is usable. Forced past
            // the "unchanged" check because the host has heard nothing yet and
            // its default is to composite.
            this._sentCursorComposite = null;
            this._sentCursorPx = null;
            // And whether we draw the host's pointer: the new link knows nothing
            // of it, and the old link's position is not this one's.
            this._sentCursorFollow = null;
            this._hostPointer.reset();
            this._sendCursorMode();
            // Same treatment, same reason: the host starts on its own floor and
            // has heard nothing about ours.
            this._sentFrameFloor = null;
            this._sendFrameFloor();
            this._inputStateInterval = setInterval(() => {
                if (this._quitting) return;
                this._sendInputState();
                // The size a composited pointer must be drawn at follows the
                // picture's size on the glass, and everything moves it: the
                // window, the pinch zoom, a rotation, the soft keyboard, the
                // stream changing resolution under a quality step. None of them
                // has one event worth wiring, and all of them are slow next to
                // this beat. Deduplicated inside, so it sends nothing at all
                // until the answer actually changes — which on a desktop, where
                // it is always 0, is never.
                this._sendCursorMode();
                // Rides the same beat, and is deduplicated the same way. It
                // catches the mouse-mode toggle even where nothing else would:
                // a fullscreen shortcut, a share popin restoring a mode.
                this._sendFrameFloor();
            }, 100);

            // Start polling connected gamepads (Xbox/PlayStation). Sends a
            // controller snapshot over the input transport only on change.
            if (!this._gamepadManager && (navigator.getGamepads || this._touchPadEligible())) {
                this._gamepadManager = new GamepadManager(
                    (msg) => {
                        if (!this._quitting) this.webrtc.send(msg);
                    },
                    {
                        profile: this._gamepadProfile,
                        // A guest forwards the one pad they picked, as
                        // controller 0 (see GamepadManager's single mode).
                        single: this._playerMode,
                        preferredKey: this._padKey,
                        // mw_perf_diag only: the pad's reads and states in
                        // the [perf] line.
                        probe: this._mainThreadProbe,
                        // A TV remote seen as a pad (the Freebox's): its
                        // arrows are arrow keys for the host, as a remote of
                        // the keyboard kind sends them.
                        onRemoteKey: (dir, down, repeat) => this._remoteArrow(dir, down, repeat),
                        // On a TV a pad has no Stop button either: its
                        // Select + Start + LB + RB opens the remote's menu.
                        onMenuChord: RemoteNav.isActive() ? () => this._openRemoteMenu() : null,
                        onVirtualYield: () => this._onTouchPadYielded(),
                        // A pad nothing maps is not forwarded; say so, or the
                        // player pushes buttons at a game that never hears
                        // them — and offer the wizard that fixes it. Longer
                        // than the default fade: this is advice to act on.
                        onIgnored: (gp) => {
                            if (this._padBtn) this._padBtn.classList.add('is-attention');
                            Toast.warning(t('stream.gamepadIgnored', { name: padName(gp) }), {
                                durationMs: 10000,
                                action: {
                                    label: t('stream.gamepadConfigure'),
                                    onClick: () => this._openGamepadDialog(padKey(gp)),
                                },
                            });
                        },
                        // A layout guessed (Chrome Android, SDL database): it
                        // is right most of the time, and one tap away from
                        // fixed when it is not.
                        onMapped: (gp) => {
                            Toast.info(t('stream.gamepadAutoMapped', { name: padName(gp) }), {
                                durationMs: 6000,
                                action: {
                                    label: t('stream.gamepadRemap'),
                                    onClick: () => this._openGamepadDialog(padKey(gp)),
                                },
                            });
                        },
                    },
                );
            }
            // A wheel switched on to go as itself waits for the host's word
            // instead of showing up first as a mapped Xbox pad; a device
            // already sent (the host answered first) stays off it too.
            const hidPassthrough = this._ensureHidPassthrough();
            if (this._gamepadManager && hidPassthrough)
                this._gamepadManager.setExcluded(hidPassthrough.excludedKeys());
            // A hold asked before the pads were up (the remote's menu opened
            // while connecting) still holds.
            if (this._gamepadManager && this._padHolds.size > 0) {
                this._gamepadManager.setPaused(true);
            }
            // Standby: created but not polling — started in activate().
            if (this._gamepadManager && !this._standby) this._gamepadManager.start();
            // Its picture may have come first: now it has a manager to plug into.
            if (this._firstFrameRendered) this._mountTouchPad();

            // The audio track's playout buffer, on either WebRTC transport.
            this._startAudioStatsPolling();
            // What this receiver sees of the link, for the native host's rate
            // governor (DataChannel transport; the media transport reports its
            // RTP counters through clientstats instead).
            this._startLinkReporting();
            // …and this screen's refresh, whenever it changes under the stream.
            this._startRefreshWatch();
            // …and its size, for the choices that follow it.
            this._startScreenWatch();

            if (this._transport === 'webrtc-media') {
                // Media track mode: video arrives natively via <video> element.
                // No WebCodecs decoder needed. The first video frame triggers
                // the 'live' status via the video element's playing event.
                // That element waits for the vsync, tearing or not.
                this._notePresentation(null);
                if (this.videoEl) {
                    const onMediaLive = () => {
                        if (this._firstFrameRendered) return;
                        const w = this.videoEl.videoWidth || 0;
                        const h = this.videoEl.videoHeight || 0;
                        if (w > 0) this._resolution = w + '×' + h;
                        this._markFirstFrame();
                    };
                    // The video track may already be playing by the time the
                    // DataChannels open (ontrack + play() can fire before onOpen),
                    // so a one-shot 'playing' listener would miss it and leave the
                    // overlay stuck on step 2. Bind several signals AND check the
                    // current state; onMediaLive is idempotent.
                    this.videoEl.onplaying = onMediaLive;
                    this.videoEl.addEventListener('timeupdate', onMediaLive);
                    if (
                        !this.videoEl.paused &&
                        this.videoEl.currentTime > 0 &&
                        this.videoEl.readyState >= 2
                    ) {
                        onMediaLive();
                    }
                }
                // Native RTP stats: poll getStats() for fps/bitrate/latency,
                // since these frames never reach the WebCodecs pipeline.
                this._startMediaStatsPolling();
            } else {
                // DataChannel mode: set up WebCodecs decoder (main thread) OR
                // hand decode+render to the OffscreenCanvas worker (opt-in).
                if (this._useWorker) {
                    this._initVideoWorker();
                } else {
                    // Create the main-thread renderer here (not in render()) so the
                    // resolved _isChromeWindowsHevc flag gates the HEVC NV12 path.
                    createVideoRenderer(this.canvas, {
                        desynchronized: this._tearing,
                        videoCodec: this.videoCodec,
                        isChromeWindowsHevc: this._isChromeWindowsHevc,
                        webgpu: this._wantWebGpu,
                        algo: this._videoEnhancementAlgo,
                        ceiling: this._enhancerCeiling,
                        // 4:4:4 negotiated: mwsr reconstructs the chroma too.
                        yuv444: this._yuv444,
                        // mwsr's gaze zone (a lab key, phones and tablets only).
                        gazeZone: mwsrGazeWanted(),
                        // mwsr's zones from the native host (a lab key, asked at /start).
                        zoneMap: mwsrMapWanted(),
                        // The eye test's split screen (a lab key, main thread only).
                        mwsrSplit: this._mwsrSplit,
                        // mwsr 2 / 3's deblocking (the debug menu's), null otherwise.
                        deblock: this._mwsrDeblock,
                        plainWebGl: this._plainWebGl,
                        hdr: (this._useVideoSink && this._hdrEnabled) || this._hdrLinear,
                        hdrTonemap: this._hdrTonemap,
                        hdrLinear: this._hdrLinear,
                        hdrExtTonemap: this._hdrExtTonemap,
                        forceVideo: this._forceVideoSink,
                        videoEl: this._useVideoSink ? this.videoEl : null,
                    }).then((r) => {
                        this._renderer = r;
                        this._activeRendererKind = r.kind;
                        this._notePresentation(r.kind);
                        this._rendererHdrActive = !!r.hdrActive;
                        this._createEnhancerGovernor(r);
                        this._watchRendererCost(r);
                        console.log(
                            '[StreamView] renderer=' +
                                r.kind +
                                ' hdr=' +
                                this._hdrEnabled +
                                ' hdrMode=' +
                                this._hdrMode +
                                ' displayHdr=' +
                                this._displayHdr +
                                ' videoSink=' +
                                this._useVideoSink +
                                ' algo=' +
                                this._videoEnhancementAlgo,
                        );
                        this._applyRendererSink(r);
                        this._applyOutputSize();
                        // Frames decoded while it was being made wait in the
                        // queue. Tearing pumps on decode only, and a still
                        // host screen may send no next frame for a while: the
                        // first picture goes up now.
                        if (this._immediateRender) this._pumpRender();
                    });
                    this.setupDecoder();
                }

                // Safety timeout: if no decoder config after 3 seconds, request an IDR.
                // In worker mode the worker owns the NAL parser and requests its
                // own IDRs, so skip the main-thread nalParser readiness probe.
                this._idrTimeout = setTimeout(() => {
                    if (!this._useWorker && !this.nalParser.isReady()) {
                        console.warn(
                            '[StreamView] No keyframe after 3s, requesting IDR from backend',
                        );
                        this._requestIdr('no keyframe after 3s');
                    }
                }, 3000);
            }

            // Mobile fullscreen/button init (all transport modes)
            this._initMobileFullscreen();
            this._applyFullscreenOnStart();
        };
        this.webrtc.onClose = () => {
            // _manualQuitting: Stop pressed, exit animation running — quit() is
            // already scheduled, don't treat the close as a disconnect.
            if (this._quitting || this._manualQuitting) return;
            // Taken over by another device — _handleTakeover() drives the exit.
            if (this._takenOver) return;
            // Standby leg (not promoted yet) — even one that already opened its
            // DCs: route to the failure handler (→ _abortStandby → retire-quit,
            // keeps the shared host session). The live-disconnect flow below
            // would toast and later quit() WITHOUT retire, cancelling the host
            // app session and killing the live sibling stream.
            if (this._standby) {
                this._reportConnectionFailed('standby transport closed');
                return;
            }
            // Never connected → connection failure, let the chain try the next
            // transport instead of showing a disconnect error.
            if (!this._everConnected && this._reportConnectionFailed('closed before connect'))
                return;
            // Why it went is the host's to say: its worker may have crashed
            // under a healthy stream, and then the stream starts again.
            if (this._handOffLinkLoss()) return;
            this._linkLostDefault();
        };
        this.webrtc.onError = (err) => {
            if (this._quitting || this._manualQuitting) return;
            console.error('[StreamView] WebRTC error:', err.message);
            // Standby leg: same routing as onClose — a hidden leg never toasts
            // and never reaches the live-disconnect flow.
            if (this._standby) {
                this._reportConnectionFailed(err.message);
                return;
            }
            // Never connected → connection failure, defer to the transport chain.
            if (!this._everConnected && this._reportConnectionFailed(err.message)) return;
            if (this._handOffLinkLoss(err)) return;
            Toast.error(t('stream.webrtcError'));
        };
        // The pc's gathering ended with not one UDP candidate of this
        // browser's own (util/LocalUdp.js): a "-udp" rung can never pair. With
        // no candidate at all, no rung can (a "-tcp" one neither). Handed to the
        // chain at once, instead of at the end of its ICE time.
        this.webrtc.onGatheringEnd = (udpCount, iceConnected, anyCount) => {
            if (this._quitting || this._manualQuitting || this._everConnected) return;
            const mode = this._transportMode;
            if (endsForNoLocalCandidate({ mode, connected: iceConnected, any: anyCount })) {
                console.warn(
                    `[StreamView] ${mode}: no candidate of this browser's own — this rung cannot pair`,
                );
                this._reportConnectionFailed(NO_LOCAL_CANDIDATE);
                return;
            }
            if (!endsForNoLocalUdp({ mode, connected: iceConnected, count: udpCount })) return;
            console.warn(
                `[StreamView] ${mode}: no UDP candidate of this browser's own — this rung cannot pair`,
            );
            this._reportConnectionFailed(NO_LOCAL_UDP);
        };
        // The browser would not start the <video> (webrtc-media only).
        this.webrtc.onVideoBlocked = () => this._onVideoPlayRefused();
        // Video frames: DataChannel mode uses WebCodecs callbacks
        if (this._transport !== 'webrtc-media') {
            this.webrtc.onVideo = (frame, isKeyframe, backendTs, frameId, zones) =>
                this.handleVideoFrame(frame, isKeyframe, backendTs, frameId, zones);
            // POC Ultra, decode by slices: the front of a frame still coming.
            this.webrtc.onVideoPart = (frameId, offset, bytes) => {
                if (!this._quitting && this._ultraPlayer && this._ultraMode())
                    this._ultraPlayer.pushPart(frameId, offset, bytes);
            };
            // Frame loss from reassembly: invalidate reference until next keyframe.
            // IDR is already requested by WebRtcDataChannel (throttled) — don't double it.
            this.webrtc.onFrameLoss = (frameId, wasKeyframe) => {
                // A host that heals by invalidation: the lost frame shows up as
                // a frameId gap on the next one, and handleVideoFrame names it
                // to the host and decodes on. Invalidating the reference here
                // would undo exactly that — every delta dropped until a
                // keyframe, the keyframe requested — half a second after the
                // gap had already been healed with a delta.
                if (this._refInvalidation) return;
                this._referenceValid = false;
                if (this._videoWorker) this._videoWorker.postMessage({ type: 'frameloss' });
            };
            // IDR requests actually sent by the transport feed the congestion
            // monitor (loss/starvation-driven — a storm means a saturated link).
            this.webrtc.onIdrRequested = (reason) => this._recordCongestionEvent('dc:' + reason);
        }
        // Audio: WSS feeds Opus packets to the AudioPipeline. WebRTC transports
        // use a native RTP Opus track (rendered via the <audio> element), so no
        // onAudio callback is wired there.
        if (!this._nativeAudio) {
            this.webrtc.onAudio = (sample) => this.handleAudioSample(sample);
        }
        this.webrtc.connect();
    }

    // ── webrtc-media native stats polling (getStats) ──────────────────────

    /**
     * Poll RTCPeerConnection.getStats() every second to derive fps, bitrate,
     * resolution and an end-to-end-ish latency for the native RTP media track.
     * These cannot come from the WebCodecs counters (frames bypass the decoder).
     */
    _startMediaStatsPolling() {
        if (this._mediaStatsTimer) return;
        const pc = this.webrtc && this.webrtc.pc;
        if (!pc || typeof pc.getStats !== 'function') return;

        // Reset adaptive jitter-buffer controller state for this session.
        this._jitterController.reset();

        this._mediaStatsTimer = setInterval(async () => {
            if (this._quitting) return;
            const peer = this.webrtc && this.webrtc.pc;
            if (!peer || typeof peer.getStats !== 'function') return;
            try {
                const report = await peer.getStats();
                /** @type {RTCInboundRtpStreamStats|null} */
                let inbound = null;
                /** @type {RTCIceCandidatePairStats|null} */
                let candidatePair = null;
                report.forEach((s) => {
                    if (s.type === 'inbound-rtp' && s.kind === 'video') inbound = s;
                    else if (
                        s.type === 'candidate-pair' &&
                        (s.nominated || s.selected || s.state === 'succeeded')
                    ) {
                        candidatePair = s;
                    }
                });
                if (!inbound) return;

                const now = performance.now();
                // Resolution
                if (inbound.frameWidth > 0 && inbound.frameHeight > 0) {
                    this._resolution = inbound.frameWidth + '×' + inbound.frameHeight;
                }
                // FPS: prefer the engine-reported value, fall back to a delta
                if (typeof inbound.framesPerSecond === 'number') {
                    this._mediaFps = Math.round(inbound.framesPerSecond);
                } else if (this._lastInboundStatsTime > 0) {
                    const dt = (now - this._lastInboundStatsTime) / 1000;
                    if (dt > 0) {
                        this._mediaFps = Math.round(
                            ((inbound.framesDecoded || 0) - this._lastInboundFrames) / dt,
                        );
                    }
                }
                // Bitrate from bytesReceived delta
                if (this._lastInboundStatsTime > 0) {
                    const dt = (now - this._lastInboundStatsTime) / 1000;
                    const dBytes = (inbound.bytesReceived || 0) - this._lastInboundBytes;
                    if (dt > 0 && dBytes >= 0) {
                        this._mediaBitrateMbps = (dBytes * 8) / dt / 1e6;
                    }
                }
                // Decode-stall watchdog: video bytes keep arriving but nothing
                // gets decoded — the decoder is waiting for a keyframe it will
                // never be sent (reference break with no RTP loss, so neither
                // NACK nor PLI ever fires). Re-request an IDR after 2 stalled
                // ticks, then every tick until decode progresses (the backend
                // throttles). A static screen stalls bytes AND frames together,
                // so it never trips this.
                if (typeof inbound.framesDecoded === 'number') {
                    const bytesAdvanced = (inbound.bytesReceived || 0) > this._lastInboundBytes;
                    const framesAdvanced = inbound.framesDecoded > this._lastInboundFrames;
                    if (this._lastInboundStatsTime > 0 && bytesAdvanced && !framesAdvanced) {
                        this._decodeStallTicks = (this._decodeStallTicks || 0) + 1;
                        if (this._decodeStallTicks >= 2) {
                            if (this._decodeStallTicks === 2) {
                                console.warn(
                                    '[StreamView] Video decode stalled (bytes flowing, ' +
                                        'framesDecoded stuck) — requesting IDR',
                                );
                            }
                            this.webrtc.send({ type: 'request_idr' });
                        }
                    } else if (framesAdvanced) {
                        this._decodeStallTicks = 0;
                    }
                }

                this._lastInboundBytes = inbound.bytesReceived || 0;
                this._lastInboundFrames = inbound.framesDecoded || 0;
                this._lastInboundStatsTime = now;

                // PLIs sent by the receiver = the media-mode equivalent of IDR
                // requests: each one means the decoder lost its reference.
                const pliCount = inbound.pliCount || 0;
                if (pliCount > this._lastPliCount) {
                    this._recordCongestionEvent('pli +' + (pliCount - this._lastPliCount));
                }
                this._lastPliCount = pliCount;

                // Report the receiver's counters to the host, which cannot see
                // any of them: on this transport the backend can send every
                // frame without a single drop while the picture is frozen, and
                // until now the only trace of that lived in this tab's memory.
                // The backend logs the line when a counter moves.
                this.webrtc.send({
                    type: 'clientstats',
                    packetsLost: inbound.packetsLost || 0,
                    nackCount: inbound.nackCount || 0,
                    pliCount: pliCount,
                    freezeCount: inbound.freezeCount || 0,
                    totalFreezesDuration: inbound.totalFreezesDuration || 0,
                    jitterMs: (typeof inbound.jitter === 'number' ? inbound.jitter : 0) * 1000,
                    fps: Math.round(this._mediaFps || 0),
                });

                // Adaptive jitter buffer: drive receiver.jitterBufferTarget from
                // measured jitter/loss/freezes (webrtc-media only, flag-gated).
                if (this._jitterAuto) {
                    const cmd = this._jitterController.update({
                        packetsLost: inbound.packetsLost || 0,
                        packetsReceived: inbound.packetsReceived || 0,
                        freezeCount: inbound.freezeCount || 0,
                        jitterMs: (typeof inbound.jitter === 'number' ? inbound.jitter : 0) * 1000,
                        rttMs:
                            candidatePair && candidatePair.currentRoundTripTime > 0
                                ? candidatePair.currentRoundTripTime * 1000
                                : 0,
                    });
                    if (cmd !== null) {
                        if (
                            this.webrtc &&
                            typeof this.webrtc.setVideoJitterBufferTarget === 'function'
                        ) {
                            this.webrtc.setVideoJitterBufferTarget(cmd);
                        }
                        const s = this._jitterController.lastSignals;
                        console.log(
                            '[JitterAuto] target=' +
                                Math.round(cmd) +
                                'ms jitter=' +
                                (s ? s.jitterEwma.toFixed(1) : '?') +
                                ' loss=' +
                                (s ? (s.lossRate * 100).toFixed(1) : '?') +
                                '%' +
                                ' rtt=' +
                                (s ? Math.round(s.rttMs) : '?') +
                                ' freezes=' +
                                (s ? s.freezes : '?'),
                        );
                    }
                }

                // Client-side latency ≈ current jitter-buffer delay + network
                // RTT/2 + per-frame decode time. The Sunshine-side legs
                // (hostProcMs, hostRttMs) are added in _updateOverlay.
                // jitterBufferDelay/jitterBufferEmittedCount are CUMULATIVE since
                // stream start: use interval deltas for a *current* value (the
                // cumulative average lags jitter-buffer changes by minutes on a
                // long session). First tick falls back to the cumulative average.
                let jitterMs = 0;
                const jbDelay = inbound.jitterBufferDelay || 0;
                const jbEmitted = inbound.jitterBufferEmittedCount || 0;
                if (jbEmitted > this._lastJbEmitted) {
                    jitterMs =
                        ((jbDelay - this._lastJbDelay) / (jbEmitted - this._lastJbEmitted)) * 1000;
                } else if (jbDelay > 0 && jbEmitted > 0) {
                    jitterMs = (jbDelay / jbEmitted) * 1000;
                }
                this._lastJbDelay = jbDelay;
                this._lastJbEmitted = jbEmitted;
                if (jitterMs > 0 && jitterMs < 5000) this._mediaJitterStats.addSample(jitterMs);
                if (candidatePair && candidatePair.currentRoundTripTime > 0) {
                    const netMs = (candidatePair.currentRoundTripTime * 1000) / 2;
                    if (netMs < 5000) this._mediaNetStats.addSample(netMs);
                }
                // Decode time per frame (delta) — parity with the DC estimate,
                // which includes decode. Not exposed by all browsers (guarded).
                const decTime = inbound.totalDecodeTime;
                const decFrames = inbound.framesDecoded || 0;
                if (
                    typeof decTime === 'number' &&
                    this._lastDecodeTime >= 0 &&
                    decFrames > this._lastDecodedForLatency
                ) {
                    const decMs =
                        ((decTime - this._lastDecodeTime) /
                            (decFrames - this._lastDecodedForLatency)) *
                        1000;
                    if (decMs >= 0 && decMs < 5000) this._mediaDecodeStats.addSample(decMs);
                }
                this._lastDecodeTime = typeof decTime === 'number' ? decTime : -1;
                this._lastDecodedForLatency = decFrames;
            } catch (e) {
                // getStats can throw transiently during teardown — ignore
            }
        }, 1000);
    }

    _stopMediaStatsPolling() {
        if (this._mediaStatsTimer) {
            clearInterval(this._mediaStatsTimer);
            this._mediaStatsTimer = null;
        }
        this._stopAudioStatsPolling();
        this._stopLinkReporting();
        this._stopRefreshWatch();
        this._stopScreenWatch();
    }

    // ── Link report for the native host's rate governor ──────────────────
    /**
     * Twice a second, tell the host what the link looks like from here: how
     * much later frames arrive than at the best of the session, and how many
     * never arrived. The host cannot see either — on its side a congested link
     * looks like frames leaving on time into a transport buffer — and the
     * arrival side is the first place a queue shows, as delay, seconds before
     * anything is lost. The native host's governor lowers the encoder's target
     * on it and raises it back through quiet, between two frames, with nothing
     * relaunched; that is why the app's own degradation ladder stands down for
     * the native host (see app.js).
     *
     * The delay figure is the minimum over the window of (arrival − host
     * present time) minus the minimum of the same over the session: the clock
     * offset between the two machines cancels in the subtraction and only
     * queueing remains. The session minimum is refreshed from the last 30 s so
     * a slow clock drift never reads as a rising queue.
     *
     * Native host on the DataChannel transport only: every other host paces
     * its own rate, and the media transport reports its RTP counters through
     * clientstats.
     */
    _startLinkReporting() {
        if (this._linkTimer || !this._nativeHost || this._transport === 'webrtc-media') return;
        this._link = {
            windowMinOffset: Infinity,
            sessionMinOffset: Infinity,
            recentMinOffset: Infinity,
            recentSince: performance.now(),
            gaps: 0,
            frames: 0,
            sentAt: 0,
        };
        this._linkTimer = setInterval(() => {
            if (this._quitting || !this._link) return;
            const l = this._link;
            const now = performance.now();
            let owdRiseMs = 0;
            if (l.windowMinOffset !== Infinity && l.sessionMinOffset !== Infinity) {
                owdRiseMs = Math.max(0, Math.round(l.windowMinOffset - l.sessionMinOffset));
            }
            const fps = Math.round(l.frames * 2);
            // How much later than its 500 ms this report leaves after the
            // last one: a main thread held up here makes the same gap in the
            // reports as a link frozen upstream, and the host counts a freeze
            // on that gap. It writes this figure next to it (plan « Gels du
            // lien », D).
            const late = l.sentAt > 0 ? Math.max(0, Math.round(now - l.sentAt - 500)) : 0;
            l.sentAt = now;
            const report = { type: 'linkstats', owdRiseMs, gaps: l.gaps, fps, late };
            // The first report after the tab came back (see _resyncAfterHidden)
            // says so: the frames it names as missing were evicted by the host's
            // own sender while nobody here was draining them, and the host cut
            // its bitrate when our reports stopped. Neither is the link's doing,
            // and the host lifts that cut at once rather than climbing back
            // through five quiet reports. The field is absent otherwise, so the
            // wire is unchanged for every ordinary report.
            if (l.resumed) {
                report.resumed = true;
                l.resumed = false;
            }
            this._sendToHost(report);
            this._linkOwdRiseMs = owdRiseMs;
            // The window closes; the 30 s reference rolls over.
            l.windowMinOffset = Infinity;
            l.gaps = 0;
            l.frames = 0;
            if (now - l.recentSince > 30000) {
                if (l.recentMinOffset !== Infinity) l.sessionMinOffset = l.recentMinOffset;
                l.recentMinOffset = Infinity;
                l.recentSince = now;
            }
        }, 500);
    }

    _stopLinkReporting() {
        if (this._linkTimer) {
            clearInterval(this._linkTimer);
            this._linkTimer = null;
        }
        this._link = null;
        this._linkOwdRiseMs = -1;
        this._hostLinkQueueMs = -1;
    }

    /**
     * The tab is visible again after being hidden or frozen.
     *
     * Measured on the native host (04/09/2026): a hidden tab keeps decoding —
     * only its timers slow to once a second — and nothing needs mending. A
     * FROZEN page (a phone's background tab, or Chrome freezing a hidden one
     * after a while) is different: its frames wait in the channel and land in
     * one burst on thaw. Every measurement that reads arrival time would take
     * that burst for the link's doing — the one-way-delay reference would
     * report seconds of "rise" and the host would cut its bitrate at the very
     * moment the viewer is back; the stall detector would score an event; the
     * pacer would pin its reserve — so they are re-primed here, and the
     * transport is told the silence was ours. Frames the host evicted while
     * we were away arrive as a frameId gap and take the ordinary path: named
     * to the host, healed with a delta. Nothing is requested here — but a
     * keyframe when the decoder lost its reference meanwhile (below), and
     * the next link report carries `resumed`, so the host's governor
     * does not read those gaps as the link's and undoes the cut it made when
     * our reports stopped (a frozen page cost five quiet reports to climb
     * back, measured 04/09/2026).
     *
     * Pads are the other thing rAF took with it: the gamepad poll stopped, the
     * host's watchdog centred what it stopped hearing, so every pad's state is
     * repeated once — a held stick comes back within a poll.
     */
    _resyncAfterHidden() {
        if (!this.connected) return;
        console.log('[StreamView] Back from the background — timing re-primed, pads repeated');
        this._stallDetector.reset();
        this._clearPacingTimer();
        if (this._framePacer) this._framePacer.reset();
        if (this._videoWorker) this._videoWorker.postMessage({ type: 'resync' });
        if (this._link) {
            this._link.windowMinOffset = Infinity;
            // Tells the host's governor, in the next report, that the silence
            // and the gaps were ours (see _startLinkReporting).
            this._link.resumed = true;
        }
        if (this.webrtc && typeof this.webrtc.noteResumed === 'function') {
            this.webrtc.noteResumed();
        }
        if (this._gamepadManager) this._gamepadManager.resendAll();
        // The one thing that cannot wait for a gap: a decoder rebuilt while
        // the page was hidden (iOS takes it back, see _onDecoderError) needs a
        // keyframe, and the request it made then went out from a page about to
        // freeze. Without this one the picture came back on the transport's
        // own starvation requests: 5.7 s after the page, 11 s in all, on an
        // iPhone (11/11). Main-thread decode only: the worker keeps its own.
        if (!this._videoWorker && !this._referenceValid)
            this._requestIdr('back from the background');
        // The next spell in the background forgives its own lost decoder.
        this._hiddenLossForgiven = false;
        // What the detection measured before is of another page: start over.
        if (this._stepper) this._stepper.linkChanged('back from the background', performance.now());
    }

    // ── This screen's refresh, for the native host's cadence ─────────────
    //
    // /start carried what the monitor had measured by then (possibly nothing,
    // on a page that launched within its first second). From here on the view
    // listens for a change — the window moving to another monitor — and tells
    // the host only when the number really moved. It measures now only when
    // nothing was measured yet: a stream that is starting is the page at its
    // busiest, and a phone read its 120 Hz as 112 then (RefreshRate.js, "Under
    // load").
    // The host re-chooses its cadence between two frames; nothing relaunches.
    // Native host only: no other host can be told how to pace its capture.
    _startRefreshWatch() {
        if (!this._nativeHost || this._offRefreshChange) return;
        const tell = (mhz) => {
            if (!mhz) return;
            const before = this._sentClientRefresh;
            if (before && Math.abs(mhz - before) <= before * 0.01) return;
            this._sentClientRefresh = mhz;
            this._sendToHost({ type: 'clientrefresh', mhz, vsync: this._clientVsync });
            console.log(
                `[StreamView] Screen refresh ${(mhz / 1000).toFixed(1)} Hz ` +
                    `(${this._clientVsync ? 'vsync' : 'tearing'}) told to the host`,
            );
            if (this._stepper) this._stepper.linkChanged('the screen changed', performance.now());
        };
        this._offRefreshChange = onRefreshRateChange(tell);
        const known = currentRefreshMilliHz();
        if (known) tell(known);
        else measureRefreshRate().then(tell, () => {});
    }

    _stopRefreshWatch() {
        if (this._offRefreshChange) {
            this._offRefreshChange();
            this._offRefreshChange = null;
        }
    }

    /**
     * The renderer this view paints with, once made (`kind` null: none, the
     * media transport's own <video>). /start told the native host what "Allow
     * tearing" asks for; on WebGPU — every HDR stream — or on a <video>
     * element the frames wait for the vsync all the same (presentsOnVsync).
     * The host is told the truth, with the refresh it already has: it then
     * runs the stream at a divisor of this screen's refresh and keeps its
     * window after a press for a client that tears. A measurement still on
     * its way (_startRefreshWatch) carries the same word.
     * @param {?string} kind
     */
    _notePresentation(kind) {
        const vsync = presentsOnVsync({ tearing: this._tearing, transport: this._transport, kind });
        if (vsync === this._clientVsync) return;
        this._clientVsync = vsync;
        if (!this._nativeHost || !this.webrtc) return;
        this._sendToHost({ type: 'clientrefresh', mhz: this._sentClientRefresh, vsync });
        console.log(
            `[StreamView] ${kind || 'The <video> element'} paints ` +
                `${vsync ? 'on the vsync' : 'as frames arrive'}, told to the host`,
        );
        if (this._stepper) this._stepper.linkChanged('the renderer changed', performance.now());
    }

    // ── This screen's size, for a resolution choice that follows it ──────
    //
    // The size in device pixels is what the stream was asked to match or fit
    // (util/StreamResolution.js). Rotation, a move to another monitor, a
    // change of scale: every one of them fires a resize or an orientation
    // event, none of them says which — so the size is re-read on either and
    // compared, and only a real change goes up. Settled for 700 ms first: a
    // rotation reports two or three intermediate sizes on its way.
    _startScreenWatch() {
        if (this._offScreenChange) return;
        this._screenSizeSeen = devicePixelSize();
        let timer = null;
        const check = () => {
            timer = null;
            const now = devicePixelSize();
            const seen = this._screenSizeSeen;
            if (!now || (seen && now.width === seen.width && now.height === seen.height)) return;
            this._screenSizeSeen = now;
            if (this.onClientScreenChanged) this.onClientScreenChanged(now);
        };
        const schedule = () => {
            if (timer) clearTimeout(timer);
            timer = setTimeout(check, 700);
        };
        window.addEventListener('resize', schedule);
        const orientation = (window.screen || {}).orientation;
        const onOrientation = orientation && typeof orientation.addEventListener === 'function';
        if (onOrientation) {
            try {
                orientation.addEventListener('change', schedule);
            } catch (e) {
                /* older WebKit exposes the object without the event */
            }
        }
        this._offScreenChange = () => {
            if (timer) clearTimeout(timer);
            window.removeEventListener('resize', schedule);
            if (onOrientation) {
                try {
                    orientation.removeEventListener('change', schedule);
                } catch (e) {
                    /* as above */
                }
            }
        };
    }

    _stopScreenWatch() {
        if (this._offScreenChange) {
            this._offScreenChange();
            this._offScreenChange = null;
        }
    }

    /**
     * Move the native host's bitrate ceiling between two frames — the
     * estimate following the frame the host really streams (app.js
     * _followFrameBitrate). Native host only: a GameStream host takes a
     * bitrate at launch and nowhere else.
     */
    sendClientBitrate(kbps) {
        if (!this._nativeHost || !(kbps > 0)) return;
        this._sendToHost({ type: 'clientbitrate', kbps: Math.round(kbps) });
    }

    /** One frame arrived at @p arrivalMs (performance.now) carrying the host's
     *  present time @p backendTs (ms, host clock). */
    _noteLinkArrival(backendTs, arrivalMs) {
        const l = this._link;
        if (!l) return;
        l.frames++;
        if (!(backendTs > 0)) return;
        const offset = arrivalMs - backendTs;
        if (offset < l.windowMinOffset) l.windowMinOffset = offset;
        if (offset < l.sessionMinOffset) l.sessionMinOffset = offset;
        if (offset < l.recentMinOffset) l.recentMinOffset = offset;
    }

    /**
     * Once a second, how long the browser holds audio before playing it: the
     * interval delta of the inbound audio track's jitterBufferDelay over its
     * emitted samples (both cumulative, so the delta is the live value). Shown
     * in the latency breakdown; nothing acts on it — the native host paces its
     * audio to the RTP clock and the browser's NetEq sizes this on its own.
     */
    _startAudioStatsPolling() {
        if (this._audioStatsTimer) return;
        const pc = this.webrtc && this.webrtc.pc;
        if (!pc || typeof pc.getStats !== 'function') return;
        this._audioStatsTimer = setInterval(async () => {
            if (this._quitting) return;
            const peer = this.webrtc && this.webrtc.pc;
            if (!peer || typeof peer.getStats !== 'function') return;
            try {
                const report = await peer.getStats();
                // The stream's sound only, never an audio-road track (POC Ultra).
                const inbound = findStreamAudioInbound(report, peer);
                if (!inbound) return;
                const row = this._audioStats.sample(
                    inbound,
                    performance.now(),
                    findAudioPlayout(report, inbound),
                );
                if (row && row.bufferMs >= 0) {
                    this._audioJbMs = row.bufferMs;
                    this._audioJbAt = performance.now();
                }
            } catch (e) {
                // getStats can throw transiently during teardown — ignore
            }
        }, 1000);
    }

    _stopAudioStatsPolling() {
        if (this._audioStatsTimer) {
            clearInterval(this._audioStatsTimer);
            this._audioStatsTimer = null;
        }
    }

    // ── Latency breakdown reveal ─────────────────────────────────────────
    /**
     * Toggle the per-leg latency breakdown when the stats card is clicked or
     * tapped. Deliberately not hover-driven, even on desktop: the breakdown is
     * something you consult, and a panel that unfolds every time the cursor
     * crosses the card — then collapses as you move away to read it — makes the
     * card jump around under the mouse.
     *
     * The listeners live on the card itself, never on the rows: the card's
     * innerHTML is rebuilt on every stats tick, so anything bound inside it —
     * including a native title tooltip, which never survives long enough to be
     * shown — dies twice a second.
     */
    _bindLatencyDetailReveal(el) {
        // Toggle on release, not on a 'click' listener: the drag handler
        // preventDefault()s the pointer sequence, so a synthetic click is not
        // guaranteed; and a real drag must not be mistaken for a tap.
        let downX = 0;
        let downY = 0;
        let downT = 0;
        el.addEventListener('pointerdown', (e) => {
            downX = e.clientX;
            downY = e.clientY;
            downT = performance.now();
        });
        el.addEventListener('pointerup', (e) => {
            // Left button only — a right-click on the card must not toggle.
            if (e.pointerType === 'mouse' && e.button !== 0) return;
            if (e.target.closest && e.target.closest('.overlay-close-btn')) return;
            // Reading the curves is not a request to hide them: a tap on the
            // graph must not collapse the panel it lives in.
            if (e.target.closest && e.target.closest('.stats-graph')) return;
            if (performance.now() - downT > 600) return;
            if (Math.abs(e.clientX - downX) > 8 || Math.abs(e.clientY - downY) > 8) return;
            this._setLatencyDetail(!this._latencyDetail);
        });
    }

    _setLatencyDetail(on) {
        if (this._latencyDetail === on) return;
        this._latencyDetail = on;
        // Repaint now instead of waiting for the next 500ms tick, so the panel
        // tracks the pointer without a visible lag.
        this._updateOverlay();
    }

    // ── Draggable stats overlay ──────────────────────────────────────────
    // Pointer-driven drag so the card can be moved off important parts of the
    // game. Switches the card from CSS top/left anchoring to inline px coords,
    // clamped to the viewport. Not persisted: reset on every new session.
    _makeStatsDraggable(el) {
        let dragging = false;
        let startX = 0,
            startY = 0,
            startLeft = 0,
            startTop = 0;

        const onMove = (e) => {
            if (!dragging) return;
            const dx = e.clientX - startX;
            const dy = e.clientY - startY;
            const maxLeft = Math.max(0, window.innerWidth - el.offsetWidth);
            const maxTop = Math.max(0, window.innerHeight - el.offsetHeight);
            el.style.left = Math.min(maxLeft, Math.max(0, startLeft + dx)) + 'px';
            el.style.top = Math.min(maxTop, Math.max(0, startTop + dy)) + 'px';
            el.style.right = 'auto';
            // Drop any CSS centering transform (gaming overlay) so the px
            // left/top above is the real visual position, not offset by -50%.
            el.style.transform = 'none';
            // Mark as manually placed: auto-positioning must not override it.
            el.classList.add('user-moved');
            // On touch devices, block move handling of the main stream — touch moves
            // on the stats card must not feed into the game's mouse tracking.
            if (e.pointerType === 'touch') e.stopPropagation();
            e.preventDefault();
        };
        const onUp = (e) => {
            if (!dragging) return;
            if (e.pointerType === 'touch') e.stopPropagation();
            dragging = false;
            el.classList.remove('dragging');
            try {
                el.releasePointerCapture(e.pointerId);
            } catch (_) {}
            window.removeEventListener('pointermove', onMove);
            window.removeEventListener('pointerup', onUp);
            window.removeEventListener('pointercancel', onUp);
            e.preventDefault();
        };
        el.addEventListener('pointerdown', (e) => {
            if (e.button !== 0 && e.pointerType === 'mouse') return;
            // A TV browser has no finger: its only touches are the swipes TV
            // Bro fakes to scroll when its cursor is held against an edge. Over
            // the card they dragged it, and as each swipe ends cancelled (no
            // pointerup), the drag never ended — the card slid away for as long
            // as the arrow was held (Mi TV, 04/10/2026).
            if (this._tvCursor && e.pointerType === 'touch') return;
            // The close (×) button handles its own pointer events — never drag.
            if (e.target.closest && e.target.closest('.overlay-close-btn')) return;
            // The compact card's breakdown scrolls under the finger: a drag
            // starts from its summary, its latency or its graph.
            if (
                el.classList.contains('stats-compact') &&
                e.target.closest &&
                e.target.closest('.stats-more')
            )
                return;
            const rect = el.getBoundingClientRect();
            startX = e.clientX;
            startY = e.clientY;
            startLeft = rect.left;
            startTop = rect.top;
            dragging = true;
            el.classList.add('dragging');
            try {
                el.setPointerCapture(e.pointerId);
            } catch (_) {}
            // Prevent the pointer from locking onto the view content behind it,
            // and block menu interaction on touch devices.
            if (e.pointerType === 'touch') e.stopPropagation();
            window.addEventListener('pointermove', onMove);
            window.addEventListener('pointerup', onUp);
            window.addEventListener('pointercancel', onUp);
            e.preventDefault();
        });
    }

    // ── Overlay close (×) button ─────────────────────────────────────────

    /**
     * The small × button that dismisses a draggable overlay. Returned as a real
     * element, not markup: it must be appended once and outlive the innerHTML
     * rebuilds of the card it sits on (see the stats overlay in _buildUI).
     */
    _makeOverlayCloseBtn() {
        const label = t('stream.closeOverlay');
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'overlay-close-btn';
        btn.setAttribute('aria-label', label);
        btn.title = label;
        btn.textContent = '×';
        return btn;
    }

    /** Dismiss the stats card (× button). */
    _closeOverlayEl(el) {
        if (el === this._overlayEl) {
            this._statsClosed = true;
            if (this._overlayEl) this._overlayEl.style.display = 'none';
            this._syncStatsButton();
        }
    }

    // ── Stream volume (header, beside the Fullscreen button) ─────────────

    /**
     * The stream's own volume (issue #29): a speaker that mutes and unmutes,
     * and a slider that opens from it on hover. It sits left of the Fullscreen
     * button, so it is there whenever the header is, for the owner and for an
     * invited player alike.
     *
     * Desktop only: a phone or a tablet has volume keys on its side, and iOS
     * does not let a page set an element's volume at all. The level goes to the
     * browser's own <audio> element on the RTP paths (never a Web Audio stage
     * there — see iosAudioUnlock), and to the pipeline's gain on WSS.
     * @param {HTMLElement|null} header
     */
    _buildVolumeControl(header) {
        if (!header || IS_MOBILE_OR_TABLET) return;
        const label = t('stream.volume');
        const ctl = document.createElement('div');
        ctl.className = 'stream-volume';
        ctl.setAttribute('role', 'group');
        ctl.setAttribute('aria-label', label);
        ctl.innerHTML =
            '<input type="range" class="stream-volume-slider" min="0" max="100" step="1">' +
            '<button type="button" class="stream-volume-btn"></button>';
        const slider = /** @type {HTMLInputElement} */ (ctl.querySelector('.stream-volume-slider'));
        const btn = /** @type {HTMLButtonElement} */ (ctl.querySelector('.stream-volume-btn'));
        slider.setAttribute('aria-label', label);
        slider.addEventListener('input', () => {
            const level = Number(slider.value) / 100;
            streamVolume.setLevel(level);
            // Turning a muted stream up is also how it comes back.
            if (level > 0) streamVolume.setMuted(false);
            this._applyVolume();
        });
        // Give the keyboard back to the game once the level is set: a focused
        // range is a local keyboard target, and the next keys would move it
        // instead of reaching the host.
        slider.addEventListener('change', () => slider.blur());
        btn.addEventListener('click', (e) => {
            e.stopPropagation();
            this.toggleMute();
            // Same reason: Space in the game would toggle it again.
            btn.blur();
        });
        // Before the Fullscreen button, for the tab order; where it shows is
        // _positionGamingOverlay's business.
        header.insertBefore(ctl, this._mobileFsBtn || header.firstChild);
        this._volumeCtl = ctl;
        this._applyVolume();
    }

    /**
     * Sound off, or back on: the volume button, and Ctrl+Alt+Shift+S
     * (Cmd+Option+Ctrl+S on a Mac) — issue #29. @returns {boolean} muted now.
     */
    toggleMute() {
        if (streamVolume.outputLevel() > 0) {
            streamVolume.setMuted(true);
        } else {
            streamVolume.setMuted(false);
            // Unmuting a level dragged down to nothing would change nothing.
            if (streamVolume.getLevel() === 0) streamVolume.setLevel(0.5);
        }
        this._applyVolume();
        return streamVolume.outputLevel() === 0;
    }

    /** Send the stream volume to whatever plays this view's audio, and redraw the control. */
    _applyVolume() {
        const out = streamVolume.outputLevel();
        if (this.audioEl) this.audioEl.volume = out;
        if (this.audioPipeline) this.audioPipeline.setVolume(out);
        // A phone or a tablet has no control to redraw, but the shortcut
        // still mutes it (a keyboard paired to a tablet).
        const ctl = this._volumeCtl;
        if (!ctl) return;

        const slider = /** @type {HTMLInputElement} */ (ctl.querySelector('.stream-volume-slider'));
        const btn = /** @type {HTMLButtonElement} */ (ctl.querySelector('.stream-volume-btn'));
        const pct = Math.round(out * 100);
        slider.value = String(pct);
        slider.style.setProperty('--level', pct + '%');
        btn.innerHTML =
            out === 0 ? Icons.volumeMuted : out < 0.5 ? Icons.volumeLow : Icons.volumeHigh;
        const action = out === 0 ? t('stream.unmute') : t('stream.mute');
        btn.title = action;
        btn.setAttribute('aria-label', action);
        ctl.classList.toggle('is-muted', out === 0);
    }

    // ── Mouse-gaming-mode exit reminder ──────────────────────────────────

    /**
     * Platform-correct fullscreen-toggle combo (…+X) as <kbd> chips, shown on
     * the header Fullscreen button in gaming mode. Same modifiers as the
     * exit reminder, ending in X (toggle fullscreen) instead of Z (release).
     */
    _fsComboKeysHtml() {
        return '<span class="fs-combo">' + StreamView._gamingComboHtml('X', 'fs-plus') + '</span>';
    }

    /**
     * The gaming-mode combo ending in `last`, as <kbd> chips. On a Mac (and an
     * iPad, which says it is one) in Apple's own symbols and order, ⌃⌥⌘, which
     * take a third of the room of the words (HDRHELP); elsewhere
     * Shift + Ctrl + Alt, the names on the keys.
     * @param {string} last
     * @param {string} plusClass
     */
    static _gamingComboHtml(last, plusClass) {
        const keys = StreamView._gamingComboKeys(last);
        if (/Mac/.test(navigator.platform)) return keys.map((k) => '<kbd>' + k + '</kbd>').join('');
        return keys
            .map((k) => '<kbd>' + k + '</kbd>')
            .join('<span class="' + plusClass + '">+</span>');
    }

    /** The same combo as plain text, for a tooltip. @param {string} last */
    static _gamingComboText(last) {
        const keys = StreamView._gamingComboKeys(last);
        return /Mac/.test(navigator.platform) ? keys.join('') : keys.join('+');
    }

    /** @param {string} last */
    static _gamingComboKeys(last) {
        return /Mac/.test(navigator.platform)
            ? ['⌃', '⌥', '⌘', last]
            : ['Shift', 'Ctrl', 'Alt', last];
    }

    /**
     * Build the gaming-mode overlay content: the platform-correct exit combo
     * plus a one-line reminder of what it does (free the mouse + leave
     * fullscreen). Built once — the combo never changes during a session.
     * No × any more (issue #28): in the header it covers nothing, and over the
     * picture it leaves by itself.
     */
    _buildGamingOverlayContent() {
        if (!this._gamingOverlay) return;
        // Win: Shift + Ctrl + Alt + Z — Mac: ⌃⌥⌘Z. The words are short; the
        // whole sentence is the tooltip.
        let html =
            '<span class="gm-keys">' + StreamView._gamingComboHtml('Z', 'gm-plus') + '</span>';
        html += '<span class="gm-text">' + t('stream.gamingExitShort') + '</span>';
        this._gamingOverlay.innerHTML = html;
        this._gamingOverlay.title = t('stream.gamingExitTitle');
    }

    /**
     * Show the gaming-mode reminder while gaming mode is on, and decide how
     * long it stays.
     *
     * Docked in the header beside the Fullscreen button, it covers nothing and
     * stays. Over the picture — fullscreen, or dragged there — it shows for a
     * few seconds each time it lands there, then fades (issue #28: it sat on
     * top of a fullscreen game until clicked away, and a captured mouse cannot
     * click anything).
     */
    _updateGamingOverlay() {
        const el = this._gamingOverlay;
        // Visible whenever gaming mode is on (after the first frame), NOT only
        // while the mouse is captured: a captured (pointer-locked) cursor cannot
        // be moved onto the card to drag it, so it must be reachable pre-capture.
        const show = !!el && this._gamingMode && this._firstFrameRendered;
        if (el) el.classList.toggle('visible', show);
        const docked = this._positionGamingOverlay();
        this._setGamingOverlayFloating(show && !docked);
    }

    /**
     * Start the reminder's time over the picture, or end it. Restarted on each
     * arrival there (fullscreen entered, gaming mode switched on), so the combo
     * is on screen exactly when it has just become the way out.
     * @param {boolean} floating
     */
    _setGamingOverlayFloating(floating) {
        const el = this._gamingOverlay;
        if (!el || floating === this._gamingFloating) return;
        this._gamingFloating = floating;
        if (this._gamingFadeTimer) clearTimeout(this._gamingFadeTimer);
        this._gamingFadeTimer = null;
        el.classList.remove('faded');
        if (!floating) return;
        this._gamingFadeTimer = setTimeout(() => {
            this._gamingFadeTimer = null;
            el.classList.add('faded');
        }, GAMING_HINT_SHOW_MS);
    }

    /**
     * Place the stats card just under the header, not over it: on a phone the
     * header holds the keyboard button, and a card parked on top of it had to
     * be dragged away before the keyboard could be opened. When the header is
     * hidden (fullscreen) the card goes back to the CSS corner.
     * No-op once the user has dragged the card (manual position wins).
     */
    _positionStatsOverlay() {
        const el = this._overlayEl;
        if (!el || el.classList.contains('user-moved')) return;
        const header = /** @type {HTMLElement} */ (this._rootEl?.querySelector('.stream-header'));
        // A real rect only: the fullscreen CSS hides the header with display
        // none, which collapses it to 0 rather than clearing any inline style.
        const r = header ? header.getBoundingClientRect() : null;
        el.style.top = r && r.height > 0 ? Math.round(r.bottom + 10) + 'px' : '';
    }

    /**
     * Lay out the middle of the header, and place the gaming-mode reminder.
     *  - Out of fullscreen (Fullscreen button laid out): the volume control on
     *    the button's left, then the microphone's button between the two when
     *    the host took it, the reminder on its right — outside the streamed
     *    image, so it never covers the game — and the group centred as one.
     *  - Fullscreen (button hidden): the reminder goes back to the CSS default
     *    (top-center, over the picture).
     * A reminder the user has dragged keeps its place.
     * @returns {boolean} whether the reminder is docked in the header
     */
    _positionGamingOverlay() {
        const el = this._gamingOverlay;
        const vol = this._volumeCtl;
        const mic = this._micBtn;
        const fsBtn = this._mobileFsBtn;
        // Default: button back to its CSS-centered position (cleared each pass so
        // the group-centering offset below is never left stale).
        if (fsBtn) fsBtn.style.transform = '';
        // Every helper shown again before measuring; the fit below takes back
        // what does not fit (HDRHELP). No paint happens in between.
        if (el) el.classList.remove('gm-short', 'gm-no-room');
        if (fsBtn) fsBtn.classList.remove('fs-no-combo');
        // A narrow bar (a phone, or a window with its inspector open) has no
        // middle to spare: everything joins one row on the right, icons only.
        const header = /** @type {HTMLElement | null} */ (
            this._rootEl?.querySelector('.stream-header') ?? null
        );
        const compact = !!header && header.clientWidth > 0 && header.clientWidth < COMPACT_BAR_PX;
        if (header) header.classList.toggle('is-compact', compact);
        // Require a REAL on-screen rect: in native fullscreen the header (and its
        // button) is hidden via CSS, so style.display stays '' while the rect
        // collapses to 0. Docking off a 0-rect would slam the card to top-left
        // over the stats card. Only dock when the button is actually laid out.
        const r = fsBtn && fsBtn.isConnected ? fsBtn.getBoundingClientRect() : null;
        // The header brought down over a fullscreen picture shows the button
        // although its inline display is 'none' (CSS .stream-fs-bar, #62): the
        // middle and the mark are then laid out as in the header out of
        // fullscreen. Only the reminder stays over the picture, where it is
        // when the header goes up again a few seconds later.
        const fsBar = !!this._rootEl?.classList.contains('stream-fs-bar');
        const fsVisible =
            !!r && r.width > 0 && r.height > 0 && (fsBtn.style.display !== 'none' || fsBar);
        const dock =
            fsVisible &&
            !fsBar &&
            !!el &&
            el.classList.contains('visible') &&
            !el.classList.contains('user-moved');
        if (vol) vol.hidden = !fsVisible;
        // Docked beside the Fullscreen button with it, or back in the bar's
        // flow before Stop when that button is not laid out.
        if (mic) {
            mic.classList.toggle('is-docked', fsVisible);
            if (!fsVisible) mic.style.left = '';
        }
        const brand = /** @type {HTMLElement | null} */ (
            this._rootEl?.querySelector('.stream-header .stream-brand') ?? null
        );
        if (!fsVisible) fitStreamBrand(brand, null, this._supportBtn);

        if (fsVisible && compact) {
            // In the row: nothing placed by hand, no combo, no reminder docked.
            fsBtn.classList.add('fs-no-combo');
            if (vol) vol.style.left = '';
            if (mic) mic.style.left = '';
            fitStreamBrand(brand, rowLimit(header, brand, 12), this._supportBtn);
        } else if (fsVisible) {
            const gap = 12;
            // The microphone sits right of the speaker, closer to it than the
            // group is to the Fullscreen button: one sound group, two buttons.
            const micGap = 6;
            const micW = mic ? mic.getBoundingClientRect().width : 0;
            // The volume counts at its resting width: the slider it opens on
            // hover grows leftwards and must not push the Fullscreen button
            // about under the cursor.
            let volW = 0;
            if (vol) {
                const speaker = vol.querySelector('.stream-volume-btn');
                volW =
                    (speaker ? speaker.getBoundingClientRect().width : 0) +
                    (vol.offsetWidth - vol.clientWidth); // its border
            }
            const micSpan = mic ? micW + (vol ? micGap : 0) : 0;
            const left = vol || mic ? volW + micSpan + gap : 0;
            // The group may not reach the buttons on the right: the helpers
            // give way, the reminder's words first (gamingHelperFit.js).
            const level = this._fitGamingHelpers(fsBtn, r, el, dock, left, gap, [vol, mic, brand]);
            const hideReminder = dock && level >= FIT_NONE;
            if (el) el.classList.toggle('gm-no-room', hideReminder);
            const right = dock && !hideReminder ? el.getBoundingClientRect().width + gap : 0;
            const shift = (right - left) / 2;
            if (shift) fsBtn.style.transform = `translate(calc(-50% - ${shift}px), -50%)`;
            const rb = fsBtn.getBoundingClientRect();
            // Both anchored by their right edge (translateX(-100%) in the CSS).
            if (mic && mic.parentElement) {
                const hr = mic.parentElement.getBoundingClientRect();
                mic.style.left = Math.round(rb.left - gap - hr.left) + 'px';
            }
            if (vol && vol.parentElement) {
                const hr = vol.parentElement.getBoundingClientRect();
                vol.style.left = Math.round(rb.left - gap - micSpan - hr.left) + 'px';
            }
            // The mark on the left stops a gap short of the whole group.
            fitStreamBrand(brand, rb.left - left - gap, this._supportBtn);
            if (dock) {
                el.style.left = Math.round(rb.right + gap) + 'px';
                el.style.top = Math.round(rb.top + rb.height / 2) + 'px';
                el.style.transform = 'translateY(-50%)';
                return true;
            }
        }
        if (el && !el.classList.contains('user-moved')) {
            // Restore the CSS default (left:50% + translateX(-50%), safe-area top).
            el.style.left = '';
            el.style.top = '';
            el.style.transform = '';
        }
        return false;
    }

    /**
     * Measures the gaming-mode helpers with everything shown, picks how much
     * of them the bar can hold (gamingHelperLevel), and applies it: the
     * reminder without its words, Fullscreen without its combo. What is no
     * longer on the bar is in Fullscreen's tooltip. Hiding the reminder itself
     * is the caller's, which also decides where it goes.
     * @param {HTMLElement} fsBtn
     * @param {DOMRect} fsRect  Fullscreen, measured with its combo
     * @param {HTMLElement | null} el  the reminder
     * @param {boolean} dock  whether the reminder goes in the bar
     * @param {number} soundW  what the sound group takes left of Fullscreen
     * @param {number} gap
     * @param {Array<Element | null | undefined>} apart  out of the flow, or the mark
     * @returns {number} the level (FIT_FULL … FIT_NONE)
     */
    _fitGamingHelpers(fsBtn, fsRect, el, dock, soundW, gap, apart) {
        const header = fsBtn.parentElement;
        if (!header) return FIT_FULL;
        const hr = header.getBoundingClientRect();
        const centre = hr.left + hr.width / 2;
        // The first button of the flow right of the middle: Stop, Share, the
        // keyboard, the on-screen controller. Without one, the bar's padding.
        let limit = hr.right - (parseFloat(getComputedStyle(header).paddingRight) || 0);
        for (const child of header.children) {
            if (child === fsBtn || apart.includes(child)) continue;
            const cr = child.getBoundingClientRect();
            if (cr.width > 0 && cr.right > centre && cr.left < limit) limit = cr.left;
        }
        const combo = fsBtn.querySelector('.fs-combo');
        // A part also takes the flex gap before it (6px on Fullscreen, 8px in
        // the reminder) and its own margin.
        const comboW = combo ? combo.getBoundingClientRect().width + 10 : 0;
        const text = dock && el ? el.querySelector('.gm-text') : null;
        const level = gamingHelperLevel({
            centre,
            limit,
            gap,
            fsW: fsRect.width,
            fsComboW: comboW,
            soundW,
            remW: dock && el ? el.getBoundingClientRect().width : 0,
            remTextW: text ? text.getBoundingClientRect().width + 8 : 0,
        });
        if (el) el.classList.toggle('gm-short', level >= FIT_KEYS);
        fsBtn.classList.toggle('fs-no-combo', level >= FIT_NO_FS_COMBO);
        let title = t('stream.enterFullscreen');
        if (this._gamingMode && level >= FIT_NO_FS_COMBO) {
            title += ' (' + StreamView._gamingComboText('X') + ')';
        }
        if (this._gamingMode && dock && level >= FIT_NONE) {
            title +=
                ' · ' + t('stream.gamingExitTitle') + ' (' + StreamView._gamingComboText('Z') + ')';
        }
        fsBtn.title = title;
        return level;
    }

    // ── Stats overlay (refreshed every 500ms) ────────────────────────────

    _updateOverlay() {
        // Refresh the gaming-mode exit reminder on the same 500ms tick so it
        // appears once streaming starts, independent of the perf-stats setting.
        this._updateGamingOverlay();

        // Sampled even while the card is hidden: reopened, it shows the last
        // 2 s at once instead of a rate across the time it was closed.
        this._byteRate.sample(performance.now(), this._totalBytes);

        if (!this._overlayEl) {
            this._tracePerfWhileHidden();
            return;
        }

        // Dismissed by the user via its × button — stays hidden for the session.
        if (this._statsClosed) {
            this._overlayEl.style.display = 'none';
            this._tracePerfWhileHidden();
            return;
        }

        // Hide entire overlay when performance stats are disabled in settings
        if (!this._showPerfStats) {
            this._overlayEl.style.display = 'none';
            this._tracePerfWhileHidden();
            return;
        }

        // Nothing to show before the first frame — the centered startup overlay
        // already reports the connection progress.
        if (!this._firstFrameRendered) {
            this._overlayEl.style.display = 'none';
            return;
        }

        const now = performance.now();
        let fps = 0;
        let bitrateMbps = 0;
        const isMedia = this._transport === 'webrtc-media';

        if (isMedia) {
            // Native RTP: values come from the getStats() poller
            fps = this._mediaFps;
            bitrateMbps = this._mediaBitrateMbps;
        } else {
            fps = this._decodedFps(now);

            // Bitrate: the last 2 s, not the session's average — after a
            // step down the ladder, the card follows within the window.
            bitrateMbps = this._byteRate.mbps();

            // Presented-frame and drop rates for the diagnostics line below.
            this._sampleDiagRates(now);
        }

        const codec = this.videoCodec === 'auto' ? 'h264' : this.videoCodec;

        // Build styled overlay HTML — each stat on its own line with a descriptive label
        let html = '<div class="stats-body">';
        const topStart = html.length;

        // Resolution
        html +=
            '<div class="stats-row">' +
            '<span class="stats-label">' +
            t('stream.statResolution') +
            '</span>' +
            '<span class="stats-value">' +
            this._resolutionStat() +
            '</span>' +
            '</div>';
        html += this._autoCeilingRow();

        // Framerate
        html +=
            '<div class="stats-row">' +
            '<span class="stats-label">' +
            t('stream.statFramerate') +
            '</span>' +
            '<span class="stats-value">' +
            fps +
            ' fps</span>' +
            '</div>';

        // Bitrate
        html +=
            '<div class="stats-row">' +
            '<span class="stats-label">' +
            t('stream.statBitrate') +
            '</span>' +
            '<span class="stats-value">' +
            bitrateMbps.toFixed(1) +
            ' Mbps</span>' +
            '</div>';

        // Codec (annotated with 4:4:4 when full-chroma was negotiated, and HDR
        // when a 10-bit profile was requested). A '*' marks that the canvas
        // actually presents in HDR (rgba16float accepted); no '*' means the
        // decode is HDR but the canvas fell back to SDR.
        let codecLabel = this._statsCodecName(codec) + (this._yuv444 ? ' 4:4:4' : '');
        // Same voice as the enhancer's '(auto)' and 'OFF (WebGL unavailable)':
        // when a setting did not take, the overlay says so where the setting
        // would have shown.
        if (!this._yuv444 && this._yuv444Declined)
            codecLabel += ' 4:2:0 (' + this._yuv444Declined + ')';
        if (this._hdrEnabled) {
            // HDR→SDR when the stream is tone-mapped for an SDR output (ACES, or
            // the browser's own on import); HDR* when the canvas or the <video>
            // sink really presents HDR; HDR when the decode is HDR but the
            // renderer fell back to an SDR canvas.
            if (this._hdrTonemap || this._hdrExtTonemap || this._hdrMode === 'browser')
                codecLabel += ' HDR→SDR';
            else if (this._hdrLinear) codecLabel += this._rendererHdrActive ? ' HDR*' : ' HDR→SDR';
            else codecLabel += this._rendererHdrActive ? ' HDR*' : ' HDR';
        }
        if (this._codecAuto) codecLabel += ' (Auto)';
        html +=
            '<div class="stats-row">' +
            '<span class="stats-label">' +
            t('stream.statCodec') +
            '</span>' +
            '<span class="stats-value">' +
            codecLabel +
            '</span>' +
            '</div>';

        // Enhancer: show the active algo when the WebGPU renderer is up. On
        // webrtc-media (<video>, no canvas) the Enhancer can't be applied — if the
        // user enabled it, flag it OFF so they know it isn't active. At 1:1 the
        // shader renderers copy the frame and the pass sits idle
        // (upscaler-mwsr.md §5): say that, not the name of a pass that is not
        // running.
        const passIdle = this._enhancerPassthrough && this._videoEnhancementAlgo !== 'off';
        let enhancerName = null;
        if (this._activeRendererKind === 'webgpu') {
            enhancerName = passIdle
                ? t('stream.enhancerPassthrough')
                : this._videoEnhancementAlgo === 'off'
                  ? t('stream.enhancerOff')
                  : {
                        fsr1: 'FSR1',
                        nis: 'NIS',
                        sgsr: 'SGSR',
                        // mwsr's mode, the device's choice; none in HDR, where
                        // the kernel draws by the law alone
                        mwsr: this._hdrEnabled ? 'MWSR' : 'MWSR Performance',
                        'mwsr-q': 'MWSR Quality',
                    }[this._videoEnhancementAlgo] || 'SGSR';
            if (this._videoEnhancementAlgo === 'mwsr' && this._mwsrDeblock && !passIdle) {
                enhancerName = this._mwsrDeblock === 'qp' ? 'MWSR 3' : 'MWSR 2';
                // mwsr 3: the last frame's QP and the threshold it gave (the
                // main-thread renderer; the worker's stays out of reach).
                const last = this._renderer && this._renderer.deblockLast;
                if (this._mwsrDeblock === 'qp' && last) {
                    enhancerName +=
                        ' (QP ' +
                        (last.qp === null ? '?' : last.qp) +
                        ', ' +
                        (last.thr ? 't' + last.thr.toFixed(1) : 'off') +
                        ')';
                }
            }
            // Stepped down by the governor: say so, otherwise the card reads as
            // if the user's setting silently changed.
            if (this._enhancerDegraded && !passIdle) enhancerName += ' (auto)';
        } else if (this._activeRendererKind === 'webgl') {
            // Enhancers without WebGPU: name what actually runs, which the
            // ladder may have stepped below the setting like on WebGPU.
            enhancerName = passIdle
                ? t('stream.enhancerPassthrough')
                : this._videoEnhancementAlgo === 'off'
                  ? t('stream.enhancerOff')
                  : {
                        'gl-fsr1': 'WebGL FSR1',
                        'gl-sgsr': 'WebGL SGSR',
                        'gl-nis': 'WebGL NIS',
                        // mwsr is named by its mode alone, on either renderer
                        'gl-mwsr': 'MWSR Performance',
                        'gl-mwsr-q': 'MWSR Quality',
                    }[this._videoEnhancementAlgo] || 'WebGL';
            if (this._enhancerDegraded && !passIdle) enhancerName += ' (auto)';
        } else if (NO_WEBGPU_ALGOS.includes(this._enhancerCeiling)) {
            // The renderer may have fallen back (no WebGL2 → Canvas2D), so the
            // kind decides, not the setting.
            enhancerName =
                this._enhancerCeiling === 'smooth2d'
                    ? 'Canvas2D smoothing high'
                    : 'OFF (WebGL unavailable)';
        } else if (this._transport === 'webrtc-media' && this._videoEnhancementRequested) {
            enhancerName = 'OFF (not available on MediaTrack)';
        } else if (
            this._activeRendererKind === 'video-element' &&
            this._videoEnhancementRequested
        ) {
            // Escape angle brackets: this string is injected via innerHTML, a raw
            // <video> would spawn a real video element (huge empty box in the overlay).
            enhancerName = 'OFF (HDR via &lt;video&gt;)';
        }
        if (enhancerName !== null) {
            html +=
                '<div class="stats-row">' +
                '<span class="stats-label">' +
                t('stream.statEnhancer') +
                '</span>' +
                '<span class="stats-value">' +
                enhancerName +
                '</span>' +
                '</div>';
        }

        // Transport
        html +=
            '<div class="stats-row">' +
            '<span class="stats-label">' +
            t('stream.statTransport') +
            '</span>' +
            '<span class="stats-value">' +
            this._transportMode +
            '</span>' +
            '</div>';
        const topEnd = html.length;

        // End-to-end latency: sum of independently measured legs, each averaged
        // over its own short sliding window (moonlight-qt composes its overlay
        // the same way from per-second stats windows — the value therefore
        // tracks reality every refresh instead of freezing on a stale estimate):
        //   hostProcMs        Sunshine capture→encode (RTP extension)
        //   hostRttMs         Sunshine↔backend one-way (ENet RTT / 2)
        //   decodeLatencyUs   backend pipeline (frame submit → transport send)
        //   browserRtt / 2    backend↔browser one-way (ping/pong)
        //   client pipeline   split per stage: decode queue + decode, wait for
        //                     the draw, then the draw itself (browser clock) —
        //                     or the getStats network/jitter/decode deltas on
        //                     the native media track.
        // Only the total shows by default; the per-leg breakdown is revealed on
        // hover (or tap on touch) — see _setLatencyDetail. It updates live with
        // the rest of the card, and a leg with no sample in its window shows
        // "–" rather than dropping out of the list.
        let avgLatency = '--';
        let latencyDetail = '';
        // Kept outside the block below: the graph plots them, and the strings
        // the card shows cannot be plotted.
        let latencyTotalMs = NaN;
        let latencyP99Ms = NaN;
        {
            // Sunshine is a single leg: capture→encode is all the host reports.
            // Everything downstream is measured separately, so it is split.
            // "counts" marks a leg whose presence is what makes the total
            // meaningful — the host-side legs alone are not an end-to-end
            // latency.
            // Native host only: where the host's own time went, stage by stage.
            // Aged out a few seconds after the last stats message carried them.
            const hostStages =
                this._hostStages && now - this._hostStagesAt < 6000 ? this._hostStages : null;
            // A host that stamps its frames gives one leg, present → last byte,
            // in place of the two GameStream legs (capture→encode as reported by
            // the host, then our own submit→send): on the native path both of
            // those contain the encode, and their sum counted it twice.
            const legs = hostStages
                ? [{ key: 'statStageTotal', stats: this._hostTotalStats }]
                : [
                      // The native host without its stages (on wss, where no
                      // sender closes them) still measures present → encoded
                      // itself: its own time, not Sunshine's.
                      {
                          key: this._nativeHost ? 'statLegHostNative' : 'statLegHost',
                          stats: this._hostProcStats,
                      },
                      { key: 'statLegHostNet', stats: this._hostRttStats },
                  ];
            if (isMedia) {
                // Native media track: no WebCodecs pipeline to time, so the
                // browser-side stages come from getStats deltas instead. The
                // <video> element does its own presentation — no render leg.
                legs.push({ key: 'statLegNet', stats: this._mediaNetStats, counts: true });
                legs.push({ key: 'statLegJitter', stats: this._mediaJitterStats, counts: true });
                legs.push({ key: 'statLegDecode', stats: this._mediaDecodeStats, counts: true });
            } else {
                if (!hostStages)
                    legs.push({ key: 'statLegServer', stats: this._decodeLatencyStats });
                legs.push({
                    key: 'statLegNet',
                    stats: this._browserRttStats,
                    scale: 0.5,
                    counts: true,
                });
                // The queue in the transport, when the host is told about it
                // (the native host's link report): how much later the frames
                // arrive than at the session's best. The ping above rides the
                // same link and sees some of it, but this is measured on the
                // picture itself, and it is the figure that read 2 s on a
                // corporate Wi-Fi while the ping still said 20 ms
                // (16/09/2026). Counted in the total: it is the picture's own
                // path. One value, refreshed twice a second, so the leg's
                // window is that value.
                if (this._linkOwdRiseMs >= 0) {
                    const rise =
                        this._hostLinkQueueMs >= 0 ? this._hostLinkQueueMs : this._linkOwdRiseMs;
                    legs.push({
                        key: 'statLegLinkQueue',
                        stats: { count: 1, avg: rise, percentile: () => rise },
                    });
                }
                // The client stages carry their tail too ("stage" names the
                // worker's snapshot entry): the p99 is the frame that was felt,
                // and a mean that hides it is how a stutter reads as healthy.
                legs.push({
                    key: 'statLegArrive',
                    stats: this._clientArriveStats,
                    stage: 'arrive',
                });
                legs.push({
                    key: 'statLegDecode',
                    stats: this._clientDecodeStats,
                    counts: true,
                    stage: 'decode',
                });
                legs.push({ key: 'statLegQueue', stats: this._clientQueueStats, stage: 'queue' });
                legs.push({
                    key: 'statLegRender',
                    stats: this._clientRenderStats,
                    stage: 'render',
                });
            }
            let latency = 0;
            // The same sum taken on the tails instead of the means: not a
            // percentile of the total (the stages' worst frames are not the
            // same frame), but the composed worst case — the line the graph
            // draws above the average, and the gap between the two is the
            // stream's roughness.
            let latencyP99 = 0;
            let haveLatency = false;
            const rows = [];
            const legRow = (label, value) =>
                '<div class="stats-leg-row">' +
                '<span class="stats-label">' +
                label +
                '</span>' +
                '<span class="stats-value">' +
                value +
                '</span>' +
                '</div>';
            // The rows follow the picture's own path, top to bottom: which
            // machine and encoder, then the host's stages in the order a frame
            // goes through them, the network, and the browser's stages down to
            // the draw. Read in order, the breakdown IS the pipeline.
            //
            // WHICH machine produced everything under this heading. First,
            // above the encoder, because it is the outermost fact: every number
            // below belongs to one PC, and a report that names the milliseconds
            // without naming the machine is a report about nobody. Read from the
            // shell's header for the same reason the stream's own bar is — one
            // source, and it cannot disagree with what the user just read.
            {
                const machine = shellIdentity().name;
                if (machine) {
                    rows.push(legRow(escapeHtml(t('stream.statMachine')), escapeHtml(machine)));
                }
            }
            // Which screen of that machine, right under it: the card the stream
            // was launched from. Absent for a guest, who chose none.
            if (this._screenLabel) {
                rows.push(
                    legRow(escapeHtml(t('stream.statScreen')), escapeHtml(this._screenLabel)),
                );
            }
            // Which encoder produced these stages. Named here rather than in
            // the compact block above because it explains the numbers under it
            // and never changes mid-session.
            //
            // ALWAYS a row, even with nothing to put in it. Only the native host
            // can name its encoder — it is the only one running on this very
            // machine — so on every other host this value is empty, and the row
            // used to vanish silently. A missing row reads as "the question does
            // not apply here", when the truth is that it applies exactly as much
            // and nobody answered it. Saying so is the difference between a user
            // reporting "encoder: not reported" and a user reporting nothing.
            rows.push(
                legRow(
                    escapeHtml(t('stream.statEncoder')),
                    escapeHtml(this._nativeEncoderLabel || t('stream.statEncoderUnknown')),
                ),
            );
            if (!isMedia) rows.push(legRow('', escapeHtml(t('stream.statLegHeader'))));
            // The host's stages, shown but not added: the total leg right after
            // them holds their sum. These say WHICH stage moved, and they come
            // first because a frame is acquired before it goes anywhere.
            if (hostStages) {
                const named = {
                    acquire: 'statStageAcquire',
                    convert: 'statStageConvert',
                    encode: 'statStageEncode',
                    queue: 'statStageQueue',
                    send: 'statStageSend',
                };
                for (const stage of Object.keys(named)) {
                    const s = hostStages[stage];
                    if (!s || !(s.n > 0)) continue;
                    rows.push(
                        legRow(
                            escapeHtml(t('stream.' + named[stage])),
                            (s.avg / 1000).toFixed(2) + ' / ' + (s.p99 / 1000).toFixed(2) + 'ms',
                        ),
                    );
                }
            }
            // Reserve currently held by the pacer. Not added to the total — the
            // hold already lands in the render-queue leg (decoder output → draw
            // start), so counting it would double it; it is shown right under
            // that leg so the adaptation is visible where it is spent: 0 on a
            // clean link, growing under jitter.
            // Worker mode: the WORKER's pacer does the pacing and posts its
            // stats with the counters; the main-thread _framePacer exists only
            // as the fallback for a failed worker init and would read 0 forever
            // here. Prefer each mode's live source.
            const pacer = this._useWorker
                ? this._pacerStats
                : this._framePacer
                  ? this._framePacer.stats
                  : this._pacerStats;
            const reserveRow = pacer
                ? legRow(escapeHtml(t('stream.statLegReserve')), pacer.targetMs.toFixed(1) + 'ms')
                : null;
            let reserveShown = false;
            for (const leg of legs) {
                const label = escapeHtml(t('stream.' + leg.key));
                let value = '–';
                if (leg.stats.count > 0) {
                    const ms = leg.stats.avg * (leg.scale || 1);
                    latency += ms;
                    const p99 = this._legP99(leg);
                    latencyP99 += (p99 >= 0 ? p99 : leg.stats.avg) * (leg.scale || 1);
                    if (leg.counts) haveLatency = true;
                    value = ms.toFixed(1) + this._legTailSuffix(leg) + 'ms';
                }
                rows.push(legRow(label, value));
                if (leg.key === 'statLegQueue' && reserveRow) {
                    rows.push(reserveRow);
                    reserveShown = true;
                }
            }
            if (reserveRow && !reserveShown) rows.push(reserveRow);
            // Where the sum stops: at the draw. The compositor and the screen's
            // scan-out still come after it, and no page can time them (the
            // click bench reads them at ~½ to 1 refresh). A row says so rather
            // than leaving the total to read as glass to glass.
            rows.push(
                legRow(
                    escapeHtml(t('stream.statLegScreen')),
                    escapeHtml(t('stream.statLegScreenValue')),
                ),
            );
            // The same way measured whole, frame by frame (stream/FrameLog.js):
            // shown, not added — it is what the sum above should read, and the
            // gap between the two is a leg nobody times. Main-thread path only.
            // The headline takes it when it has one (stream/LatencyHeadline.js),
            // so the sum gets its own row, just above.
            if (!isMedia && !this._useWorker) {
                const m = this._e2eMeasuredStats;
                rows.push(
                    legRow(
                        escapeHtml(t('stream.statLegSum')),
                        haveLatency ? latency.toFixed(1) + 'ms' : '–',
                    ),
                );
                rows.push(
                    legRow(
                        escapeHtml(t('stream.statLegMeasured')),
                        m.count > 0
                            ? m.avg.toFixed(1) + ' / ' + m.percentile(0.99).toFixed(1) + 'ms'
                            : '–',
                    ),
                );
            }
            // The audio playout buffer: how far the sound sits behind the
            // picture on the browser side. Shown, not added — audio and video
            // are independent paths, and the total is the picture's.
            if (this._audioJbMs >= 0 && now - this._audioJbAt < 4000) {
                rows.push(
                    legRow(escapeHtml(t('stream.statLegAudio')), this._audioJbMs.toFixed(0) + 'ms'),
                );
                // Its floor (target / minimum NetEq held), the arrival jitter
                // and the share of sound made up — the crackle — last second.
                const a = this._audioStats.last;
                if (a) {
                    const ms = (v) => (v >= 0 ? v.toFixed(0) : '–');
                    rows.push(
                        legRow(
                            escapeHtml(t('stream.statLegAudioDetail')),
                            ms(a.targetMs) +
                                ' / ' +
                                ms(a.minimumMs) +
                                ' · ' +
                                (a.jitterMs >= 0 ? a.jitterMs.toFixed(1) : '–') +
                                'ms · ' +
                                AudioStatsSampler.concealedPercent(a).toFixed(2) +
                                '%',
                        ),
                    );
                }
            }
            if (haveLatency) latencyDetail = rows.join('');
            // The headline: the frame log's measure where there is one, the
            // picture's age while it is frozen, the sum otherwise (25/10/2026:
            // the sum said 78 ms while the frames came 4 s late).
            const measuredHere = !isMedia && !this._useWorker;
            const ages = this._e2eMeasuredStats;
            const head = latencyHeadline({
                sumMs: haveLatency ? latency : NaN,
                sumP99Ms: haveLatency ? latencyP99 : NaN,
                measured:
                    measuredHere && ages.count > 0
                        ? { count: ages.count, avg: ages.avg, p99: ages.percentile(0.99) }
                        : null,
                lastE2eMs: measuredHere ? this._lastDrawnE2e : NaN,
                sinceDrawMs: now - this._lastDrawnAt,
                sinceRxMs: now - this._lastRxAt,
                silentAfterMs: LINK_STALL_MS,
                framesSinceDraw: this._lastFrameInAt > this._lastDrawnAt,
                hidden: typeof document !== 'undefined' && document.hidden === true,
            });
            if (head.source !== 'none') {
                avgLatency = head.ms.toFixed(1) + 'ms';
                latencyTotalMs = head.ms;
                latencyP99Ms = head.p99Ms;
            }
        }
        const showDetail = this._latencyDetail && latencyDetail !== '';
        html +=
            '<div class="stats-row stats-latency-row">' +
            '<span class="stats-label">' +
            t('stream.statLatency') +
            '</span>' +
            '<span class="stats-value stats-latency">' +
            avgLatency +
            '</span>' +
            '</div>';
        const moreStart = html.length;
        if (showDetail) {
            html += '<div class="stats-latency-detail">' + latencyDetail + '</div>';
        }

        // ── Frame loss, split by who lost them (mirrors moonlight-qt) ────────
        // Two different faults that both read as "it stutters", and the fix for
        // one does nothing for the other:
        //
        //   network — frames the host sent that never arrived (frameId gaps).
        //             Packet loss. Costs a reference picture and an IDR round
        //             trip, so it shows up as a visible glitch, not a hitch.
        //   jitter  — frames that DID arrive and were decoded, then were thrown
        //             away at the render stage because a newer one overtook
        //             them. Nothing was lost on the wire: they just arrived too
        //             unevenly to be shown in turn. This is the number the
        //             presentation reserve exists to drive down.
        //
        // webrtc-media has neither counter (no frameId framing, no WebCodecs
        // render queue) — the browser owns that pipeline.
        // One snapshot per tick, shared with the pipeline line below (the worker
        // path posts its own; the main-thread path prunes its windows on read).
        // Diagnostic reading, not a health light — lives behind the same click
        // that expands the latency breakdown.
        const diagSnap = isMedia ? null : this._workerDiag || this._diag.snapshot();
        if (!isMedia && showDetail) {
            const span =
                this._lastFrameId >= 0 && this._firstFrameId >= 0
                    ? this._lastFrameId - this._firstFrameId + 1
                    : 0;
            const lossPct = span > 0 ? (this.stats.networkLost / span) * 100 : 0;
            const staleDrops = diagSnap.dropStale || 0;
            const jitterPct = this.stats.decoded > 0 ? (staleDrops / this.stats.decoded) * 100 : 0;
            const lossRows = [
                { key: 'statLossNetwork', pct: lossPct },
                { key: 'statLossJitter', pct: jitterPct },
            ];
            for (const row of lossRows) {
                html +=
                    '<div class="stats-row">' +
                    '<span class="stats-label">' +
                    escapeHtml(t('stream.' + row.key)) +
                    '</span>' +
                    '<span class="stats-value">' +
                    row.pct.toFixed(2) +
                    '%</span>' +
                    '</div>';
            }
            // How often the picture had to be put back: decoder rebuilds,
            // silences past the starvation window, ride-outs that gave up.
            // Counts, not rates — each one was a visible freeze.
            const tStats = (this.webrtc && this.webrtc.stats) || {};
            html +=
                '<div class="stats-row">' +
                '<span class="stats-label">' +
                escapeHtml(t('stream.statRecovery')) +
                '</span>' +
                '<span class="stats-value">' +
                (this.stats.recoveries || 0) +
                ' · ' +
                (tStats.stalls || 0) +
                ' · ' +
                (tStats.rideOutFailed || 0) +
                '</span>' +
                '</div>';
            // Times the link stopped carrying anything, in either direction,
            // and the longest of them — what a latency average cannot show.
            const fz = this._linkFreezes;
            html +=
                '<div class="stats-row">' +
                '<span class="stats-label">' +
                escapeHtml(t('stream.statFreezes')) +
                '</span>' +
                '<span class="stats-value">' +
                (fz && fz.n > 0 ? fz.n + ' · ' + Math.round(fz.maxMs) + 'ms' : '0') +
                '</span>' +
                '</div>';
        }

        // ── Pipeline observations ───────────────────────────────────────────
        // The legs above say how long each stage took; this line says why they
        // move — arrival cadence, queue depths, how the draw splits between our
        // own work and waiting on the GPU/compositor, and where frames are lost
        // between decode and presentation ("fps in/out"). Raw debugging output,
        // so it stays behind mw_perf_diag: shown with the latency breakdown (it
        // explains it) and traced to the console once a second, so a session can
        // be reported without watching the overlay.
        // Not applicable to webrtc-media: no WebCodecs pipeline to observe.
        if (!isMedia) {
            if (this._perfDiag) {
                const diagLine = this._perfDiagLine(diagSnap, fps, now);
                if (showDetail) {
                    html += '<div class="stats-diag">' + escapeHtml(diagLine) + '</div>';
                }
                if (now - this._lastDiagLogMs > 1000) {
                    this._lastDiagLogMs = now;
                    console.log('[perf] ' + diagLine);
                }
            }
        }

        this._fillStatsCard(html, { topStart, topEnd, moreStart }, showDetail);

        // ── The last minute, under the numbers ──────────────────────────────
        // Sampled on EVERY tick, whether or not the breakdown is open: the
        // point of a history is that it already exists when you go looking for
        // it. Opening the panel after a hitch must show the minute that
        // contains the hitch, not an empty box that fills in once it is over.
        // Cumulative counters go in raw — StatsGraph differences them, so the
        // curves show what happened during the tick where the rows above show
        // the session's average.
        const tStats = /** @type {any} */ ((this.webrtc && this.webrtc.stats) || {});
        this._statsGraph.sample(now, {
            latencyMs: latencyTotalMs,
            latencyP99Ms: latencyP99Ms,
            fpsIn: fps,
            // The <video> element presents on its own: nothing counts the
            // frames it actually put on screen, so there is no second curve.
            fpsOut: isMedia ? NaN : this._presentedFps,
            bytes: isMedia ? NaN : this._totalBytes,
            mbps: bitrateMbps,
            netLost: this.stats.networkLost,
            frameSpan:
                this._lastFrameId >= 0 && this._firstFrameId >= 0
                    ? this._lastFrameId - this._firstFrameId + 1
                    : NaN,
            dropStale: diagSnap ? diagSnap.dropStale || 0 : NaN,
            decoded: this.stats.decoded,
            events:
                (this.stats.recoveries || 0) +
                (tStats.stalls || 0) +
                (tStats.rideOutFailed || 0) +
                (this._linkFreezes ? this._linkFreezes.n : 0),
        });
        this._drawStatsGraph(showDetail);
    }

    /**
     * The pipeline line ([perf]): what the decoder and the presenter did this
     * window, the stages' tails, the GPU and main-thread readings, and the way
     * measured whole. Shown under the latency breakdown, and traced to the
     * console once a second while verbose logs are on.
     *
     * @param {any} diagSnap the pipeline snapshot of this tick
     * @param {number} fps decoded frames per second
     * @param {number} now performance.now() of this tick
     * @returns {string}
     */
    _perfDiagLine(diagSnap, fps, now) {
        let diagLine = formatDiag(diagSnap, {
            decodedFps: fps,
            presentedFps: this._presentedFps,
            dropsPerSec: this._dropsPerSec,
        });
        // The tails, so a session's log says which stage had the frame
        // that was felt — the averages above cannot.
        const tails = this._formatStageTails(now);
        if (tails) diagLine += ' · ' + tails;
        // What the enhancer ladder read from the GPU fences this window.
        if (this._gpuBehind !== null && this._gpuBehind !== undefined) {
            diagLine += ' · gpu behind ' + Math.round(this._gpuBehind * 100) + '%';
        }
        if (this._mainThreadProbe) {
            diagLine += ' · ' + formatMainThread(this._mainThreadProbe.snapshot());
        }
        // The way measured whole, host's stamp → end of the draw.
        if (this._e2eMeasuredStats.count > 0) {
            const m = this._e2eMeasuredStats;
            diagLine +=
                ' · e2e measured ' + m.avg.toFixed(1) + '/' + m.percentile(0.99).toFixed(1) + 'ms';
        }
        // The presentation reserve (mw_pacing), from the pacer that paces in
        // this mode — the worker's, or the main thread's — as the card does.
        if (this._pacingEnabled) {
            const pacer = this._useWorker
                ? this._pacerStats
                : this._framePacer
                  ? this._framePacer.stats
                  : this._pacerStats;
            if (pacer)
                diagLine +=
                    ' · reserve ' +
                    pacer.targetMs.toFixed(1) +
                    'ms (cap ' +
                    (this._pacingMax || 'default') +
                    ', underruns ' +
                    pacer.underruns +
                    ')';
        }
        return diagLine;
    }

    /**
     * The [perf] trace while the stats card is hidden, once a second. The
     * card's tick writes it when the card is shown; hidden, that tick returned
     * before reaching it, and a session with verbose logs on left no pipeline
     * line at all — a car's archive that could not tell its link from its
     * decoder (issue #48).
     */
    _tracePerfWhileHidden() {
        if (!this._perfDiag || !this._firstFrameRendered) return;
        if (this._transport === 'webrtc-media') return; // no WebCodecs pipeline
        const now = performance.now();
        if (now - this._lastDiagLogMs <= 1000) return;
        const fps = this._decodedFps(now);
        this._sampleDiagRates(now);
        const diagSnap = this._workerDiag || this._diag.snapshot();
        this._lastDiagLogMs = now;
        console.log('[perf] ' + this._perfDiagLine(diagSnap, fps, now));
    }

    /**
     * Paint the history strip under the card, or hide it. Sized from the card's
     * own width every tick — the card grows and shrinks with its longest row,
     * and a bitmap that does not follow it would blur or clip.
     *
     * @param {boolean} show
     */
    /**
     * Put the card's markup in place: the rows down to the latency in the
     * stats body, what the breakdown opens in its own wrapper.
     *
     * A phone in portrait, the breakdown open (03/12/2026): some 40 rows, the
     * graph cut off under the screen's bottom edge. The rows above the latency
     * become one line of their values, what the breakdown opens scrolls
     * inside the card, which never runs past the screen, and the graph stays
     * at the card's bottom, always in sight. Nothing is left out.
     *
     * @param {string} html the stats body, its closing tag not yet written
     * @param {{topStart: number, topEnd: number, moreStart: number}} at where
     *        the rows above the latency start and end, and where the
     *        breakdown starts
     * @param {boolean} showDetail whether the breakdown is open
     */
    _fillStatsCard(html, at, showDetail) {
        const compact = showDetail && !!this._statsMoreEl && statsCompactHere();
        if (!this._statsMoreEl) {
            this._statsBodyEl.innerHTML = html + '</div>';
        } else {
            let head = html.slice(0, at.moreStart);
            if (compact) {
                const values = [
                    ...html
                        .slice(at.topStart, at.topEnd)
                        .matchAll(/<span class="stats-value">(.*?)<\/span>/g),
                ].map((m) => m[1]);
                head =
                    html.slice(0, at.topStart) +
                    '<div class="stats-row stats-summary"><span class="stats-value">' +
                    values.join(' · ') +
                    '</span></div>' +
                    html.slice(at.topEnd, at.moreStart);
            }
            const more = html.slice(at.moreStart);
            this._statsBodyEl.innerHTML = head + '</div>';
            this._statsMoreEl.innerHTML = more ? '<div class="stats-body">' + more + '</div>' : '';
        }
        this._overlayEl.classList.toggle('stats-compact', compact);
        // From where the card sits down to the screen's bottom edge: it may
        // sit under the header, or where it was dragged.
        this._overlayEl.style.maxHeight = compact
            ? Math.max(
                  STATS_COMPACT_MIN_PX,
                  window.innerHeight - this._overlayEl.getBoundingClientRect().top - STATS_EDGE_PX,
              ) + 'px'
            : '';
    }

    _drawStatsGraph(show) {
        const el = this._statsGraphEl;
        if (!el) return;
        // Existing labels, minus their trailing ':' — the rows above are a list
        // of "label: value", a lane header is a title.
        const label = (key) => t('stream.' + GRAPH_LABEL_KEYS[key]).replace(/[\s:：]+$/, '');
        const h = this._statsGraph.height(label);
        if (!show || h <= 0) {
            if (el.style.display !== 'none') el.style.display = 'none';
            return;
        }
        el.style.display = 'block';
        if (el.style.height !== h + 'px') el.style.height = h + 'px';
        const cssW = el.clientWidth;
        if (cssW <= 0) return;
        // Capped: a 3x-DPR phone gains nothing visible from a 3x bitmap of
        // hairlines, and pays for it in fill rate while a game is streaming.
        const dpr = Math.min(window.devicePixelRatio || 1, 2);
        const bw = Math.round(cssW * dpr);
        const bh = Math.round(h * dpr);
        if (el.width !== bw || el.height !== bh) {
            el.width = bw;
            el.height = bh;
        }
        const ctx = el.getContext('2d');
        if (!ctx) return;
        ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
        this._statsGraph.draw(ctx, cssW, label, this._statsGraphHoverX);
    }

    /**
     * Crosshair on the history strip, for a mouse only: a touch has no hover,
     * and a finger on the card is a drag. The pointer is read as it moves and
     * painted at most once per display frame — a 1000 Hz gaming mouse must not
     * repaint the strip a thousand times a second. The data under the rule
     * keeps scrolling on the 500 ms tick, as any live chart does.
     *
     * @param {HTMLCanvasElement} el
     */
    _bindStatsGraphHover(el) {
        this._statsGraphHoverX = NaN;
        let pending = 0;
        const repaint = () => {
            if (pending) return;
            pending = requestAnimationFrame(() => {
                pending = 0;
                this._drawStatsGraph(el.style.display !== 'none');
            });
        };
        el.addEventListener('pointermove', (e) => {
            // A button held is the card being dragged, not the graph being read.
            if (e.pointerType !== 'mouse' || e.buttons !== 0) {
                if (!Number.isNaN(this._statsGraphHoverX)) {
                    this._statsGraphHoverX = NaN;
                    repaint();
                }
                return;
            }
            this._statsGraphHoverX = e.clientX - el.getBoundingClientRect().left;
            repaint();
        });
        el.addEventListener('pointerleave', () => {
            this._statsGraphHoverX = NaN;
            repaint();
        });
    }

    /**
     * " / p99" for a client leg's value, or "" when no tail is known. Worker
     * mode reads the worker's own snapshot (its clock); the main-thread path
     * asks the leg's window directly.
     */
    _legTailSuffix(leg) {
        if (!leg.stage) return '';
        const p99 = this._legP99(leg);
        return p99 >= 0 ? ' / ' + p99.toFixed(1) : '';
    }

    /**
     * A leg's p99 in ms, or -1 when its tail is unknown. Worker mode reads the
     * worker's own snapshot (its clock) for the client stages; every other leg
     * keeps its own sliding window and can be asked directly.
     */
    _legP99(leg) {
        if (this._useWorker && leg.stage) {
            const s = this._clientStages ? this._clientStages[leg.stage] : null;
            return s && s.n > 0 ? s.p99 : -1;
        }
        return leg.stats.count > 0 ? leg.stats.percentile(0.99) : -1;
    }

    /**
     * One compact fragment of p99s for the console trace: the client stages
     * (handoff / decode / queue / render), and the host's when it stamps its
     * frames. Empty when nothing is known yet.
     */
    _formatStageTails(now) {
        const parts = [];
        const n1 = (v) => (v || 0).toFixed(1);
        const client = [];
        for (const stage of ['arrive', 'decode', 'queue', 'render']) {
            let p99 = -1;
            if (this._useWorker) {
                const s = this._clientStages ? this._clientStages[stage] : null;
                if (s && s.n > 0) p99 = s.p99;
            } else {
                const stats = {
                    arrive: this._clientArriveStats,
                    decode: this._clientDecodeStats,
                    queue: this._clientQueueStats,
                    render: this._clientRenderStats,
                }[stage];
                if (stats.count > 0) p99 = stats.percentile(0.99);
            }
            client.push(p99 >= 0 ? n1(p99) : '–');
        }
        if (client.some((v) => v !== '–')) {
            parts.push('p99 client handoff/decode/queue/render ' + client.join('/') + 'ms');
        }
        const host = this._hostStages && now - this._hostStagesAt < 6000 ? this._hostStages : null;
        if (host) {
            const n2 = (s) => (s && s.n > 0 ? (s.p99 / 1000).toFixed(2) : '–');
            parts.push(
                'p99 host acquire/convert/encode/queue/send/total ' +
                    [
                        n2(host.acquire),
                        n2(host.convert),
                        n2(host.encode),
                        n2(host.queue),
                        n2(host.send),
                        n2(host.total),
                    ].join('/') +
                    'ms',
            );
        }
        return parts.join(' · ');
    }

    /**
     * Feed the observation window to the enhancer ladder and apply its verdict
     * (main-thread renderer path). The draw wait is the enhancer's own GPU
     * cost; the arrival interval is the budget it has to fit into. The decode
     * queue covers the case the draw wait cannot see: a GPU pass that only
     * queues its work reports no cost at all while it starves the decoder.
     */
    /** Decoded frames per second, over the last 2 s. */
    _decodedFps(now) {
        const cutoff = now - 2000;
        this._fpsTimestamps = this._fpsTimestamps.filter((t) => t > cutoff);
        return Math.round(this._fpsTimestamps.length / 2);
    }

    /**
     * Feed the enhancer and decode-rate governors on the 500 ms tick, whether
     * the stats card shows or not: they used to run inside _updateOverlay,
     * whose early returns stopped both ladders once the card was hidden or
     * closed, and whose repaints (a hover on the card) fed them extra windows.
     * The decoded-frame window is pruned here too, so a hidden card does not
     * let it grow for the whole session.
     */
    _runPipelineGovernors(now) {
        const fps = this._decodedFps(now);
        if (this._transport === 'webrtc-media' || !this._firstFrameRendered) return;
        const diag = this._workerDiag || this._diag.snapshot();
        // Main-thread path only: the worker applies its own ladder before
        // posting, so re-deciding here would fight it with stale numbers.
        if (!this._useWorker) {
            this._enhancerPassthrough = !!(this._renderer && this._renderer.passthrough);
            this._applyEnhancerGovernor(diag, now);
        }
        this._applyDecodeRateGovernor(diag, fps, now);
        this._tickAutoCeiling(diag, now);
        this._tickAv1Watch(diag, now);
    }

    /**
     * An 8-bit AV1 that does not keep up raises no error (util/CodecAuto.js,
     * Av1Watch): the decoder's queue says so, or the host asked for fewer
     * pictures. Under Auto it is a failure: the stream comes back in H.264 at
     * once, the way an HEVC that fails does, and the next launches ask H.264.
     * A stream whose moving pictures ran smoothly is remembered, whoever
     * chose AV1. Not an HDR or a 4:4:4 AV1, which are other decoders.
     * @param {{decodeQueueAvg?: number, arrivalAvgMs?: number}|null} diag
     * @param {number} now
     */
    _tickAv1Watch(diag, now) {
        if (this._av1Watch === null) return;
        if (this._av1Watch === undefined) {
            const plainAv1 =
                String(this.videoCodec).toLowerCase() === 'av1' &&
                !this._hdrEnabled &&
                !this._yuv444;
            this._av1Watch = plainAv1 ? new Av1Watch() : null;
            if (!plainAv1) return;
        }
        if (!diag) return;
        const verdict = this._av1Watch.sample(
            {
                queue: diag.decodeQueueAvg || 0,
                fps: diag.arrivalAvgMs > 0 ? 1000 / diag.arrivalAvgMs : 0,
                capped: this._decodeRateCap > 0,
            },
            now,
        );
        if (!verdict) return;
        this._av1Watch = null;
        if (verdict === 'proven') {
            noteAv1Proven();
            console.log('[MW] AV1 ran smoothly here for two minutes — remembered');
        } else if (this._codecAuto) {
            // Kept whatever follows: H.264 from the next launch on.
            noteAv1Failed();
            // And this stream back in H.264 now (Bruno, 11/11/2026): left to
            // run, it only falls further behind. A guest stays where it is:
            // the feed is the owner's.
            const relaunch = !this._playerMode;
            console.warn(
                '[MW] Auto: AV1 does not keep up in this browser — ' +
                    (relaunch ? 'back in H.264' : 'H.264 from the next launch on'),
            );
            if (relaunch) this._requestCodecFallback();
        }
    }

    /**
     * Feed the meter of Auto's ceiling (stream/AutoCeilingMeter.js). What a
     * share, a transition or a hidden page does to the numbers says nothing of
     * this machine: those windows count for nothing. A step of the cadence can
     * only count for it.
     */
    _tickAutoCeiling(diag, now) {
        const meter = this.autoCeilingMeter;
        if (!meter || this._quitting) return;
        const idle = !!(this.autoCeilingIdle && this.autoCeilingIdle());
        meter.tick(now, {
            neutral:
                (typeof document !== 'undefined' && document.hidden) ||
                this.hasActiveShare() ||
                idle,
            stepped: !!(this._stepper && this._stepper.stepFps > 0),
            arrivalFps: diag && diag.arrivalAvgMs > 0 ? 1000 / diag.arrivalAvgMs : 0,
            sizeMatches: frameMatchesAsked(this._resolution, meter.asked),
            frames: this.stats.received,
            drops: diag ? (diag.dropQueueFull || 0) + (diag.dropBackpressure || 0) : 0,
            rebuilds: diag ? diag.recoverReset || 0 : 0,
            fpsCap: this._decodeRateCap,
            presentsFps: this._hostPresentsFps,
        });
    }

    /** The stats card's resolution: the decoded frame's size, "host limit"
     *  beside it when the native host's own screen is what capped it. */
    _resolutionStat() {
        const size = this._resolution || '?';
        const m = /^(\d+)[×x](\d+)/.exec(this._resolution || '');
        const frame = m ? { width: +m[1], height: +m[2] } : null;
        const hs = this._hostScreen;
        return hs && hostScreenCaps(hs.asked, hs.display, frame)
            ? t('stream.statResolutionHostLimit', { size })
            : size;
    }

    /** The stats card's line on what Auto learned from this host; '' when it
     *  has nothing to say. */
    _autoCeilingRow() {
        const line = this.autoCeilingLine ? this.autoCeilingLine() : null;
        if (!line) return '';
        return (
            '<div class="stats-row">' +
            '<span class="stats-label">' +
            t('stream.statAuto') +
            '</span>' +
            '<span class="stats-value">' +
            t(line.trial ? 'stream.statAutoTrial' : 'stream.statAutoLearned', { size: line.size }) +
            '</span>' +
            '</div>'
        );
    }

    /** The fastest step of the cadence Auto's ceiling allows at this frame; 0: no bound. */
    _autoCeilingMaxFps() {
        const m = /^(\d+)[×x](\d+)/.exec(this._resolution || '');
        if (!(this.autoCeilingMaxPixelRate > 0) || !m) return 0;
        return Math.floor(this.autoCeilingMaxPixelRate / (Number(m[1]) * Number(m[2])));
    }

    /** The enhancer is about to run @p algo: a step down is a signal for the
     *  meter of Auto's ceiling. Starting low on its memory is none: only a step
     *  taken in this stream comes through here. */
    _noteEnhancerStep(algo) {
        if (!this.autoCeilingMeter) return;
        const from = ENHANCER_LADDER.indexOf(ladderRung(this._videoEnhancementAlgo));
        const to = ENHANCER_LADDER.indexOf(ladderRung(algo));
        if (from >= 0 && to > from) this.autoCeilingMeter.noteSick('enhancer');
    }

    /**
     * Feed the decode-rate governor and tell the host what it decides.
     *
     * Native host only — no GameStream host can change its rate mid-stream —
     * and only once the enhancer has stepped aside: a deep decode queue is the
     * enhancer ladder's signal too, the enhancer is the cheaper thing to give
     * up, and two governors answering the same queue would both pay for it.
     */
    _applyDecodeRateGovernor(diag, decodedFps, now) {
        if (!this._nativeHost || !diag || this._quitting) return;
        if (this._governor && this._governor.level !== 'off') return;
        if (!this._rateGovernor) {
            if (diag.arrivalAvgMs > 0) {
                this._peakArrivalFps = Math.max(this._peakArrivalFps, 1000 / diag.arrivalAvgMs);
            }
            // The first seconds are start-up traffic, not a rate.
            if (now - this._startTime < 10000) return;
            const ceiling = this._streamFps || Math.round(this._peakArrivalFps);
            if (!(ceiling > 0)) return;
            this._rateGovernor = new DecodeRateGovernor(ceiling);
        }
        const cap = this._rateGovernor.update({
            decodeQueue: diag.decodeQueueAvg,
            decodedFps,
            now,
        });
        if (cap === null) return;
        this._decodeRateCap = cap > 0 ? cap : 0;
        console.log(
            '[StreamView] Decode rate: ' +
                (cap > 0
                    ? 'the decoder keeps a queue — asking the host for ' + cap + ' fps'
                    : 'the queue stayed empty — back to the rate that was set'),
        );
        this._sendToHost({ type: 'clientfpscap', fps: cap });
        // A decoder that asks for fewer frames is never stepped above them.
        if (this._stepper) this._stepper.setDecoderCapped(cap > 0, now);
    }

    _applyEnhancerGovernor(diag, now) {
        if (!this._governor || !this._renderer) return;
        // The GPU fences of the window (WebGlRenderer.takeGpuBehind): the one
        // signal of a pass the GPU keeps up with, frames late. Other renderers
        // cannot tell, and null says so.
        this._gpuBehind =
            typeof this._renderer.takeGpuBehind === 'function'
                ? this._renderer.takeGpuBehind()
                : null;
        const fencesIgnored = this._governor.fencesIgnored;
        const presentationBound = this._governor.presentationBound;
        const algo = this._governor.update({
            serviceMs: diag.renderServiceMs,
            arrivalMs: diag.arrivalAvgMs,
            decodeQueue: diag.decodeQueueAvg,
            gpuBehind: this._gpuBehind,
            // A frame copied at 1:1 ran no pass: the window is not a measurement.
            passthrough: this._renderer.passthrough === true,
            now,
        });
        if (!fencesIgnored && this._governor.fencesIgnored) {
            console.log(
                '[StreamView] Enhancer: the GPU fences read the plain copy late — ignored for this session',
            );
        }
        if (!presentationBound && this._governor.presentationBound) {
            console.log(
                '[StreamView] Enhancer: the plain copy waits on presentation — the draw time cuts only past a whole frame, for this session',
            );
        }
        if (!algo) return;
        const pass = rendererAlgo(algo, this._renderer.kind);
        if (!this._renderer.setAlgo(pass)) return;
        this._noteEnhancerStep(pass);
        this._videoEnhancementAlgo = pass;
        this._enhancerDegraded = this._governor.degraded;
        this._rememberEnhancer(this._renderer.kind, algo, this._governor.recoverAfterMs);
    }

    /** The ladder's profile: the session's own, plus where to start from. */
    _governorProfile() {
        const s = this._enhancerStart;
        return s
            ? { ...this._enhancerProfile, startRung: s.rung, recoverAfterMs: s.recoverAfterMs }
            : this._enhancerProfile;
    }

    /** Main-thread ladder, for a renderer that has an enhancer pass to switch. */
    _createEnhancerGovernor(r) {
        if (r.kind !== 'webgpu' && r.kind !== 'webgl') return;
        this._governor = new EnhancerGovernor(
            ladderRung(this._enhancerCeiling),
            this._governorProfile(),
        );
    }

    /** Keep the ladder's verdict for this device's next session (owner only:
     *  a guest's ladder follows its own fixed rule). */
    _rememberEnhancer(kind, rung, recoverAfterMs) {
        if (this._guestUi) return;
        // A verdict from a rung on trial would follow the viewer back down to a
        // size where it means nothing: the memory holds no size.
        if (this.autoCeilingOnTrial && this.autoCeilingOnTrial()) return;
        rememberRung(kind, ladderRung(this._enhancerCeiling), rung, recoverAfterMs);
    }

    /**
     * Refresh the derived diagnostic rates: frames actually PRESENTED per
     * second — the card's fps counts decoded frames, which is not the same
     * number once the render stage starts dropping — and the drop rate.
     * Cumulative counters over the wall clock, so the worker path (counters
     * posted every 500ms) and the main-thread path (live increments) read alike.
     */
    _sampleDiagRates(now) {
        if (this._lastDropSampleMs === 0) {
            this._lastDropSampleMs = now;
            this._lastRenderedCount = this.stats.rendered;
            this._lastDropCount = this.stats.dropped;
            return;
        }
        const dt = (now - this._lastDropSampleMs) / 1000;
        if (dt < 0.4) return;
        this._presentedFps = Math.max(0, this.stats.rendered - this._lastRenderedCount) / dt;
        this._dropsPerSec = Math.max(0, this.stats.dropped - this._lastDropCount) / dt;
        this._lastDropSampleMs = now;
        this._lastRenderedCount = this.stats.rendered;
        this._lastDropCount = this.stats.dropped;
    }

    // ── HID passthrough (hid/HidPassthrough.js) ─────────────────────────────

    /**
     * The devices the viewer switched on in Settings go to the host as
     * themselves — the real wheel, not an Xbox pad — when it says it can
     * (`hidcaps`). Made at the first message about it, so a `hidcaps` sent at
     * channel open is never missed. Null without WebHID or on a transport
     * without the 'hid' channel (the WebSocket fallback).
     */
    _ensureHidPassthrough() {
        if (this._hidPassthrough) return this._hidPassthrough;
        if (!navigator.hid || !this.webrtc || typeof this.webrtc.sendHid !== 'function')
            return null;
        this._hidPassthrough = new HidPassthrough({
            send: (msg) => {
                if (!this._quitting) this.webrtc.send(msg);
            },
            sendFrame: (frame) => this.webrtc.sendHid(frame),
            // A device sent as itself is never forwarded as a mapped pad too.
            onChange: () =>
                this._gamepadManager?.setExcluded(this._hidPassthrough?.excludedKeys() || []),
            onResult: (device, ok, why) => {
                const name = device.productName || '';
                if (ok) Toast.info(t('stream.hidForwarded', { name }), { durationMs: 5000 });
                else Toast.warning(t('stream.hidRefused', { name, why }), { durationMs: 8000 });
            },
        });
        // Chrome shows a pad once a button is pressed: offer it then too.
        this._onHidPadConnected = () => this._offerHid();
        window.addEventListener('gamepadconnected', this._onHidPadConnected);
        return this._hidPassthrough;
    }

    /**
     * A wheel, radio or stick plugged in but never linked: offer, once a
     * stream, to send it as itself. The toast's button is the click Chrome's
     * chooser needs (narrowed to that model). It stays until clicked — the
     * stream's first seconds bring many toasts — and goes with the stream.
     */
    async _offerHid() {
        const hp = this._hidPassthrough;
        if (!hp || this._quitting || !navigator.getGamepads) return;
        const pads = Array.from(navigator.getGamepads()).filter(Boolean);
        for (const m of await hp.offers(pads)) {
            if (hp !== this._hidPassthrough) return; // the stream ended meanwhile
            const toast = Toast.info(t('stream.hidOffer', { name: m.name }), {
                sticky: true,
                action: {
                    label: t('stream.hidOfferAction'),
                    onClick: () => hp.link(m.vendorId, m.productId),
                },
            });
            (this._hidOfferToasts ||= []).push(toast);
        }
    }

    /** The pad-number notice, made the first time the host speaks of it. */
    _padNumberNotice() {
        if (!this._padNumber) {
            this._padNumber = new PadNumberNotice({
                hosts: () => BackendClient.getHosts(),
                stopSession: (uuid) => BackendClient.stopHostSession(uuid),
                replug: () => this._gamepadManager && this._gamepadManager.replugAll(),
                warn: (text, options) => Toast.warning(text, options),
                error: (text) => Toast.error(text),
                t,
            });
        }
        return this._padNumber;
    }

    // ── Stats message handler (ping/pong + periodic backend stats) ─────────

    _handleStatsMessage(msg) {
        this._lastRxAt = performance.now();
        if (typeof msg.type === 'string' && msg.type.startsWith('hid')) {
            this._ensureHidPassthrough()?.handleMessage(msg);
            if (msg.type === 'hidcaps') this._offerHid();
            return;
        }
        if (msg.type === 'inputcaps') {
            this._setMouseAllowed(msg.keyboardMouse === true);
            // Whether the host takes a pen as a pen (issue #50). Absent from
            // an older relay's: the pen stays the mouse, or a finger.
            this._setPenSupported(msg.pen === true);
            // Whether it takes fingers as touch (#70): false as well for a
            // viewer without the mouse. Absent from an older relay's.
            this._setTouchSupported(msg.touch === true);
            return;
        }
        if (msg.type === 'micoff') {
            this._micRefusedByHost(typeof msg.why === 'string' ? msg.why : '');
            return;
        }
        if (msg.type === 'rumble') {
            if (this._gamepadManager) this._gamepadManager.rumble(msg.index, msg.low, msg.high);
            return;
        }
        if (msg.type === 'padnumber') {
            // Native Windows host: a pad another session left plugged in took
            // player 1 (stream/HostPadNumber.js). The owner's to settle: a
            // guest cannot close the host's sessions.
            if (this._nativeHost && !this._playerMode) this._padNumberNotice().note(msg);
            return;
        }
        if (msg.type === 'inputgate') {
            this._applyInputGate(msg);
            return;
        }
        if (msg.type === 'displayformat') {
            // The native host's display changed mode, shape or dynamic range.
            // The frame already follows the shape when the aspect is Auto (the
            // decoder picks the new size up on the keyframe); whether HDR is
            // worth a new session is the app's call, which owns relaunching.
            console.log(
                '[StreamView] Host display: ' +
                    msg.displayWidth +
                    '×' +
                    msg.displayHeight +
                    (msg.displayHdr ? ' HDR' : ' SDR') +
                    ', stream ' +
                    msg.frameWidth +
                    '×' +
                    msg.frameHeight +
                    (msg.hdr ? ' HDR' : ' SDR'),
            );
            if (this._frameSize && msg.frameWidth > 0 && msg.frameHeight > 0) {
                this._frameSize = { width: msg.frameWidth, height: msg.frameHeight };
                if (this._videoWorker)
                    this._videoWorker.postMessage({
                        type: 'framesize',
                        frameSize: this._frameSize,
                    });
            }
            if (this._hostScreen && msg.displayWidth > 0 && msg.displayHeight > 0)
                this._hostScreen.display = { width: msg.displayWidth, height: msg.displayHeight };
            if (this.onHostDisplayFormat) this.onHostDisplayFormat(msg);
            return;
        }
        if (msg.type === 'feedcodec') {
            this._followFeedCodec(msg.codec);
            return;
        }
        if (msg.type === 'feedmode') {
            // The owner's stream, its app shared: watch the shared feed or an
            // encoder of its own. A boolean, or nothing; with cut, the host
            // takes one session and this stream must end first.
            if (typeof msg.feed === 'boolean' && this.onFeedMode)
                this.onFeedMode(msg.feed, msg.cut === true);
            return;
        }
        if (msg.type === 'cursor') {
            // The host's pointer, for us to draw. See _pictureCursor: visible
            // with no image is a real state, not a missing one.
            const firstShape = !this._hostCursorSeen;
            this._hostDrawsCursor = true;
            this._hostCursorVisible = msg.visible === true;
            this._hostCursorPng = msg.png || null;
            this._hostCursorKind = typeof msg.kind === 'string' ? msg.kind : '';
            this._hostCursorHotspot = [msg.hotspotX | 0, msg.hotspotY | 0];
            // Desktop pixels to frame pixels — see _pictureScale. Absent on a
            // host that predates the field, where the two were assumed equal.
            this._hostCursorScale = msg.scale > 0 ? msg.scale : 1;
            // Once, on the first shape: the counterpart of the host's own line,
            // so "the pointer is missing" can be told from "the pointer never
            // arrived" without instrumenting anything.
            if (!this._hostCursorSeen) {
                this._hostCursorSeen = true;
                console.log('[StreamView] Host cursor: drawing it here, not in the frame');
            }
            // Repainted now only if this shape is about OUR pointer.
            //
            // The shape follows whatever the host's pointer is over, and the
            // viewer's pointer is not the only thing that moves it: a hand on
            // the host's own mouse moves it too, over other windows, changing
            // the shape reported. Painting that here changed the pointer under
            // a hand that had never moved — an I-beam appearing on a still
            // desktop pointer because someone at the host swept across a text
            // field. So a shape that lands while our own pointer has been
            // still is kept, not shown: it is applied by the next move of the
            // viewer's mouse, which is when it becomes about their pointer
            // again (every mousemove re-reads it — see _applyLocalCursor).
            //
            // The grace is generous on purpose: the host's answer to our own
            // move arrives a round trip later, by which time the hand may
            // already have stopped. And the first shape of a session is always
            // shown — there is no earlier one to keep, and nothing has moved
            // yet by definition.
            if (firstShape || this._clientPointerFresh()) this._applyHostCursor();
            this._clientCursorShapeChanged();
            this._hostPointerShapeChanged();
            return;
        }
        if (msg.type === 'cursorpos') {
            if (this._hostPointer.noteReport(msg)) this._placeHostPointer();
            this._clientCursorHostSaid(msg);
            return;
        }
        if (msg.type === 'clipboardcaps') {
            // Backend advertises clipboard sync (streamed host == backend
            // machine). Until this arrives, Ctrl+V is forwarded as a plain
            // keystroke like before.
            this._clipboardEnabled = !!msg.available;
            console.log(
                '[StreamView] Host clipboard sync ' +
                    (this._clipboardEnabled ? 'enabled' : 'disabled'),
            );
            return;
        }
        if (msg.type === 'clipboard') {
            if (typeof msg.text === 'string') this._applyHostClipboard(msg.text);
            return;
        }
        if (msg.type === 'textviaime') {
            // Touch-keyboard characters the host could only take as text.
            if (typeof msg.text === 'string') this._noteTextViaIme(msg.text);
            return;
        }
        if (msg.type === 'inputstamp') {
            // The host's answer to a stamped input (stream/InputUplink.js).
            this._inputUplink.noteReply(msg, performance.now());
            return;
        }
        if (msg.type === 'fpsstep') {
            // The native host's answer to a step of the detection.
            if (this._stepper) this._stepper.noteReply(msg, performance.now());
            return;
        }
        if (msg.type === 'pong') {
            this._contentAge.notePong(msg, performance.now());
            this._frameLog.notePong(msg, performance.now());
            this._vsyncGrid.notePong(msg, performance.now());
            this._inputUplink.notePong(msg, performance.now());
            if (this._stepper) this._stepper.notePong(msg, performance.now());
            // The host would aim its frames at this screen's refreshes: tell it
            // when they are (native host, cadence=deadline).
            if (msg.grid === true && this._nativeHost && !this._vsyncGrid.running)
                this._vsyncGrid.start();
            const browserRtt = performance.now() - msg.ts;
            if (browserRtt > 0 && browserRtt < 10000) {
                this._browserRttStats.addSample(browserRtt);
            }
        } else if (msg.type === 'stats') {
            if (msg.hostRttMs !== undefined && msg.hostRttMs > 0) {
                this._hostRttStats.addSample(msg.hostRttMs);
            }
            if (msg.decodeLatencyUs !== undefined && msg.decodeLatencyUs > 0) {
                this._decodeLatencyStats.addSample(msg.decodeLatencyUs / 1000);
            }
            // Sunshine capture→encode latency, averaged backend-side over the
            // frames of the last stats window (moonlight-qt's "host processing
            // latency", from the RTP extension). 0 = not reported by the host.
            if (msg.hostProcMs !== undefined && msg.hostProcMs > 0) {
                this._hostProcStats.addSample(msg.hostProcMs);
            }
            // Native host: where the host's time went, stage by stage, mean and
            // tail over the backend's window. Absent from every other host.
            if (msg.stages && typeof msg.stages === 'object') {
                this._hostStages = msg.stages;
                this._hostStagesAt = performance.now();
                if (this._vdGpuApartWatch?.note(msg.stages)) {
                    const notice = takeVdGpuApartNotice(
                        { vd_gpu_apart: this._vdGpuApart },
                        this.host?.uuid || '',
                    );
                    if (notice) Toast.info(t('launch.vdGpuApart', notice), { durationMs: 12000 });
                }
                const total = msg.stages.total;
                if (total && total.n > 0 && total.avg > 0) {
                    this._hostTotalStats.addSample(total.avg / 1000);
                }
            }
            // Backend SCTP backpressure drops (cumulative). Frames dropped
            // backend-side never get a frameId, so this is the only signal the
            // frontend has of the "keyframe slideshow" congestion regime.
            if (typeof msg.bpDrops === 'number') {
                if (msg.bpDrops > this._lastBpDrops) {
                    this._recordCongestionEvent(
                        'backend drops +' + (msg.bpDrops - this._lastBpDrops),
                    );
                }
                this._lastBpDrops = msg.bpDrops;
            }
            // Link freezes the host saw, both directions, cumulative. Absent
            // until the first one. The only figure that shows the link stopping
            // outright: a 2 s ping and frameId gaps both miss it.
            if (msg.freezes && typeof msg.freezes.n === 'number') {
                this._linkFreezes = msg.freezes;
            }
            // Our own link report with the host's share taken out: the rise we
            // measure is timed from capture, so a slower encode reads as a
            // queue (22/09/2026: 14 ms of "link queue" on a loopback link,
            // counted again in the host's leg). Native host only; absent
            // elsewhere, and the raw rise is shown as before.
            if (typeof msg.linkQueueMs === 'number') {
                this._hostLinkQueueMs = msg.linkQueueMs;
            }
            // The native host's cadence, for "Auto" with detection. Absent
            // from every other host, and from a guest on the shared feed.
            if (msg.cadence && typeof msg.cadence === 'object') this._noteHostCadence(msg.cadence);
        }
    }

    /**
     * The host's cadence, once a second: the first one builds the detection
     * (stream/CadenceStepper.js) where it can measure — a rate left to Auto
     * (the switch `mw_autostep`), every frame drawn the moment it is decoded
     * (a canvas that tears), on this thread, as it comes (no pacer). A client
     * on vsync shows one frame per refresh and keeps its rate.
     */
    _noteHostCadence(cadence) {
        const now = performance.now();
        this._hostPresentsFps = cadence.presents > 0 ? cadence.presents : 0;
        if (!this._stepper) {
            if (!this._autostep || this._standby || this._quitting || !this._nativeHost) return;
            // A canvas that tears or a TV's sink, as before: not a device that
            // draws on decode only because it runs Android.
            const onDecode = this._immediateRender && (this._tearing || this._tvSink === true);
            if (!onDecode || this._useWorker || this._framePacer) return;
            this._stepper = new CadenceStepper({
                baseFps: this._streamFps,
                send: (msg) => {
                    if (this.webrtc) this._sendToHost(msg);
                },
                sendPing: (seq, ts) => {
                    if (this.webrtc) this.webrtc.send({ type: 'ping', seq, ts });
                },
                // The steps this device failed at, for this host at this size.
                memory: stepMemory((this.host.uuid || '') + '|' + (this._resolution || '')),
                maxFps: this._autoCeilingMaxFps(),
            });
            window.mwCadenceStepper = this._stepper;
            this._stepper.start();
            console.log(
                '[StreamView] Auto with detection on: steps above ' +
                    (this._streamFps || '?') +
                    ' fps are tried while the content is faster',
            );
        }
        this._stepper.noteStats(cadence, now);
    }

    handleVideoFrame(data, isKeyframe, backendTs, frameId = 0, zones = null) {
        // Debug stall test: the frames wait here, as the link would have held
        // them, then come in again one after the other, each stamped at its
        // release as a frame held by the link is. A release always carries
        // the frame that started the stall plus the one that ended it.
        if (this._stallTest && !this._stallReleasing && !this._quitting) {
            const out = this._stallTest.admit(
                { data, isKeyframe, backendTs, frameId, zones },
                performance.now(),
            );
            if (out.length === 0) return;
            if (out.length > 1) {
                const burst = this._stallTest.lastBurst;
                console.warn(
                    '[StreamView] stall test: releasing ' +
                        burst.frames +
                        ' frames held ' +
                        Math.round(burst.heldMs) +
                        ' ms',
                );
                this._stallReleasing = true;
                try {
                    for (const f of out)
                        this.handleVideoFrame(
                            f.data,
                            f.isKeyframe,
                            f.backendTs,
                            f.frameId,
                            f.zones,
                        );
                } finally {
                    this._stallReleasing = false;
                }
                return;
            }
        }
        // The frame is whole: this is where the network's time ends and the
        // browser's begins. Stamped on the absolute clock so the decode worker,
        // which has its own time origin, can measure the hop to decode().
        const arrivalAbs = performance.timeOrigin + performance.now();
        this._lastRxAt = arrivalAbs - performance.timeOrigin;
        this._lastFrameInAt = this._lastRxAt;
        // Stop processing frames once quit() has started.  The DC may still
        // deliver queued messages during the async HTTP /quit call.
        if (this._quitting) return;
        // Terminal decoder failure (e.g. broken AV1 in Safari): the stream
        // keeps delivering frames — drop them silently, the error is displayed.
        if (this._fatalDecodeError) return;

        if (data.length < 4) {
            console.warn('[StreamView] Video frame too small:', data.length);
            return;
        }
        // Received, against painted: the detection's share of frames shown.
        if (this._stepper) this._stepper.noteReceived(performance.now());

        // POC Ultra (U4): the host codes PyroWave (enc12=pyrowave), the page
        // decodes it on WebGPU. Every frame stands alone: no stale-frame or
        // gap logic, no keyframe to wait for.
        if (this._ultraMode()) {
            this._handleUltraFrame(data, backendTs, arrivalAbs, frameId);
            return;
        }

        // ── Stale frame detection (safety net) ───────────────────────────────
        // The video DataChannel is now ordered=true (SCTP reorders internally),
        // so frames normally arrive in send order. This filter remains as a
        // safety net for transports/paths that can still deliver out of order
        // (WS fallback races, historical unordered sessions): an older frame
        // (lower backendTs) decoded after a newer one would overwrite the canvas
        // with old pixels — the "ghosting" bug.
        //
        // We track the monotonic maximum backend timestamp.  Any frame with a
        // lower backendTs than the max is stale and is dropped, EXCEPT for
        // bootstrapping keyframes needed to configure the VideoDecoder for the
        // first time (they arrive early in the stream before _maxBackendTs is
        // meaningful).  Once the decoder is configured, all out-of-order frames
        // of any type are dropped.
        if (backendTs !== undefined && backendTs > 0) {
            if (this._maxBackendTs === undefined || backendTs > this._maxBackendTs) {
                this._maxBackendTs = backendTs;
            } else if (backendTs < this._maxBackendTs) {
                // Out-of-order: frame is older than the newest seen.
                // Recovery keyframes always pass when the reference is invalid —
                // recovery takes priority over anti-ghosting.
                if (isKeyframe && !this._referenceValid) {
                    // Let through to restore the reference
                } else if (this.decoderConfigured || !isKeyframe) {
                    // Decoder is configured or this isn't a keyframe — drop safely
                    this.stats.dropped++;
                    return;
                }
                // Keyframe before decoder config: let through to bootstrap decoder
            }
            // Equal timestamps: pass through (same-ms frames)
        }

        // Gap detection: frameId is provided by WebRtcDataChannel (optional).
        // A non-consecutive frameId means packets were lost — drop deltas until
        // the next keyframe restores the reference picture.
        // Disabled for WSS transport: TCP does not lose frames, so a frameId
        // discontinuity there is a false positive that would freeze the stream.
        if (this._transport !== 'wss' && frameId !== undefined && frameId !== 0) {
            // Debug hook: lose this delta on purpose, so the next one opens a
            // gap. The id is not remembered, exactly as if it never arrived.
            if (
                this._dropTestEvery > 0 &&
                !isKeyframe &&
                this._lastFrameId !== -1 &&
                frameId % this._dropTestEvery === 0
            ) {
                console.warn('[StreamView] drop test: discarding frame ' + frameId);
                return;
            }
            // Forward jump = frames were lost or delayed.
            if (this._lastFrameId !== -1 && frameId > this._lastFrameId + 1) {
                const lostFrom = this._lastFrameId + 1;
                const lostTo = frameId - 1;
                // Frames the network owes us and will never deliver. frameId is
                // assigned in backend send order, so the size of the jump IS the
                // count lost — this is the overlay's network-loss numerator.
                this.stats.networkLost += frameId - this._lastFrameId - 1;
                if (this._link) this._link.gaps += frameId - this._lastFrameId - 1;
                if (this._refInvalidation && lostTo - lostFrom < 16) {
                    // The native host heals a named loss with a delta: tell it
                    // which frames, keep decoding. Only the frames in the hole
                    // are missing from the decoder's picture buffer; every
                    // frame from here on predicts from ones it has. A decoder
                    // that objects anyway lands in _handleDecoderError, which
                    // asks for a keyframe as before.
                    console.warn(
                        '[StreamView] Frame gap: lost ' +
                            lostFrom +
                            '..' +
                            lostTo +
                            ' — naming them to the host, decoding on',
                    );
                    this._sendToHost({ type: 'invalidateref', from: lostFrom, to: lostTo });
                } else {
                    // Drop deltas until the next keyframe restores the reference.
                    console.warn(
                        '[StreamView] Frame gap: expected ' +
                            lostFrom +
                            ' got ' +
                            frameId +
                            ' — invalidating reference, requesting IDR',
                    );
                    this._referenceValid = false;
                    if (this._videoWorker) this._videoWorker.postMessage({ type: 'frameloss' });
                    this._requestIdr('frame gap');
                }
            }
            if (this._firstFrameId === -1) this._firstFrameId = frameId;
            if (frameId > this._lastFrameId) {
                this._lastFrameId = frameId;
            } else if (this._lastFrameId !== -1 && !(isKeyframe && !this._referenceValid)) {
                // Late out-of-order frame (SCTP unordered delivery): a newer frame
                // was already submitted, so decoding this one would replay old
                // pixels after newer ones (back-and-forth "future frame" jumps).
                // frameId is assigned in backend send order, so it is authoritative;
                // the backendTs check above misses backend bursts that share one
                // timestamp. Recovery keyframes pass while the reference is invalid.
                this.stats.dropped++;
                return;
            }
        }

        // Track cumulative video bytes for bitrate calculation
        this._totalBytes += data.length;

        // What the link did to this frame, for the native host's governor.
        this._noteLinkArrival(backendTs, arrivalAbs - performance.timeOrigin);

        // Arrival cadence, sampled here rather than deeper in the pipeline: this
        // is the last point that is common to every transport and to both the
        // worker and main-thread decode paths, and the only one where the time
        // measured is still purely the link's.
        if (this._decoderTrail) this._decoderTrail.noteArrival(performance.now());
        const stall = this._stallDetector.note(backendTs, performance.now(), isKeyframe);
        if (stall) this._notePeriodicStall(stall);

        // Direct frame processing — no reordering.
        this._processVideoFrame(data, isKeyframe, backendTs, arrivalAbs, zones);
    }

    /**
     * A metronomic disturbance was proven on the link (see
     * PeriodicStallDetector). Congestion is random, so a fixed cadence means
     * something is taking the radio on a timer — on Apple hardware that is
     * almost always AWDL (AirDrop, Handoff, AirPlay, Sidecar, Continuity),
     * which the user can turn off in seconds.
     *
     * Logged everywhere because the period is a genuinely useful diagnostic,
     * but only surfaced where there is advice to give and the user has not
     * already said they know.
     */
    /**
     * The host stopped applying our presses, or resumed — {type:"inputgate",
     * blocked, reason, window} from the native host. Shown as a strip over the
     * picture, not a modal: it fires whenever an administrator window takes
     * focus on the host, which can be often, and the viewer's way out is to
     * click somewhere else on the picture — a modal would be in the way of
     * exactly that.
     *
     * Except when it is not. Where the block is Windows' own (reason "uipi"),
     * the whole injection is refused while that window holds the foreground,
     * the pointer included: there is no "somewhere else" to click, because the
     * pointer will not go there. That is a dead end, so the strip carries the
     * way out of it — see _releaseInputBlock. It carries it under our own
     * policy too: a game run as administrator that fills the host's screen
     * leaves an invited player nothing else to click either.
     *
     * Kept up for a few seconds at least, even if the host says "open" right
     * after: a dropped click on a window off to the side closes and reopens
     * the gate within one event, and a strip that flashed for a frame would
     * explain nothing.
     */
    _applyInputGate(msg) {
        const el = this._inputGateEl;
        if (!el) return;
        const textEl = this._inputGateTextEl || el;
        const btn = this._inputGateReleaseEl;
        if (msg.blocked) {
            const stuck = msg.reason === 'uipi';
            const key = stuck ? 'stream.inputGateHostUnelevated' : 'stream.inputGateAdmin';
            textEl.textContent = t(key, { window: msg.window || '' });
            if (btn) {
                btn.textContent = t('stream.inputGateRelease');
                btn.disabled = false;
                // Offered in both cases (decision of 22/10/2026). Where the
                // pointer itself is stuck it is the only way out. Under our own
                // policy (an invited player, an administrator window) the
                // pointer still works, but a game run as administrator that
                // fills the host's screen leaves nothing else to click, and
                // Win+D is held back with the rest — so the guest may minimise
                // the host's windows, the owner's game included. The stylesheet
                // had shown it there since 0.3.1 anyway (its display outranks
                // the attribute); this says so.
                btn.hidden = false;
            }
            el.hidden = false;
            this._inputGateShownAt = performance.now();
            if (this._inputGateHideTimer) {
                clearTimeout(this._inputGateHideTimer);
                this._inputGateHideTimer = null;
            }
            console.warn('[StreamView] Input gate closed (' + msg.reason + '): ' + msg.window);
            return;
        }
        const minShownMs = 4000;
        const left = minShownMs - (performance.now() - (this._inputGateShownAt || 0));
        const hide = () => {
            this._inputGateHideTimer = null;
            el.hidden = true;
            if (btn) btn.hidden = true;
        };
        if (this._inputGateHideTimer) clearTimeout(this._inputGateHideTimer);
        if (left > 0) this._inputGateHideTimer = setTimeout(hide, left);
        else hide();
    }

    /**
     * Ask the host to minimise its desktop, the one way out of a gate closed
     * by Windows itself — and of an administrator window that fills the
     * screen in front of an invited player.
     *
     * The button exists because the alternative is a session the viewer can
     * only end: while an elevated window holds the foreground, injection is
     * refused wholesale, so no click and no keystroke of theirs can move the
     * focus off it. The host does not answer this with input either — it asks
     * the shell, which is allowed what we are not (see releaseInputBlock in
     * NativeHost.h). The gate reopens by itself a moment later, over the
     * normal "open" message, so there is nothing to confirm here.
     */
    _releaseInputBlock() {
        const btn = this._inputGateReleaseEl;
        if (btn) {
            btn.disabled = true;
            btn.textContent = t('stream.inputGateReleasing');
        }
        console.warn('[StreamView] Asking the host to minimise its windows (input gate)');
        this._sendToHost({ type: 'unblockinput' });
    }

    _notePeriodicStall(stall) {
        console.warn(
            '[StreamView] Periodic link stall: every ~' +
                Math.round(stall.periodMs) +
                'ms over ' +
                stall.events +
                ' events',
        );
        if (this._stallNoticeShown || !IS_APPLE) return;
        try {
            if (localStorage.getItem('mw_awdl_notice') === 'off') return;
        } catch (e) {}
        this._stallNoticeShown = true;
        this._showNoticePopin({
            title: t('stream.periodicStallTitle'),
            body: t('stream.periodicStallWarning', { period: Math.round(stall.periodMs) }),
            muteKey: 'mw_awdl_notice',
        });
    }

    /**
     * A seat on a MultiSeat host hands input rights out per device, and gives
     * them to the first device that pairs — every one after that gets the
     * picture and nothing else, silently. There is no way to ask the seat which
     * side of that line this device is on, so say it once, up front, and let
     * the user silence it for good.
     */
    async _maybeShowMultiSeatInputNotice() {
        if (this._standby || this.host?.backendType !== 'multiseat') return;
        const uuid = this.host.uuid || '';
        if (multiSeatNoticeShown.has(uuid)) return;
        const muteKey = multiSeatMuteKey(uuid);
        try {
            if (localStorage.getItem(muteKey) === 'off') return;
        } catch (e) {}
        // Latch before the await below: a quality change can render its own
        // first frame while the seat list is still in flight.
        multiSeatNoticeShown.add(uuid);

        const urls = await this._seatWebUiUrls();
        this._showNoticePopin({
            title: t('stream.multiSeatInputTitle'),
            body: t('stream.multiSeatInputBody'),
            note: urls.length
                ? t('stream.multiSeatInputWhere', { url: urls.join(', ') })
                : t('stream.multiSeatInputWhereUnknown'),
            muteKey,
        });
    }

    /**
     * Where to go and grant those rights: a seat's Apollo web interface, which
     * listens on the seat's stream port plus one, over https.
     *
     * Narrowed to the seat that is streaming when exactly one is — that one is
     * this session. Otherwise every seat is listed, because naming the wrong
     * seat is worse than naming them all. Empty if the host cannot say, and the
     * notice then describes the address rather than printing it.
     */
    async _seatWebUiUrls() {
        try {
            const { seats } = await BackendClient.getHostSeats(this.host.uuid);
            let list = (seats || []).filter((s) => s.address && s.httpPort);
            const busy = list.filter((s) => s.busy);
            if (busy.length === 1) list = busy;
            return list.map((s) => `https://${s.address}:${s.httpPort + 1}`);
        } catch (e) {
            console.warn('[StreamView] no seat list for the input notice:', e.message);
            return [];
        }
    }

    /**
     * Surface advice as a modal popin, not a toast. These notices can fire
     * mid-game, where a toast is unreachable: gaming mode holds a pointer lock
     * on the canvas, so the OS cursor is captured and can never land on the
     * toast's button. The share popin is clickable during a stream for a
     * different reason — it only ever opens from a header click, i.e. from an
     * already-unlocked state — so we reuse its overlay AND release the lock
     * ourselves here, which is the one thing the share flow gets for free.
     *
     * `.share-popin-overlay` also earns keyboard handling: isLocalKeyboardTarget
     * matches it, so Escape and any typing go to the page, not the host.
     *
     * `muteKey` is the localStorage flag the "don't show again" button sets;
     * checking it is the caller's job, since only the caller knows whether the
     * notice is worth computing at all. `note` is an optional second paragraph,
     * for the part of the advice that depends on what the host answered.
     */
    _showNoticePopin({ title, body, note, muteKey }) {
        if (this._stallPopinOverlay) return;
        // Free the cursor so the dialog is actually reachable (see above).
        if (document.pointerLockElement) document.exitPointerLock();

        const overlay = document.createElement('div');
        overlay.className = 'share-popin-overlay';
        overlay.innerHTML = `
            <div class="share-popin" role="dialog" aria-modal="true">
                <h3>${escapeHtml(title)}</h3>
                <p class="share-exit-body">${escapeHtml(body)}</p>
                ${note ? `<p class="share-exit-body">${escapeHtml(note)}</p>` : ''}
                <div class="share-popin-actions share-popin-actions-split">
                    <button class="btn btn-secondary share-stall-mute" type="button">${escapeHtml(t('stream.periodicStallDismiss'))}</button>
                    <button class="btn share-stall-ok" type="button">${escapeHtml(t('stream.periodicStallOk'))}</button>
                </div>
            </div>
        `;
        (this._rootEl || document.body).appendChild(overlay);
        this._stallPopinOverlay = overlay;

        const close = () => {
            if (!this._stallPopinOverlay) return;
            this._stallPopinOverlay.remove();
            this._stallPopinOverlay = null;
            document.removeEventListener('keydown', onKey, true);
        };
        // Capture: the stream's own Escape handling must not see this one.
        const onKey = (e) => {
            if (e.key !== 'Escape') return;
            e.preventDefault();
            e.stopPropagation();
            close();
        };
        document.addEventListener('keydown', onKey, true);

        overlay.addEventListener('click', (e) => {
            if (e.target === overlay) close();
        });
        overlay.querySelector('.share-stall-ok').addEventListener('click', close);
        overlay.querySelector('.share-stall-mute').addEventListener('click', () => {
            try {
                localStorage.setItem(muteKey, 'off');
            } catch (e) {}
            close();
        });
    }

    /**
     * Process a single video frame (deliver to NAL parser / decoder).
     * Called in monotonically-increasing frameId order. `zones`: MWSR's zones
     * from the native host's side block (stream/MwsrZoneBlock.js), or null.
     */
    _processVideoFrame(data, isKeyframe, backendTs, arrivalAbs = 0, zones = null) {
        if (!this._firstFrameProcessed) {
            this._firstFrameProcessed = true;
            console.log(
                '[StreamView] First video frame: isKeyframe=' + isKeyframe,
                'size=' + data.length + ' codec=' + this.videoCodec,
            );
        }

        // Worker mode: hand the frame to the OffscreenCanvas worker for decode
        // + render. Transfer a fresh copy of the frame bytes (zero further copy)
        // so the buffer ownership moves to the worker without aliasing.
        if (this._useWorker) {
            if (this._videoWorker) {
                // Transfer the frame buffer to the worker (zero-copy). Reassembled
                // frames are standalone Uint8Arrays (byteOffset 0, full buffer), so
                // we can hand over data.buffer directly; otherwise copy the view.
                // The caller does not touch the bytes after this point.
                let buf;
                if (data.byteOffset === 0 && data.byteLength === data.buffer.byteLength) {
                    buf = data.buffer;
                } else {
                    buf = data.buffer.slice(data.byteOffset, data.byteOffset + data.byteLength);
                }
                this._videoWorker.postMessage(
                    { type: 'frame', data: buf, isKeyframe, backendTs, arrivalAbs, zones },
                    [buf],
                );
            }
            return;
        }

        // Arrival cadence + encoded size at the pipeline entry (worker mode
        // measures its own, past the postMessage hop): distinguishes "the host
        // now sends 60fps of heavy frames" from "the browser slowed down" when
        // the latency legs inflate together.
        this._diag.noteArrival(data.length);

        // AV1 pipeline: no NAL units, no SPS/PPS, no Annex B start codes.
        // OBUs are passed directly to the decoder.
        if (this.videoCodec === CODEC_AV1) {
            this.handleAv1Frame(data, isKeyframe, backendTs, arrivalAbs, zones);
            return;
        }

        // --- H.264 / HEVC pipeline ---

        // New parameter sets at a keyframe: the host changed the picture size
        // (or profile) mid-stream. The decoder holds the old sets as its
        // description and the chunks have theirs stripped, so it would decode
        // this keyframe against the wrong size — green blocks. Re-read the sets
        // from this keyframe and configure again; the keyframe waits in
        // pendingFrames until the new configuration is in (decodeFrame buffers
        // while decoderConfigured is false).
        //
        // configure() on the running decoder, no new decoder and no extra
        // keyframe: a resize comes from a host short of CPU, the moment a
        // keyframe costs it most. The green the reporter of issue #15 saw after
        // "reconfiguring" was in the stream itself — the host encoded an empty
        // picture after its own rebuild (fixed there, 15/09/2026) — and this
        // path decodes cleanly on AMD VA-API, Intel VA-API and Windows alike.
        if (isKeyframe && this.decoderConfigured && this.nalParser.changedBy(data)) {
            console.log(
                '[StreamView] Parameter sets changed at a keyframe — reconfiguring decoder',
            );
            this.nalParser.reset();
            this.nalParser.feed(data);
            this.decoderConfigured = false;
            this.decoderConfiguring = false;
            this.configureDecoder();
        }

        // Extract SPS/PPS from the first keyframe if not done yet
        if (!this.nalParser.isReady()) {
            if (isKeyframe) {
                // If we requested an IDR, clear stale pending frames that reference
                // the old (lost) IDR. They would corrupt the decoder if fed with the
                // new SPS/PPS.
                if (this._idrRequested && this.pendingFrames.length > 0) {
                    console.log(
                        '[StreamView] IDR received, clearing ' +
                            this.pendingFrames.length +
                            ' stale pending frames',
                    );
                    this.pendingFrames = [];
                    this._idrRequested = false;
                }

                const ready = this.nalParser.feed(data);
                if (ready) {
                    this.configureDecoder();
                }
            } else {
                // First frame is not a keyframe — this is a problem
                console.warn('[StreamView] First frame is NOT a keyframe! Cannot extract SPS/PPS');

                // Request an IDR if we've buffered too many delta frames without decoder config.
                // Threshold: 30 frames (~0.5s at 60fps) without a keyframe (warn sampled).
                if (this.pendingFrames.length > 30) {
                    if (this.pendingFrames.length % 30 === 0) {
                        console.warn(
                            '[StreamView] No keyframe after ' +
                                this.pendingFrames.length +
                                ' frames, requesting IDR from backend',
                        );
                    }
                    this._requestIdr('no keyframe while buffering');
                }
            }
        }

        // Try to configure decoder if SPS/PPS just became available
        if (!this.decoderConfigured && this.nalParser.isReady()) {
            this.configureDecoder();
        }

        // Submit frame to decoder
        this.decodeFrame(data, isKeyframe, backendTs, arrivalAbs, zones);
    }

    // --- AV1 pipeline ---

    handleAv1Frame(data, isKeyframe, backendTs = 0, arrivalAbs = 0, zones = null) {
        // On first keyframe, extract the Sequence Header OBU for decoder config
        // and immediately configure the decoder.
        if (!this.decoderConfigured && !this.decoderConfiguring) {
            if (isKeyframe) {
                // Discard deltas buffered BEFORE this keyframe: they have no
                // reference and would be submitted first after configure,
                // throwing "Key frame is required" (seen on Safari).
                if (this.pendingFrames.length > 0) {
                    console.log(
                        '[StreamView] AV1: keyframe received, clearing ' +
                            this.pendingFrames.length +
                            ' stale pending frames',
                    );
                    this.pendingFrames = [];
                }
                this._idrRequested = false;

                // Extract the Sequence Header OBU from the first keyframe (may be
                // absent — the decoder is then configured without a description).
                const seqHeader = findSequenceHeader(data);
                this.configureAv1Decoder(seqHeader || undefined);
            } else {
                // Wait for a keyframe before configuring — buffer until then
                if (this.pendingFrames.length < 120) {
                    this.pendingFrames.push({ data, isKeyframe, zones });
                }

                // Request an IDR if we've buffered too many delta frames
                // (warn sampled: 1 line per 30 frames, not one per frame)
                if (this.pendingFrames.length > 30) {
                    if (this.pendingFrames.length % 30 === 0) {
                        console.warn(
                            '[StreamView] AV1: No keyframe after ' +
                                this.pendingFrames.length +
                                ' frames, requesting IDR',
                        );
                    }
                    this._requestIdr('AV1 no keyframe while buffering');
                }
                return;
            }
        }

        // Submit frame to AV1 decoder (no AVCC conversion needed)
        this.decodeAv1Frame(data, isKeyframe, backendTs, arrivalAbs, zones);
    }

    configureAv1Decoder(seqHeaderObu) {
        if (this.decoderConfigured || this.decoderConfiguring) return;
        if (!this.decoder) {
            console.warn('[StreamView] configureAv1Decoder: no decoder, calling setupDecoder()');
            this.setupDecoder();
        }
        this.decoderConfiguring = true;

        let configs = buildAv1DecoderConfigs(seqHeaderObu || null);
        if (this._hdrYuv) {
            // The HDR readback paths read the YUV planes back (copyTo); hardware
            // decoders output opaque frames (format=null) that don't support it.
            // Same forcing as the HEVC/H264 path in configureDecoder().
            configs = configs.map((c) => ({ ...c, hardwareAcceleration: 'prefer-software' }));
        }

        const tryCodecs = (index) => {
            if (index >= configs.length) {
                console.error('[StreamView] All AV1 codec configs rejected');
                // Trigger the codec fallback chain (e.g. AV1 HDR → HEVC SDR)
                // instead of dead-ending on an error screen.
                this._requestCodecFallback();
                return;
            }

            const cfg = configs[index];
            VideoDecoder.isConfigSupported(cfg)
                .then((result) => {
                    if (result.supported) {
                        try {
                            this.decoder.configure(cfg);
                            // Applied again after a queue flush (_flushDecodeQueue).
                            this._activeDecoderCfg = cfg;
                            this.decoderConfigured = true;
                            this.decoderConfiguring = false;
                            console.log(
                                '[StreamView] AV1 VideoDecoder configured: codec=' +
                                    cfg.codec +
                                    ', dequeuing ' +
                                    this.pendingFrames.length +
                                    ' pending frames',
                            );
                            // Drain pending frames using AV1 decoder path (not flushPendingFrames
                            // which calls toAvcc() and corrupts OBU data). The first
                            // submitted chunk MUST be a keyframe — skip leading deltas.
                            while (
                                this.pendingFrames.length > 0 &&
                                !this.pendingFrames[0].isKeyframe
                            ) {
                                this.pendingFrames.shift();
                                this.stats.dropped++;
                            }
                            while (this.pendingFrames.length > 0) {
                                const entry = this.pendingFrames.shift();
                                this.decodeAv1Frame(
                                    entry.data,
                                    entry.isKeyframe,
                                    0,
                                    0,
                                    entry.zones,
                                );
                            }
                        } catch (e) {
                            console.warn(
                                '[StreamView] AV1 applyConfig failed, trying next:',
                                e.message,
                            );
                            tryCodecs(index + 1);
                        }
                    } else {
                        tryCodecs(index + 1);
                    }
                })
                .catch((err) => {
                    console.warn(
                        '[StreamView] AV1 isConfigSupported error for codec=' + cfg.codec + ':',
                        err.message,
                    );
                    tryCodecs(index + 1);
                });
        };

        tryCodecs(0);
    }

    decodeAv1Frame(data, isKeyframe, backendTs = 0, arrivalAbs = 0, zones = null) {
        if (!this.decoderConfigured) {
            // Buffer until decoder is ready (limit to avoid OOM)
            if (this.pendingFrames.length < 120) {
                this.pendingFrames.push({ data, isKeyframe, zones });
            }
            return;
        }

        // Belt-and-suspenders: decoder was nulled during cleanup
        if (!this.decoder) {
            console.warn('[StreamView] decodeAv1Frame: decoder is null, dropping frame');
            return;
        }

        // The brakes H.264 and HEVC have in decodeFrame, which AV1 had none
        // of: a decoder too slow for the stream was fed every picture, and a
        // thousand were waiting after 50 s (stream/DecodeBrake.js). Deltas
        // wait for a keyframe while the reference is lost, as there.
        if (!isKeyframe && !this._referenceValid) {
            this.stats.dropped++;
            this._diag.noteDrop('backpressure');
            // Retry while waiting — the original request may have been lost.
            this._requestIdr('reference invalid');
            return;
        }

        // The decoder's queue, as the other codecs and the worker report it:
        // without it the overlay read an empty queue under an AV1 that had a
        // thousand pictures waiting, and nothing that watches the queue (the
        // enhancer's ladder, the decode-rate governor, Av1Watch) saw it.
        this._diag.noteDecodeQueue(this.decoder.decodeQueueSize);

        const brake = queueBrake({
            isKeyframe,
            queued: this.decoder.decodeQueueSize,
            queueMax: this.DECODE_QUEUE_MAX,
            stallStart: this._queueStallStart,
            now: performance.now(),
            stallMs: this.QUEUE_STALL_MS,
            resetMs: this.QUEUE_RESET_MS,
        });
        this._queueStallStart = brake.stallStart;
        if (brake.verdict === 'reset') {
            console.warn(
                '[StreamView] AV1 decode queue stalled >' +
                    this.QUEUE_RESET_MS +
                    'ms (queueSize=' +
                    this.decoder.decodeQueueSize +
                    ') — resetting decoder',
            );
            this._handleDecoderError(new Error('Decode queue stalled'));
            return;
        }
        if (brake.verdict === 'drop') {
            this.stats.dropped++;
            this._diag.noteDrop('backpressure');
            this._referenceValid = false;
            this._requestIdr('decode queue overflow');
            return;
        }

        const timestamp = this.frameCount * 16667;
        this.frameCount++;

        const type = isKeyframe ? 'key' : 'delta';

        // AV1 data is raw OBUs — no Annex B / AVCC conversion. Temporal
        // Delimiter and Padding OBUs must be stripped: the WebCodecs sample
        // format forbids them and Safari/VideoToolbox rejects the frame.
        const obuData = stripNonEssentialObus(data);

        // A keyframe behind a saturated queue recovers nothing: flush the
        // stale pictures in front of it, when they are worth it (see
        // decodeFrame and DecodeQueuePolicy).
        if (
            isKeyframe &&
            shouldFlushAtKeyframe({
                queued: this.decoder.decodeQueueSize,
                arrivalMs: this._diag.arrivalAvgMs,
                sinceLastFlushMs: performance.now() - this._lastQueueFlushMs,
            })
        ) {
            this._flushDecodeQueue();
        }

        try {
            const chunk = new EncodedVideoChunk({
                type: type,
                timestamp: timestamp,
                duration: 16667,
                data: obuData,
            });
            // AV1 has no backendTs here (synthetic chunk timestamps), so the
            // pacer sees 0 and this path keeps presenting on decode. The
            // frame's stamp (hostTs) still reaches what measures its age: the
            // detection, the content-age probe, the frame log.
            if (this._renderer) this._renderer.noteEncodedFrame(obuData.length, isKeyframe);
            // mwsr's zones from the native host, kept by the chunk's timestamp.
            if (zones && this._renderer && this._renderer.wantsFrameZones)
                this._renderer.noteFrameZones(timestamp, zones);
            this._trackChunkSubmit(timestamp, 0, {
                arrived: arrivalAbs > 0 ? arrivalAbs - performance.timeOrigin : 0,
                bytes: obuData.length,
                key: isKeyframe,
                hostTs: backendTs > 0 ? backendTs : 0,
            });
            if (this._decoderTrail)
                this._decoderTrail.noteDecode(isKeyframe, this.decoder.decodeQueueSize);
            this.decoder.decode(chunk);
            this.stats.received++;
            this._tellDecodeQueue();
            // Keyframe submitted: the reference is valid again, and the
            // saturation clock starts over (as in decodeFrame).
            if (isKeyframe) {
                this._referenceValid = true;
                this._idrRequested = false;
                this._queueStallStart = 0;
            }
        } catch (err) {
            console.error('[StreamView] decodeAv1Frame() error:', err.message, err);
            this.stats.dropped++;
        }
    }

    // =========================================================================
    // Input events
    // =========================================================================

    bindEvents() {
        // Lock keys (Num/Caps/Scroll) are toggles and the Moonlight protocol
        // carries no initial lock state, so the host can't know the client
        // started with e.g. NumLock on. Re-sync once per session on the first
        // real keyboard event (getModifierState requires a KeyboardEvent).
        // Not from a TV remote: it has no lock keys, reads them all off, and
        // its first press would turn the host's NumLock off.
        this._locksSynced = RemoteNav.isActive();
        // Load the physical-key → printed-label map so control combos match the
        // user's layout (AZERTY: KeyA → 'q') instead of the QWERTY position.
        // Chromium-only; Safari/Firefox fall back to e.key/e.code detection.
        this._loadKeyboardLayoutMap();
        // Common events (both modes)
        document.addEventListener('keydown', this._onKeyDown);
        document.addEventListener('keyup', this._onKeyUp);
        document.addEventListener('keypress', this._onKeyPress);
        // Native paste event: the only permission-free way to read the local
        // clipboard (Ctrl/Cmd+V IS the user's consent). See handlePaste().
        document.addEventListener('paste', this._onPaste);
        this._buildKeyField();
        // Any pointer gesture is an opportunity to flush a host-clipboard
        // write that was denied for lack of transient activation.
        document.addEventListener('pointerdown', this._onPointerDownFlush, true);
        this.inputEl.addEventListener('wheel', this._onWheel, { passive: false });
        // Safari on a Mac pinches through its own gesture events, which reach
        // the element although 'ongesturechange' is not in window. On an iPad
        // they are the finger pinch, StreamViewTouch's.
        this._gestureBound = StreamView.listensForGestures();
        if (this._gestureBound) {
            for (const type of StreamView.GESTURE_EVENTS)
                this.inputEl.addEventListener(type, this._onGesture, { passive: false });
        }
        this._bindPointerRaw();
        // After the raw path: the pen takes its raw reports by the same switch.
        this._bindPen();
        this._bindNativeTouch();
        this.streamEl.addEventListener('contextmenu', this._onContextMenu);
        // Touch events (mobile): bound to the WHOLE overlay so the entire
        // screen acts as a laptop trackpad, not just the canvas rectangle.
        this.streamEl.addEventListener('touchstart', this._onTouchStart, { passive: false });
        this.streamEl.addEventListener('touchmove', this._onTouchMove, { passive: false });
        this.streamEl.addEventListener('touchend', this._onTouchEnd, { passive: false });
        this.streamEl.addEventListener('touchcancel', this._onTouchEnd, { passive: false });
        window.addEventListener('beforeunload', this._onBeforeUnload);
        window.addEventListener('pagehide', this._onPageHide);
        window.addEventListener('blur', this._onWindowBlur);
        window.addEventListener('focus', this._onWindowFocus);
        document.addEventListener('visibilitychange', this._onVisibilityChange);
        // All platforms: keep Escape inside the host while in fullscreen.
        document.addEventListener('fullscreenchange', this._onFsChangeLock);

        // Debug mode switched on in Admin after this page loaded (an iPad web
        // app left open for days, 27/10/2026): the console mirror was off, and
        // the archive held no browser line at all. Asked again at each stream.
        void refreshClientLog();
        console.log(
            `[StreamView] Mouse: ${this._gamingMode ? 'gaming' : 'desktop'} mode,` +
                ` pointer lock ${typeof this.inputEl?.requestPointerLock === 'function' ? 'offered' : 'absent'}` +
                ` by this browser${IS_IOS ? ' (iOS/iPadOS' + (navigator.standalone ? ', home-screen app)' : ')') : ''}` +
                (this._lockFreeLook ? ', lock-free look on once the lock is refused' : ''),
        );

        // Mode-specific events
        if (this._gamingMode) {
            this._bindGamingEvents();
        } else {
            this._setupNormalMouse();
        }
    }

    /** True when the visible surface is the <video> element: webrtc-media
     *  (native RTP) or the HDR sink (MediaStreamTrackGenerator). In both cases
     *  the <canvas> is hidden, so coordinate mapping must use the <video>. */
    _videoIsDisplay() {
        return this._transport === 'webrtc-media' || this._useVideoSink;
    }

    /** Active display element used for absolute-coordinate mapping:
     *  the <video> when it is the visible surface, the <canvas> otherwise. */
    _displayEl() {
        return this._videoIsDisplay() ? this.videoEl : this.canvas;
    }

    /** Display surface and its INTRINSIC size, for the AspectProbe. Deliberately
     *  not the element box: object-fit: contain adds client-side bars of its
     *  own, and the probe must only see what the host encoded. */
    getProbeSurface() {
        if (!this._firstFrameRendered) return null;
        const el = this._displayEl();
        if (!el) return null;
        const width = this._videoIsDisplay() ? this.videoEl.videoWidth : this.canvas.width;
        const height = this._videoIsDisplay() ? this.videoEl.videoHeight : this.canvas.height;
        return width > 0 && height > 0 ? { el, width, height } : null;
    }

    /** Displayed media rectangle in client coordinates, accounting for
     *  object-fit: contain (letterbox/pillarbox bars). The <video> element box
     *  fills the whole canvas area, so its real content rect must be derived
     *  from the intrinsic video size; the <canvas> box already matches its
     *  content. Used so the cursor is hidden only over the actual image and
     *  coordinates map to the real picture, not the surrounding black bars. */
    _mediaRect() {
        const el = this._displayEl();
        const [iw, ih] = this._surfaceIntrinsic(el);

        // Serve from cache when nothing that shapes the rect has changed. The
        // getBoundingClientRect() below is a LAYOUT READ, and the renderer
        // rewrites canvas.width/height on every draw — so an uncached read on
        // every mousemove forces a synchronous reflow ~100x/s, delaying the rAF
        // tick that presents the next frame (visible as a climbing RENDER QUEUE
        // under a moving mouse, with the render stage itself flat).
        //
        // The cache key covers what changes the rect without a layout read of
        // its own: the display element (canvas <-> video swap) and the intrinsic
        // size (resolution change), both plain attribute reads. Everything else
        // — element box, zoom/pan transform, scroll, viewport — is invalidated
        // explicitly by _setupMediaRectInvalidation / _applyZoomTransform. The
        // TTL is the backstop for layout shifts nothing observes (a sibling
        // resizing pushes the area down without resizing it): worst case the
        // mapping is stale for one TTL, against 4 reflows/s instead of 100+.
        const c = this._mediaRectCache;
        if (
            c &&
            c.el === el &&
            c.iw === iw &&
            c.ih === ih &&
            performance.now() - c.t < this.MEDIA_RECT_TTL_MS
        ) {
            return c.rect;
        }
        // A picture that turned (a host screen rotated) may bring the header
        // back in a window held upright, or put it away (#83). Later, not from
        // inside a layout read.
        const liesDown = (/** @type {number} */ w, /** @type {number} */ h) =>
            !(w > 0 && h > 0) || w >= h;
        if (c && liesDown(iw, ih) !== liesDown(c.iw, c.ih)) {
            queueMicrotask(() => this._syncWinBar());
        }

        // A new size of picture (the host changed its resolution): its seat
        // above the controller is measured again before the rect is.
        if (c && c.el === el && (c.iw !== iw || c.ih !== ih)) this._seatPictureOnTouchPad?.();
        let rect = this._computeMediaRect(el, iw, ih);
        // A rect with no area maps NOTHING: every position is "outside", so no
        // mouse position ever goes out, while clicks still do — the host
        // pointer sits where it was and every click lands there. Measured on
        // 2026-09-07 from the Debian bench: the surface designated by
        // _displayEl() was a hidden <video> (0×0, no frame), the canvas was
        // the picture, and the host logged 16 events — all clicks, no move.
        // The picture the viewer is looking at is never degenerate, so measure
        // whichever surface actually shows it, and say so once.
        if (!(rect.width > 0) || !(rect.height > 0)) {
            const other = el === this.videoEl ? this.canvas : this.videoEl;
            const [ow, oh] = this._surfaceIntrinsic(other);
            const fallback = other ? this._computeMediaRect(other, ow, oh) : null;
            if (fallback && fallback.width > 0 && fallback.height > 0) {
                if (!this._mediaRectWarned) {
                    this._mediaRectWarned = true;
                    console.warn(
                        '[StreamView] Media rect: ' +
                            (el && el.id) +
                            ' has no area, mapping input on ' +
                            (other && other.id),
                    );
                }
                rect = fallback;
            }
        }
        this._mediaRectCache = { el, iw, ih, rect, t: performance.now() };
        return rect;
    }

    /** Intrinsic size of a display surface, with the decoded frame's own size
     *  as the fallback — a canvas whose control went to a worker reports
     *  300×150 until the first commit, a <video> reports 0×0 before its first
     *  frame (see _pictureWidth for the same reasoning). */
    _surfaceIntrinsic(el) {
        if (!el) return [0, 0];
        let w = el === this.videoEl ? el.videoWidth : el.width;
        let h = el === this.videoEl ? el.videoHeight : el.height;
        if (!(w > 0) || !(h > 0)) {
            const m = /^(\d+)×(\d+)/.exec(this._resolution || '');
            if (m) {
                w = parseInt(m[1], 10);
                h = parseInt(m[2], 10);
            }
        }
        return [w > 0 ? w : 0, h > 0 ? h : 0];
    }

    /** Drop the cached media rect; the next _mediaRect() re-measures. Called
     *  whenever the element box, transform or viewport may have moved. */
    _invalidateMediaRect() {
        this._mediaRectCache = null;
    }

    /** Uncached measurement — the single layout read behind _mediaRect(). */
    _computeMediaRect(el, iw, ih) {
        const r = el.getBoundingClientRect();
        if (!iw || !ih) return r;
        const scale = Math.min(r.width / iw, r.height / ih);
        const w = iw * scale,
            h = ih * scale;
        return {
            left: r.left + (r.width - w) / 2,
            top: r.top + (r.height - h) / 2,
            width: w,
            height: h,
        };
    }

    _bindGamingEvents() {
        document.addEventListener('pointerlockchange', this._onPointerLockChange);
        document.addEventListener('pointerlockerror', this._onPointerLockError);

        // Pre-focus: default cursor until the first move; the first mousemove
        // hides it over the picture (the host cursor tracks the position and is
        // rendered in the video, so showing the local cursor too looks double).
        this.inputEl.style.cursor = 'default';

        // Unified mousemove: absolute tracking when visible (pre-focus),
        // relative movement via pointer lock deltas when focused.
        this._onGamingMouseMove = (e) => {
            if (this._mouseFocused) {
                // Raw mode: every report already went out from _onPointerRaw;
                // this is the same motion summed up, a frame late.
                if (this._rawPointerLive()) return;
                this._sendRelativeMouse(e.movementX, e.movementY);
                this._noteMouseSent(e);
            } else if (
                this._pointerLockRefused &&
                this._lockFreeLook &&
                this._mouseAllowed !== false &&
                this._lookFreeByDeltas(e)
            ) {
                // Lock-free look (iOS, or key mw_lookfree): no lock to be had, so the browser's own
                // motion goes out relative — the game turns as long as the
                // browser reports movement, edge or not. The host's cursor no
                // longer follows the local one: a look mode, not for menus —
                // so only while the host hides its pointer (_lookFreeByDeltas).
                // While the vertical turn sends, the hand's small dy does
                // not: never both on one axis (V3). A larger one stops
                // the turn (_edgeTurnMove) and goes out as it is.
                const dy =
                    this._edgeTurnVertActive() &&
                    Math.abs(e.movementY) <= StreamView.EDGE_TURN_REAL_PX
                        ? 0
                        : e.movementY;
                if (e.movementX || dy) {
                    this._sendRelativeMouse(e.movementX, dy);
                    this._noteMouseSent(e);
                    // The host's pointer moves by deltas again: its reports
                    // place the drawing (_clientCursorHostSaid).
                    this._steeredAbsolute = false;
                    // Where the page draws the host's pointer (a tablet), that
                    // drawing is the only thing to aim with: move it by the
                    // same motion the host was sent (IPADAIM, 15/11/2026).
                    const s = this._mouseSensitivity;
                    this._clientCursorMoved(e.movementX * s, dy * s);
                }
                this._edgeTurnMove(e);
            } else {
                this._stopEdgeTurn();
                this._lastMouseClientX = e.clientX;
                this._lastMouseClientY = e.clientY;
                this._lastClientMoveMs = performance.now();
                const rect = this._mediaRect();
                const rawX = e.clientX - rect.left;
                const rawY = e.clientY - rect.top;
                // Hide the local cursor over the actual picture — the host cursor
                // (which follows this absolute position) is already drawn in the
                // stream, so both showing at once looks like a double cursor.
                // Keep the arrow over the surrounding letterbox bars.
                const inside = rawX >= 0 && rawY >= 0 && rawX <= rect.width && rawY <= rect.height;
                if (!IS_TOUCH_DEVICE) this._applyLocalCursor(inside);
                // Outside the picture (letterbox bars) → don't move the host
                // cursor; nor for a guest who watches without the mouse (P1).
                if (!inside || this._mouseAllowed === false) return;
                const x = Math.round(Math.max(0, Math.min(rawX, rect.width)));
                const y = Math.round(Math.max(0, Math.min(rawY, rect.height)));
                const refW = Math.round(rect.width);
                const refH = Math.round(rect.height);
                this._sendToHost({
                    type: 'mousemove',
                    x,
                    y,
                    referenceWidth: refW,
                    referenceHeight: refH,
                });
                this._noteMouseSent(e);
                // The page-drawn pointer goes where the host's was just put,
                // so lock-free look later starts from the same point.
                if (refW > 0 && refH > 0) this._clientCursorPlacedAt(x / refW, y / refH);
            }
        };
        this.inputEl.addEventListener('mousemove', this._onGamingMouseMove);

        // Click to capture focus: set host cursor at clicked position, then grab pointer.
        this._onGamingClick = (e) => {
            if (this._mouseFocused) return; // Already focused — click handled by mousedown/mouseup
            // The refusal known before any click: this one is still the
            // capture's, kept from the game (P2), and asks once all the same.
            // No absolute move to the clicked point: the host's pointer is
            // already where the deltas or the absolute moves put it.
            if (this._captureClickOwed) {
                e.preventDefault();
                this._captureClickOwed = false;
                this._announceLockRefusal();
                this._lockPointerOnClick();
                return;
            }
            // Refused already: the click went out as a click (mousedown/up).
            // On iOS asking again would only be refused again; elsewhere the
            // refusal may have been a moment's, so this click asks once more.
            if (this._pointerLockRefused) {
                if (!this._lockRefusalFinal) this._lockPointerOnClick();
                return;
            }
            e.preventDefault();
            // A guest who watches without the mouse: the click moves nothing (P1).
            if (this._mouseAllowed === false) return;

            // Send absolute position so the host cursor teleports to the clicked point
            const rect = this._mediaRect();
            const x = Math.round(Math.max(0, Math.min(e.clientX - rect.left, rect.width)));
            const y = Math.round(Math.max(0, Math.min(e.clientY - rect.top, rect.height)));
            const refW = Math.round(rect.width);
            const refH = Math.round(rect.height);
            this._sendToHost({
                type: 'mousemove',
                x,
                y,
                referenceWidth: refW,
                referenceHeight: refH,
            });
            if (refW > 0 && refH > 0) this._clientCursorPlacedAt(x / refW, y / refH);
            this._lockPointerOnClick();
        };
        this.inputEl.addEventListener('click', this._onGamingClick);

        // Mouse button events: only send when focused (pre-focus click only
        // captures), or once the browser has refused the lock for good.
        // The capture's click is the game's neither down nor up.
        this._onGamingMouseDown = (e) => {
            if (this._mouseFocused) {
                this.handleMouseDown(e);
            } else if (this._captureClickOwed) {
                this._captureDownKept = true;
            } else if (this._pointerLockRefused && this._mouseAllowed !== false) {
                this.handleMouseDown(e);
            }
        };
        this._onGamingMouseUp = (e) => {
            if (this._mouseFocused) {
                this.handleMouseUp(e);
            } else if (this._captureDownKept) {
                this._captureDownKept = false;
            } else if (this._pointerLockRefused && this._mouseAllowed !== false) {
                this.handleMouseUp(e);
            }
        };
        this.inputEl.addEventListener('mousedown', this._onGamingMouseDown);
        this.inputEl.addEventListener('mouseup', this._onGamingMouseUp);
        this._lockRefusalKnown();
    }

    /**
     * Where the lock is never granted (_lockRefusalFinal), say so as gaming
     * mode starts rather than at the first click (IPADPRE = A): the moves go
     * out as lock-free look from the first one, and the edge turns work
     * before any click. The first click stays the capture's (_onGamingClick).
     * A guest without the mouse is not refused anything: nothing was asked.
     */
    _lockRefusalKnown() {
        if (!this._lockRefusalFinal || !this._gamingMode || this.pointerLocked) return;
        if (this._mouseAllowed === false || this._pointerLockRefused) return;
        this._pointerLockRefused = true;
        this._captureClickOwed = true;
        this._captureDownKept = false;
        console.log(
            '[StreamView] Mouse: pointer lock never granted here — lock-free from the start',
        );
    }

    /** Hide the local arrow cursor when a client point sits over the streamed
     *  picture, show it over the letterbox bars. Shared by mousemove, mouseenter
     *  and the window-focus refresh so the decision is always consistent. */
    _updateLocalCursor(clientX, clientY) {
        if (IS_TOUCH_DEVICE || !this.inputEl) return;
        if (typeof clientX !== 'number' || typeof clientY !== 'number') return;
        const rect = this._mediaRect();
        const rawX = clientX - rect.left;
        const rawY = clientY - rect.top;
        const inside = rawX >= 0 && rawY >= 0 && rawX <= rect.width && rawY <= rect.height;
        this._applyLocalCursor(inside);
    }

    /**
     * Write the cursor for a point that is (or is not) over the picture.
     *
     * The single place that writes it, so the anti-dedupe trick below covers
     * every path — mousemove, mouseenter, and the focus refresh.
     *
     * Chrome remembers the cursor it last APPLIED and ignores a write of that
     * same value, and it applies nothing at all while the tab is in the
     * background. Both together are the double cursor after a tab switch: the
     * hide written while the page was hidden never reached the OS pointer, the
     * property nonetheless holds 'none', and every mousemove afterwards writes
     * 'none' again — a no-op. The arrow stays on screen over the host's own
     * pointer until the session is reloaded.
     *
     * So the hidden pointer has two spellings that both hide it (see
     * _hiddenCursor), and coming back to the tab arms a flip. The flip is spent
     * on the first write that happens with the window really focused, which
     * makes that write a genuine value change whenever it lands — the rAF right
     * after the return if focus is already back, the first mousemove otherwise.
     */
    _applyLocalCursor(inside) {
        if (!this.inputEl) return;
        if (this._cursorForcePending && document.hasFocus()) {
            this._cursorForcePending = false;
            this._hideCursorAlt = !this._hideCursorAlt;
        }
        this.inputEl.style.cursor = inside ? this._pictureCursor() : 'default';
    }

    /**
     * A hidden pointer, in whichever of its two spellings is current.
     *
     * `none` and a fully transparent 1×1 bitmap are the same thing on screen
     * and different strings to the style engine — which is the whole point, see
     * _applyLocalCursor. The bitmap is drawn rather than pasted in as base64 so
     * it is transparent by construction: a blank canvas has no pixels set.
     */
    _hiddenCursor() {
        if (!this._hideCursorAlt) return 'none';
        if (!this._hiddenCursorAltCss) {
            try {
                const c = document.createElement('canvas');
                c.width = 1;
                c.height = 1;
                this._hiddenCursorAltCss = `url(${c.toDataURL('image/png')}) 0 0, none`;
            } catch {
                // No canvas, no second spelling: the ordinary keyword still
                // hides the pointer, it just cannot force the transition.
                this._hiddenCursorAltCss = 'none';
            }
        }
        return this._hiddenCursorAltCss;
    }

    /**
     * What the cursor should look like over the streamed picture.
     *
     * Two possible worlds. When the host burns the pointer into the frame — a
     * remote GameStream host, or a gaming-mode session — showing ours too would
     * be a double cursor, so ours is hidden. When the host hands us the shape
     * instead, we draw it: the OS composites it at the display's refresh rate,
     * so it never stutters with the video and costs the stream nothing.
     *
     * The `none` fallback after the url() matters: if the image ever fails to
     * decode, the browser falls back to the next entry, and `none` keeps the
     * double cursor from coming back.
     */
    _pictureCursor() {
        // A mouse that reaches nothing: the viewer's own arrow is the only
        // pointer that is theirs.
        if (!this._mouseAllowed) return 'default';
        // The host is drawing it into the frame — showing ours too would be a
        // double cursor.
        if (!this._hostDrawsCursor) return this._hiddenCursor();
        // The host says there is no pointer on that display, or a game hid it.
        if (!this._hostCursorVisible) return this._hiddenCursor();
        // The viewer's own pointer, restyled to match what the host is showing.
        // Only when the host could NAME the shape: an application's own artwork
        // has no keyword, and there the bitmap below is the only faithful
        // answer. See CURSOR_USES_CLIENT_STYLE.
        // A drag keeps the pointer it started with.
        //
        // Dragging is exactly where the host is least likely to have a name for
        // what it shows: dropping a file, pulling a selection, resizing inside a
        // canvas — the application draws its own artwork, `kind` comes back
        // empty, and the bitmap below would take over. The pointer would swap to
        // the host's foreign arrow at the moment the viewer is aiming with it,
        // then swap back on release. Whatever was showing when the button went
        // down stays until it comes back up.
        //
        // Only in client-style mode: with the host's bitmap the shape changing
        // mid-drag is the host telling the truth, and worth seeing.
        if (CURSOR_USES_CLIENT_STYLE && this._dragCursor && this._heldMouseButtons.size)
            return this._dragCursor;

        if (CURSOR_USES_CLIENT_STYLE && this._hostCursorKind) return this._hostCursorKind;

        // There is one, but Desktop Duplication has not shown us its shape yet
        // — it only hands one over when the shape CHANGES, so a session can
        // start knowing the pointer is there and not what it looks like. An
        // ordinary arrow is right far more often than nothing at all, and the
        // real shape replaces it the moment the host sees one.
        if (!this._hostCursorPng) return 'default';
        return this._scaledCursorCss();
    }

    /**
     * The host's pointer bitmap as a CSS cursor, sized to match the picture.
     *
     * A 1440p desktop shown in a 1080p window is drawn at two thirds — every
     * window, every letter and every icon on it. The pointer is the one thing
     * that would not be: it arrives as a bitmap in HOST pixels and the browser
     * draws it at that size, so it comes out half again too big for what it is
     * pointing at, and the gap grows with the mismatch.
     *
     * So it is rebuilt at the same ratio the picture is drawn at, hotspot
     * included — the hotspot is in pixels of the image it belongs to, so a
     * resized bitmap with the original hotspot would aim off-centre.
     *
     * Only the bitmap can be resized. In client-style mode the browser draws the
     * viewer's own system pointer, whose size belongs to the viewer's OS and
     * their accessibility settings; CSS has no way to scale it, and overriding
     * it would be the wrong answer even if it did.
     */
    _scaledCursorCss() {
        const png = this._hostCursorPng;
        const [hx, hy] = this._hostCursorHotspot;
        const raw = `url(data:image/png;base64,${png}) ${hx} ${hy}, default`;

        const scale = this._pictureScale();
        const built = this._scaledCursor;
        if (built && built.png === png && built.scale === scale) return built.css;

        // Building decodes the image, which is asynchronous. Until it lands,
        // anything already built for this same bitmap is closer than nothing —
        // a slightly stale size beats the pointer jumping to full size on every
        // window resize.
        this._buildScaledCursor(png, hx, hy, scale);
        return built && built.png === png ? built.css : raw;
    }

    /**
     * The picture's own width, in the host's pixels.
     *
     * NOT `canvas.width`. The WebGPU renderer sizes its backing store to the
     * OUTPUT box — the CSS area × devicePixelRatio × the zoom step — so that
     * field follows the window, not the host. Measuring the window against
     * itself gives a constant (1 on an ordinary screen, ½ on a Retina one),
     * which is why the pointer used to keep whatever size it was born at
     * however the window was resized, and why changing the host's resolution
     * did nothing either.
     *
     * `_resolution` is the decoded frame's own size, maintained on every
     * transport (worker stats, video element, inbound-rtp), so it says what the
     * host actually sent. The element's intrinsic size comes first where the
     * element IS the picture — it is the same number, without the parse — and
     * `canvas.width` stays as a last resort for the Canvas2D renderer, which
     * does size its backing to the frame.
     *
     * Before the first frame there is no answer, and 0 says so. The canvas is
     * NOT a fallback there: its control has been handed to the worker, so until
     * the worker commits a frame the element still reports the 300×150 every
     * canvas is born with. Measured against a full-width window that reads as a
     * picture drawn five times its own size — and the pointer, the one thing
     * sized from this ratio, came out at the browser's 128 px ceiling. The host
     * sends its shape as soon as the session opens, which is exactly this
     * window: a stream started without touching the mouse showed a giant
     * pointer until the first move rebuilt it.
     */
    _pictureWidth() {
        if (this._videoIsDisplay()) {
            const vw = (this.videoEl && this.videoEl.videoWidth) || 0;
            if (vw > 0) return vw;
        }
        const m = /^(\d+)×/.exec(this._resolution || '');
        if (m) {
            const w = parseInt(m[1], 10);
            if (w > 0) return w;
        }
        if (!this._firstFrameRendered) return 0;
        return (this.canvas && this.canvas.width) || 0;
    }

    /**
     * How much smaller (or larger) than the host's own pixels the pointer must
     * be drawn.
     *
     * Two ratios, not one, because there are two scalings between the desktop
     * the pointer was captured on and the pixels it ends up occupying:
     *
     *   desktop → frame   the host's converter, when the client asked for a
     *                     resolution the host is not running at. The bitmap
     *                     arrives in DESKTOP pixels, so this one is invisible
     *                     from here and the host has to say it (`scale` on the
     *                     cursor message). It also moves mid-session: changing
     *                     the host's display mode resizes the desktop while the
     *                     frame stays where it was negotiated, which is exactly
     *                     the case where the pointer looked stuck at its old
     *                     size while everything around it rescaled.
     *   frame → window    object-fit, measured here.
     *
     * Rounded to 5% steps so a drag-resize does not rebuild the bitmap on every
     * frame.
     */
    _pictureScale() {
        const iw = this._pictureWidth();
        if (!iw) return 1;
        const rect = this._mediaRect();
        if (!rect || !(rect.width > 0)) return 1;
        const host = this._hostCursorScale > 0 ? this._hostCursorScale : 1;
        const scale = (rect.width / iw) * host;
        if (!isFinite(scale) || !(scale > 0)) return 1;
        return Math.max(0.25, Math.min(4, Math.round(scale * 20) / 20));
    }

    /**
     * How wide the host should draw its pointer, in FRAME pixels — 0 for "the
     * size it has on the desktop".
     *
     * Frame pixels because that is the only unit the two sides share. We are the
     * only one who knows how large the picture ends up in front of the viewer:
     * the window, the pinch zoom, the orientation, the soft keyboard eating half
     * the screen. The host is the only one who knows how many pixels its pointer
     * actually covers — which is not 32 on a scaled display, and not 32 for a
     * viewer who set a large cursor. So we convert the size we want on the glass
     * into the frame's own pixels, and the host works out the rest (see
     * Session::setCompositeCursor).
     *
     * Zoom falls out of this for free, which is what makes it worth doing here
     * rather than picking a magnification: as the picture is zoomed in, the same
     * CSS target buys fewer and fewer frame pixels, the request drops below what
     * the pointer already measures, and the host stops magnifying. The pointer
     * grows back to its true size as the viewer gets closer, without a step.
     *
     * Quantized: a pinch would otherwise send a message per frame, each one
     * asking the host to redraw a picture that has not otherwise changed.
     */
    _compositeCursorPx() {
        if (!IS_MOBILE) return 0;
        const frameW = this._pictureWidth();
        if (!frameW) return 0;
        const rect = this._mediaRect();
        if (!rect || !(rect.width > 0)) return 0;
        const px = (PHONE_CURSOR_CSS_PX * frameW) / rect.width;
        if (!isFinite(px) || !(px > 0)) return 0;
        return Math.round(px / 4) * 4;
    }

    /** Redraw the host's pointer at `scale` and keep the result. Asynchronous:
     *  decoding is, and the caller has already returned something usable. */
    _buildScaledCursor(png, hx, hy, scale) {
        const key = png + '@' + scale;
        if (this._scaledCursorPending === key) return;
        this._scaledCursorPending = key;

        const img = new Image();
        img.onload = () => {
            if (this._scaledCursorPending !== key) return; // a newer shape won
            this._scaledCursorPending = null;
            this._scaledCursor = { png, scale, css: this._drawCursor(img, png, hx, hy, scale) };
            this._applyHostCursor();
        };
        img.onerror = () => {
            if (this._scaledCursorPending === key) this._scaledCursorPending = null;
        };
        img.src = `data:image/png;base64,${png}`;
    }

    /** The canvas half of _buildScaledCursor. Returns a CSS cursor value, and
     *  falls back to the untouched bitmap whenever resizing cannot help. */
    _drawCursor(img, png, hx, hy, scale) {
        const raw = `url(data:image/png;base64,${png}) ${hx} ${hy}, default`;
        const iw = img.width,
            ih = img.height;
        if (!(iw > 0) || !(ih > 0)) return raw;

        // Browsers refuse a cursor larger than 128 px and silently draw nothing
        // — worse than a slightly oversized pointer.
        const MAX = 128;
        const capped = Math.min(scale, MAX / Math.max(iw, ih));
        const w = Math.round(iw * capped),
            h = Math.round(ih * capped);
        if (!(w > 0) || !(h > 0) || (w === iw && h === ih)) return raw;

        try {
            const c = document.createElement('canvas');
            c.width = w;
            c.height = h;
            const ctx = c.getContext('2d');
            ctx.imageSmoothingEnabled = true;
            ctx.imageSmoothingQuality = 'high';
            ctx.drawImage(img, 0, 0, w, h);
            // Clamped inside the image: a hotspot on or past the edge makes the
            // browser drop the cursor entirely.
            const sx = Math.max(0, Math.min(w - 1, Math.round(hx * capped)));
            const sy = Math.max(0, Math.min(h - 1, Math.round(hy * capped)));
            return `url(${c.toDataURL('image/png')}) ${sx} ${sy}, default`;
        } catch {
            return raw;
        }
    }

    /**
     * Re-apply the picture cursor after the host sent a new shape.
     *
     * Only where the cursor is ours to set: over the picture. The letterbox
     * bars keep the ordinary arrow, and a locked pointer has no visible cursor
     * at all — so the last known pointer position decides, exactly as it does
     * for the show/hide rule itself.
     */
    _applyHostCursor() {
        if (IS_TOUCH_DEVICE || !this.inputEl || this.pointerLocked) return;
        this._updateLocalCursor(this._lastMouseClientX, this._lastMouseClientY);
    }

    /** Whether the viewer's own pointer has moved recently enough that what the
     *  host is reporting about ITS pointer is an answer to that move. */
    _clientPointerFresh() {
        return performance.now() - this._lastClientMoveMs < CLIENT_POINTER_FRESH_MS;
    }

    /**
     * Tell the host who draws the mouse pointer, and how big.
     *
     * Two things force the host to draw it. Pointer lock, because while it holds
     * the browser has taken the viewer's real pointer away and no CSS cursor can
     * be shown — so the only pointer that can exist is one burned into the
     * frame. And a touch screen, for the same reason arrived at from the other
     * end: there is no pointer device, `cursor` styles nothing, and a
     * client-drawn pointer is simply no pointer at all. That is why the phone
     * and the tablet had none.
     *
     * Not IS_TOUCH_DEVICE: a touchscreen laptop has a real mouse and a real
     * pointer, and handing its cursor back to the host would trade a pointer
     * that moves at the viewer's refresh rate for one that moves at the
     * stream's.
     *
     * Unless the touch screen draws an image of the pointer for itself, moved
     * from the finger — MOBILE_CURSOR_CLIENT_DRAWN — which gives it exactly what
     * the desktop has: a pointer that moves at the viewer's rate, with the host
     * only ever naming the shape (and, there, correcting the position).
     *
     * Everywhere else — desktop mode, and gaming mode before the first click —
     * we draw it ourselves and should.
     */
    _sendCursorMode() {
        const composite =
            !!this.pointerLocked || (IS_MOBILE_OR_TABLET && !MOBILE_CURSOR_CLIENT_DRAWN);
        const cursorPx = composite ? this._compositeCursorPx() : 0;
        if (composite === this._sentCursorComposite && cursorPx === this._sentCursorPx) {
            this._syncHostPointer();
            return;
        }
        // Only the transition into compositing invalidates what we hold; a size
        // change is the same host drawing the same pointer.
        const taken = composite && this._sentCursorComposite !== true;
        this._sentCursorComposite = composite;
        this._sentCursorPx = cursorPx;
        this._sendToHost({ type: 'cursormode', composite, cursorPx });
        // Whatever the host was showing is about to stop being true.
        if (taken) {
            this._hostDrawsCursor = false;
            this._hostCursorVisible = false;
            this._hostCursorPng = null;
            this._hostCursorKind = '';
            this._hostCursorHotspot = [0, 0];
            this._hostCursorScale = 1;
            this._dragCursor = null;
            this._scaledCursor = null;
            this._scaledCursorPending = null;
            this._clientCursorPos = null;
            this._clientCursorImg = null;
        }
        this._placeClientCursor();
        // After the mode, on the same channel: a host that takes the pointer
        // into its picture has stopped reporting it before it hears this.
        this._syncHostPointer();
    }

    // ── The pointer a touch screen draws for itself ──────────────────────────
    //
    // See MOBILE_CURSOR_CLIENT_DRAWN. Two inputs, one drawing: the shape the
    // host named (the `cursor` message, as on a desktop) and the finger's own
    // moves — applied the instant they are sent, which is what makes the
    // pointer feel attached to the finger. The host's position reports
    // (`cursorpos`) place the pointer once, at the start, and are otherwise
    // ignored: see _clientCursorHostSaid.

    /** Whether this view draws the pointer itself, right now. */
    _clientCursorActive() {
        // Not for a viewer without the mouse: the finger moves nothing on the
        // host, and the pointer drawn is the host's, where the host has it
        // (_placeHostPointer).
        return (
            MOBILE_CURSOR_CLIENT_DRAWN &&
            IS_MOBILE_OR_TABLET &&
            !this.pointerLocked &&
            this._mouseAllowed !== false
        );
    }

    /** Frame height, the way _pictureWidth gives the width. */
    _pictureHeight() {
        if (this._videoIsDisplay()) {
            const vh = (this.videoEl && this.videoEl.videoHeight) || 0;
            if (vh > 0) return vh;
        }
        const m = /^\d+×(\d+)/.exec(this._resolution || '');
        if (m) {
            const h = parseInt(m[1], 10);
            if (h > 0) return h;
        }
        if (!this._firstFrameRendered) return 0;
        return (this.canvas && this.canvas.height) || 0;
    }

    /** The host sent a shape (or "no shape yet"): decode it for the drawing. */
    _clientCursorShapeChanged() {
        if (!this._clientCursorActive() || !this._clientCursorEl) return;
        // The host has handed the pointer over: its position should follow
        // shortly. If it never does (an older host), start from the middle.
        if (!this._clientCursorPos && !this._clientCursorSeedTimer) {
            this._clientCursorSeedTimer = setTimeout(() => {
                this._clientCursorSeedTimer = null;
                if (this._clientCursorPos || !this._clientCursorActive()) return;
                const fw = this._pictureWidth(),
                    fh = this._pictureHeight();
                if (!(fw > 0) || !(fh > 0)) return;
                console.log('[StreamView] Client cursor: no position from the host, seeding it');
                this._clientCursorPos = { x: fw / 2, y: fh / 2 };
                this._placeClientCursor();
            }, CLIENT_CURSOR_SEED_MS);
        }
        const png = this._hostCursorPng;
        if (!png) {
            this._clientCursorImg = null;
            this._placeClientCursor();
            return;
        }
        if (this._clientCursorImg && this._clientCursorImg.png === png) return;
        const img = new Image();
        img.onload = () => {
            if (this._hostCursorPng !== png) return; // a newer shape won
            const [inkW, inkH] = this._inkExtent(img);
            this._clientCursorImg = { png, w: img.width, h: img.height, inkW, inkH };
            this._placeClientCursor();
        };
        img.src = 'data:image/png;base64,' + png;
    }

    /**
     * How many columns and rows of the bitmap actually hold ink — the host's
     * own inkWidth/inkHeight, measured here because the shape message does not
     * carry them. Windows pads an arrow into a 32-pixel canvas; sizing on the
     * canvas would size on the padding. Falls back to the bitmap when the
     * pixels cannot be read.
     */
    _inkExtent(img) {
        try {
            const c = document.createElement('canvas');
            c.width = img.width;
            c.height = img.height;
            const ctx = c.getContext('2d');
            ctx.drawImage(img, 0, 0);
            const data = ctx.getImageData(0, 0, c.width, c.height).data;
            let maxX = -1,
                maxY = -1;
            for (let y = 0; y < c.height; y++) {
                for (let x = 0; x < c.width; x++) {
                    if (data[(y * c.width + x) * 4 + 3] > 0) {
                        if (x > maxX) maxX = x;
                        if (y > maxY) maxY = y;
                    }
                }
            }
            if (maxX >= 0) return [maxX + 1, maxY + 1];
        } catch {
            /* unreadable: the bitmap will do */
        }
        return [img.width, img.height];
    }

    /**
     * What to multiply the bitmap by to draw it on the glass.
     *
     * The natural size first — host desktop pixels through the frame and the
     * window, as _pictureScale does for the desktop cursor. Then, on a phone,
     * the same magnification the host would have applied when compositing:
     * enough for the longer side of the ink to reach PHONE_CURSOR_CSS_PX, never
     * below natural size, never past the point where a stretched bitmap stops
     * looking like a pointer. Zoom walks it back down on its own, exactly as it
     * does on the host — see _compositeCursorPx.
     */
    _clientCursorCssScale(img = this._clientCursorImg) {
        const natural = this._pictureScale();
        if (!IS_MOBILE || !img) return natural;
        const ink = Math.max(img.inkW, img.inkH);
        if (!(ink > 0)) return natural;
        const magnify = PHONE_CURSOR_CSS_PX / (ink * natural);
        if (!isFinite(magnify) || !(magnify > 1)) return natural;
        return natural * Math.min(2.5, magnify);
    }

    /** Whether the finger steers the pointer we draw — which needs a place to
     *  steer it from. Before the host's first word (or the seed) the relative
     *  path carries on. */
    _clientCursorSteers() {
        return this._clientCursorActive() && !!this._clientCursorPos;
    }

    /**
     * The finger moved by (cssDx, cssDy) CSS pixels: move the pointer we draw
     * and put the host's exactly there.
     *
     * Absolute, not relative, on purpose. A delta is handed to the host's OS,
     * which applies its own acceleration and clamps at its own edges, so the
     * host's pointer ends up somewhere other than the one drawn here — and a
     * tap then clicks where the host's is, not where the viewer sees it. A
     * position in the picture's own pixels lands on the host at the same
     * point in the picture, zoomed or not, and the drawing IS the pointer.
     *
     * `sens` is the trackpad sensitivity (finger CSS px → host desktop px),
     * as on the relative path; the acceleration is ours, from finger speed.
     */
    _clientCursorSteer(cssDx, cssDy, sens) {
        const p = this._clientCursorPos;
        if (!p) return;
        const fw = this._pictureWidth(),
            fh = this._pictureHeight();
        if (!(fw > 0) || !(fh > 0)) return;
        const now = performance.now();
        const dt = this._clientCursorSteerAt ? now - this._clientCursorSteerAt : 0;
        this._clientCursorSteerAt = now;
        // Speed over this event, ignoring a stale first event of a gesture.
        let gain = 1;
        if (dt > 0 && dt < 100) {
            const v = Math.hypot(cssDx, cssDy) / Math.max(dt, 4);
            gain =
                1 + (CLIENT_CURSOR_ACCEL_MAX - 1) * (1 - Math.exp(-v / CLIENT_CURSOR_ACCEL_SPEED));
        }
        // Host desktop pixels to frame pixels, as everywhere else.
        const s = this._hostCursorScale > 0 ? this._hostCursorScale : 1;
        p.x = Math.max(0, Math.min(fw - 1, p.x + cssDx * sens * gain * s));
        p.y = Math.max(0, Math.min(fh - 1, p.y + cssDy * sens * gain * s));
        // The host's pointer is put exactly here: until the mouse sends deltas
        // again, a report of its position can only be late (IPADJUMPFIX).
        this._steeredAbsolute = true;
        this.webrtc.send({
            type: 'mousemove',
            x: Math.round(p.x),
            y: Math.round(p.y),
            referenceWidth: Math.round(fw),
            referenceHeight: Math.round(fh),
        });
        this._placeClientCursor();
    }

    /** The finger moved the pointer by (dx, dy) host desktop pixels. */
    _clientCursorMoved(dx, dy) {
        if (!this._clientCursorActive() || !this._clientCursorPos) return;
        const s = this._hostCursorScale > 0 ? this._hostCursorScale : 1;
        const fw = this._pictureWidth(),
            fh = this._pictureHeight();
        const p = this._clientCursorPos;
        p.x = Math.max(0, Math.min(fw > 0 ? fw - 1 : p.x, p.x + dx * s));
        p.y = Math.max(0, Math.min(fh > 0 ? fh - 1 : p.y, p.y + dy * s));
        this._placeClientCursor();
    }

    /** Touch-screen mode: the pointer was put under the finger, at this
     *  fraction of the picture. */
    _clientCursorPlacedAt(fx, fy) {
        if (!this._clientCursorActive()) return;
        const fw = this._pictureWidth(),
            fh = this._pictureHeight();
        if (!(fw > 0) || !(fh > 0)) return;
        this._clientCursorPos = { x: fx * fw, y: fy * fh };
        this._placeClientCursor();
    }

    /**
     * The host said where its pointer is (frame pixels). Used ONCE, to place
     * the pointer before the finger has moved it — the host is the only one
     * who knows where it starts. Never afterwards: the finger sends absolute
     * positions, so the host's pointer is wherever the drawing is, and a word
     * from the host can only be late (a round trip old, mid-gesture) or wrong
     * — Desktop Duplication reported "hidden, at 0,0" for the whole of a
     * title-bar drag on Windows 11 (17/09/2026), and the drawing, then the
     * host's pointer and the window under it, followed it into the corner.
     * A hidden pointer carries no position at all and places nothing.
     */
    _clientCursorHostSaid(msg) {
        if (!this._clientCursorActive()) return;
        // Lock-free look is the exception: the host's pointer moves by deltas
        // that Windows' own speed and acceleration reshape, so the drawing is
        // put back on the host's word at every report — the click lands where
        // the host's pointer really is (IPADLOOK, 15/11/2026). Between two
        // reports the deltas move it (see _onGamingMouseMove). Only while the
        // moves go out as deltas: in between they are absolute again
        // (_lookFreeByDeltas), and the drawing follows the viewer's pointer;
        // before the first move has said which, the deltas are assumed. Not
        // after a finger or the remote has put the host's pointer at an exact
        // point (_steeredAbsolute): a report a round trip old would pull the
        // drawing back behind the finger (IPADJUMPFIX, iPad, 27/11/2026).
        const lookFree =
            this._gamingMode &&
            this._pointerLockRefused &&
            this._lockFreeLook &&
            this._lookFreeDeltas !== false &&
            !this._steeredAbsolute;
        if (this._clientCursorPos && !lookFree) return;
        if (msg.visible === false) return;
        let x = Number(msg.x),
            y = Number(msg.y);
        if (!isFinite(x) || !isFinite(y)) return;
        // Inside the picture, as _clientCursorMoved keeps it: a report off it
        // would draw the pointer over the page's own controls.
        const fw = this._pictureWidth(),
            fh = this._pictureHeight();
        if (fw > 0) x = Math.max(0, Math.min(fw - 1, x));
        if (fh > 0) y = Math.max(0, Math.min(fh - 1, y));
        this._clientCursorPos = { x, y };
        this._placeClientCursor();
    }

    /**
     * Whether a move in lock-free look goes out as a delta (true) or as an
     * absolute position (false), and so whether the host's pointer is moved
     * by the motion or put under the viewer's own (IPADHYB, 16/11/2026).
     *
     * The deltas are for a game that hides the pointer and turns the camera
     * with the motion: there no edge must stop it. With the host's pointer
     * shown — a desktop, a menu — deltas only made two pointers: the viewer's
     * own, which iPadOS draws and the page can neither move nor hide, and the
     * host's, moved by the same motion reshaped by Windows' speed and
     * acceleration and stopped at the screen's edges. The two drifted apart
     * (Bruno, iPad, 16/11/2026). Absolute positions keep them one.
     *
     * Only a host that sends its pointer's shape says whether it shows it
     * (`cursor`); without that word the deltas stay, as before. And a press
     * keeps the way it began until every button is up: Windows hides the
     * pointer for the whole of some drags (a title bar, 17/09/2026), and
     * switching mid-drag would drop the window somewhere else.
     */
    _lookFreeByDeltas(e) {
        const hidden = !(this._hostDrawsCursor && this._hostCursorVisible);
        if (!e.buttons || this._lookFreeDeltas === undefined) this._lookFreeDeltas = hidden;
        return this._lookFreeDeltas;
    }

    /** How long the hand may stay still at the edge before the turn stops (E2). */
    static EDGE_TURN_IDLE_MS = 200;
    /** A turn never runs longer than this without a real move (backstop). */
    static EDGE_TURN_MAX_MS = 30000;
    /**
     * The turn's speed, in the CSS pixels a second movementX counts in. The
     * hand slows down as it reaches the edge, so the floor is what most turns
     * run at: 300 felt slow on an iPad in Portal 2 (Bruno, 16/11/2026).
     */
    static EDGE_TURN_MIN_SPEED = 500;
    static EDGE_TURN_MAX_SPEED = 1500;
    /** The motion before the edge that sets the speed. */
    static EDGE_TURN_SAMPLE_MS = 100;
    /**
     * The band before the top and bottom edges the vertical turn runs in, at
     * the least: the black above and below the picture is the band where it
     * is deeper (VERTBAND = C, _edgeTurnBands).
     */
    static EDGE_TURN_BAND_PX = 48;
    /** How long the pointer rests in that band before the vertical turn starts. */
    static EDGE_TURN_REST_MS = 200;
    /** A move larger than this, on either axis, is the hand's own (V3). */
    static EDGE_TURN_REAL_PX = 2;
    /** The vertical turn's cap without a real move (VERTCAP, Bruno 16/11/2026). */
    static EDGE_TURN_VERT_MAX_MS = 3000;

    /**
     * Lock-free look turns the camera on at the page's edge (IPADFPS,
     * 16/11/2026).
     *
     * Without the lock, Safari's own pointer stops at the edge of the page
     * and so do its movementX — and moving the mouse back sends the way back,
     * since that pointer cannot be lifted like a mouse. A camera could turn
     * one sweep of the screen at most. So while the viewer's pointer rests on
     * the left or right edge and the hand keeps pushing (mousemove events
     * still arrive, with nothing to move), the page goes on sending the turn
     * at the speed the hand had when it got there. Leaving the edge, letting
     * go, or anything a real move would not survive stops it.
     *
     * Up and down, the edges belong to iPadOS (the notification centre at the
     * top, the home bar at the bottom): the pointer never rests on them. In
     * full screen only, a band before them does instead (VERTFIX,
     * 16/11/2026): see _edgeTurnVertMove. A corner turns sideways only.
     *
     * Called by every lock-free move that went out as deltas.
     */
    _edgeTurnMove(e) {
        const now = performance.now();
        const samples = (this._edgeTurnSamples ??= []);
        if (e.movementX) samples.push({ t: now, dx: e.movementX });
        while (samples.length && now - samples[0].t > StreamView.EDGE_TURN_SAMPLE_MS)
            samples.shift();
        const samplesY = (this._edgeTurnSamplesY ??= []);
        if (e.movementY) samplesY.push({ t: now, dy: e.movementY });
        while (samplesY.length && now - samplesY[0].t > StreamView.EDGE_TURN_SAMPLE_MS)
            samplesY.shift();
        if (e.movementX) this._edgeTurnCapped = false;
        const w = window.innerWidth;
        const dir = e.clientX <= 0.5 ? -1 : w > 0 && e.clientX >= w - 1.5 ? 1 : 0;
        // Off the edge, or moving back into the page: no sideways turn.
        if (!dir || e.movementX * dir < 0) {
            if (this._edgeTurn?.axis === 'x') this._stopEdgeTurn();
            this._edgeTurnVertMove(e, now);
            return;
        }
        const turn = this._edgeTurn;
        if (turn && turn.axis === 'x' && turn.dir === dir) {
            turn.lastEventMs = now;
            return;
        }
        // On a side edge, a vertical turn or its rest gives way (V5).
        this._stopEdgeTurn();
        if (this._edgeTurnCapped || !this._edgeTurnMayRun()) return;
        let sum = 0;
        for (const p of samples) if (p.dx * dir > 0) sum += Math.abs(p.dx);
        const speed = StreamView._edgeTurnSpeed(sum);
        this._edgeTurn = {
            axis: 'x',
            dir,
            speed,
            active: true,
            startMs: now,
            lastEventMs: now,
            lastTickMs: now,
            carry: 0,
            owner: this._onGamingMouseMove,
            raf: requestAnimationFrame(() => this._edgeTurnTick()),
        };
        console.log(
            `[StreamView] Mouse: edge turn ${dir > 0 ? 'right' : 'left'}, ${Math.round(speed)} px/s`,
        );
    }

    /** A turn's speed from the motion towards the edge in the last sample window. */
    static _edgeTurnSpeed(sum) {
        return Math.max(
            StreamView.EDGE_TURN_MIN_SPEED,
            Math.min(StreamView.EDGE_TURN_MAX_SPEED, (sum * 1000) / StreamView.EDGE_TURN_SAMPLE_MS),
        );
    }

    /**
     * How deep the top and bottom bands are, from each edge of the window of
     * height h (VERTBAND = C, Bruno 26/11/2026): all the black above or below
     * the picture (a 16:9 stream on a 4:3 iPad leaves some), so that none of
     * it is dead and the picture's edge is where the turn begins; and
     * EDGE_TURN_BAND_PX where there is less black, or none.
     */
    _edgeTurnBands(h) {
        const min = StreamView.EDGE_TURN_BAND_PX;
        const r = this._mediaRect();
        if (!r || !(r.height > 0)) return { top: min, bottom: min };
        return {
            top: Math.max(min, r.top),
            bottom: Math.max(min, h - (r.top + r.height)),
        };
    }

    /** Whether the page is in full screen now (the vertical turn's condition). */
    static _edgeTurnFullscreen() {
        return !!(document.fullscreenElement || document.webkitFullscreenElement);
    }

    /**
     * ...or in the page's own full screen in a home-screen app, where it is
     * the only one (_enterCssFallbackFullscreen): there the page is the
     * whole screen as well. Not in a browser's tab, under its toolbar.
     */
    _edgeTurnFullscreenNow(standalone = IS_STANDALONE) {
        return StreamView._edgeTurnFullscreen() || (this._cssFullscreen === true && standalone);
    }

    /**
     * The vertical turn (VERTFIX = A, V1-V7). Armed only in full screen,
     * by a pointer that came into the band before the top or bottom edge
     * moving towards that edge (V4) — a pointer that slides into it sideways
     * arms nothing. Once the pointer has rested there for EDGE_TURN_REST_MS,
     * the turn runs at the speed the hand had, until a real move (more than
     * EDGE_TURN_REAL_PX: one towards the edge rests it again, and it starts
     * again after the same rest; any other disarms it), leaving the band, the edge
     * itself (iPadOS takes it: no turn until the pointer has left the band,
     * V2) or EDGE_TURN_VERT_MAX_MS. Its deltas are a real move's, on the same
     * timer as the sideways turn (V5, V6).
     */
    _edgeTurnVertMove(e, now) {
        const h = window.innerHeight;
        const cy = e.clientY;
        const dy = e.movementY || 0;
        const stopY = () => {
            if (this._edgeTurn?.axis === 'y') this._stopEdgeTurn();
        };
        if (!this._edgeTurnFullscreenNow() || !(h > 0)) {
            stopY();
            this._edgeVertSpent = false;
            return;
        }
        if (cy <= 1 || cy >= h - 1) {
            stopY();
            this._edgeVertSpent = true;
            return;
        }
        const band = this._edgeTurnBands(h);
        const dir = cy <= band.top ? -1 : cy >= h - band.bottom ? 1 : 0;
        if (!dir) {
            stopY();
            this._edgeVertSpent = false;
            return;
        }
        const turn = this._edgeTurn;
        if (this._edgeVertSpent || (turn && turn.axis !== 'y')) return;
        const real =
            Math.abs(dy) > StreamView.EDGE_TURN_REAL_PX ||
            Math.abs(e.movementX || 0) > StreamView.EDGE_TURN_REAL_PX;
        // Away from the edge: disarmed until the next move towards it.
        if (dy * dir < 0 && real) {
            stopY();
            return;
        }
        let sum = 0;
        // The net motion towards the edge: a jitter back and forth sums to nothing.
        for (const p of this._edgeTurnSamplesY) sum += p.dy * dir;
        // Towards the edge, by more than a jitter over the sample window: a
        // pointer that slides in sideways arms nothing (V4).
        const towards = dy * dir > 0 && sum > StreamView.EDGE_TURN_REAL_PX;
        if (turn && turn.dir === dir) {
            if (!real) return;
            // The hand's own move (V3): towards the edge, the turn rests
            // again, armed; any other — aiming sideways in the band — and it
            // is disarmed until the next move towards the edge (R1).
            if (!towards) {
                stopY();
                return;
            }
            if (turn.active) {
                turn.active = false;
                console.log('[StreamView] Mouse: edge turn stopped');
            }
            turn.restSince = now;
            turn.speed = StreamView._edgeTurnSpeed(sum);
            return;
        }
        stopY();
        if (!towards || !this._edgeTurnMayRun()) return;
        this._edgeTurn = {
            axis: 'y',
            dir,
            speed: StreamView._edgeTurnSpeed(sum),
            active: false,
            restSince: now,
            startMs: now,
            lastEventMs: now,
            lastTickMs: now,
            carry: 0,
            owner: this._onGamingMouseMove,
            raf: requestAnimationFrame(() => this._edgeTurnTick()),
        };
    }

    /**
     * Whether the turn may send now: what a real lock-free move needs, read
     * again at every frame (E1) — a guest whose mouse is taken back mid-
     * turn, a mode toggled, the lock granted, the tab hidden all stop it.
     */
    _edgeTurnMayRun() {
        return (
            !!this.inputEl &&
            this._gamingMode &&
            this._mouseAllowed !== false &&
            !this._mouseFocused &&
            !this.pointerLocked &&
            this._pointerLockRefused &&
            this._lockFreeLook &&
            this._lookFreeDeltas === true &&
            !this._rawPointerLive() &&
            document.visibilityState === 'visible' &&
            document.hasFocus()
        );
    }

    _edgeTurnTick() {
        const turn = this._edgeTurn;
        if (!turn) return;
        turn.raf = 0;
        const now = performance.now();
        const vertical = turn.axis === 'y';
        if (
            turn.owner !== this._onGamingMouseMove ||
            !this._edgeTurnMayRun() ||
            (vertical && !this._edgeTurnFullscreenNow())
        ) {
            this._stopEdgeTurn();
            return;
        }
        if (vertical) {
            if (!turn.active) {
                if (now - turn.restSince < StreamView.EDGE_TURN_REST_MS) {
                    turn.raf = requestAnimationFrame(() => this._edgeTurnTick());
                    return;
                }
                turn.active = true;
                turn.startMs = now;
                turn.lastTickMs = now;
                console.log(
                    `[StreamView] Mouse: edge turn ${turn.dir > 0 ? 'down' : 'up'}, ${Math.round(turn.speed)} px/s`,
                );
            }
            if (now - turn.startMs > StreamView.EDGE_TURN_VERT_MAX_MS) {
                this._edgeVertSpent = true;
                this._stopEdgeTurn();
                return;
            }
        } else {
            if (now - turn.lastEventMs > StreamView.EDGE_TURN_IDLE_MS) {
                this._stopEdgeTurn();
                return;
            }
            if (now - turn.startMs > StreamView.EDGE_TURN_MAX_MS) {
                this._edgeTurnCapped = true;
                this._stopEdgeTurn();
                return;
            }
        }
        // A frame's worth, never more than a short frame's after a stall.
        const dt = Math.min(now - turn.lastTickMs, 50);
        turn.lastTickMs = now;
        const d = turn.dir * turn.speed * (dt / 1000) + turn.carry;
        const out = Math.trunc(d);
        turn.carry = d - out;
        if (out) {
            const s = this._mouseSensitivity;
            if (vertical) {
                this._sendRelativeMouse(0, out);
                this._clientCursorMoved(0, out * s);
            } else {
                this._sendRelativeMouse(out, 0);
                this._clientCursorMoved(out * s, 0);
            }
        }
        turn.raf = requestAnimationFrame(() => this._edgeTurnTick());
    }

    /** Whether the vertical turn is sending now: the hand's small dy waits (V3). */
    _edgeTurnVertActive() {
        return this._edgeTurn?.axis === 'y' && this._edgeTurn.active === true;
    }

    _stopEdgeTurn() {
        const turn = this._edgeTurn;
        if (!turn) return;
        this._edgeTurn = null;
        if (turn.raf) cancelAnimationFrame(turn.raf);
        if (turn.active) console.log('[StreamView] Mouse: edge turn stopped');
    }

    /** Draw (or hide) the pointer where we think it is. */
    _placeClientCursor() {
        // Everything that moves the picture calls this: the host's pointer,
        // drawn over the same picture, follows it too.
        this._placeHostPointer();
        const el = this._clientCursorEl;
        if (!el) return;
        const pos = this._clientCursorPos;
        const fw = this._pictureWidth(),
            fh = this._pictureHeight();
        const show =
            this._clientCursorActive() &&
            !this._touchScreenPointer.hidden() &&
            this._hostDrawsCursor &&
            this._hostCursorVisible &&
            !!pos &&
            fw > 0 &&
            fh > 0;
        if (!show) {
            el.hidden = true;
            return;
        }
        this._drawPointerImage(el, pos, this._clientCursorImg);
    }

    // -- The host's pointer, where the host has it (stream/HostPointer.js) --

    /**
     * Whether this page draws the host's pointer where the host has it, and the
     * host told so when that changes. Sent after the pointer mode, on the same
     * channel (see _sendCursorMode). Native host only; any other ignores it.
     */
    _syncHostPointer() {
        const wanted = hostPointerWanted({
            pointerLocked: !!this.pointerLocked,
            mouseAllowed: this._mouseAllowed,
        });
        if (this._hostPointer.setWanted(wanted) && wanted) this._hostPointerShapeChanged();
        if (wanted !== this._sentCursorFollow) {
            this._sentCursorFollow = wanted;
            this._sendToHost({ type: 'cursorfollow', on: wanted });
        }
        this._placeHostPointer();
    }

    /** The host sent a shape: decode it for the host's pointer we draw. */
    _hostPointerShapeChanged() {
        if (!this._hostPointer.wanted) return;
        const png = this._hostCursorPng;
        if (!png) {
            this._hostPointerImg = null;
            this._placeHostPointer();
            return;
        }
        if (this._hostPointerImg && this._hostPointerImg.png === png) {
            this._placeHostPointer();
            return;
        }
        const img = new Image();
        img.onload = () => {
            if (this._hostCursorPng !== png) return; // a newer shape won
            const [inkW, inkH] = this._inkExtent(img);
            this._hostPointerImg = { png, w: img.width, h: img.height, inkW, inkH };
            this._placeHostPointer();
        };
        img.src = 'data:image/png;base64,' + png;
    }

    /** Draw (or hide) the host's pointer where the host has it. */
    _placeHostPointer() {
        const el = this._hostPointerEl;
        if (!el || !this._hostPointer) return;
        const pos = this._hostPointer.pos;
        const fw = this._pictureWidth(),
            fh = this._pictureHeight();
        const show =
            this._hostPointer.wanted &&
            this._hostDrawsCursor &&
            this._hostCursorVisible &&
            !!pos &&
            fw > 0 &&
            fh > 0;
        if (!show) {
            el.hidden = true;
            return;
        }
        // Inside the picture: a report off it would draw over the page's own
        // controls.
        const clamped = {
            x: Math.max(0, Math.min(fw - 1, pos.x)),
            y: Math.max(0, Math.min(fh - 1, pos.y)),
        };
        this._drawPointerImage(el, clamped, this._hostPointerImg);
    }

    /**
     * Put a pointer image at a place in the picture (frame pixels, the
     * hotspot): its shape when decoded, the ordinary arrow otherwise, sized to
     * the picture, clipped like the picture when zoomed.
     *
     * @param {HTMLImageElement} el
     * @param {{ x: number, y: number }} pos
     * @param {{ png: string, w: number, h: number, inkW: number, inkH: number } | null} img
     */
    _drawPointerImage(el, pos, img) {
        const fw = this._pictureWidth(),
            fh = this._pictureHeight();
        const rect = this._mediaRect();
        if (!rect || !(rect.width > 0) || !(rect.height > 0)) {
            el.hidden = true;
            return;
        }
        const cx = rect.left + (pos.x * rect.width) / fw;
        const cy = rect.top + (pos.y * rect.height) / fh;
        // Zoomed in, the picture runs past its area and so would the pointer:
        // clip it the way the picture is.
        if (this._zoom > 1.001 && this.canvasArea) {
            const a = this.canvasArea.getBoundingClientRect();
            if (cx < a.left || cy < a.top || cx > a.right || cy > a.bottom) {
                el.hidden = true;
                return;
            }
        }
        const s = this._clientCursorCssScale(img);
        let w, h, hx, hy;
        if (img) {
            const src = 'data:image/png;base64,' + img.png;
            if (el.getAttribute('src') !== src) el.src = src;
            w = img.w * s;
            h = img.h * s;
            [hx, hy] = this._hostCursorHotspot;
            hx *= s;
            hy *= s;
        } else {
            // A pointer we have not been shown: the ordinary arrow, sized the
            // way the phone wants a pointer (its ink is 12×19).
            if (el.getAttribute('src') !== CLIENT_CURSOR_ARROW_SVG) {
                el.src = CLIENT_CURSOR_ARROW_SVG;
            }
            const arrowScale = IS_MOBILE ? PHONE_CURSOR_CSS_PX / 19 : Math.max(1, s);
            w = 12 * arrowScale;
            h = 19 * arrowScale;
            hx = 0;
            hy = 0;
        }
        el.style.width = w + 'px';
        el.style.height = h + 'px';
        el.style.transform = 'translate(' + (cx - hx) + 'px, ' + (cy - hy) + 'px)';
        el.hidden = false;
    }

    /**
     * The still-screen frame floor this session should be asking for.
     *
     * Only the mouse mode decides. Desktop mode asks for nothing on every device
     * there is, because the host's own reaction to a change is already faster
     * than a floor — see FRAME_FLOOR_GAMING_FPS for the whole argument.
     */
    _frameFloorFps() {
        return this._gamingMode ? FRAME_FLOOR_GAMING_FPS : 0;
    }

    /**
     * Tell the host that floor, when it changes.
     *
     * Deduplicated like the cursor mode, and for the same reason: this rides the
     * 100 ms input beat, and the answer only changes when the viewer switches
     * mouse mode. Every host but the native one ignores it — a remote GameStream
     * host paces its own capture and cannot be told otherwise.
     */
    _sendFrameFloor() {
        const fps = this._frameFloorFps();
        if (fps === this._sentFrameFloor) return;
        this._sentFrameFloor = fps;
        this._sendToHost({ type: 'framefloor', fps });
    }

    /** When the tab/window regains focus, the pointer may already sit over the
     *  streamed picture without emitting a mousemove — the local arrow would
     *  then stay visible on top of the host cursor (double cursor). Re-apply the
     *  hide/show decision from the last known pointer position. */
    _refreshLocalCursorOnFocus() {
        if (this._quitting || IS_TOUCH_DEVICE || !this.inputEl) return;
        // Gaming mode hides the cursor via pointer lock once focused: nothing to do.
        if (this._gamingMode && this._mouseFocused) return;
        // Chrome swallows cursor changes made while the window is unfocused but
        // still caches the value: mousemoves delivered to the unfocused window
        // set 'none' without effect, and every later 'none' is deduplicated, so
        // the local arrow never hides again (permanent double cursor). Arm the
        // spelling flip so the next write made with focus really back is a value
        // change the style engine cannot dedupe — see _applyLocalCursor. The
        // arrow shown meanwhile is what Chrome is drawing anyway.
        this._cursorForcePending = true;
        this.inputEl.style.cursor = 'default';
        requestAnimationFrame(() => {
            if (this._quitting || !this.inputEl) return;
            this._updateLocalCursor(this._lastMouseClientX, this._lastMouseClientY);
        });
    }

    _setupNormalMouse() {
        // In non-gaming mode, mouse position is sent in absolute coordinates
        // mapped to the host screen. The cursor on the host follows the client
        // cursor position on the video canvas 1:1.
        // The host cursor is visible in the video stream, so the local cursor
        // is hidden — but ONLY over the actual image, not the letterbox bars
        // around it (managed per-move below). On touch devices there is no CSS
        // cursor to hide (trackpad model).

        this._onNormalMouseMove = (e) => {
            // Remember where the pointer is so the cursor decision can be
            // re-applied on window focus (see _refreshLocalCursorOnFocus), and
            // when — see _clientPointerFresh.
            this._lastMouseClientX = e.clientX;
            this._lastMouseClientY = e.clientY;
            this._lastClientMoveMs = performance.now();

            const rect = this._mediaRect();
            // Absolute pixel position within the displayed image
            const rawX = e.clientX - rect.left;
            const rawY = e.clientY - rect.top;

            // Over the picture the cursor is whatever the host decided we should
            // draw — its own bitmap, or nothing when the host draws its own.
            // Over the surrounding black bars it is the ordinary arrow.
            //
            // Not hardcoded to 'none': this runs on EVERY mousemove, so writing
            // a literal here overwrites the host's bitmap a few milliseconds
            // after it is applied — which looked exactly like the cursor
            // flashing once and vanishing.
            const inside = rawX >= 0 && rawY >= 0 && rawX <= rect.width && rawY <= rect.height;
            if (!IS_TOUCH_DEVICE) this._applyLocalCursor(inside);

            // Over the letterbox bars (outside the picture): leave the host cursor
            // where it is — the client cursor is off the stream surface.
            if (!inside) return;

            // Made up from a pen that speaks for itself (StreamViewPen.js).
            if (this._penOwnsMouseEvent()) return;

            // Raw mode: the position already went out from _onPointerRaw, at
            // the device's own rate. Only the cursor bookkeeping above is ours.
            // Only while raw reports actually arrive — see _rawPointerLive.
            if (this._rawPointerLive()) return;

            // Send absolute position. LiSendMousePositionEvent() on the backend
            // will scale (x, y) from the reference plane to host screen coords.
            const msg = this._absoluteMouseMessage(e.clientX, e.clientY);
            if (msg) {
                this._sendToHost(msg);
                this._noteMouseSent(e);
            }
        };

        this._onNormalMouseDown = (e) => {
            // A click is aimed at a point, so it carries that point. Positions
            // and presses used to travel separately, and a press went out even
            // for a point the position path refuses to map (a degenerate rect,
            // the letterbox bars) — the host then clicked wherever its pointer
            // last was, with nothing on the client to show the gap. Over the
            // bars there is nothing to aim at: no press either, the release
            // below still goes out so a button is never left held.
            // The mouse events a browser makes up after a tap: the touch path
            // has already clicked there, a second press would double it.
            if (firedByTouch(e)) return;
            // Same for the ones made up from a pen that speaks for itself.
            if (this._penOwnsMouseEvent()) return;
            const msg = this._absoluteMouseMessage(e.clientX, e.clientY);
            if (!msg) return;
            this._sendToHost(msg);
            this.handleMouseDown(e);
        };

        this._onNormalMouseUp = (e) => {
            if (firedByTouch(e) || this._penOwnsMouseEvent()) return;
            this.handleMouseUp(e);
        };

        // Entering the area: decide the cursor straight away from the pointer
        // position (mouseenter carries client coords) instead of flashing the
        // arrow until the first mousemove — this also fixes the double cursor
        // when the pointer re-enters over the picture after regaining focus.
        this._onNormalMouseEnter = (e) => {
            this._lastMouseClientX = e.clientX;
            this._lastMouseClientY = e.clientY;
            this._lastClientMoveMs = performance.now();
            this._updateLocalCursor(e.clientX, e.clientY);
        };

        this._onNormalMouseLeave = () => {
            if (!IS_TOUCH_DEVICE) {
                this.inputEl.style.cursor = 'default';
            }
        };

        // Touch Screen Mode hides the host's pointer; a mouse or a trackpad
        // moving brings it back, under itself (issue #61). The pointer event
        // names its device, which the mouse events Safari makes up after a tap
        // do not.
        this._onTouchScreenPointerMove = (e) => {
            if (e.pointerType !== 'mouse') return;
            this._touchScreenPointer.moved(e.pointerType);
            if (this._touchScreenPointer.hidden()) return;
            const rect = this._mediaRect();
            if (!rect || !(rect.width > 0) || !(rect.height > 0)) return;
            const fx = (e.clientX - rect.left) / rect.width;
            const fy = (e.clientY - rect.top) / rect.height;
            if (!(fx >= 0 && fy >= 0 && fx <= 1 && fy <= 1)) return;
            this._clientCursorPlacedAt(fx, fy);
        };

        this.inputEl.addEventListener('mousemove', this._onNormalMouseMove);
        if (this._touchScreenPointer.on()) {
            this.inputEl.addEventListener('pointermove', this._onTouchScreenPointerMove);
        }
        this.inputEl.addEventListener('mousedown', this._onNormalMouseDown);
        this.inputEl.addEventListener('mouseup', this._onNormalMouseUp);
        this.inputEl.addEventListener('mouseenter', this._onNormalMouseEnter);
        this.inputEl.addEventListener('mouseleave', this._onNormalMouseLeave);
    }

    unbindEvents() {
        if (this._gamepadManager) this._gamepadManager.stop();
        if (this._hidPassthrough) {
            this._hidPassthrough.stop();
            this._hidPassthrough = null;
            window.removeEventListener('gamepadconnected', this._onHidPadConnected);
        }
        for (const toast of this._hidOfferToasts || []) toast.dismiss();
        this._hidOfferToasts = [];
        document.removeEventListener('keydown', this._onKeyDown);
        document.removeEventListener('keyup', this._onKeyUp);
        document.removeEventListener('keypress', this._onKeyPress);
        this._dropComposedKey();
        this._removeKeyField();
        document.removeEventListener('paste', this._onPaste);
        document.removeEventListener('pointerdown', this._onPointerDownFlush, true);
        if (this._pendingPasteKey) {
            clearTimeout(this._pendingPasteKey.timer);
            this._pendingPasteKey = null;
        }
        document.removeEventListener('pointerlockchange', this._onPointerLockChange);
        document.removeEventListener('pointerlockerror', this._onPointerLockError);
        this._disarmPointerCapture();
        clearTimeout(this._lockWatch);
        clearTimeout(this._wheelFlushTimer);
        this._endPinch();
        window.removeEventListener('beforeunload', this._onBeforeUnload);
        window.removeEventListener('pagehide', this._onPageHide);
        window.removeEventListener('blur', this._onWindowBlur);
        window.removeEventListener('focus', this._onWindowFocus);
        document.removeEventListener('visibilitychange', this._onVisibilityChange);
        document.removeEventListener('fullscreenchange', this._onFsChangeLock);
        // Release the keyboard lock if still held (e.g. quit while fullscreen).
        if (this._keyboardLocked && navigator.keyboard && navigator.keyboard.unlock) {
            try {
                navigator.keyboard.unlock();
            } catch (e) {}
            this._keyboardLocked = false;
        }
        if (this.streamEl) {
            this.streamEl.removeEventListener('contextmenu', this._onContextMenu);
            // Touch events (mobile) — bound to the whole overlay
            this.streamEl.removeEventListener('touchstart', this._onTouchStart);
            this.streamEl.removeEventListener('touchmove', this._onTouchMove);
            this.streamEl.removeEventListener('touchend', this._onTouchEnd);
            this.streamEl.removeEventListener('touchcancel', this._onTouchEnd);
            this._stopScrollMomentum();
            this._stopPanMomentum();
        }
        if (this._clientCursorSeedTimer) {
            clearTimeout(this._clientCursorSeedTimer);
            this._clientCursorSeedTimer = null;
        }
        if (this.inputEl) {
            this.inputEl.removeEventListener('wheel', this._onWheel);
            if (this._gestureBound) {
                for (const type of StreamView.GESTURE_EVENTS)
                    this.inputEl.removeEventListener(type, this._onGesture);
                this._gestureBound = false;
            }
            // A stroke still open is lifted on the host before the pen goes.
            this._unbindPen();
            // So are the contacts still down, native touch's (#70).
            this._unbindNativeTouch();
            if (this._onPointerRaw) {
                this.inputEl.removeEventListener('pointerrawupdate', this._onPointerRaw);
                this._onPointerRaw = null;
                this._rawPointer = false;
            }

            // Mode-specific listeners
            if (this._gamingMode) {
                this._stopEdgeTurn();
                if (this._onGamingMouseMove)
                    this.inputEl.removeEventListener('mousemove', this._onGamingMouseMove);
                if (this._onGamingClick)
                    this.inputEl.removeEventListener('click', this._onGamingClick);
                if (this._onGamingMouseDown)
                    this.inputEl.removeEventListener('mousedown', this._onGamingMouseDown);
                if (this._onGamingMouseUp)
                    this.inputEl.removeEventListener('mouseup', this._onGamingMouseUp);
            } else {
                if (this._onNormalMouseMove)
                    this.inputEl.removeEventListener('mousemove', this._onNormalMouseMove);
                if (this._onTouchScreenPointerMove)
                    this.inputEl.removeEventListener('pointermove', this._onTouchScreenPointerMove);
                if (this._onNormalMouseDown)
                    this.inputEl.removeEventListener('mousedown', this._onNormalMouseDown);
                if (this._onNormalMouseUp)
                    this.inputEl.removeEventListener('mouseup', this._onNormalMouseUp);
                if (this._onNormalMouseEnter)
                    this.inputEl.removeEventListener('mouseenter', this._onNormalMouseEnter);
                if (this._onNormalMouseLeave)
                    this.inputEl.removeEventListener('mouseleave', this._onNormalMouseLeave);
            }
        }
    }

    requestPointerLock() {
        if (!this.pointerLocked && this.inputEl) {
            this._lockPointer();
        }
    }

    /**
     * The owner gave this guest's mouse to the host, or took it back, while
     * they watch. Taken back: the lock goes with it, and the viewer's arrow
     * comes back over the picture. Given: the next move styles the pointer as
     * for anyone, and gaming mode takes the mouse at the next click.
     */
    _setMouseAllowed(allowed) {
        if (this._mouseAllowed === allowed) return;
        this._mouseAllowed = allowed;
        console.log(`[StreamView] Mouse ${allowed ? 'given to' : 'taken from'} this viewer`);
        if (this._kbdBtn) this._kbdBtn.hidden = !allowed;
        this._syncNativeZoomButton();
        if (allowed) {
            this._lockRefusalKnown();
            return;
        }
        this._hideVirtualKeyboard();
        if (document.pointerLockElement === this.inputEl) document.exitPointerLock();
        if (this.inputEl) this.inputEl.style.cursor = 'default';
    }

    /**
     * Take the mouse without waiting for a click.
     *
     * Gaming mode is chosen before the stream exists, and it means "the mouse
     * belongs to the host": making the viewer click the picture once more to
     * say it again left the session opening with the client's own pointer over
     * the game, free to wander out of the frame. So the first picture takes it.
     *
     * Best effort, never noisy. Chromium grants this off sticky activation —
     * the click that started the session is in the same document — but a
     * refusal is a normal outcome (a page opened without any gesture at all,
     * an engine that wants a fresh one), and there the "click to capture" hint
     * is still on screen and still works. Never while another view holds the
     * lock: the standby-to-live promotion has its own hand-over, which waits
     * for the retiring view to let go (see activate()).
     */
    _autoCapturePointer() {
        if (!this._gamingMode || !this.inputEl || this.pointerLocked || !this._mouseAllowed) return;
        if (document.pointerLockElement && document.pointerLockElement !== this.inputEl) return;
        try {
            const p = this._lockPointer();
            if (p && typeof p.catch === 'function') p.catch(() => this._armPointerCapture());
            else if (!p) this._armPointerCapture();
        } catch (e) {
            this._armPointerCapture();
        }
    }

    /**
     * The mouse was refused at the first picture: take it at the first thing
     * the viewer does instead.
     *
     * A browser may want a gesture of its own for the lock, and the one that
     * started the session is minutes old by the time a stream is up. A key —
     * the first W of the game — is such a gesture, and asking on it is the
     * difference between "gaming mode took the mouse" and "gaming mode took the
     * mouse once I remembered to click the picture". Clicks over the picture
     * already capture (see the gaming click handler), which is why only the
     * keyboard is listened for here; one shot, and gone as soon as it fires or
     * the lock arrives by any other road.
     */
    _armPointerCapture() {
        if (this._pointerCaptureArmed || !this._gamingMode) return;
        this._pointerCaptureArmed = () => {
            this._disarmPointerCapture();
            this._autoCapturePointer();
        };
        document.addEventListener('keydown', this._pointerCaptureArmed, true);
    }

    _disarmPointerCapture() {
        if (!this._pointerCaptureArmed) return;
        document.removeEventListener('keydown', this._pointerCaptureArmed, true);
        this._pointerCaptureArmed = null;
    }

    /**
     * Ask for the lock on a click on the picture, and stop waiting for it if
     * the browser says no.
     *
     * Until the lock arrives, gaming mode keeps a click for itself: it is the
     * "click to capture". On an engine that never grants it — Safari on an
     * iPad with a Magic Keyboard trackpad (27/10/2026) — every click went to
     * the lock request and none reached the game. So a refusal (pointerlockerror,
     * a rejected promise, or no pointerlockchange LOCK_WATCH_MS after a click)
     * ends the wait for this stream: clicks go through as clicks, and the
     * viewer is told once why aiming stops at the screen edge. Only a click
     * counts: the first picture's attempt has no gesture of its own, and a
     * refusal there means nothing.
     */
    _lockPointerOnClick() {
        // The mouse is off for this viewer: nothing is asked, nothing refused.
        if (!this._mouseAllowed) return;
        clearTimeout(this._lockWatch);
        this._lockWatch = setTimeout(() => {
            if (!this.pointerLocked)
                this._pointerLockRefusedForGood('no pointerlockchange after a click');
        }, StreamView.LOCK_WATCH_MS);
        let p = null;
        try {
            p = this._lockPointer();
        } catch (e) {
            this._pointerLockRefusedForGood(`request threw ${e && e.name}`);
            return;
        }
        if (p && typeof p.catch === 'function')
            p.catch((err) =>
                this._pointerLockRefusedForGood(`request rejected (${err && err.name})`),
            );
    }

    /** How long a click waits for the lock before the browser is taken at its silence. */
    static LOCK_WATCH_MS = 500;

    _handlePointerLockError() {
        console.log('[StreamView] Mouse: pointerlockerror');
        // A click is waiting on it: that is the refusal. Otherwise (the first
        // picture's own attempt), the "click to capture" hint stays up.
        if (this._lockWatch) this._pointerLockRefusedForGood('pointerlockerror after a click');
    }

    _pointerLockRefusedForGood(why) {
        clearTimeout(this._lockWatch);
        this._lockWatch = 0;
        if (this.pointerLocked || !this._gamingMode) return;
        // Known before the click (_lockRefusalKnown): the click's answer is
        // still worth a line, it says how this browser refuses.
        if (this._pointerLockRefused) {
            if (this._lockRefusalFinal)
                console.log(`[StreamView] Mouse: pointer lock refused again (${why})`);
            return;
        }
        this._pointerLockRefused = true;
        console.log(
            `[StreamView] Mouse: pointer lock refused (${why}) — clicks now go to the host`,
        );
        this._announceLockRefusal();
    }

    /** The "click to capture" goes, and the viewer is told once why. */
    _announceLockRefusal() {
        // "Click to capture" would ask for something this browser won't give.
        if (this.hintEl) this.hintEl.style.display = 'none';
        if (!StreamView._lockRefusedToastShown) {
            StreamView._lockRefusedToastShown = true;
            const text = this._lockFreeLook
                ? 'stream.pointerLockRefusedLookFree'
                : 'stream.pointerLockRefused';
            Toast.info(t(text), { durationMs: 8000 });
        }
    }

    /**
     * Take the pointer, asking for the mouse's own counts.
     *
     * Without `unadjustedMovement`, movementX/Y is what the viewer's OS made
     * of the motion: pointer speed, "enhance pointer precision" and display
     * scaling all applied. The host then injects that as a relative move and
     * its own pointer settings apply a second time — and a game reading the
     * cursor (Counter-Strike with m_rawinput 0) gets both. Measured on a
     * 125 % Windows client on 18/09/2026: 2000 counts injected at ~1 kHz
     * arrived as 6529 with the default lock, with a 553-pixel single event
     * and a phantom vertical component from the cursor warp; as exactly 2000,
     * 20 per event, with unadjusted movement. Slow moves looked fine both
     * ways, which is why the desktop felt right and aiming did not.
     *
     * The option is Chromium-only (Windows, macOS, Linux, ChromeOS). Where it
     * is refused the promise rejects with NotSupportedError and the plain lock
     * is asked for instead; Firefox and Safari ignore the argument and return
     * undefined, so nothing to retry there. The caller's pointerlockchange
     * handler sees the outcome either way.
     */
    _lockPointer() {
        const el = this.inputEl;
        if (!el || !this._mouseAllowed) return null;
        // No API at all: the old-engine retry below would throw a TypeError.
        if (typeof el.requestPointerLock !== 'function') {
            return Promise.reject(
                Object.assign(new Error('no requestPointerLock'), { name: 'NotSupportedError' }),
            );
        }
        let p = null;
        try {
            p = el.requestPointerLock({ unadjustedMovement: true });
        } catch (e) {
            // An old engine that takes no argument object and throws on one.
            return el.requestPointerLock();
        }
        if (!p || typeof p.catch !== 'function') return p;
        return p.catch((err) => {
            if (err && err.name === 'NotSupportedError') {
                console.log(
                    '[StreamView] Mouse: unadjusted movement unsupported here, plain pointer lock',
                );
                return el.requestPointerLock();
            }
            throw err;
        });
    }

    // Filler kept in the hidden capture <textarea> so Backspace always has
    // something to delete (iOS Safari emits no deletion event on an empty
    // field). Non-breaking spaces avoid soft-keyboard auto-capitalize/predict.

    // Maps KeyboardEvent.code (layout-independent physical key position)
    // to Windows Virtual Key codes.
    //
    // This is a fallback/supplement for browsers where e.keyCode may be
    // unreliable (deprecated in some specs). On Chrome/Edge, e.keyCode
    // already returns correct Windows VK codes — this table covers the
    // same keys so codeToWindowsVk(e.code) can be used as a fallback
    // when e.keyCode is 0.
    //
    /**
     * True when a keystroke belongs to the page, not the game: a text field, or
     * anything inside a dialog layered over the stream (the share popin, the
     * sharing board, a booth's People window). The whole surface is a keyboard capture, so without this
     * exclusion typing a guest's name or copying a PIN sends the chord to the
     * host and does nothing here.
     */
    static isLocalKeyboardTarget(target) {
        const el = /** @type {Element|null} */ (target);
        if (!el || typeof el.closest !== 'function') return false;
        return !!el.closest(
            'input, textarea, select, [contenteditable="true"], ' +
                '.share-popin-overlay, .share-board-overlay, .gamepad-remap-overlay, ' +
                '.ms-people-overlay',
        );
    }

    // IMPORTANT: The VK codes here do NOT include the 0x8000 modifier bit
    // (VK_RAW). MoonlightShim::sendKeyEvent() adds 0x8000 internally.
    static WINDOWS_VK_BY_CODE = Object.freeze({
        // Letters (A-Z) — VK_A=0x41 through VK_Z=0x5A
        KeyA: 0x41,
        KeyB: 0x42,
        KeyC: 0x43,
        KeyD: 0x44,
        KeyE: 0x45,
        KeyF: 0x46,
        KeyG: 0x47,
        KeyH: 0x48,
        KeyI: 0x49,
        KeyJ: 0x4a,
        KeyK: 0x4b,
        KeyL: 0x4c,
        KeyM: 0x4d,
        KeyN: 0x4e,
        KeyO: 0x4f,
        KeyP: 0x50,
        KeyQ: 0x51,
        KeyR: 0x52,
        KeyS: 0x53,
        KeyT: 0x54,
        KeyU: 0x55,
        KeyV: 0x56,
        KeyW: 0x57,
        KeyX: 0x58,
        KeyY: 0x59,
        KeyZ: 0x5a,
        // Digits — VK_0=0x30 through VK_9=0x39
        Digit1: 0x31,
        Digit2: 0x32,
        Digit3: 0x33,
        Digit4: 0x34,
        Digit5: 0x35,
        Digit6: 0x36,
        Digit7: 0x37,
        Digit8: 0x38,
        Digit9: 0x39,
        Digit0: 0x30,
        // Special keys
        Enter: 0x0d,
        Escape: 0x1b,
        Backspace: 0x08,
        Tab: 0x09,
        Space: 0x20,
        Minus: 0xbd,
        Equal: 0xbb,
        BracketLeft: 0xdb,
        BracketRight: 0xdd,
        Backslash: 0xdc,
        IntlBackslash: 0xe2, // VK_OEM_102 — ISO key; backend applies SS_KBE_FLAG_NON_NORMALIZED
        Semicolon: 0xba,
        Quote: 0xde,
        Backquote: 0xc0,
        Comma: 0xbc,
        Period: 0xbe,
        Slash: 0xbf,
        CapsLock: 0x14,
        // Function keys — VK_F1=0x70 through VK_F24=0x87
        F1: 0x70,
        F2: 0x71,
        F3: 0x72,
        F4: 0x73,
        F5: 0x74,
        F6: 0x75,
        F7: 0x76,
        F8: 0x77,
        F9: 0x78,
        F10: 0x79,
        F11: 0x7a,
        F12: 0x7b,
        F13: 0x7c,
        F14: 0x7d,
        F15: 0x7e,
        F16: 0x7f,
        F17: 0x80,
        F18: 0x81,
        F19: 0x82,
        F20: 0x83,
        F21: 0x84,
        F22: 0x85,
        F23: 0x86,
        F24: 0x87,
        // Navigation cluster
        PrintScreen: 0x2c,
        ScrollLock: 0x91,
        Pause: 0x13,
        Insert: 0x2d,
        Home: 0x24,
        PageUp: 0x21,
        Delete: 0x2e,
        End: 0x23,
        PageDown: 0x22,
        // Arrow keys
        ArrowRight: 0x27,
        ArrowLeft: 0x25,
        ArrowDown: 0x28,
        ArrowUp: 0x26,
        // Numpad
        NumLock: 0x90,
        NumpadDivide: 0x6f,
        NumpadMultiply: 0x6a,
        NumpadSubtract: 0x6d,
        NumpadAdd: 0x6b,
        NumpadEnter: 0x0d,
        Numpad1: 0x61,
        Numpad2: 0x62,
        Numpad3: 0x63,
        Numpad4: 0x64,
        Numpad5: 0x65,
        Numpad6: 0x66,
        Numpad7: 0x67,
        Numpad8: 0x68,
        Numpad9: 0x69,
        Numpad0: 0x60,
        NumpadDecimal: 0x6e,
        // Modifiers (physical position — logical state sent via ctrlKey etc.)
        ControlLeft: 0x11,
        ShiftLeft: 0x10,
        AltLeft: 0x12,
        MetaLeft: 0x5b,
        ControlRight: 0x11,
        ShiftRight: 0x10,
        // VK_RMENU, not VK_MENU: on a European layout the right Alt is
        // AltGr. As 0x12 it reached Wolf and Sunshine as the LEFT Alt, and
        // AltGr+E on a French host typed no € (issue #44, 29/10/2026).
        AltRight: 0xa5,
        MetaRight: 0x5c,
        // Context menu
        ContextMenu: 0x5d,
        // International
        IntlRo: 0x73, // JIS \ key — backend applies SS_KBE_FLAG_NON_NORMALIZED
        IntlYen: 0xff, // VK_OEM_AUTO (yen sign)
        Lang1: 0xf2, // VK_HANGUL
        Lang2: 0xf1, // VK_HANJA
        Lang3: 0xf4, // VK_KATAKANA
        Lang4: 0xf3, // VK_HIRAGANA
        Lang5: 0xf5, // VK_ZENKAKU
    });

    static codeToWindowsVk(code) {
        return Object.hasOwn(StreamView.WINDOWS_VK_BY_CODE, code)
            ? StreamView.WINDOWS_VK_BY_CODE[code]
            : 0;
    }

    /** Every physical key the stream can send, for the keyboard mapping. */
    static get KEY_CODES() {
        return Object.keys(StreamView.WINDOWS_VK_BY_CODE);
    }

    // What the US layout prints on each printable key: e.code → [plain, shifted].
    //
    // This is NOT used to type anything. It is used to answer one question —
    // "did the client's layout produce the same character the host would get
    // from this position?" — because the whole protocol below us is positional:
    // codeToWindowsVk() sends the POSITION, and the host resolves it through
    // ITS OWN layout, which is US-normalized by contract (Limelight.h:704).
    //
    // When the answer is yes (every key of a US client, and most keys of an
    // AZERTY one), the message stays exactly what it was before layout fidelity
    // existed and the host path is untouched. Only a genuinely divergent key —
    // AZERTY's A/Z/Q/W/M, its digit row, its punctuation — carries a character
    // and takes the new path. That is what keeps this change from costing
    // anything to the people it cannot help.
    static US_LAYOUT_CHARS = {
        KeyA: ['a', 'A'],
        KeyB: ['b', 'B'],
        KeyC: ['c', 'C'],
        KeyD: ['d', 'D'],
        KeyE: ['e', 'E'],
        KeyF: ['f', 'F'],
        KeyG: ['g', 'G'],
        KeyH: ['h', 'H'],
        KeyI: ['i', 'I'],
        KeyJ: ['j', 'J'],
        KeyK: ['k', 'K'],
        KeyL: ['l', 'L'],
        KeyM: ['m', 'M'],
        KeyN: ['n', 'N'],
        KeyO: ['o', 'O'],
        KeyP: ['p', 'P'],
        KeyQ: ['q', 'Q'],
        KeyR: ['r', 'R'],
        KeyS: ['s', 'S'],
        KeyT: ['t', 'T'],
        KeyU: ['u', 'U'],
        KeyV: ['v', 'V'],
        KeyW: ['w', 'W'],
        KeyX: ['x', 'X'],
        KeyY: ['y', 'Y'],
        KeyZ: ['z', 'Z'],
        Digit1: ['1', '!'],
        Digit2: ['2', '@'],
        Digit3: ['3', '#'],
        Digit4: ['4', '$'],
        Digit5: ['5', '%'],
        Digit6: ['6', '^'],
        Digit7: ['7', '&'],
        Digit8: ['8', '*'],
        Digit9: ['9', '('],
        Digit0: ['0', ')'],
        Minus: ['-', '_'],
        Equal: ['=', '+'],
        BracketLeft: ['[', '{'],
        BracketRight: [']', '}'],
        Backslash: ['\\', '|'],
        Semicolon: [';', ':'],
        Quote: ["'", '"'],
        Backquote: ['`', '~'],
        Comma: [',', '<'],
        Period: ['.', '>'],
        Slash: ['/', '?'],
        Space: [' ', ' '],
        // The numpad prints digits on every layout, and its VKs (VK_NUMPAD0…)
        // are position-free already — never divergent, never worth a character.
        NumpadDivide: ['/', '/'],
        NumpadMultiply: ['*', '*'],
        NumpadSubtract: ['-', '-'],
        NumpadAdd: ['+', '+'],
        NumpadDecimal: ['.', '.'],
    };

    /**
     * The character this keystroke produced on the client, and whether the US
     * layout would have produced something else at the same position.
     *
     * Both halves are needed because the two kinds of host use them
     * differently, and only the backend knows which kind it is talking to
     * (see InputMsg::resolveKey):
     *
     *  - The native host resolves the CHARACTER in its own real layout, so it
     *    wants it for every printable key — including the ones that happen to
     *    agree with US. A US-layout viewer on a French host pressed the key
     *    marked A, meant `q`, and used to get `a`: nothing about that keystroke
     *    diverges from US, and it was wrong all the same. What the position
     *    must be compared against is the HOST's layout, which the client cannot
     *    know — so it stops guessing and always says which character it meant.
     *  - A Sunshine host cannot resolve a character at all; the best it can do
     *    is re-interpret a letter's virtual key in its active layout. That is
     *    worth doing only when the client's character actually differs from the
     *    US one, hence `nonUs`: for everyone else it would swap a deterministic
     *    scancode for one Sunshine derives from its own thread's layout, for no
     *    gain.
     *
     * @param {KeyboardEvent} e
     * @returns {{char: string, nonUs: boolean}|null}
     */
    static clientChar(e) {
        const key = e.key;
        // Anything with a name rather than a character: Enter, ArrowUp, F1,
        // Shift, and the 'Dead' of a pending dead key (whose composed result
        // arrives as a plain character on the NEXT keydown, and is handled
        // there for free).
        if (typeof key !== 'string' || [...key].length !== 1) return null;

        // AltGr is a layout feature, not a chord: € ~ # @ on AZERTY, and the US
        // position has no character for it at all — so it is non-US by
        // definition. (Windows reports AltGr as Ctrl+Alt, so this has to be
        // decided before anything treats the keystroke as a chord.)
        let altGraph = false;
        try {
            altGraph = typeof e.getModifierState === 'function' && e.getModifierState('AltGraph');
        } catch {
            altGraph = false;
        }
        if (altGraph) return { char: key, nonUs: true };

        // A real Ctrl/Meta chord goes through here unchanged: e.key is still the
        // layout's character, so Ctrl+A on AZERTY reads 'a' and is marked non-US
        // against the 'q' at that position — precisely the case that used to
        // reach the host as Ctrl+Q.
        const us = StreamView.US_LAYOUT_CHARS[e.code];
        // A key US has no character for at all (IntlBackslash, …) is non-US too.
        if (!us) return { char: key, nonUs: true };
        return { char: key, nonUs: key !== us[e.shiftKey ? 1 : 0] };
    }

    /**
     * Whether the Ctrl and Alt of a keystroke chose its character rather than
     * made a shortcut: AltGr (Chrome on Windows reports it as Ctrl+Alt with
     * AltGraph, on Linux as AltGraph alone), a left Ctrl+Alt that typed what
     * AltGr types there (Windows takes the one for the other: € on AZERTY's E),
     * or a Mac's Option, which composes characters as AltGr does ({ [ | ~ € on
     * the Mac's AZERTY). Said so, the host lets them go when its own layout
     * does not need them: "@" from a French AltGr is Shift+2 on a US host, "{"
     * from Option is Shift+[. Ctrl+Alt+T, which types its plain t, stays a
     * shortcut.
     *
     * @param {KeyboardEvent} e
     * @param {boolean} apple the client's keyboard is a Mac's
     * @param {Map<string, string>|null} map navigator.keyboard's layout map
     * @returns {boolean}
     */
    static altGraphLevel(e, apple, map) {
        let altGraph = false;
        try {
            altGraph = typeof e.getModifierState === 'function' && e.getModifierState('AltGraph');
        } catch {
            altGraph = false;
        }
        if (altGraph) return true;
        if (apple) return !!(e.altKey && !e.ctrlKey && !e.metaKey);
        if (e.ctrlKey && e.altKey && !e.shiftKey && !e.metaKey && map) {
            const plain = map.get(e.code);
            return typeof plain === 'string' && e.key !== plain && e.key !== plain.toUpperCase();
        }
        return false;
    }

    /**
     * The character a keystroke carries to the host, or null where its
     * position is what counts.
     *
     * A shortcut names a key, not a character: Ctrl, Cmd (the host's Windows
     * key) or an Alt that is not AltGr. A letter keeps its character — Ctrl+A
     * on an AZERTY is the host's A, not the Q of its position — and anything
     * else goes by its position, as a keyboard plugged into the host would
     * send it: Ctrl+1 on an AZERTY is Ctrl+1, where its "&" was Ctrl+Shift+7
     * on a US host. Decided at the press, which its release and the heartbeat
     * replay.
     *
     * @param {KeyboardEvent} e
     * @param {{char: string, nonUs: boolean}|null} cc clientChar(e)
     * @param {boolean} altGraph altGraphLevel(e, …)
     * @returns {{char: string, nonUs: boolean}|null}
     */
    static keyChar(e, cc, altGraph) {
        if (!cc) return null;
        const shortcut = (e.ctrlKey || e.metaKey || e.altKey) && !altGraph;
        if (shortcut && !/^[A-Za-z]$/.test(cc.char)) return null;
        return cc;
    }

    // Cache navigator.keyboard.getLayoutMap() to resolve a physical key code
    // (e.code) to its printed label for the active layout. Used by combo
    // detection so Cmd+Option+Ctrl+{Q,X,Z,M} matches the labelled key on
    // AZERTY/other layouts rather than the QWERTY physical position. Refreshes
    // on layoutchange. No-op where the API is unavailable.
    async _loadKeyboardLayoutMap() {
        this._layoutMap = null;
        const kb = navigator.keyboard;
        if (!kb || typeof kb.getLayoutMap !== 'function') return;
        try {
            this._layoutMap = await kb.getLayoutMap();
            if (typeof kb.addEventListener === 'function') {
                kb.addEventListener('layoutchange', async () => {
                    try {
                        this._layoutMap = await kb.getLayoutMap();
                    } catch {
                        /* keep previous map */
                    }
                });
            }
        } catch {
            this._layoutMap = null;
        }
    }

    /**
     * An AltGr keystroke the layout has no character for: a dead key, or
     * nothing at all. Chrome on Windows names neither 'Dead' — e.key reads the
     * key's plain character, as if AltGr were not held: 'é' for AltGr+2 on
     * AZERTY, whose tilde then comes composed with the next key ("~" with the
     * Space). Sent as that 'é', it typed "é~" on the native host for one tilde
     * (12/10/2026). The layout map holds each key's plain character, which a
     * real AltGr character ('#' for AltGr+3) is not. A left Ctrl+Alt chord
     * reports Control and Alt, not AltGraph, and stays a chord.
     *
     * @param {KeyboardEvent} e
     * @param {Map<string, string>|null} map navigator.keyboard's layout map
     * @returns {boolean}
     */
    static isAltGrWithoutChar(e, map) {
        if (!map || typeof e.key !== 'string' || [...e.key].length !== 1) return false;
        let altGraph = false;
        try {
            altGraph = typeof e.getModifierState === 'function' && e.getModifierState('AltGraph');
        } catch {
            altGraph = false;
        }
        return altGraph && map.get(e.code) === e.key;
    }

    // Align the host's toggle-lock state with the client's. The Moonlight
    // protocol has no lock-state field, so we send the client's lock states
    // to the backend, which reads the host's REAL state (when the streamed
    // host is the backend machine) and taps only the locks that differ —
    // blindly tapping here turned locks OFF on hosts that booted with them
    // on. Runs once per session — subsequent presses pass through as normal
    // toggles. getModifierState only works on a real KeyboardEvent.
    _syncLockState(e) {
        this._locksSynced = true;
        if (typeof e.getModifierState !== 'function') return;
        // For the lock key being pressed right now, getModifierState already
        // reflects the post-toggle value while the host will still receive
        // this very keydown as a toggle — send the pre-toggle state so both
        // sides land on the same final value.
        const state = (name) =>
            e.code === name ? !e.getModifierState(name) : e.getModifierState(name);
        this.webrtc.send({
            type: 'locksync',
            // An Apple keyboard has no NumLock to read, and its keypad always
            // types digits: NumLock on, at the PC. Read as off, the PC's keypad
            // would type arrows from the first key on (26/10/2026). Its Clear
            // key carries the NumLock code: pressed first, the PC toggles after
            // the sync, so the sync says off and the PC ends on.
            numLock: this._appleKeyboard ? e.code !== 'NumLock' : state('NumLock'),
            capsLock: state('CapsLock'),
            scrollLock: state('ScrollLock'),
        });
    }

    handleKeyDown(e) {
        // Ignore all keyboard input while the stream is being shut down
        if (this._quitting) return;
        // Any keystroke is a user gesture: flush a host-clipboard write that
        // was denied for lack of transient activation (Safari/Firefox).
        if (this._pendingClipboardWrite) this._flushPendingClipboard();
        // Soft-keyboard events on the capture element are handled by its own
        // listeners (beforeinput/keydown) — don't double-process here.
        if (e.target === this._kbdCapture) return;
        // A keystroke still waiting for its composed character goes out first:
        // the host must see the two presses in the order they were made.
        if (this._composedKey) this._flushComposedKey();
        // The OK that opened the remote's menu, still held: its repeats land
        // on the menu's first button the moment it takes the focus, and press
        // it — the menu closed again under the finger (measured on a Freebox).
        if (this._okHold && this._okHold.fired && e.key === 'Enter' && !e.code) {
            e.preventDefault();
            return;
        }
        // A remote's colour key is "back" (RemoteNav): over the bare stream it
        // opens the stream's menu — RemoteNav closes it again. Never the
        // host's: its code reads MediaStop, Eject or BrowserSearch.
        if (RemoteNav.isRemoteBackKey(e)) {
            e.preventDefault();
            if (RemoteNav.isActive() && RemoteNav.backKeyFresh(e)) this._openRemoteMenu();
            return;
        }
        // A dialog over the stream owns the keyboard. Forwarding its keystrokes
        // to the host — and preventDefault-ing them — made Ctrl+C on the share
        // popin's PIN do nothing locally while sending a copy chord to the game.
        // The Mac's key field is a text field, and the stream's own.
        if (e.target !== this._keyField && StreamView.isLocalKeyboardTarget(e.target)) return;
        // A keystroke that missed the Mac's key field (a toolbar button kept
        // the focus): the next ones go through it.
        if (this._keyField && e.target !== this._keyField) this._focusKeyField();
        // The remote's menu is up: nothing reaches the host. Its buttons have
        // the keys through the focus (RemoteNav moves it there).
        if (this._remoteMenu && this._remoteMenu.isOpen) {
            e.preventDefault();
            return;
        }
        // A key the host has no code for — a remote's colour or app keys
        // (no code, keyCode 0), an IME's 229 — has nothing to press there.
        if (!e.code && (!e.keyCode || e.keyCode === 229)) {
            e.preventDefault();
            return;
        }
        if (RemoteNav.isActive() && this._remoteOkDown(e)) return;
        if (this._remotePointerOn && this._remotePointerActive() && this._remotePointerKeyDown(e))
            return;

        // Cmd ↔ Ctrl between a Mac and a PC (util/ShortcutSwap.js): from here
        // on, `e` is the keystroke as the host is to see it. `real` is the one
        // this browser saw, for what stays local — its own paste event, the
        // stream's control combos, the character its layout types.
        // The viewer's key mapping, when there is one, does the same (and the
        // swap with it): see util/KeyMapping.js.
        const real = e;
        if (this._keyMapper) e = this._keyMapper.hostEvent(real);
        else if (this._cmdCtrlSwap) e = hostKeyEvent(real);
        // A key the mapping turns off: nothing for the host, nor for the page.
        if (/** @type {{ignored?: boolean}} */ (e).ignored) {
            real.preventDefault();
            return;
        }

        // Before anything else reads this event: a modifier the local OS ate
        // the key-up of is still down on the host, and this event says so.
        // Above the auto-repeat branch on purpose — a held movement key then
        // clears the drift on its own, without the player doing anything.
        this._reconcileModifiers(e);
        this._markAltGrCtrl(real);
        // A Cmd starts out alone; any other key pressed after it makes it a
        // chord's.
        if (!e.repeat) {
            this._metaAloneCode = e.code === 'MetaLeft' || e.code === 'MetaRight' ? e.code : null;
        }

        // OS auto-repeat (e.repeat) is forwarded, because nothing on the host
        // would produce it otherwise: typematic is generated by the keyboard
        // controller, not by Windows, so a key injected with SendInput — the
        // native host's path, and Sunshine's — yields exactly one character no
        // matter how long it is held. Dropping these left a held key doing
        // nothing at all.
        //
        // Only a press the host actually received repeats: the branches below
        // deliberately swallow theirs (a control combo is a one-shot action, and
        // re-arming the clipboard bridge on every repeat would paste in a loop),
        // and _heldPhysKeys is exactly the set that went out.
        //
        // Except when this browser streams its own machine. The host injects
        // into the foreground window, which is this one: its press of a key
        // already down comes straight back here as a repeat, went out again,
        // was injected again — forty-odd presses a second of every held key,
        // for as long as the stream lasted. There the keyboard is local, and
        // its own typematic already repeats on the host; nothing to forward.
        if (e.repeat) {
            e.preventDefault();
            if (this._selfStream) return;
            const held = this._heldPhysKeys.get(e.code);
            if (!held) return;
            // The repeat replays the press the host actually received — its
            // character, its mouse mode and its AltGr included, or the host
            // would resolve the repeats, then the release, through another
            // path than the press: a key held in gaming mode turned into a
            // character after the first repeat.
            this._sendKeyEvent({
                ...held,
                type: 'keydown',
                ctrlKey: e.ctrlKey,
                shiftKey: e.shiftKey,
                altKey: e.altKey,
                metaKey: e.metaKey,
            });
            return;
        }

        // Sync lock keys to the host once, on the first real keyboard event.
        if (!this._locksSynced) this._syncLockState(e);

        // ── CSS fallback fullscreen Escape ─────────────────────────────────
        // When in CSS fake fullscreen (no native Fullscreen API), Escape
        // exits the CSS fullscreen rather than being forwarded to the host.
        if (this._cssFullscreen && e.key === 'Escape') {
            e.preventDefault();
            this._exitCssFallbackFullscreen();
            return;
        }

        // ── Ctrl/Cmd+V: local→host clipboard paste ─────────────────────────
        // When the backend shares the host clipboard, neither forward nor
        // preventDefault the paste chord: letting the browser run its default
        // action fires the native 'paste' event — the only permission-free
        // way to read the local clipboard. handlePaste() then ships the text
        // and the backend replays the chord AFTER committing the clipboard.
        // If no paste event follows (empty/non-text local clipboard), a short
        // timer forwards the swallowed keydown so host-side Ctrl+V still
        // pastes the HOST's own clipboard.
        //
        // Only the chord the LOCAL system pastes with can ever produce that
        // native event: Cmd+V on Apple, Ctrl+V everywhere else. macOS fires
        // nothing for Ctrl+V, so routing it through here bought a 150ms wait
        // and a swallowed key-up for a paste event that was never coming —
        // and the swallowed release left V held on the host, where typematic
        // turned one paste into an endless one. Ctrl+V on a Mac is a plain
        // keystroke again: the host pastes its own clipboard, immediately.
        const pasteChord = this._appleKeyboard ? real.metaKey && !real.ctrlKey : real.ctrlKey;
        if (
            this._clipboardEnabled &&
            pasteChord &&
            !e.altKey &&
            !e.shiftKey &&
            (e.key === 'v' || e.key === 'V')
        ) {
            if (this._pendingPasteKey) clearTimeout(this._pendingPasteKey.timer);
            this._pendingPasteKey = {
                code: e.code,
                keydownMsg: {
                    type: 'keydown',
                    keyCode: StreamView.codeToWindowsVk(e.code) || e.keyCode,
                    code: e.code,
                    key: e.key,
                    ctrlKey: e.ctrlKey,
                    shiftKey: e.shiftKey,
                    altKey: e.altKey,
                    metaKey: e.metaKey,
                },
                // Cmd-based paste (Mac): the host sees Cmd as the Win key, so
                // the backend must wrap the injected V with its own Ctrl. Not
                // with the swap: Cmd is the host's Ctrl then, already held.
                injectCtrl: !this._cmdCtrlSwap && e.metaKey && !e.ctrlKey,
                timer: setTimeout(() => this._sendPendingPasteKey(), 150),
            };
            return;
        }

        // ── Ctrl/Cmd+Alt+{Shift|Ctrl} combos ──
        //   Win: Ctrl+Alt+Shift+{Q,X,Z,M}
        //   Mac: Cmd+Option+Ctrl+{Q,X,Z,M}
        // Mac replaces Shift with Ctrl because Shift combos conflict with
        // system-level macOS keyboard shortcuts.
        // The keys the viewer actually holds: these combos are the stream's
        // own, read on this side, whatever the host is to see.
        const modCtrl = real.ctrlKey || real.metaKey;
        const isMac = /Mac/.test(navigator.platform);
        const modThird = isMac ? real.ctrlKey : real.shiftKey; // Ctrl on Mac, Shift elsewhere

        // ── Escape key ────────────────────────────────────────────────────
        // Prevent the browser from exiting fullscreen or releasing pointer
        // lock. The Fullscreen API defaults to exiting on Escape — we must
        // intercept it here so the key is forwarded to the host session as
        // a normal VK_ESCAPE keypress instead.
        if (e.key === 'Escape') {
            e.preventDefault();
            // In native fullscreen, Escape stays inside the host (Keyboard Lock
            // keeps it from exiting). Remind the user how to actually leave
            // fullscreen, since Escape no longer does it.
            if (document.fullscreenElement) {
                this._showFullscreenExitHint();
            }
            // Fall through to normal keydown handling below — VK_ESCAPE
            // (0x1B) will be sent to the host.
        }

        // ── Combo key detection ───────────────────────────────────────────
        // Dual detection: e.key (layout label) + e.code (physical position).
        //
        // Primary:   e.key — e.g. AZERTY Q key → e.key='q' → matches.
        // Fallback:  e.code — only used when e.key is NOT a simple a-z letter
        //            (AltGr on Windows can turn Q into ä on US-Intl layouts).
        //            This prevents false positives on AZERTY where pressing A
        //            at the physical KeyQ position would otherwise trigger Q.
        if (modCtrl && real.altKey && modThird) {
            // Resolve the printed label of the physical key. On macOS, holding
            // Option mangles e.key into a special char (Option+q → 'œ'), which
            // would force the e.code (QWERTY position) fallback and break AZERTY.
            // The layout map gives the real label (AZERTY: KeyA → 'q').
            const layoutLabel = this._layoutMap?.get(e.code);
            const k = (layoutLabel || e.key).toLowerCase();
            const c = e.code;
            // e.code fallback only when no layout map is available AND AltGr
            // altered e.key to a non-letter. With a layout map, k is reliable.
            const isLetter = /^[a-z]$/.test(k);
            const chk = (letter, code) =>
                k === letter || (!this._layoutMap && !isLetter && c === code);

            // Quit: Ctrl+Alt+Shift+Q (Win) / Cmd+Option+Ctrl+Q (Mac)
            if (chk('q', 'KeyQ')) {
                e.preventDefault();
                this._handleManualQuit();
                return;
            }
            // Fullscreen toggle: Ctrl+Alt+Shift+X (Win) / Cmd+Option+Ctrl+X (Mac)
            if (chk('x', 'KeyX')) {
                e.preventDefault();
                this.toggleFullscreen();
                return;
            }
            // Exit gaming mode: Ctrl+Alt+Shift+Z (Win) / Cmd+Option+Ctrl+Z (Mac)
            // Frees the mouse, releases the full keyboard lock and leaves
            // fullscreen — the single combo advertised by the overlay.
            if (chk('z', 'KeyZ')) {
                e.preventDefault();
                this._exitGamingMode();
                return;
            }
            // Header down: Ctrl+Alt+Shift+H (Win) / Cmd+Option+Ctrl+H (Mac).
            // Frees the mouse and brings the header over the picture, where
            // the handle has it; a mouse in gaming mode cannot reach the handle.
            if (chk('h', 'KeyH')) {
                e.preventDefault();
                if (!e.repeat) this._bringHeaderDown();
                return;
            }
            // Mouse mode toggle: Ctrl+Alt+Shift+M (Win) / Cmd+Option+Ctrl+M (Mac)
            if (chk('m', 'KeyM')) {
                e.preventDefault();
                this.toggleMouseMode();
                return;
            }

            // Sound off / on: Ctrl+Alt+Shift+S (Win) / Cmd+Option+Ctrl+S (Mac),
            // issue #29. Said on screen: in fullscreen the volume control,
            // and with it any sign of the change, is out of sight.
            if (chk('s', 'KeyS')) {
                e.preventDefault();
                if (!e.repeat) {
                    const muted = this.toggleMute();
                    Toast.info(t(muted ? 'stream.soundOff' : 'stream.soundOn'), {
                        durationMs: 1500,
                    });
                }
                return;
            }

            // Microphone open / cut: Ctrl+Alt+Shift+P (Win) / Cmd+Option+Ctrl+P
            // (Mac).
            if (chk('p', 'KeyP')) {
                e.preventDefault();
                if (!e.repeat) this._toggleMicSaid();
                return;
            }

            // Stats overlay open / closed: Ctrl+Alt+Shift+I (Win) /
            // Cmd+Option+Ctrl+I (Mac) — the same toggle as the menu's entry.
            if (chk('i', 'KeyI')) {
                e.preventDefault();
                if (!e.repeat) this._toggleStatsFromMenu();
                return;
            }

            // Switch host desktop: Ctrl+Alt+Shift+Left/Right (Win, Linux) /
            // Ctrl+Option+Cmd+Left/Right (Mac). Tested on e.code, not through
            // chk(): the arrows carry no layout label, and chk() only ever
            // resolves letters.
            if (e.code === 'ArrowLeft' || e.code === 'ArrowRight') {
                e.preventDefault();
                // Auto-repeat would run through every desktop on the host for
                // one held arrow. One press, one desktop.
                if (!e.repeat) this.sendDesktopSwitch(e.code === 'ArrowLeft' ? -1 : 1);
                return;
            }

            // The eye test's split screen, next view: Ctrl+Alt+Shift+G
            // (Win) / Cmd+Option+Ctrl+G (Mac), with its lab key only.
            if (this._mwsrSplit && chk('g', 'KeyG')) {
                e.preventDefault();
                if (!e.repeat) this._cycleMwsrSplit();
                return;
            }

            // Block ANY other triple-modifier combo from reaching the host.
            // Ctrl+Alt+Shift (Win) / Cmd+Option+Ctrl (Mac) combos that are NOT
            // mapped above are still streaming-control territory — they must not
            // be forwarded as regular keystrokes to the remote host.
            e.preventDefault();
            return;
        }

        // Use physical-position-based VK code (like moonlight-qt's SDL scancode→VK).
        // e.code is always layout-independent ("KeyQ" = top-left letter row).
        // e.keyCode may be layout-dependent on some browsers (VK_A for 'a' on
        // AZERTY instead of VK_Q), which breaks Sunshine's layout correction.
        // Fall back to e.keyCode only for unmapped codes.
        const vkCode = StreamView.codeToWindowsVk(e.code) || e.keyCode;
        // A dead key (AltGr+2's tilde on AZERTY): its character comes composed
        // with the next key. Said so, for the native host to leave it out.
        // Read on the real event: the layout is this browser's.
        //
        // A key the viewer mapped, or one pressed under a modifier the viewer
        // mapped, goes by its position alone: its character was chosen with
        // keys the host does not see (Option+E is "é" on a Mac).
        const positional = !!this._keyMapper && this._keyMapper.positional(real);
        const dead =
            !positional &&
            (real.key === 'Dead' || StreamView.isAltGrWithoutChar(real, this._layoutMap));
        // …and, for a printable key, which character the client's layout put
        // there — plus whether the US layout disagrees. What each host does with
        // that is InputMsg::resolveKey's business, not ours. A dead key has none
        // yet, whatever e.key reads.
        const typed = dead || positional ? null : StreamView.clientChar(real);
        // AltGr, or a Mac's Option, chose the character: the host lets their
        // Ctrl and Alt go for the key when its own layout does not need them
        // (Alt+Shift+[ was a shortcut on a US host, not "{"). With a key that
        // types nothing (Tab, F4, an arrow) they stay modifiers.
        const altGraph =
            !!typed && StreamView.altGraphLevel(real, this._appleKeyboard, this._layoutMap);
        const cc = StreamView.keyChar(real, typed, altGraph);
        const char = cc ? cc.char : null;
        const nonUs = cc ? cc.nonUs : false;

        // The printable key after a dead key: what it types is the browser's
        // composition, and Chrome on Windows does not put that in this event —
        // e.key still reads ' ' for the Space of "~", 'n' for the n of "ñ". It
        // comes in the keypress, which only fires if this keydown is left alone.
        // Never in gaming mode: a game's key does not wait, and there the dead
        // key itself goes by its position and the host composes.
        if (this._deadPending && !dead && cc && !e.ctrlKey && !e.metaKey && !this._gamingMode) {
            this._deadPending = false;
            this._deferComposedKey(e, vkCode, cc);
            // A Mac typing into its key field: the browser composed it already,
            // "~" on the Space itself, and fires no keypress (the keyCode of an
            // IME's keystroke says so). Nothing to wait for, and the keydown,
            // the IME's, is left alone all the same.
            if (e.keyCode === 229) this._flushComposedKey();
            return;
        }
        if (dead) this._deadPending = true;
        else if (!StreamView.MODIFIER_CODES.has(e.code)) this._deadPending = false;

        e.preventDefault();

        // ── Cmd+key on an Apple keyboard: send a tap, not a hold ──────────
        // macOS never delivers the keyup of a key pressed while Cmd is down.
        // The keydown for KeyC arrives, its keyup never does, so _heldPhysKeys
        // keeps KeyC forever and the 100ms heartbeat re-asserts it — guest
        // typematic then turns one Cmd+C into "ccccccc…". Release it ourselves
        // right away, and remember to swallow the keyup if the OS relents (it
        // does when the user lets go of Cmd before the letter).
        // Cmd itself keeps its normal press/release: it is the host's Windows
        // key, for Win+E and the like. Pressed alone, it no longer opens the
        // Start menu (see handleKeyUp).
        // macOS's habit follows the real Cmd, wherever the swap sends it.
        if (this._appleKeyboard && real.metaKey && !StreamView.MODIFIER_CODES.has(e.code)) {
            // Cmd+C with the shared clipboard copies on the host, as Cmd+V
            // pastes there: sent as is it would be Win+C, which copies nothing.
            // With the swap it is Ctrl+C there already, and goes as it is.
            if (
                this._clipboardEnabled &&
                !this._cmdCtrlSwap &&
                !e.ctrlKey &&
                !e.altKey &&
                !e.shiftKey &&
                (e.key === 'c' || e.key === 'C')
            ) {
                this._sendCopyChord();
                this._metaTapCodes.add(e.code);
                return;
            }
            // No `hold`: a tap has nothing to hold through a stall.
            const tap = {
                keyCode: vkCode,
                code: e.code,
                key: e.key,
                char,
                nonUs,
                dead,
                gaming: !!this._gamingMode,
                altGraph,
                ctrlKey: e.ctrlKey,
                shiftKey: e.shiftKey,
                altKey: e.altKey,
                metaKey: e.metaKey,
            };
            this._sendKeyEvent({ type: 'keydown', ...tap });
            this._sendKeyEvent({ type: 'keyup', ...tap });
            this._metaTapCodes.add(e.code);
            return;
        }

        // _sendKeyEvent remembers the matching keyup, so the key can be released
        // if focus is lost before the real keyup fires (modifier flags are
        // cleared on release) and so the held-input heartbeat reports it.
        this._sendKeyEvent({
            type: 'keydown',
            keyCode: vkCode,
            // Keep e.code for backend to detect IntlBackslash/IntlRo
            code: e.code,
            key: e.key,
            char,
            nonUs,
            dead,
            hold: this._holdsThroughStall(e.code),
            // The client's mouse mode at the press: under "auto" the host
            // plays gaming mode by key positions (InputMsg::resolveKey).
            gaming: !!this._gamingMode,
            altGraph,
            ctrlKey: e.ctrlKey,
            shiftKey: e.shiftKey,
            altKey: e.altKey,
            metaKey: e.metaKey,
        });
    }

    /**
     * Hold back the printable keystroke that follows a dead key, until the
     * browser has said what the two compose to. Its keydown is left without
     * preventDefault() so that the keypress carrying the composition fires;
     * handleKeyPress() collects it and cancels that one instead. The press goes
     * out at the first of: its own release, the next keydown, or 50 ms — with
     * the composed character when one came, with the key's own otherwise.
     *
     * The position is unchanged, so a Sunshine host, which gets the dead key as
     * a position too and composes on its side, sees the same two presses as
     * before. Only the native host, which types the character, gets the "~".
     */
    _deferComposedKey(e, vkCode, cc) {
        this._dropComposedKey();
        this._composedKey = {
            code: e.code,
            msg: {
                type: 'keydown',
                keyCode: vkCode,
                code: e.code,
                key: e.key,
                char: cc.char,
                nonUs: cc.nonUs,
                dead: false,
                hold: this._holdsThroughStall(e.code),
                gaming: !!this._gamingMode,
                altGraph: StreamView.altGraphLevel(e, this._appleKeyboard, this._layoutMap),
                ctrlKey: e.ctrlKey,
                shiftKey: e.shiftKey,
                altKey: e.altKey,
                metaKey: e.metaKey,
            },
            chars: [],
            timer: setTimeout(() => this._flushComposedKey(), 50),
        };
    }

    /** The keypress of a keystroke held back by _deferComposedKey(). */
    handleKeyPress(e) {
        if (!this._composedKey || e.target === this._kbdCapture) return;
        e.preventDefault();
        if (typeof e.key === 'string' && [...e.key].length === 1)
            this._composedKey.chars.push(e.key);
    }

    _flushComposedKey() {
        const pending = this._composedKey;
        if (!pending) return;
        clearTimeout(pending.timer);
        this._composedKey = null;
        // One keypress: the composition ("~" from the tilde and Space). Two:
        // the pair did not compose ("~" then "z"), and the key types its own,
        // the last one — the accent is lost there, as on a single key press
        // there is room for one character only.
        const composed = pending.chars.length
            ? pending.chars[pending.chars.length - 1]
            : pending.msg.char;
        const msg = { ...pending.msg, char: composed };
        if (composed !== pending.msg.char) msg.nonUs = true;
        this._sendKeyEvent(msg);
    }

    _dropComposedKey() {
        if (!this._composedKey) return;
        clearTimeout(this._composedKey.timer);
        this._composedKey = null;
    }

    /**
     * A Mac composes a dead key for a text field only. On the page itself,
     * Chrome and Safari both report Option+n as 'Dead' and the Space after it
     * as ' ', in every event, cancelled or not: the "~" is nowhere, and the
     * native host typed a space for every tilde (Chrome 126 and Safari 27, a
     * French Mac, 24/10/2026). In a field the next keystroke reads the
     * composition itself, "~" on the Space and "ñ" on the n, even with the
     * dead key's keydown cancelled. So a Mac's keys go through this invisible
     * field, emptied as the compositions land in it.
     *
     * Not on a touch device, where a field brings up the on-screen keyboard,
     * and not in gaming mode (see _focusKeyField).
     */
    _buildKeyField() {
        if (this._keyField || !IS_APPLE || IS_IOS || IS_TOUCH_DEVICE) return;
        this._keyField = StreamView.createKeyField();
        (this._rootEl || document.body).appendChild(this._keyField);
        // A click on the picture leaves the focus nowhere: give it back.
        this._onKeyFieldPointerUp = (e) => {
            if (!StreamView.isLocalKeyboardTarget(e.target)) this._focusKeyField();
        };
        document.addEventListener('pointerup', this._onKeyFieldPointerUp, true);
        this._focusKeyField();
    }

    /** The key field itself: invisible, and empty once a composition is in. */
    static createKeyField() {
        const field = document.createElement('textarea');
        field.className = 'stream-kbd-capture';
        field.setAttribute('autocomplete', 'off');
        field.setAttribute('autocorrect', 'off');
        field.setAttribute('autocapitalize', 'off');
        field.setAttribute('spellcheck', 'false');
        field.setAttribute('aria-hidden', 'true');
        field.setAttribute('tabindex', '-1');
        const empty = () => {
            field.value = '';
        };
        // Never from inside a composition: emptied under it, the field ends it.
        field.addEventListener('input', (e) => {
            const ev = /** @type {InputEvent} */ (e);
            if (!ev.isComposing && !/Composition/.test(ev.inputType || '')) empty();
        });
        field.addEventListener('compositionend', () => setTimeout(empty, 0));
        return field;
    }

    /**
     * The keyboard back on the Mac's key field, unless a text field or a
     * dialog of the page has it. Never in gaming mode: there a dead key goes
     * by its position, and a field's press-and-hold (the accents of a held
     * letter) would stop the repeats of a held key.
     */
    _focusKeyField() {
        const field = this._keyField;
        if (!field || this._gamingMode || this._quitting) return;
        const active = document.activeElement;
        if (active === field || (active && StreamView.isLocalKeyboardTarget(active))) return;
        try {
            field.focus({ preventScroll: true });
        } catch {
            field.focus();
        }
    }

    _removeKeyField() {
        if (!this._keyField) return;
        document.removeEventListener('pointerup', this._onKeyFieldPointerUp, true);
        this._keyField.blur();
        this._keyField.remove();
        this._keyField = null;
    }

    handleKeyUp(e) {
        if (e.target === this._kbdCapture) return;
        // Its press, held back for a composition, goes out before its release.
        if (this._composedKey && this._composedKey.code === e.code) this._flushComposedKey();
        // Ahead of the dialog exclusion: the OK that opened the remote's menu
        // comes back up on the menu's button, and its hold must end there.
        if (this._okHold && this._remoteOkUp(e)) return;
        // A colour key's release: its press never went to the host.
        if (RemoteNav.isRemoteBackKey(e)) {
            e.preventDefault();
            return;
        }
        // An arrow that was steering the pointer: its press never went to the
        // host, neither does its release — even if the mode went off meanwhile.
        if ((this._remotePointer || this._remotePointerOn) && this._remotePointerKeyUp(e)) return;
        // Same exclusion as handleKeyDown: a release whose press was never sent
        // would land on the host as an unmatched key-up.
        if (e.target !== this._keyField && StreamView.isLocalKeyboardTarget(e.target)) return;
        if (!e.code && (!e.keyCode || e.keyCode === 229)) {
            e.preventDefault();
            return;
        }
        // The same view of the key as its press had (see handleKeyDown).
        const real = e;
        if (this._keyMapper) e = this._keyMapper.hostEvent(real);
        else if (this._cmdCtrlSwap) e = hostKeyEvent(real);
        if (/** @type {{ignored?: boolean}} */ (e).ignored) {
            real.preventDefault();
            return;
        }
        // The menu takes its keys down and up; and the release of the OK that
        // picked one of its buttons comes after the menu is gone — its press
        // never went to the host, so neither does it. Same once Stop was
        // chosen (from the menu's "leave or stop" question, say): a release of
        // a key the host does not hold has nothing to release.
        const held = this._heldPhysKeys.has(e.code) || this._heldPhysKeys.has(e.keyCode);
        if (
            (this._remoteMenu && this._remoteMenu.isOpen) ||
            (!held && performance.now() - this._remoteMenuClosedAt < 1000) ||
            (!held && this._manualQuitting)
        ) {
            e.preventDefault();
            return;
        }
        // Above every branch below, all of which return early.
        this._reconcileModifiers(e);
        // A key the meta-tap branch already released: its press is long gone
        // from the host, so this late release must not land unmatched.
        if (this._metaTapCodes && this._metaTapCodes.delete(e.code)) {
            e.preventDefault();
            this._forgetHeldKey(e.code);
            return;
        }
        // A modifier sendDesktopSwitch() released on the host to get a clean
        // chord: the host has already seen it go up, so the physical release
        // now arriving must not be sent a second time.
        if (this._swallowKeyUpCodes && this._swallowKeyUpCodes.delete(e.code)) {
            e.preventDefault();
            this._forgetHeldKey(e.code);
            return;
        }
        // Cmd coming back up: sweep out anything still held whose keyup macOS
        // ate — keys pressed BEFORE Cmd joined them, which the meta-tap branch
        // never saw. Done here, before Cmd's own release goes out, so the host
        // sees the chord break up in the order a real keyboard would send it.
        if (this._appleKeyboard && (real.code === 'MetaLeft' || real.code === 'MetaRight')) {
            this._releaseKeysHeldUnderMeta();
        }
        // The host's Windows key coming back up: the real Cmd, or with the swap
        // the Mac's Ctrl.
        if (this._appleKeyboard && (e.code === 'MetaLeft' || e.code === 'MetaRight')) {
            // A Cmd pressed and let go of alone is a Mac's reflex, not a
            // request for the Start menu: Cmd is where a Mac's hand rests for
            // its shortcuts, and macOS's own screenshot keys leave it alone
            // once its thumbnail takes the letters. A Ctrl tap while the
            // Windows key is still down makes it a chord's. The Start menu
            // stays one click away, on the toolbar's Windows key and Ctrl+Esc.
            if (
                this._metaAloneCode === e.code &&
                this._heldPhysKeys.has(e.code) &&
                StreamView.metaAloneOpensStart(this.host)
            ) {
                this._tapCtrlUnderMeta();
            }
        }
        if (this._metaAloneCode === e.code) this._metaAloneCode = null;
        // Clipboard paste chord: the backend injected V down+up itself —
        // swallow the real keyup so the host doesn't get an unmatched release.
        if (this._suppressPasteKeyUpCode && e.code === this._suppressPasteKeyUpCode) {
            this._suppressPasteKeyUpCode = null;
            e.preventDefault();
            this._forgetHeldKey(e.code);
            return;
        }
        // V released before its 'paste' event arrived: flush the swallowed
        // keydown now so the keyup below doesn't land unmatched on the host.
        if (this._pendingPasteKey && e.code === this._pendingPasteKey.code) {
            this._sendPendingPasteKey();
            // A Cmd+V flush asks the backend to inject the whole chord; the
            // release below would be a second, unmatched one.
            if (this._suppressPasteKeyUpCode === e.code) {
                this._suppressPasteKeyUpCode = null;
                e.preventDefault();
                this._forgetHeldKey(e.code);
                return;
            }
        }
        e.preventDefault();
        // Streaming its own machine, the host's injected release lands here
        // too, for a key this view already let go of: sent back, it is
        // injected again and comes back again, forever. A release of a key
        // not held is only ever that echo there.
        if (this._selfStream && !this._heldPhysKeys.has(e.code)) return;
        const vkCode = StreamView.codeToWindowsVk(e.code) || e.keyCode;
        this._sendKeyEvent({
            type: 'keyup',
            keyCode: vkCode,
            code: e.code,
            key: e.key,
            // Replay the press's character, never recompute it from this event:
            // releasing Shift before the letter changes what e.key reads, and a
            // release resolved differently from its press leaves the key held on
            // the host — Sunshine identifies a key by (keyCode, flags), so a
            // normalized press and a non-normalized release are two keys, and
            // the first one never comes back up.
            char: this._heldPhysKeys.get(e.code)?.char ?? null,
            nonUs: this._heldPhysKeys.get(e.code)?.nonUs ?? false,
            dead: this._heldPhysKeys.get(e.code)?.dead ?? false,
            gaming: this._heldPhysKeys.get(e.code)?.gaming ?? false,
            altGraph: this._heldPhysKeys.get(e.code)?.altGraph ?? false,
            ctrlKey: e.ctrlKey,
            shiftKey: e.shiftKey,
            altKey: e.altKey,
            metaKey: e.metaKey,
        });
    }

    // Release every physically-held key and mouse button on the host. Called
    // when the window loses focus or goes hidden: the OS may eat the keyup (Win
    // key → Start menu, Alt+Tab), which would otherwise leave a modifier stuck
    // on the host. Mouse buttons have the same hole in gaming mode, where a
    // mouseup arriving after focus loss is dropped by the _mouseFocused gate.
    _releaseAllPhysKeys() {
        // A press still held back would go out after the releases below, with
        // no keyup ever coming for it: it is dropped instead.
        if (this._composedKey) {
            clearTimeout(this._composedKey.timer);
            this._composedKey = null;
        }
        this._deadPending = false;
        if (this._keyMapper) this._keyMapper.reset();
        // Cmd+Tab away from the stream: macOS keeps the Tab, so the host saw
        // the Windows key alone, and letting go of it below would open the
        // Start menu there.
        if (this._appleKeyboard && StreamView.metaAloneOpensStart(this.host)) {
            this._releaseHeldMeta();
        }
        this._metaAloneCode = null;
        // Nothing stays held, so no late keyup is worth swallowing any more.
        if (this._metaTapCodes) this._metaTapCodes.clear();
        if (this._swallowKeyUpCodes) this._swallowKeyUpCodes.clear();
        if (this._heldPhysKeys && this._heldPhysKeys.size > 0) {
            for (const payload of this._heldPhysKeys.values()) {
                this.webrtc.send({
                    ...payload,
                    ctrlKey: false,
                    shiftKey: false,
                    altKey: false,
                    metaKey: false,
                });
            }
            this._heldPhysKeys.clear();
        }
        // A pinch's Ctrl went with the keys above; the pinch, if it goes on,
        // starts afresh.
        if (this._pinch) {
            clearTimeout(this._pinch.timer);
            this._pinch = null;
            this._pinchWheel.reset();
        }
        if (this._heldMouseButtons && this._heldMouseButtons.size > 0) {
            for (const button of this._heldMouseButtons) {
                this.webrtc.send({ type: 'mouseup', button });
            }
            this._heldMouseButtons.clear();
            this._dragCursor = null; // the drag it was latched for is over
        }
    }

    // =========================================================================
    // Held-input heartbeat (host-side watchdog — see backend MoonlightShim)
    // =========================================================================

    /**
     * Whether the host keeps a key pressed through a brief stall instead of
     * releasing it at the short grace period.
     *
     * Every key held in gaming mode: a game reads what is down, and a key let
     * go of then pressed again when the link wakes is a second press the
     * player never made — an "interact" or a reload fired twice. It used to be
     * the movement keys alone (WASD, the same positions as ZQSD, and the
     * arrows), until a Mac on Wi-Fi went silent for 300 ms every few seconds
     * under a held letter (bench of 09/11/2026). At the desktop a key keeps
     * the short period: there the host's typematic would type a held letter
     * again and again for the length of the stall.
     *
     * @param {string} _code the key's e.code (every key is treated alike)
     */
    _holdsThroughStall(_code) {
        return !!this._gamingMode;
    }

    /**
     * Physical codes of the keys that are modifiers rather than characters.
     *
     * The Apple Cmd workarounds skip them: a modifier's own keyup is always
     * delivered, and auto-releasing one would break the control combos, which
     * are held across several events (Cmd+Option+Ctrl+Q).
     */
    static MODIFIER_CODES = new Set([
        'ControlLeft',
        'ControlRight',
        'ShiftLeft',
        'ShiftRight',
        'AltLeft',
        'AltRight',
        'MetaLeft',
        'MetaRight',
        'CapsLock',
    ]);

    /**
     * The same keys, each against the DOM flag that says it is being held.
     *
     * CapsLock is deliberately absent. getModifierState('CapsLock') reports
     * the LOCK, not a key being held down, so reconciling against it would
     * release a key the viewer never pressed — and, with the lock on, never
     * let it go up at all.
     */
    static MODIFIER_FLAG_BY_CODE = new Map([
        ['ControlLeft', 'ctrlKey'],
        ['ControlRight', 'ctrlKey'],
        ['ShiftLeft', 'shiftKey'],
        ['ShiftRight', 'shiftKey'],
        ['AltLeft', 'altKey'],
        ['AltRight', 'altKey'],
        ['MetaLeft', 'metaKey'],
        ['MetaRight', 'metaKey'],
    ]);

    /** The DOM modifier-state name behind each of those flags. */
    static MODIFIER_STATE_BY_FLAG = {
        ctrlKey: 'Control',
        shiftKey: 'Shift',
        altKey: 'Alt',
        metaKey: 'Meta',
    };

    /**
     * Release every non-modifier key the host still believes is down.
     *
     * Called when Cmd comes back up on an Apple keyboard. The meta-tap branch
     * in handleKeyDown covers keys pressed WHILE Cmd was held; this covers the
     * mirror case — a key already down when Cmd joined it, whose keyup macOS
     * ate just the same. Toolbar-synthesised presses (numeric ids) are left
     * alone: they have no physical release to miss.
     */
    _releaseKeysHeldUnderMeta() {
        if (!this._heldPhysKeys || this._heldPhysKeys.size === 0) return;
        // Snapshot: _sendKeyEvent deletes from the map we are iterating.
        for (const [id, payload] of [...this._heldPhysKeys]) {
            if (typeof id !== 'string' || StreamView.MODIFIER_CODES.has(id)) continue;
            // The press's own template, mouse mode included: a release
            // resolved otherwise lets go of another key.
            this._sendKeyEvent({
                ...payload,
                type: 'keyup',
                ctrlKey: false,
                shiftKey: false,
                altKey: false,
                metaKey: false,
            });
        }
    }

    /**
     * Release every modifier we believe is held that this event says is not.
     *
     * A modifier can get stuck on the host for one everyday reason: the local
     * OS eats its key-up. Press the Windows key and the Start menu takes the
     * focus; Alt+Tab and the desktop-switch chords do the same. Blur catches
     * most of it, but not all — and on a macOS host the damage outlives the
     * slip, because there a modifier is not a key the OS holds for us but a
     * flag we put on every event we send. Command left down turned the Space
     * bar into Cmd+Space: Spotlight opened instead of the character jumping.
     *
     * Every keyboard event states the whole modifier state, so the truth is
     * right there on each one. Run it before anything else looks at the
     * event and a stuck modifier lasts exactly one keystroke — in a game,
     * where a movement key is repeating, that is a few dozen milliseconds
     * and the player never sees it.
     *
     * The released key is NOT added to _swallowKeyUpCodes: a stale token
     * would eat the real key-up of the NEXT press of that modifier, which is
     * the very bug this method exists to clear. An unmatched key-up costs
     * nothing on any of the three hosts.
     */
    _reconcileModifiers(e) {
        if (!this._heldPhysKeys || this._heldPhysKeys.size === 0) return;
        // Snapshot: _sendKeyEvent deletes from the map we are iterating.
        for (const [id, payload] of [...this._heldPhysKeys]) {
            // Toolbar-latched modifiers have numeric ids and no physical key
            // behind them: they are held on purpose until the user unlatches
            // them, and the DOM event knows nothing about them.
            if (typeof id !== 'string') continue;
            // The key this event is about settles its own state below.
            if (id === e.code) continue;
            const flag = StreamView.MODIFIER_FLAG_BY_CODE.get(id);
            if (!flag) continue;
            if (StreamView.modifierHeld(e, flag)) continue;
            this._sendKeyEvent({
                type: 'keyup',
                keyCode: payload.keyCode,
                code: payload.code,
                key: payload.key,
                char: payload.char ?? null,
                nonUs: !!payload.nonUs,
                dead: !!payload.dead,
                ctrlKey: false,
                shiftKey: false,
                altKey: false,
                metaKey: false,
            });
        }
    }

    /**
     * The left Ctrl Windows puts under an AltGr, told apart from the viewer's.
     *
     * Windows sends it with the right Alt, at the same instant, and the right
     * Alt's event says AltGraph. Held, it stopped AltGr+E from typing € on a
     * Linux host, where Ctrl with the right Alt is no AltGr (issue #44,
     * 29/10/2026). Its release goes out marked, for a positional host only:
     * Windows reads Ctrl and Alt as AltGr, and the native host keeps it. The
     * key stays held here, marked, for the heartbeat.
     *
     * Read on the real event: the AltGr is this keyboard's. With the Cmd ↔ Ctrl
     * swap, that Ctrl is held on the host as its Windows (Cmd) key.
     *
     * @param {KeyboardEvent} e
     */
    _markAltGrCtrl(e) {
        if (e.repeat) return;
        if (e.code === 'ControlLeft') {
            this._ctrlLeftAt = e.timeStamp;
            return;
        }
        if (e.code !== 'AltRight') return;
        let altGraph = false;
        try {
            altGraph = typeof e.getModifierState === 'function' && e.getModifierState('AltGraph');
        } catch {
            altGraph = false;
        }
        const ctrlCode = this._keyMapper
            ? this._keyMapper.hostCode('ControlLeft')
            : this._cmdCtrlSwap
              ? 'MetaLeft'
              : 'ControlLeft';
        const ctrl = this._heldPhysKeys && this._heldPhysKeys.get(ctrlCode);
        if (!altGraph || !ctrl || ctrl.altGrCtrl) return;
        // Pressed by a hand, the Ctrl comes well before; Windows sends both
        // from one key, in the same millisecond.
        if (!(Math.abs(e.timeStamp - (this._ctrlLeftAt ?? -Infinity)) <= 20)) return;
        // With the swap the host is a Mac, whose AltGr is its Option alone: that
        // Ctrl, there its Cmd, would turn every AltGr character into a Cmd
        // shortcut. Let go of it for good, and swallow its real release. The
        // same for any key the viewer's mapping sends the left Ctrl as.
        if (ctrlCode !== 'ControlLeft') {
            this._sendKeyEvent({
                ...ctrl,
                type: 'keyup',
                ctrlKey: false,
                shiftKey: !!e.shiftKey,
                altKey: false,
                metaKey: false,
            });
            if (this._swallowKeyUpCodes) this._swallowKeyUpCodes.add(ctrlCode);
            return;
        }
        ctrl.altGrCtrl = true;
        this.webrtc.send({
            type: 'keyup',
            keyCode: ctrl.keyCode,
            code: ctrlCode,
            key: ctrl.key,
            altGrCtrl: true,
            ctrlKey: false,
            shiftKey: !!e.shiftKey,
            altKey: false,
            metaKey: false,
        });
    }

    /**
     * Whether @p e says the modifier behind @p flag is down.
     *
     * getModifierState is the normative answer and the one that knows about
     * a key held since before this event; the boolean is the fallback for a
     * synthesised event that has no such method (the test harness, and the
     * soft keyboard's own events).
     *
     * Under AltGr, Chrome on Windows says Control and Alt are up while its
     * Ctrl and Alt keys are down: AltGraph stands for both. Read as up, they
     * were let go of on the host as the AltGr went down, its Alt with nothing
     * between, and Notepad turned its KeyTips on at each @ (29/10/2026).
     */
    static modifierHeld(e, flag) {
        const name = StreamView.MODIFIER_STATE_BY_FLAG[flag];
        if (name && typeof e.getModifierState === 'function') {
            if (e.getModifierState(name)) return true;
            return (flag === 'ctrlKey' || flag === 'altKey') && !!e.getModifierState('AltGraph');
        }
        return !!e[flag];
    }

    /**
     * Send a key event and keep _heldPhysKeys in sync.
     *
     * Every keydown/keyup goes through here — physical keys, the soft-keyboard
     * toolbar, latched modifiers — because the host now releases anything we
     * stop mentioning. A press this set does not know about (a latched Ctrl, a
     * held arrow on the touch toolbar) would be dropped by the watchdog after
     * the short grace period.
     *
     * @param {object} msg a `keydown` or `keyup` input message
     */
    /**
     * Whether this host runs a console reached by a keyboard shortcut the
     * browser may intercept. Today that is Wolf: its UI is an app like any
     * other, and Ctrl+Alt+Shift+W is how a player gets back to it.
     *
     * A player joining a shared session never sees the button — the console
     * belongs to whoever owns the session, not to a guest.
     */
    _hasConsoleHotkey() {
        return !this._playerMode && this.host?.backendType === 'wolf';
    }

    /**
     * Press Ctrl+Alt+Shift+W on the host.
     *
     * The modifiers are pressed and released explicitly rather than relying on
     * whatever the user happens to be holding: this is a synthetic combo, and
     * the host has to see the modifiers go down before the W arrives. Order
     * matters on release too — letting go of W first keeps the host from
     * reading a stray modifier chord.
     *
     * Routed through _sendKeyEvent, not the transport directly, so the held-key
     * bookkeeping stays exact: the heartbeat releases anything it stops seeing.
     */
    sendConsoleHotkey() {
        const VK_CONTROL = 0x11;
        const VK_SHIFT = 0x10;
        const VK_MENU = 0x12; // Alt
        const VK_W = 0x57;

        const mods = { ctrlKey: true, shiftKey: true, altKey: true, metaKey: false };
        const key = (type, keyCode) =>
            this._sendKeyEvent({ type, keyCode, code: '', key: '', ...mods });

        key('keydown', VK_CONTROL);
        key('keydown', VK_MENU);
        key('keydown', VK_SHIFT);
        key('keydown', VK_W);
        key('keyup', VK_W);
        key('keyup', VK_SHIFT);
        key('keyup', VK_MENU);
        key('keyup', VK_CONTROL);
    }

    /** The Statistics button, left of Settings, for whoever owns the stream. Idempotent. */
    _mountStatsButton() {
        if (!this._rootEl || this._playerMode) return;
        if (this._rootEl.querySelector('#btn-stream-stats')) return;
        const next = this._rootEl.querySelector(
            '#btn-stream-settings, #btn-stream-shortcuts, #btn-stream-suspend, #btn-stream-quit',
        );
        if (!next) return;
        next.before(
            barButton({
                id: 'btn-stream-stats',
                icon: Icons.activity,
                label: t('stream.remoteStats'),
                hint: t('stream.scStats'),
                onPress: () => this._toggleStatsFromMenu(),
            }),
        );
        this._syncStatsButton();
    }

    /** The button lit while the card shows, however it was shown or closed. */
    _syncStatsButton() {
        const btn = this._rootEl && this._rootEl.querySelector('#btn-stream-stats');
        if (btn) btn.setAttribute('aria-pressed', String(this._statsShown()));
    }

    _statsShown() {
        return !!(this._showPerfStats && !this._statsClosed);
    }

    /** The Settings button, left of Shortcuts, for whoever owns the stream. Idempotent. */
    _mountLiveSettingsButton() {
        if (!this._rootEl || this._rootEl.querySelector('#btn-stream-settings')) return;
        if (this._playerMode || !this.onLiveSettings) return;
        const next = this._rootEl.querySelector(
            '#btn-stream-shortcuts, #btn-stream-suspend, #btn-stream-quit',
        );
        if (!next) return;
        next.before(
            barButton({
                id: 'btn-stream-settings',
                icon: Icons.sliders,
                label: t('liveSettings.button'),
                hint: t('liveSettings.title'),
                onPress: () => this.onLiveSettings && this.onLiveSettings(),
            }),
        );
    }

    /** The Shortcuts button, left of Suspend. Idempotent. */
    _mountShortcutsButton() {
        if (!this._rootEl || this._rootEl.querySelector('#btn-stream-shortcuts')) return;
        const { _playerMode: playerMode, _plainHttp: plainHttp, host } = this;
        if (!canSendShortcuts({ playerMode, plainHttp, host })) return;
        const next = this._rootEl.querySelector('#btn-stream-suspend, #btn-stream-quit');
        if (!next) return;
        next.before(
            barButton({
                id: 'btn-stream-shortcuts',
                icon: Icons.command,
                label: t('hostShortcuts.button'),
                hint: t('hostShortcuts.title'),
                onPress: () => this._openShortcuts(),
            }),
        );
    }

    /** The window of shortcuts: a press on one sends it and closes the window. */
    _openShortcuts() {
        if (!this._rootEl || this._rootEl.querySelector('.host-shortcuts-overlay')) return;
        const overlay = document.createElement('div');
        overlay.className = 'share-popin-overlay host-shortcuts-overlay';
        overlay.innerHTML = shortcutsHtml();
        this._addCompactActions(overlay);
        const close = () => {
            document.removeEventListener('keydown', onKey, true);
            overlay.remove();
            this._refocusCapture();
        };
        const onKey = (e) => {
            // The stream ended under the window: nothing left to close.
            if (!overlay.isConnected) {
                document.removeEventListener('keydown', onKey, true);
                return;
            }
            if (e.key !== 'Escape') return;
            e.preventDefault();
            e.stopPropagation();
            close();
        };
        // Capture: the stream's own Escape handling must not see this one.
        document.addEventListener('keydown', onKey, true);
        overlay.addEventListener('click', (e) => {
            const target = /** @type {Element} */ (e.target);
            const id = target.closest('[data-shortcut]')?.getAttribute('data-shortcut');
            if (!id && target !== overlay && !target.closest('[data-close]')) return;
            close();
            if (id) this.sendShortcut(id);
        });
        this._rootEl.appendChild(overlay);
        // Focus in the window, or what is typed over it goes to the host.
        /** @type {HTMLElement|null} */ (overlay.querySelector('[data-shortcut]'))?.focus();
    }

    /**
     * On a compact bar, the buttons it hides for want of room (stream.css):
     * each closes the window and presses the bar's own.
     */
    _addCompactActions(overlay) {
        const header = this._rootEl.querySelector('.stream-header');
        if (!header || !header.classList.contains('is-compact')) return;
        const row = document.createElement('div');
        row.className = 'host-shortcuts-actions';
        for (const id of ['btn-stream-stats', 'btn-stream-settings', 'btn-stream-suspend']) {
            const own = /** @type {HTMLElement|null} */ (header.querySelector('#' + id));
            if (!own) continue;
            const btn = document.createElement('button');
            btn.type = 'button';
            btn.className = 'btn btn-secondary';
            btn.dataset.close = '';
            btn.dataset.bar = id;
            btn.innerHTML = own.innerHTML.replace(' class="stream-bar-label"', '');
            // After the window's own handler has closed it.
            btn.addEventListener('click', () => setTimeout(() => own.click(), 0));
            row.appendChild(btn);
        }
        if (row.childElementCount) overlay.querySelector('.host-shortcuts-grid').before(row);
    }

    /** Send one shortcut of hostShortcuts() to the host. */
    sendShortcut(id) {
        if (!this.connected) {
            Toast.show(t('hostShortcuts.notConnected'), 'error');
            return;
        }
        for (const msg of shortcutMessages(id)) this._sendKeyEvent(msg);
    }

    /** The Suspend button, right before Stop. Idempotent. */
    _mountSuspendButton() {
        if (!this._rootEl || this._rootEl.querySelector('#btn-stream-suspend')) return;
        const { _playerMode: playerMode, _plainHttp: plainHttp, host } = this;
        if (!canSuspendHost({ playerMode, plainHttp, host })) return;
        const quitBtn = this._rootEl.querySelector('#btn-stream-quit');
        if (!quitBtn) return;
        quitBtn.before(
            barButton({
                id: 'btn-stream-suspend',
                icon: Icons.moon,
                label: t('stream.suspend'),
                hint: t('stream.suspendHint'),
                onPress: () => this.suspendHost(),
            }),
        );
    }

    /**
     * Suspend the host, once confirmed, and leave the stream. The app is not
     * closed: it is still there when the host wakes up.
     */
    async suspendHost() {
        const ending = () => this._quitting || this._manualQuitting || this._takenOver;
        if (this._suspendAsked || this._suspending || ending()) return;
        this._suspendAsked = true;
        let yes = false;
        try {
            const answer = confirmAction(t('stream.suspendConfirm'), {
                inPage: true,
                danger: true,
                confirmLabel: t('stream.suspend'),
            });
            // Focus in the dialog, or what is typed over it goes to the host.
            /** @type {HTMLElement|null} */ (
                document.querySelector('.mw-confirm-overlay [data-answer="no"]')
            )?.focus();
            yes = await answer;
        } finally {
            this._suspendAsked = false;
        }
        if (!yes || ending()) return;
        if (!this.connected) {
            Toast.show(t('stream.suspendNotConnected'), 'error');
            return;
        }
        this._suspending = true;
        try {
            const sent = await suspendThroughRunBox({
                shortcut: (id) => this.sendShortcut(id),
                // As text, not US keys: the command's signs move with the layout.
                text: (text) => this.webrtc.send({ type: 'textinput', text, exact: true }),
                alive: () => this.connected && !ending(),
            });
            if (!sent) return;
            this._hostSuspended = true;
        } finally {
            this._suspending = false;
        }
        this._handleManualQuit({ keepHostSession: true });
    }

    /**
     * The chord that moves one desktop over, by host OS.
     *
     * Which keys those are is the host's business, not the client's: Windows
     * puts virtual desktops on Ctrl+Win+Arrow, GNOME and KDE put workspaces on
     * Ctrl+Alt+Arrow, macOS puts Spaces on Ctrl+Arrow. The combo the user types
     * is the same everywhere (Ctrl+Alt+Shift+Arrow, Ctrl+Option+Cmd+Arrow on a
     * Mac client) — it is intercepted here and never reaches the host.
     *
     * An unknown host takes the Windows chord: it is what a GameStream host is
     * overwhelmingly likely to be running, and a chord the host does not know
     * is simply ignored there.
     */
    static DESKTOP_SWITCH_CHORDS = {
        windows: { mods: [0x11, 0x5b], ctrlKey: true, metaKey: true }, // Ctrl+Win
        linux: { mods: [0x11, 0x12], ctrlKey: true, altKey: true }, // Ctrl+Alt
        macos: { mods: [0x11], ctrlKey: true }, // Ctrl
    };

    /**
     * Move the host one desktop to the left (dir < 0) or right (dir > 0).
     *
     * Unlike sendConsoleHotkey(), which starts from a click, this one starts
     * from a key chord the user is still holding: Ctrl, Alt and Shift (or Cmd)
     * went out as ordinary keystrokes long before the arrow arrived and the
     * host believes they are down. Sending Ctrl+Win+Right on top of that would
     * reach the host as Ctrl+Alt+Shift+Win+Right, which is nothing at all. So
     * the held modifiers are released first, and their physical keyup — still
     * to come, whenever the user lets go — is marked to be swallowed.
     *
     * @param {number} dir negative for the previous desktop, positive for the next
     */
    sendDesktopSwitch(dir) {
        const VK_LEFT = 0x25;
        const VK_RIGHT = 0x27;

        const os = (this.host?.hostOs || '').toLowerCase();
        const chord =
            StreamView.DESKTOP_SWITCH_CHORDS[os] || StreamView.DESKTOP_SWITCH_CHORDS.windows;

        this._releaseHeldModifiers();

        const mods = {
            ctrlKey: !!chord.ctrlKey,
            shiftKey: false,
            altKey: !!chord.altKey,
            metaKey: !!chord.metaKey,
        };
        const key = (type, keyCode) =>
            this._sendKeyEvent({ type, keyCode, code: '', key: '', ...mods });

        for (const vk of chord.mods) key('keydown', vk);
        const arrow = dir < 0 ? VK_LEFT : VK_RIGHT;
        key('keydown', arrow);
        key('keyup', arrow);
        for (let i = chord.mods.length - 1; i >= 0; i--) key('keyup', chord.mods[i]);
    }

    /**
     * Release every modifier the host still believes is down, and remember to
     * swallow the physical keyup that will follow.
     *
     * For the synthetic chords that must be seen alone. Toolbar-synthesised
     * presses (numeric ids) are left alone: they have no physical release to
     * miss, and a latched touch modifier is meant to stay down.
     */
    _releaseHeldModifiers() {
        if (!this._heldPhysKeys || this._heldPhysKeys.size === 0) return;
        // Snapshot: _sendKeyEvent deletes from the map we are iterating.
        for (const [id, payload] of [...this._heldPhysKeys]) {
            if (typeof id !== 'string' || !StreamView.MODIFIER_CODES.has(id)) continue;
            this._sendKeyEvent({
                type: 'keyup',
                keyCode: payload.keyCode,
                code: payload.code,
                key: payload.key,
                ctrlKey: false,
                shiftKey: false,
                altKey: false,
                metaKey: false,
            });
            if (this._swallowKeyUpCodes) this._swallowKeyUpCodes.add(id);
        }
    }

    _sendKeyEvent(msg) {
        const id = msg.code || msg.keyCode;
        if (msg.type === 'keydown') {
            this._heldPhysKeys.set(id, {
                type: 'keyup',
                keyCode: msg.keyCode,
                code: msg.code,
                key: msg.key,
                char: msg.char ?? null,
                nonUs: !!msg.nonUs,
                dead: !!msg.dead,
                hold: !!msg.hold,
                // A toolbar chord releases the key its press resolved to.
                chord: !!msg.chord,
                // So does a key pressed in one mouse mode and let go in the
                // other: under "auto" the host resolved it by its position in
                // gaming mode, by its character at the desktop.
                gaming: !!msg.gaming,
                altGraph: !!msg.altGraph,
            });
        } else {
            this._heldPhysKeys.delete(id);
        }
        this.webrtc.send(msg);
    }

    /**
     * Drop a key from the held set without sending anything.
     *
     * For the paths that swallow a real key-up: the token that tells them to
     * (a meta tap, a paste chord the backend completed) is armed on a press
     * whose release macOS may simply never deliver, so a stale token can meet
     * the NEXT press of the same key. Swallowing that release is harmless —
     * leaving the key in _heldPhysKeys is not: the heartbeat keeps re-asserting
     * it and guest typematic turns one paste into "xxxxxxxx…". Whenever we see
     * a physical release, the key stops being held, whatever we send.
     */
    _forgetHeldKey(code) {
        if (code) this._heldPhysKeys.delete(code);
    }

    /**
     * Click-to-photon probe (debug builds, Windows host). Installed only when
     * the launch reply said the host raises its flag; reachable from the
     * console as `mwLatency` (results in `mwLatencyResults`). The clicks it
     * sends take the same path as a real one, at the host's current pointer.
     */
    _initLatencyProbe(root) {
        const mark = /** @type {HTMLElement} */ (root.querySelector('#stream-latency-mark'));
        const results = (window.mwLatencyResults = window.mwLatencyResults || []);
        this._latencyProbe = new LatencyProbe({
            // Whatever shows the picture right now: the <video> on the
            // media-track / HDR sink paths (the only ones that set its inline
            // display to block — the stylesheet hides it otherwise), the
            // canvas everywhere else.
            source: () =>
                this.videoEl && this.videoEl.style.display === 'block' ? this.videoEl : this.canvas,
            // The press carries the probe's stamp, for the host to date its
            // arrival (stream/InputUplink.js).
            sendClick: (stamp) => {
                this._sendMouseButton(1, true, stamp);
                this._sendMouseButton(1, false);
            },
            uplink: this._inputUplink,
            // The grey circle: at the pointer when we know where it is, at the
            // centre otherwise, up for exactly one frame (hidden again from the
            // rAF after the one that paints it).
            showMark: () => {
                if (!mark || !this.canvasArea) return;
                const rect = this.canvasArea.getBoundingClientRect();
                const x =
                    this._lastMouseClientX !== undefined
                        ? this._lastMouseClientX - rect.left
                        : rect.width / 2;
                const y =
                    this._lastMouseClientY !== undefined
                        ? this._lastMouseClientY - rect.top
                        : rect.height / 2;
                mark.style.left = x + 'px';
                mark.style.top = y + 'px';
                mark.hidden = false;
                requestAnimationFrame(() => {
                    requestAnimationFrame(() => {
                        mark.hidden = true;
                    });
                });
            },
            // The worker path presents off the main thread: ask it to report
            // each draw for the length of the measurement.
            requestFrameEvents: (ms) => {
                if (this._videoWorker) this._videoWorker.postMessage({ type: 'probe', ms });
            },
            // Renderers whose canvas cannot be read once presented (WebGL2,
            // desynchronized) hand the probe their own pixel read instead.
            samplePixels: () => (this._renderer ? this._renderer.probePixels : undefined),
            pixelsDrawnAt: () => (this._renderer ? this._renderer.probeDrawnAt : null),
            setProbing: (on) => {
                if (this._renderer) this._renderer.probeActive = on;
            },
            // Named in a failed measurement, so a miss says which surface was
            // read and at what size instead of only "timeout".
            describeSource: () => {
                const el =
                    this.videoEl && this.videoEl.style.display === 'block' ? null : this.canvas;
                const kind = this._renderer ? this._renderer.kind : 'video sink';
                const w = el ? el.width : this.videoEl && this.videoEl.videoWidth;
                const h = el ? el.height : this.videoEl && this.videoEl.videoHeight;
                return `${kind} ${w || '?'}x${h || '?'}`;
            },
            results,
        });
        // Standby views measure nothing; the visible one owns the console handle.
        if (!this._standby) window.mwLatency = this._latencyProbe;
        console.log(
            '[StreamView] Click-to-photon probe ready: mwLatency.run(clicks = 3, spacingMs = 2000)',
        );
    }

    /** Send a mouse button event and keep _heldMouseButtons in sync (same
     *  reason as _sendKeyEvent). `button` is 1-based, as the host expects. */
    _sendMouseButton(button, down, stamp = null) {
        // Latch the pointer as the drag opens, read while it lasts — see
        // _pictureCursor. Taken BEFORE the set changes, so it is the shape the
        // viewer was actually looking at when they pressed.
        if (down && this._heldMouseButtons.size === 0) this._dragCursor = this._pictureCursor();

        if (down) this._heldMouseButtons.add(button);
        else this._heldMouseButtons.delete(button);

        if (this._heldMouseButtons.size === 0) this._dragCursor = null;
        const msg = {
            type: down ? 'mousedown' : 'mouseup',
            button,
            // Aim/fire in gaming mode is a genuine hold, not a drag.
            hold: down && !!this._gamingMode,
        };
        // A measured click (the latency probe): the host answers with when it
        // arrived. Nothing else sets it.
        if (stamp !== null) msg.stamp = stamp;
        this.webrtc.send(msg);
    }

    /**
     * Beat our held-input state to the host.
     *
     * The input channel is ordered+reliable, so a stall does not lose events —
     * it delays them. A press that already landed stays down on the host for
     * the whole stall while its release waits in the queue, and guest typematic
     * turns one "r" into forty. We cannot fix that from here (a correction
     * would ride the same blocked queue), so the host releases held inputs when
     * this heartbeat goes silent, and each beat re-asserts what is genuinely
     * still down so anything released mid-stall comes straight back.
     *
     * Sends nothing while nothing is held — except the one `force`d beat at
     * channel open, which tells the host this client heartbeats at all (older
     * cached frontends must not have their keys released out from under them),
     * and one CLOSING beat after a burst.
     *
     * That closing beat is what repairs a key the host believes is down and
     * we do not: an empty state makes the host's watchdog release everything
     * it still holds. Without it the heartbeat only ever speaks about keys
     * that ARE held, so a phantom one — a modifier whose key-up the local OS
     * ate — was never contradicted, and on a macOS host, where a modifier is
     * a flag we put on every event rather than a key the OS holds for us,
     * Command stayed down for the rest of the stream.
     *
     * @param {boolean} force send even when nothing is held
     */
    _sendInputState(force = false) {
        const held = this._heldPhysKeys;
        const buttonsHeld = this._heldMouseButtons;
        const padActive = !!(this._gamepadManager && this._gamepadManager.hasActiveState());
        // A pen held still on the glass sends nothing either: the beat keeps
        // the host from lifting it (StreamViewPen.js).
        const penDown = !!(this._penStroke && this._penStroke.contact);
        // Nor does a finger held still on native touch (#70).
        const touchDown = !!(this._nativeTouches && this._nativeTouches.anyDown);
        const hasState = held.size > 0 || buttonsHeld.size > 0 || padActive || penDown || touchDown;
        if (!force && !hasState && !this._lastBeatHadState) return;
        this._lastBeatHadState = hasState;

        // Modifier flags are a property of the whole state, not of each key.
        const mods = {
            ctrlKey: held.has('ControlLeft') || held.has('ControlRight'),
            shiftKey: held.has('ShiftLeft') || held.has('ShiftRight'),
            altKey: held.has('AltLeft') || held.has('AltRight'),
            metaKey: held.has('MetaLeft') || held.has('MetaRight'),
        };
        const keys = [];
        for (const payload of held.values()) {
            keys.push({
                keyCode: payload.keyCode,
                code: payload.code,
                // Same reason as the keyup: a re-press the watchdog resolves
                // differently from the original press would strand a key.
                char: payload.char ?? null,
                nonUs: !!payload.nonUs,
                dead: !!payload.dead,
                hold: !!payload.hold,
                chord: !!payload.chord,
                gaming: !!payload.gaming,
                // An AltGr's Ctrl, which a positional host does not hold.
                altGrCtrl: !!payload.altGrCtrl,
                ...mods,
            });
        }
        let buttons = 0;
        for (const button of buttonsHeld) buttons |= 1 << (button - 1);

        this._sendToHost({
            type: 'inputstate',
            keys,
            buttons,
            // A held mouse button in gaming mode is aim/fire, not a drag: give
            // it the long grace period like the keys.
            buttonsHold: !!this._gamingMode,
            // When it was written. A stall holds the heartbeats back in the
            // channel's queue, ahead of a release made meanwhile; the host
            // tells them from a fresh one by this, and does not press again a
            // key on their word (InputWatchdog::sync).
            t: Math.round(performance.now()),
        });
    }

    /** Ship an input message to the host. */
    _sendToHost(msg) {
        if (!this._mainThreadProbe) {
            this.webrtc.send(msg);
            return;
        }
        const t0 = performance.now();
        this.webrtc.send(msg);
        this._mainThreadProbe.noteInput(performance.now() - t0);
    }

    /**
     * Mouse motion at the device's own report rate, towards every host.
     *
     * `mousemove` is dispatched once per display frame with the motion since
     * the previous one summed up: a 1000 Hz mouse on a 60 Hz screen reaches
     * the host as 60 messages a second, each up to 16 ms after the hand moved.
     * `pointerrawupdate` (Chromium) fires for every report instead, off the
     * frame clock. The native host injects each event on the thread that
     * receives it (no per-frame batching anywhere downstream), so there the
     * extra messages buy the delay back. Sunshine, Wolf, Apollo and MultiSeat
     * get it too since 13/10/2026: moonlight-common-c sums the motions and
     * sends them at most every millisecond, so the host is not flooded, and
     * an A/B in game showed no difference either way — the rate meant to be
     * fastest won.
     *
     * The mousemove handlers stay bound for what only they know how to do
     * (cursor styling, the pre-focus click-to-capture position) and skip the
     * send while this is active.
     */
    _bindPointerRaw() {
        this._rawPointer = false;
        if (!this.inputEl) return;
        if (!('onpointerrawupdate' in window)) return;
        // Diagnostics, read once here: mw_raw_pointer = '0' goes back to the
        // coalesced mousemove cadence. Not a setting, same family as mw_pacing.
        let key = null;
        try {
            key = localStorage.getItem('mw_raw_pointer');
        } catch (e) {}
        if (key === '0') {
            console.log('[StreamView] Mouse: raw report rate held off (mw_raw_pointer=0)');
            return;
        }
        this._onPointerRaw = (e) => {
            if (e.pointerType !== 'mouse') return;
            this._lastRawPointerMs = performance.now();
            if (this._gamingMode) {
                // Pre-focus, the pointer is free: the mousemove path places the
                // host cursor and handles the capture click.
                if (!this._mouseFocused) return;
                if (e.movementX || e.movementY) {
                    this._sendRelativeMouse(e.movementX, e.movementY);
                    this._noteMouseSent(e);
                }
                return;
            }
            this._lastClientMoveMs = performance.now();
            const msg = this._absoluteMouseMessage(e.clientX, e.clientY);
            if (msg) {
                this._sendToHost(msg);
                this._noteMouseSent(e);
            }
        };
        this.inputEl.addEventListener('pointerrawupdate', this._onPointerRaw);
        this._rawPointer = true;
        console.log(
            this._nativeHost
                ? '[StreamView] Mouse: raw report rate (pointerrawupdate, native host)'
                : '[StreamView] Mouse: raw report rate (pointerrawupdate, GameStream host)',
        );
    }

    /**
     * Diagnostics (mw_perf_diag): a mouse motion went out for @p e — how old
     * its report was, for the [perf] line's mouse part. A null check otherwise.
     */
    _noteMouseSent(e) {
        if (this._mainThreadProbe) {
            this._mainThreadProbe.noteMouseSend(performance.now() - e.timeStamp);
        }
    }

    /**
     * Whether the raw path is actually delivering right now — not merely
     * whether the browser has the API.
     *
     * The mousemove handlers stand down while raw reports flow, so that the
     * same motion is not sent twice. They used to stand down on the mere
     * existence of `onpointerrawupdate`, a promise the browser does not always
     * keep (the event is gated on document focus, among other things) — and
     * when it did not, no position went out at all, silently. A report seen
     * within the last quarter second is the only evidence worth acting on;
     * past that the ordinary handlers send, a duplicate position being
     * harmless where a missing one is not.
     */
    _rawPointerLive() {
        return this._rawPointer && performance.now() - this._lastRawPointerMs < 250;
    }

    /**
     * The absolute-position message for a client point, or null when the point
     * is over the letterbox bars (the host cursor stays where it is). The host
     * scales (x, y) from the (referenceWidth, referenceHeight) plane to its
     * screen.
     */
    _absoluteMouseMessage(clientX, clientY) {
        const rect = this._mediaRect();
        const rawX = clientX - rect.left;
        const rawY = clientY - rect.top;
        if (rawX < 0 || rawY < 0 || rawX > rect.width || rawY > rect.height) return null;
        return {
            type: 'mousemove',
            x: Math.round(Math.max(0, Math.min(rawX, rect.width))),
            y: Math.round(Math.max(0, Math.min(rawY, rect.height))),
            referenceWidth: Math.round(rect.width),
            referenceHeight: Math.round(rect.height),
        };
    }

    // =========================================================================
    // Clipboard sync (see backend ClipboardBridge for the full protocol)
    // =========================================================================

    // Max text shipped per paste — mirrors ClipboardBridge::kMaxTextChars and
    // keeps the JSON message well under the input channel's message limits.
    static kMaxClipboardChars = 262144;

    /** Native 'paste' event following a Ctrl/Cmd+V swallowed by
     *  handleKeyDown. Ships the local clipboard text to the backend, which
     *  commits it to the host clipboard and injects the paste chord. */
    handlePaste(e) {
        // Mobile soft-keyboard textarea: its input-diff listener already
        // turns the paste into a 'textinput' message — don't double-handle.
        if (e.target === this._kbdCapture) return;
        const pending = this._pendingPasteKey;
        if (!pending) return; // not initiated by a swallowed Ctrl/Cmd+V
        e.preventDefault();
        let text = '';
        try {
            text = e.clipboardData ? e.clipboardData.getData('text/plain') : '';
        } catch (err) {
            /* clipboardData unavailable — fall back to a plain keystroke */
        }
        if (!text) {
            // Non-text local clipboard (image/files): forward the swallowed
            // keydown so the host pastes its own clipboard content instead.
            this._sendPendingPasteKey();
            return;
        }
        clearTimeout(pending.timer);
        this._pendingPasteKey = null;
        // Cmd is still down, and the host knows it as the Windows key: the
        // chord the backend is about to inject would land as Win+Ctrl+V, which
        // pastes nothing on Windows. Let go of it first.
        if (pending.injectCtrl) this._releaseHeldMeta();
        // The backend injects the complete V down+up — swallow the real keyup.
        this._suppressPasteKeyUpCode = pending.code;
        this.webrtc.send({
            type: 'clipboardpaste',
            text:
                text.length > StreamView.kMaxClipboardChars
                    ? text.slice(0, StreamView.kMaxClipboardChars)
                    : text,
            injectCtrl: pending.injectCtrl,
        });
    }

    /**
     * Let go of the Windows key on the host before a paste chord goes out.
     *
     * Cmd streams as the host's Win key and it is still held while the chord
     * is injected — Win+Ctrl+V is not a paste. macOS delivers Cmd's own
     * release normally, so the later key-up simply arrives unmatched, which
     * the host ignores. The cost is that a Cmd held ACROSS the paste is no
     * longer down for whatever follows it; nobody chords off a Cmd they just
     * pasted with, and the paste working matters more.
     *
     * The host saw the Windows key alone so far, and letting go of it now would
     * open the Start menu, which then takes the paste. A Ctrl tap while it is
     * held says it was part of a chord (_tapCtrlUnderMeta).
     */
    _releaseHeldMeta() {
        for (const code of ['MetaLeft', 'MetaRight']) {
            const held = this._heldPhysKeys.get(code);
            if (!held) continue;
            this._tapCtrlUnderMeta();
            this._sendKeyEvent({
                ...held,
                ctrlKey: false,
                shiftKey: false,
                altKey: false,
                metaKey: false,
            });
        }
    }

    /**
     * A Ctrl tap under the Windows key the host holds: Windows opens the Start
     * menu when that key comes back up with nothing pressed since it went
     * down, and a Ctrl pressed meanwhile makes it part of a chord, one that
     * does nothing (09/11/2026: a Cmd left alone after a Mac screenshot
     * opened the Start menu on the host).
     */
    _tapCtrlUnderMeta() {
        const ctrl = {
            keyCode: StreamView.codeToWindowsVk('ControlLeft'),
            code: 'ControlLeft',
            key: 'Control',
            shiftKey: false,
            altKey: false,
            metaKey: true,
        };
        this._sendKeyEvent({ ...ctrl, type: 'keydown', ctrlKey: true });
        this._sendKeyEvent({ ...ctrl, type: 'keyup', ctrlKey: false });
    }

    /**
     * Whether the host opens a menu on a Windows key pressed and let go of
     * alone: Windows does, its Start menu, and so do the Linux desktops, their
     * launcher or overview on Super alone. On a Mac host Cmd alone does
     * nothing. A host of unknown OS is taken for Windows, the common case.
     */
    static metaAloneOpensStart(host) {
        return String(host?.hostOs || '').toLowerCase() !== 'macos';
    }

    /**
     * Cmd+C on an Apple keyboard, as the host's Ctrl+C.
     *
     * The Windows key Cmd streams as is let go of first (with its Ctrl tap, so
     * no Start menu opens), then the whole chord goes out as a tap: macOS never
     * delivers the C's release while Cmd is down. The host always gets VK_C,
     * whichever key types "c" on the Mac's layout: Windows copies with VK_C.
     */
    _sendCopyChord() {
        this._releaseHeldMeta();
        const ctrl = {
            keyCode: StreamView.codeToWindowsVk('ControlLeft'),
            code: 'ControlLeft',
            key: 'Control',
            shiftKey: false,
            altKey: false,
            metaKey: false,
        };
        const c = {
            keyCode: StreamView.codeToWindowsVk('KeyC'),
            code: 'KeyC',
            key: 'c',
            char: null,
            nonUs: false,
            dead: false,
            gaming: !!this._gamingMode,
            altGraph: false,
            ctrlKey: true,
            shiftKey: false,
            altKey: false,
            metaKey: false,
        };
        this._sendKeyEvent({ ...ctrl, type: 'keydown', ctrlKey: true });
        this._sendKeyEvent({ ...c, type: 'keydown' });
        this._sendKeyEvent({ ...c, type: 'keyup' });
        this._sendKeyEvent({ ...ctrl, type: 'keyup', ctrlKey: false });
    }

    /** The swallowed paste chord's 'paste' event brought no text (or never
     *  fired): make the host paste its OWN clipboard instead.
     *  Ctrl+V is forwarded as the plain keydown it was — Ctrl is genuinely
     *  held, so the host reads a real chord. Cmd+V cannot be: it would reach
     *  the host as Win+V. That one asks the backend for the same injected
     *  Ctrl+V it does for a real paste, with no text — an empty payload leaves
     *  the host clipboard untouched and only replays the chord. */
    _sendPendingPasteKey() {
        const pending = this._pendingPasteKey;
        if (!pending) return;
        clearTimeout(pending.timer);
        this._pendingPasteKey = null;
        if (pending.injectCtrl) {
            this._releaseHeldMeta();
            this._suppressPasteKeyUpCode = pending.code;
            this.webrtc.send({ type: 'clipboardpaste', text: '', injectCtrl: true });
            return;
        }
        // Registers for focus-loss auto-release like any forwarded keydown.
        this._sendKeyEvent(pending.keydownMsg);
    }

    /** Host clipboard changed: mirror it into the local clipboard. Browsers
     *  may reject the write outside a user gesture (Safari always, Firefox
     *  when the last gesture is >5s old) — keep the text pending and retry
     *  on the next keystroke/pointer gesture. */
    _applyHostClipboard(text) {
        if (!text) return;
        this._pendingClipboardWrite = text;
        this._flushPendingClipboard();
    }

    _flushPendingClipboard() {
        const text = this._pendingClipboardWrite;
        if (text == null) return;
        if (!navigator.clipboard || !navigator.clipboard.writeText) {
            this._pendingClipboardWrite = null; // no async clipboard API — give up
            return;
        }
        navigator.clipboard.writeText(text).then(
            () => {
                if (this._pendingClipboardWrite === text) this._pendingClipboardWrite = null;
            },
            () => {
                /* denied (no activation / unfocused doc) — retry on next gesture */
            },
        );
    }

    /**
     * One relative mouse move, scaled by the Settings sensitivity. Whole counts
     * go out, the remainder waits for the next move — so a slow hand at 0.5 is
     * half as fast, not stopped.
     */
    _sendRelativeMouse(dx, dy) {
        const s = this._mouseSensitivity;
        if (s === 1) {
            this._sendToHost({ type: 'mousemove', dx, dy });
            return;
        }
        const x = dx * s + this._mouseCarryX;
        const y = dy * s + this._mouseCarryY;
        const outX = Math.trunc(x);
        const outY = Math.trunc(y);
        this._mouseCarryX = x - outX;
        this._mouseCarryY = y - outY;
        if (outX || outY) this._sendToHost({ type: 'mousemove', dx: outX, dy: outY });
    }

    handleMouseMove(e) {
        if (!this.pointerLocked) return;
        if (this._rawPointer) return; // already sent per report by _onPointerRaw
        this._sendRelativeMouse(e.movementX, e.movementY);
    }

    handleMouseDown(e) {
        this._sendMouseButton(e.button + 1, true);
    }

    handleMouseUp(e) {
        this._sendMouseButton(e.button + 1, false);
    }

    /** One wheel notch, in the units the GameStream scroll packet carries. */
    static WHEEL_DELTA = 120;

    /** Safari's pinch, on a Mac. */
    static GESTURE_EVENTS = ['gesturestart', 'gesturechange', 'gestureend'];

    /**
     * Whether the view takes Safari's gesture events as a pinch: Safari on a
     * Mac, whatever 'ongesturechange' in window says (false in Safari 27).
     * Never on a touch screen, where they are the fingers' pinch.
     */
    static listensForGestures(ua = navigator.userAgent, maxTouchPoints = navigator.maxTouchPoints) {
        return wheelSourceSupport(ua, maxTouchPoints) === 'safari-mac';
    }

    /**
     * The Ctrl a pinch holds on the host. The right one: a Mac's own keyboard
     * has only the left, so the user's Ctrl stays apart from the pinch's.
     */
    static PINCH_CTRL = {
        keyCode: 0x11,
        code: 'ControlRight',
        key: 'Control',
        shiftKey: false,
        altKey: false,
        metaKey: false,
    };

    /**
     * Browser wheel delta → notches, whatever unit the event is expressed in.
     * Chromium reports pixels (100 per notch), Firefox lines (3 per notch),
     * and pages only on rare configurations — where a page is one big step.
     */
    static _wheelNotches(delta, deltaMode) {
        if (deltaMode === 1) return delta / 3; // DOM_DELTA_LINE
        if (deltaMode === 2) return delta * 3; // DOM_DELTA_PAGE
        return delta / 100; // DOM_DELTA_PIXEL
    }

    /**
     * Queue one axis of wheel travel, in notches, and ship whole host units.
     *
     * The protocol counts WHEEL_DELTA units, not browser pixels — moonlight-qt
     * sends preciseY * 120. Forwarding the raw deltaY made a notch 100 units,
     * which Windows hosts absorb (SendInput accumulates leftovers) but Linux
     * hosts drop: Sunshine's uinput backend emits REL_WHEEL = amount / 120, so
     * anything short of a full notch scrolls by zero clicks and only survives
     * if the compositor consumes the REL_WHEEL_HI_RES companion event.
     *
     * The fractional carry matters just as much: the backend reads the value
     * with QJsonValue::toInt(), which yields the 0 default for a non-integer,
     * so a trackpad's 53.33px delta used to vanish entirely.
     */
    _sendWheel(type, notches, axis) {
        const key = axis === 'x' ? '_wheelAccumX' : '_wheelAccum';
        const pending = this[key] + notches * StreamView.WHEEL_DELTA;
        // Clamp to the packet's signed 16-bit field rather than letting a wild
        // page-scroll wrap around into a scroll the other way.
        const whole = Math.max(-32768, Math.min(32767, Math.trunc(pending)));
        this[key] = pending - whole;
        if (whole !== 0) this.webrtc.send({ type, delta: whole });
    }

    handleWheel(e) {
        e.preventDefault();
        // A guest who watches without the mouse turns no wheel either (P1).
        if (this._mouseAllowed === false) return;
        // A trackpad pinch: Ctrl on the event, and no Ctrl key down here. It
        // zooms on the host, and never turns around with the wheel.
        if (e.ctrlKey && !this._realCtrlHeld()) {
            this._pinchFromWheel(e);
            return;
        }
        const inverter = this._wheelInverter;
        if (!inverter) {
            this._sendWheelTravel(e);
            return;
        }
        clearTimeout(this._wheelFlushTimer);
        for (const d of inverter.push(e, e.timeStamp)) this._sendWheelTravel(d);
        // A Safari gesture may hold its opening step until it knows the
        // device; should no event follow, the step goes as a notch.
        if (inverter.holding)
            this._wheelFlushTimer = setTimeout(() => {
                for (const d of inverter.flush()) this._sendWheelTravel(d);
            }, WHEEL_GESTURE_GAP_MS);
    }

    /**
     * A Control key the user holds down here. Not the one a pinch holds on
     * the host, and not getModifierState('Control'), which Chrome sets for a
     * pinch too.
     */
    _realCtrlHeld() {
        const held = this._heldPhysKeys;
        if (!held) return false;
        if (held.has('ControlLeft')) return true;
        return held.has(StreamView.PINCH_CTRL.code) && !(this._pinch && this._pinch.ctrl);
    }

    /** Chrome's pinch: wheel events with Ctrl, deltaY = -100 × ln(scale). */
    _pinchFromWheel(e) {
        // Safari's own gesture already is the pinch: one source per gesture.
        if (this._pinch && this._pinch.gesture) return;
        if (e.deltaMode !== 0) return;
        if (!this._pinch) this._pinch = { ctrl: false, gesture: false, scale: 1, timer: 0 };
        clearTimeout(this._pinch.timer);
        this._pinchZoom(chromePinchLog(e.deltaY));
        if (this._pinch) this._pinch.timer = setTimeout(() => this._endPinch(), PINCH_GAP_MS);
    }

    /** Safari's pinch: gesturestart, gesturechange and gestureend, scale since the start. */
    handleGesture(e) {
        // Or Safari zooms the page itself.
        e.preventDefault();
        const scale = typeof e.scale === 'number' && e.scale > 0 ? e.scale : 1;
        if (e.type === 'gesturestart') {
            this._endPinch();
            this._pinch = { ctrl: false, gesture: true, scale: 1, timer: 0 };
        }
        if (!this._pinch || !this._pinch.gesture) return;
        this._pinchZoom(Math.log(scale / this._pinch.scale));
        if (this._pinch) this._pinch.scale = scale;
        if (e.type === 'gestureend') this._endPinch();
    }

    /** Turn the host's wheel by a pinch's scale, Ctrl held. */
    _pinchZoom(lnScale) {
        // A Mac host has no Ctrl+wheel zoom: there the pinch does nothing.
        if (String(this.host?.hostOs || '').toLowerCase() === 'macos') return;
        // A Safari wheel step the inverter holds goes first, as it would have.
        if (this._wheelInverter && this._wheelInverter.holding) {
            clearTimeout(this._wheelFlushTimer);
            for (const d of this._wheelInverter.flush()) this._sendWheelTravel(d);
        }
        const units = this._pinchWheel.push(lnScale);
        if (!units) return;
        if (!this._pinch.ctrl) {
            // Held for the whole pinch, and in _heldPhysKeys so the heartbeat
            // keeps it down on the host.
            this._sendKeyEvent({ ...StreamView.PINCH_CTRL, type: 'keydown', ctrlKey: true });
            this._pinch.ctrl = true;
        }
        this.webrtc.send({ type: 'mousewheel', delta: Math.max(-32768, Math.min(32767, units)) });
    }

    /** The pinch is over: its Ctrl comes up, its fraction of a notch goes. */
    _endPinch() {
        const pinch = this._pinch;
        if (!pinch) return;
        clearTimeout(pinch.timer);
        this._pinch = null;
        this._pinchWheel.reset();
        if (pinch.ctrl && this.webrtc && this._heldPhysKeys.has(StreamView.PINCH_CTRL.code))
            this._sendKeyEvent({ ...StreamView.PINCH_CTRL, type: 'keyup', ctrlKey: false });
    }

    /** @param {{deltaX: number, deltaY: number, deltaMode: number}} d */
    _sendWheelTravel(d) {
        // Browser deltaY is positive scrolling down; LiSendHighResScrollEvent
        // expects positive = up. Negate so standard wheels scroll the right way
        // (macOS "natural scrolling" already flips the sign at the OS level).
        if (d.deltaY)
            this._sendWheel('mousewheel', StreamView._wheelNotches(-d.deltaY, d.deltaMode), 'y');
        // Horizontal wheel (trackpad swipe, tilt wheel): browser deltaX is
        // positive scrolling right, same sign as the host's hscroll event.
        if (d.deltaX)
            this._sendWheel('mousehwheel', StreamView._wheelNotches(d.deltaX, d.deltaMode), 'x');
    }

    // =========================================================================
    // Mobile orientation-based fullscreen (iOS Safari native player / Android)
    // =========================================================================

    /**
     * Set up a matchMedia listener for orientation changes on mobile devices.
     * Landscape → enters native fullscreen on the <video> element (webrtc-media mode).
     * Portrait  → exits fullscreen.
     *
     * Only activates on mobile/tablet platforms (detected via User-Agent in
     * BrowserDetect.js) to avoid triggering on touchscreen laptops (Surface, Chromebooks).
     * Silently ignored when the transport is not webrtc-media or when the video element
     * does not exist (DataChannel SCTP mode).
     */
    // =========================================================================
    // Virtual keyboard (touch devices)
    // =========================================================================

    handlePointerLockChange() {
        const was = !!this.pointerLocked;
        this.pointerLocked = document.pointerLockElement === this.inputEl;
        if (was !== this.pointerLocked)
            console.log(
                `[StreamView] Mouse: pointer ${this.pointerLocked ? 'locked' : 'released'}`,
            );
        // However the mouse was taken, the one-shot that was waiting for a
        // keystroke to ask for it has nothing left to do — nor the watch on a
        // click's request, and a refusal is history.
        if (this.pointerLocked) {
            this._disarmPointerCapture();
            clearTimeout(this._lockWatch);
            this._lockWatch = 0;
            this._pointerLockRefused = false;
            this._captureClickOwed = false;
        }
        this._mouseFocused = this.pointerLocked;
        // The hint asks for a click only gaming mode answers. Leaving gaming
        // mode lets the lock go afterwards, asynchronously: shown again there,
        // the hint stayed over the desktop-mode picture for good (12/10/2026).
        if (this.hintEl) {
            this.hintEl.style.display =
                this._gamingMode && !this.pointerLocked && !this._pointerLockRefused
                    ? 'flex'
                    : 'none';
        }
        // Capturing/releasing the mouse drives both the full keyboard lock and
        // the gaming-mode exit-reminder overlay.
        this._syncKeyboardLock();
        this._updateGamingOverlay();
        // …and who draws the mouse pointer. Under pointer lock the browser has
        // taken the real one away, so only the host can draw one.
        this._sendCursorMode();
    }

    // =========================================================================
    // Keyboard shortcut actions
    // =========================================================================

    /**
     * Toggle browser fullscreen mode for the streaming view.
     * Uses the Fullscreen API — requestFullscreen / exitFullscreen.
     */
    toggleFullscreen() {
        if (document.fullscreenElement) {
            this._leaveNativeFullscreen();
        } else if (this._cssFullscreen) {
            this._exitCssFallbackFullscreen();
        } else {
            this._requestFullscreen();
        }
    }

    /**
     * The eye test's split screen, its next view (BrowserDetect.MWSR_SPLIT_VIEWS),
     * kept for the next streams: the button's press and Ctrl+Alt+Shift+G. The
     * grid's side stays the one the lab key set. The main thread's renderer
     * only — the worker's never takes the split.
     */
    _cycleMwsrSplit() {
        if (!this._mwsrSplit) return;
        this._mwsrSplit = { ...this._mwsrSplit, view: nextMwsrSplitView(this._mwsrSplit.view) };
        if (this._renderer && typeof this._renderer.setMwsrSplit === 'function')
            this._renderer.setMwsrSplit(this._mwsrSplit);
        const btn = this.streamEl && this.streamEl.querySelector('#btn-mwsr-split');
        if (btn) btn.textContent = mwsrSplitLabel(this._mwsrSplit.view);
    }

    /**
     * Toggle mouse mode between gaming (relative, pointer lock) and
     * desktop (absolute coordinates, no pointer lock).
     *
     * Gaming mode:   pointer-lock-based relative mouse, click to capture
     * Desktop mode:  absolute mouse coordinates, cursor visible, no capture
     *
     * Re-binds mouse event handlers for the new mode.
     */
    toggleMouseMode() {
        // The pen is desktop mode's alone: a stroke still open ends here.
        this._penLift();
        // ── Remove current mouse event listeners ─────────────────────────
        if (this._gamingMode) {
            this._stopEdgeTurn();
            if (this._onGamingMouseMove)
                this.inputEl.removeEventListener('mousemove', this._onGamingMouseMove);
            if (this._onGamingClick) this.inputEl.removeEventListener('click', this._onGamingClick);
            if (this._onGamingMouseDown)
                this.inputEl.removeEventListener('mousedown', this._onGamingMouseDown);
            if (this._onGamingMouseUp)
                this.inputEl.removeEventListener('mouseup', this._onGamingMouseUp);
        } else {
            if (this._onNormalMouseMove)
                this.inputEl.removeEventListener('mousemove', this._onNormalMouseMove);
            if (this._onTouchScreenPointerMove)
                this.inputEl.removeEventListener('pointermove', this._onTouchScreenPointerMove);
            if (this._onNormalMouseDown)
                this.inputEl.removeEventListener('mousedown', this._onNormalMouseDown);
            if (this._onNormalMouseUp)
                this.inputEl.removeEventListener('mouseup', this._onNormalMouseUp);
            if (this._onNormalMouseEnter)
                this.inputEl.removeEventListener('mouseenter', this._onNormalMouseEnter);
            if (this._onNormalMouseLeave)
                this.inputEl.removeEventListener('mouseleave', this._onNormalMouseLeave);
        }

        // ── Exit pointer lock if leaving gaming mode ────────────────────
        if (this._gamingMode && document.pointerLockElement === this.inputEl) {
            document.exitPointerLock();
        }
        // Whichever way it is going, a capture that was waiting for a keystroke
        // belongs to the mode being left.
        this._disarmPointerCapture();

        // ── Toggle mode ─────────────────────────────────────────────────
        this._gamingMode = !this._gamingMode;

        // ── Bind new mode's event handlers ──────────────────────────────
        if (this._gamingMode) {
            this._bindGamingEvents();
            // Show hint so user knows to click to capture
            if (this.hintEl) this.hintEl.style.display = 'flex';
            // …though it should not be needed: switching mode is itself the
            // gesture, so the mouse can be taken right now. The hint stays up
            // if the browser refuses, and goes as soon as the lock lands.
            this._autoCapturePointer();
        } else {
            this._setupNormalMouse();
            // Hide hint — no pointer lock in desktop mode
            if (this.hintEl) this.hintEl.style.display = 'none';
        }
        // The Mac's key field is the desktop's only (see _focusKeyField).
        if (this._gamingMode) this._keyField?.blur();
        else this._focusKeyField();

        // Leaving gaming mode hides the exit reminder and drops the full
        // keyboard lock; entering it keeps the overlay hidden until capture.
        this._updateGamingOverlay();
        this._syncKeyboardLock();
        // The header's handle says its combo in gaming mode, as a pill.
        this._syncFsHandlePill();
        // What a still screen is worth changed with the mode. The input beat
        // would carry it within 100 ms anyway; sending it here means the mode
        // the viewer just chose is the mode the next frame is paced for.
        this._sendFrameFloor();

        console.log(
            '[StreamView] Mouse mode toggled: ' +
                (this._gamingMode ? 'gaming (relative+lock)' : 'desktop (absolute)'),
        );

        Toast.info(
            t('stream.mouseMode', {
                mode: this._gamingMode ? t('stream.mouseModeGaming') : t('stream.mouseModeDesktop'),
            }),
        );
    }

    // =========================================================================
    // Status
    // =========================================================================

    setStatus(state, text) {
        // No-op — status indicators in the header were removed.
        // Connection state is conveyed through the stats overlay
        // (shown after first frame) or the "Waiting..." / "Connecting..."
        // state before the first frame arrives in _updateOverlay().
    }

    // =========================================================================
    // Keyboard shortcuts slide (startup overlay, 5s auto-hide)
    // =========================================================================

    /**
     * Build the shortcuts-slide content: the key combos, or — on a device with
     * touch, which has no physical keyboard to press them on — the gestures.
     *
     * The rows themselves live in util/shortcutsHelp.js, because the settings
     * page shows the same list: this slide auto-hides after 5s, and that is
     * where you go when it went by too fast.
     */
    _buildShortcutsSlideContent() {
        const touch = IS_TOUCH_DEVICE;
        const opts = {
            touch,
            touchScreen: this._touchScreen,
            touchPad: this._touchPadAvailable(),
            nativeTouch: this._nativeTouch,
            isMac: /Mac/.test(navigator.platform),
            remote: RemoteNav.isActive(),
        };
        this._shortcutsSlide.innerHTML =
            '<div class="shortcuts-slide-title">' +
            escapeHtml(shortcutsTitle(opts)) +
            '</div>' +
            shortcutsGridHtml(opts);
    }

    /**
     * Show the shortcuts/gesture slide and set an auto-hide timer.
     * Safe to call multiple times — resets the timer each call.
     */
    _showShortcutsSlide() {
        // Only shown once per user-initiated launch. Transport relaunches
        // (congestion degradation / fallback chain) build a fresh StreamView
        // with _firstFrameRendered reset, which would otherwise re-pop the
        // slide on every degrade step — app.js sets this flag to suppress it.
        if (!this._shortcutsSlide || this._suppressShortcutsSlide) return;
        // A guest invited to watch: the gestures move a cursor and open a
        // keyboard that reach nothing. (A computer's key combos stay: quitting,
        // fullscreen and stats are this page's own.)
        if (IS_TOUCH_DEVICE && !this._mouseAllowed && !RemoteNav.isActive()) return;
        this._shortcutsSlide.classList.remove('fading-out');
        this._shortcutsSlide.style.display = '';

        if (this._shortcutsTimeout) {
            clearTimeout(this._shortcutsTimeout);
        }
        // Touch help has more rows to read than the keyboard combos, and a TV
        // is read from the sofa.
        this._shortcutsTimeout = setTimeout(
            () => {
                this._hideShortcutsSlide();
            },
            IS_TOUCH_DEVICE || RemoteNav.isActive() ? 7000 : 4000,
        );
    }

    /**
     * Hide the shortcuts slide with a fast fade-out and clear the auto-hide
     * timer. The element is reused on the next show, so reset its state.
     */
    _hideShortcutsSlide() {
        if (this._shortcutsTimeout) {
            clearTimeout(this._shortcutsTimeout);
            this._shortcutsTimeout = null;
        }
        const slide = this._shortcutsSlide;
        if (!slide || slide.style.display === 'none' || slide.classList.contains('fading-out')) {
            return;
        }
        slide.classList.add('fading-out');
        slide.addEventListener(
            'animationend',
            () => {
                slide.style.display = 'none';
                slide.classList.remove('fading-out');
            },
            { once: true },
        );
    }

    // =========================================================================
    // Startup overlay (3-step connection status, centered)
    // =========================================================================

    /**
     * Advance the startup overlay to the given step and mark previous
     * steps as completed. Step 1 = connecting, step 2 = video starting,
     * step 3 = stream ready. After step 3, call _hideStartupOverlay().
     * @param {number} step - 1-indexed step to activate.
     */
    _updateStartupStep(step) {
        console.log(
            '[StreamView] _updateStartupStep(' +
                step +
                ') overlay=' +
                (this._startupOverlay ? 'present' : 'NULL'),
        );
        if (!this._startupOverlay) return;
        // The overlay defaults to display:none in CSS — reveal it while the
        // stream initializes (hidden again by _hideStartupOverlay after step 3).
        this._startupOverlay.classList.remove('hidden');
        this._startupOverlay.style.display = 'flex';
        const items = this._startupOverlay.querySelectorAll('.startup-step');
        items.forEach((el) => {
            const idx = parseInt(el.getAttribute('data-step'), 10);
            el.classList.remove('active', 'done');
            if (idx < step) {
                el.classList.add('done');
            } else if (idx === step) {
                // Step 3 is the final state — mark as done (green), not active (yellow pulse)
                el.classList.add(step >= 3 ? 'done' : 'active');
            }
        });

        // Step 3 == first frame == stream arrival → fire the boot reveal.
        // Guard against a reveal exception bubbling up and aborting the
        // caller's _hideStartupOverlay() scheduling (overlay stuck on step 2).
        if (step >= 3) {
            try {
                this._playStreamReveal();
            } catch (e) {
                console.warn('[StreamView] _playStreamReveal failed:', e);
            }
        }
    }

    /**
     * Cyberpunk boot reveal, synchronized with the first decoded frame.
     * Plays once: a cyan scan-beam sweeps the screen while a brief RGB glitch
     * and HUD corner brackets converge, then everything fades to leave the
     * live stream. pointer-events:none, so it never blocks the Stop button.
     */
    _playStreamReveal() {
        if (this._revealPlayed || !this._revealEl) return;
        this._revealPlayed = true;
        const el = this._revealEl;
        // Size the reveal to the actual frame rectangle (object-fit: contain
        // letterboxes the image inside the area) so the boot animation covers
        // only the streamed image, not the surrounding black bars.
        this._fitRevealToFrame();
        el.style.display = 'block';
        // Force reflow so the animation always (re)starts from frame 0.
        void el.offsetWidth;
        el.classList.add('playing');
        setTimeout(() => {
            if (!el) return;
            el.classList.remove('playing');
            el.style.display = 'none';
        }, 1000);
    }

    /**
     * Position the reveal overlay to match the letterboxed frame rectangle.
     * object-fit: contain centers the image and leaves black bars; the reveal
     * must align with the image only, not the full canvas area.
     */
    _fitRevealToFrame() {
        const el = this._revealEl;
        if (!el || !this.canvasArea) return;
        const rect = this.canvasArea.getBoundingClientRect();
        const disp = this._displayEl();
        let iw = 0,
            ih = 0;
        if (this._videoIsDisplay() && disp) {
            iw = /** @type {HTMLVideoElement} */ (disp).videoWidth;
            ih = /** @type {HTMLVideoElement} */ (disp).videoHeight;
        } else if (this.canvas) {
            iw = this.canvas.width;
            ih = this.canvas.height;
        }
        if (iw > 0 && ih > 0 && rect.width > 0 && rect.height > 0) {
            // Restrict the reveal to the frame's height only; width stays 100%.
            const fit = Math.min(rect.width / iw, rect.height / ih);
            const imgH = ih * fit;
            el.style.inset = 'auto';
            el.style.left = '0';
            el.style.width = '100%';
            el.style.top = (rect.height - imgH) / 2 + 'px';
            el.style.height = imgH + 'px';
        } else {
            // Fallback: no known frame size → cover the whole area.
            el.style.inset = '0';
            el.style.left = el.style.top = el.style.width = el.style.height = '';
        }
    }

    /**
     * Fade out and hide the startup overlay.
     * Called ~0.5s after the first video frame is decoded (step 3).
     */
    _hideStartupOverlay() {
        const domCount = document.querySelectorAll('#stream-startup-overlay').length;
        const inDom = this._startupOverlay && document.body.contains(this._startupOverlay);
        console.log(
            '[StreamView] _hideStartupOverlay called, overlay=' +
                (this._startupOverlay ? 'present' : 'NULL') +
                ' inDom=' +
                inDom +
                ' domCount=' +
                domCount,
        );
        if (!this._startupOverlay) return;
        this._startupOverlay.classList.add('hidden');
        // Remove from DOM after the CSS transition completes
        setTimeout(() => {
            if (this._startupOverlay) {
                this._startupOverlay.style.display = 'none';
                console.log('[StreamView] _hideStartupOverlay: display=none applied');
            }
        }, 500);
    }

    // =========================================================================
    // Quit / Cleanup
    // =========================================================================

    /**
     * The session was taken over by another device. Show a 2s cyberpunk
     * "connection terminated" transition, then quit. Guarded so the generic
     * onClose disconnect path stays silent.
     */
    _handleTakeover() {
        this._handleForcedExit(t('stream.takenOverTitle'), t('stream.takenOverBody'));
    }

    /**
     * This device's access was revoked by the admin mid-stream. The backend
     * already tore down the relay and the Sunshine session, so exit locally
     * without calling /quit (the session cookie is dead — it would 401).
     */
    _handleRevoked() {
        this._handleForcedExit(t('stream.revokedTitle'), t('stream.revokedBody'));
    }

    /**
     * The owner ended the session this player was invited to. Same graceful
     * exit as a take-over, then the player page takes over and explains it —
     * the guest did nothing wrong and should not see an error.
     *
     * Anyone else hears it when the host's tray disconnected them (a TV on
     * plain HTTP, a browser): the calm exit of a stream ended on purpose,
     * saying where.
     *
     * A stream nobody used for the idle time (@p notice: {reason: 'idle',
     * idle_minutes}) says so instead, to everyone on it; the owner reads it
     * in a notice that stays until OK, since nobody was there to see it go.
     * @param {any} [notice] what the end notice says beyond itself
     */
    _handleSessionEnded(notice) {
        const idle = idleEndBody(notice);
        if (!this._playerMode) {
            if (this._quitting || this._takenOver || this._manualQuitting || this._standby) return;
            if (idle) {
                this._handleCalmExit(t('multiSession.idleTitle'), escapeHtml(idle), () =>
                    noticeDialog(t('multiSession.idleTitle'), idle),
                );
                return;
            }
            console.info('[StreamView] Exit shown: stream.stoppedOnHostTitle');
            this._handleCalmExit(t('stream.stoppedOnHostTitle'), t('stream.stoppedOnHostBody'));
            return;
        }
        console.info('[StreamView] Exit shown: player.endedTitle');
        this._sessionEndedByOwner = true;
        // The page after it (PlayerJoinView, or a joined device's app list)
        // says why.
        this._sessionEndNotice = notice || null;
        this._handleForcedExit(t('player.endedTitle'), idle || t('player.endedBody'));
    }

    /**
     * The host side stopped streaming without meaning to: Sunshine crashed or
     * its encoder hung the GPU (29/09/2026, Vulkan Video on RADV), or the
     * native engine died. The browser link is healthy, so "DataChannel closed"
     * would send the viewer looking in the wrong place; this names the host.
     * An error, so the alarm transition; the relay closes right after.
     */
    _handleHostLost() {
        if (this._quitting || this._takenOver || this._manualQuitting) return;
        // A hidden standby leg keeps its own failure path (retire, no toast).
        if (this._standby) return;
        console.warn('[StreamView] Exit shown: stream.hostLostTitle');
        this.webrtc.markStopping();
        this._handleForcedExit(t('stream.hostLostTitle'), t('stream.hostLostBody'));
    }

    /**
     * The host ended the stream on purpose: the app was closed there (Quit to
     * Desktop in the game, or quit from another client). Not an error, so the
     * clean-exit transition rather than the alarm one, and no disconnect
     * toasts. The host session is already gone: exit locally, no /quit — the
     * backend cleans up the slot on its own when the worker ends.
     */
    _handleHostEnded() {
        if (this._quitting || this._takenOver || this._manualQuitting) return;
        // A hidden standby leg keeps its own failure path (retire, no toast).
        if (this._standby) return;
        // A guest sees the owner's session end, whoever closed the app.
        if (this._playerMode) {
            this.webrtc.markStopping();
            this._handleSessionEnded();
            return;
        }
        console.info('[StreamView] Exit shown: stream.hostEndedTitle');
        this._handleCalmExit(t('stream.hostEndedTitle'), t('stream.hostEndedBody'));
    }

    /**
     * The clean-exit transition of a stream the host ended on purpose: no
     * alarm and no disconnect toasts, then a local quit (no /quit — the host
     * session is already gone, and the backend cleans up the slot on its own).
     * @param {string} title
     * @param {string} body
     * @param {() => void} [after] once the stream is gone
     */
    _handleCalmExit(title, body, after) {
        this._manualQuitting = true;
        this.connected = false;
        // The relay closes its channels right after the notice: keep that
        // close from reading as an unexpected disconnect.
        this.webrtc.markStopping();
        if (this.onQuitStart) {
            try {
                this.onQuitStart();
            } catch (e) {}
        }
        const el = document.createElement('div');
        el.className = 'stream-takeover-overlay is-quit';
        el.innerHTML =
            '<div class="takeover-scanlines"></div>' +
            '<div class="takeover-box">' +
            '<div class="takeover-title" data-text="' +
            title +
            '">' +
            title +
            '</div>' +
            '<div class="takeover-sub">' +
            body +
            '</div>' +
            '<div class="takeover-bar"><span></span></div>' +
            '</div>';
        const root = this._rootEl || document.body;
        root.appendChild(el);
        requestAnimationFrame(() => el.classList.add('is-active'));
        setTimeout(() => {
            try {
                el.classList.add('is-closing');
            } catch (e) {}
            this._playPowerOff(() => {
                this.quit({ takenOver: true });
                if (after) after();
            });
        }, 1200);
    }

    /**
     * Backend-initiated exit (take-over / revocation): show the 2s cyberpunk
     * "connection terminated" transition, then quit locally (no backend /quit).
     */
    _handleForcedExit(title, body) {
        if (this._quitting || this._takenOver) return;
        this._takenOver = true;
        this.connected = false;

        // Full-screen glitch overlay (CP2077 style — see stream.css).
        const el = document.createElement('div');
        el.className = 'stream-takeover-overlay';
        // Escaped: a take-over notice names a machine somebody else named.
        el.innerHTML =
            '<div class="takeover-scanlines"></div>' +
            '<div class="takeover-box">' +
            '<div class="takeover-title" data-text="' +
            escapeHtml(title) +
            '">' +
            escapeHtml(title) +
            '</div>' +
            '<div class="takeover-sub">' +
            escapeHtml(body) +
            '</div>' +
            '<div class="takeover-bar"><span></span></div>' +
            '</div>';
        const root = this._rootEl || document.body;
        root.appendChild(el);
        // Trigger the close-in animation on the next frame.
        requestAnimationFrame(() => el.classList.add('is-active'));

        // After the transition, power off the "screen", then quit.
        setTimeout(() => {
            try {
                el.classList.add('is-closing');
            } catch (e) {}
            this._playPowerOff(() => this.quit({ takenOver: true }));
        }, 2000);
    }

    /**
     * User pressed Stop. Play a short cyberpunk "disconnecting" transition
     * (clean-exit variant — signature yellow/cyan, no alarm magenta), then
     * quit normally (backend /quit). Guarded so a double-tap is a no-op.
     *
     * @param {{keepHostSession?: boolean, quitApp?: boolean}} [opts]
     *        keepHostSession leaves the game — and every guest on it — running;
     *        see _askShareExit(). quitApp closes the app on the host as well
     *        (implied by the "Quit the app when the stream stops" setting).
     */
    _handleManualQuit(opts = {}) {
        if (this._quitting || this._takenOver || this._manualQuitting) return;
        // With people watching, Stop is two different intentions. Ask which one
        // before the exit animation starts, not after. Not with several devices
        // on one stream (multi_session_enabled): a Stop there leaves, and the
        // app stays for whoever is still on it, which the server decides.
        if (
            opts.keepHostSession === undefined &&
            !BackendClient.multiSession &&
            this.hasActiveShare()
        ) {
            this._askShareExit();
            return;
        }
        this._manualQuitting = true;
        // Its own Stop, or a guest's own Leave: the page after it says nothing.
        this._leftByHand = true;
        this.connected = false;

        // Pre-build the apps view in the background during the ~1.8s exit
        // animation, so its content is already there once the animation ends.
        if (this.onQuitStart) {
            try {
                this.onQuitStart();
            } catch (e) {}
        }

        // Full-screen glitch overlay (CP2077 style — see stream.css).
        const el = document.createElement('div');
        el.className = 'stream-takeover-overlay is-quit';
        const title = t('stream.disconnectTitle');
        el.innerHTML =
            '<div class="takeover-scanlines"></div>' +
            '<div class="takeover-box">' +
            '<div class="takeover-title" data-text="' +
            title +
            '">' +
            title +
            '</div>' +
            '<div class="takeover-sub">' +
            t('stream.disconnectBody') +
            '</div>' +
            '<div class="takeover-bar"><span></span></div>' +
            '</div>';
        const root = this._rootEl || document.body;
        root.appendChild(el);
        requestAnimationFrame(() => el.classList.add('is-active'));

        // Whatever stalls past this — the backend /quit has its own 5-10 s
        // bounds — the exit screen does not outlive it: the page goes back to
        // the host list.
        this._quitWatchdog = setTimeout(() => {
            if (this._quitFinished) return;
            console.warn('[StreamView] Quit still pending: forcing the way out');
            this._quitting = true;
            this._quitDone();
        }, StreamView.QUIT_WATCHDOG_MS);

        // Shorter than take-over (1.2s deplete) — voluntary, friendly exit.
        // Then power off the "screen" like an old CRT terminal before quitting.
        setTimeout(() => {
            try {
                el.classList.add('is-closing');
            } catch (e) {}
            this._playPowerOff(() =>
                this.quit({
                    keepHostSession: opts.keepHostSession === true,
                    quitApp:
                        opts.keepHostSession !== true &&
                        (opts.quitApp === true || this._quitAppOnStop),
                }),
            );
        }, 1200);
    }

    /** How long the exit screen may stay up before the way out is forced. */
    static get QUIT_WATCHDOG_MS() {
        return 15000;
    }

    // ── A TV remote: OK held opens the stream's own menu ───────────────────

    /** How long OK must be held to open the menu instead of pressing Enter. */
    static get REMOTE_MENU_HOLD_MS() {
        return 800;
    }

    /**
     * How long after the OK that opened the menu comes up the menu still
     * ignores clicks: the TV browser's own click for that key may land just
     * after its release.
     */
    static get REMOTE_OK_SETTLE_MS() {
        return 300;
    }

    /**
     * Whether the remote's menu may act on a click now. Not while the OK that
     * opened it is held: TV Bro clicks the focused button on every repeat of a
     * held OK, preventDefault or not, so the menu closed and opened again
     * under the finger (Freebox, 03/10/2026).
     */
    _remoteMenuAcceptsClick() {
        if (this._okHold && this._okHold.fired) return false;
        const ended = this._okHoldEndedAt || 0;
        return !ended || performance.now() - ended >= StreamView.REMOTE_OK_SETTLE_MS;
    }

    /**
     * A remote's OK going down — Enter with no code; a keyboard's Enter has
     * one. Nothing goes to the host yet: released before REMOTE_MENU_HOLD_MS
     * it becomes an Enter press and release (_remoteOkUp), held past it the
     * menu opens and the host never hears of it. The price is that Enter
     * cannot be held down on the host from a remote, which nothing asks of it.
     * @returns {boolean} whether the event was taken
     */
    _remoteOkDown(e) {
        if (!RemoteNav.isActive() || e.key !== 'Enter' || e.code) return false;
        e.preventDefault();
        if (e.repeat || this._okHold) return true;
        const hold = { fired: false, timer: 0 };
        hold.timer = setTimeout(() => {
            if (this._okHold !== hold) return;
            hold.fired = true;
            this._openRemoteMenu();
        }, StreamView.REMOTE_MENU_HOLD_MS);
        this._okHold = hold;
        return true;
    }

    /** The same OK coming back up: an Enter tap, or nothing if it opened the menu. */
    _remoteOkUp(e) {
        if (!this._okHold || e.key !== 'Enter' || e.code) return false;
        e.preventDefault();
        const { fired, timer } = this._okHold;
        clearTimeout(timer);
        this._okHold = null;
        if (fired) this._okHoldEndedAt = performance.now();
        if (!fired) {
            if (this._remotePointerOn && this._remotePointerActive()) {
                // Mouse mode: OK is the left button, where the pointer is.
                this._sendMouseButton(1, true);
                this._sendMouseButton(1, false);
            } else {
                const tap = {
                    keyCode: 0x0d,
                    code: 'Enter',
                    key: 'Enter',
                    char: null,
                    nonUs: false,
                };
                this._sendKeyEvent({ type: 'keydown', ...tap });
                this._sendKeyEvent({ type: 'keyup', ...tap });
            }
        }
        return true;
    }

    // ── A TV remote as a mouse (the menu's "Mouse") ────────────────────────

    /** The device's choice, off unless it was turned on here before. */
    static readRemotePointerPref() {
        try {
            return localStorage.getItem('mw_remote_pointer') === '1';
        } catch (e) {
            return false;
        }
    }

    /** Mouse mode is on, on a TV, and no menu is over the stream. */
    _remotePointerActive() {
        return (
            this._remotePointerOn &&
            RemoteNav.isActive() &&
            !(this._remoteMenu && this._remoteMenu.isOpen)
        );
    }

    /** The menu's "Mouse": on, or back to the arrows going to the host. */
    _toggleRemotePointer() {
        this._remotePointerOn = !this._remotePointerOn;
        try {
            localStorage.setItem('mw_remote_pointer', this._remotePointerOn ? '1' : '0');
        } catch (e) {
            /* private mode: for this stream only */
        }
        if (!this._remotePointerOn && this._remotePointer) this._remotePointer.releaseAll();
    }

    _pointerOfRemote() {
        if (!this._remotePointer) {
            this._remotePointer = new RemotePointer({
                move: (dx, dy) => this._remotePointerMove(dx, dy),
            });
        }
        return this._remotePointer;
    }

    /**
     * The remote moved the pointer by (dx, dy) host desktop pixels. Where the
     * page draws the pointer itself, it is moved there and the host's put at
     * the same point (absolute, as the finger does — see _clientCursorSteer);
     * elsewhere the host moves its own by the delta.
     */
    _remotePointerMove(dx, dy) {
        if (this._quitting) return;
        if (this._clientCursorSteers()) {
            this._clientCursorMoved(dx, dy);
            const p = this._clientCursorPos;
            const fw = this._pictureWidth(),
                fh = this._pictureHeight();
            if (p && fw > 0 && fh > 0) {
                this._steeredAbsolute = true; // as the finger: see _clientCursorSteer
                this._sendToHost({
                    type: 'mousemove',
                    x: Math.round(p.x),
                    y: Math.round(p.y),
                    referenceWidth: Math.round(fw),
                    referenceHeight: Math.round(fh),
                });
                return;
            }
        }
        this._sendToHost({ type: 'mousemove', dx, dy });
    }

    /**
     * A key of a remote in mouse mode: an arrow steers, Ch+ / Ch− scroll.
     * @returns {boolean} whether the event was taken
     */
    _remotePointerKeyDown(e) {
        const dir = REMOTE_POINTER_DIRS[e.key];
        if (dir) {
            e.preventDefault();
            if (!e.repeat) this._pointerOfRemote().press(dir);
            return true;
        }
        if (e.key === 'ChannelUp' || e.key === 'ChannelDown') {
            e.preventDefault();
            this._sendWheel('mousewheel', e.key === 'ChannelUp' ? 1 : -1);
            return true;
        }
        return false;
    }

    /** @returns {boolean} whether the release was a steering arrow's */
    _remotePointerKeyUp(e) {
        const dir = REMOTE_POINTER_DIRS[e.key];
        if (!dir || !this._remotePointer || !this._remotePointer.isHeld(dir)) {
            // Ch± in mouse mode scrolled: no key went down on the host.
            if (this._remotePointerActive() && (e.key === 'ChannelUp' || e.key === 'ChannelDown')) {
                e.preventDefault();
                return true;
            }
            return false;
        }
        e.preventDefault();
        this._remotePointer.release(dir);
        return true;
    }

    /**
     * An arrow of a TV remote that reaches the page as a pad (GamepadManager's
     * onRemoteKey): pressed, repeated while held, released — as a keyboard's
     * arrow would be, so a remote of either kind does the same on the host.
     */
    _remoteArrow(dir, down, repeat) {
        const keys = {
            up: ['ArrowUp', 0x26],
            down: ['ArrowDown', 0x28],
            left: ['ArrowLeft', 0x25],
            right: ['ArrowRight', 0x27],
        };
        const k = keys[dir];
        if (!k || this._quitting) return;
        // Mouse mode: the pad's arrows steer the pointer, as the keys' do.
        if (this._remotePointer && this._remotePointer.isHeld(dir) && !down) {
            this._remotePointer.release(dir);
            return;
        }
        if (this._remotePointerOn && this._remotePointerActive()) {
            if (down && !repeat) this._pointerOfRemote().press(dir);
            return;
        }
        if (!down && !this._heldPhysKeys.has(k[0])) return;
        if (down && repeat && !this._heldPhysKeys.has(k[0])) return;
        this._sendKeyEvent({
            type: down ? 'keydown' : 'keyup',
            keyCode: k[1],
            code: k[0],
            key: k[0],
            char: null,
            nonUs: false,
        });
    }

    /** Keep the pads from reaching the host for as long as `who` asks. */
    _holdPads(who) {
        this._padHolds.add(who);
        if (this._gamepadManager) this._gamepadManager.setPaused(true);
        if (this._touchPadView) this._syncTouchPad();
    }

    _releasePads(who) {
        this._padHolds.delete(who);
        if (this._gamepadManager && this._padHolds.size === 0) {
            this._gamepadManager.setPaused(false);
        }
        if (this._touchPadView) this._syncTouchPad();
    }

    /**
     * Open the remote's menu: Resume, Statistics, Stop. Whatever was held is
     * let go on the host first, and the pads stop reaching it, so a menu over
     * a game does not leave a key or a trigger down underneath.
     */
    _openRemoteMenu() {
        if (this._quitting || this._manualQuitting) return;
        if (!this._remoteMenu) {
            this._remoteMenu = new StreamRemoteMenu({
                container: this._rootEl || document.body,
                statsOn: () => !!(this._showPerfStats && !this._statsClosed),
                onResume: () => this._closeRemoteMenu(),
                onStats: () => this._toggleStatsFromMenu(),
                pointerOn: () => this._remotePointerOn,
                onPointer: () => this._toggleRemotePointer(),
                onStop: () => {
                    this._closeRemoteMenu();
                    this._handleManualQuit();
                },
                acceptsClick: () => this._remoteMenuAcceptsClick(),
            });
        }
        if (this._remoteMenu.isOpen) return;
        this._releaseAllPhysKeys();
        if (this._remotePointer) this._remotePointer.releaseAll();
        this._holdPads('remote-menu');
        this._remoteMenu.open();
    }

    _closeRemoteMenu() {
        if (!this._remoteMenu || !this._remoteMenu.isOpen) return;
        this._remoteMenu.close();
        this._remoteMenuClosedAt = performance.now();
        this._releasePads('remote-menu');
    }

    /** The menu's Statistics: the stats card on, or off as its × would. */
    _toggleStatsFromMenu() {
        if (this._showPerfStats && !this._statsClosed) {
            this._closeOverlayEl(this._overlayEl);
        } else {
            this._showPerfStats = true;
            this._statsClosed = false;
            // The refresh never unhides the card (only the first frame does):
            // shown again here, or a second press would leave it hidden.
            if (this._overlayEl && this._firstFrameRendered) {
                this._overlayEl.style.display = '';
                this._positionStatsOverlay();
            }
            this._updateOverlay();
        }
        this._syncStatsButton();
    }

    /**
     * Stop, with guests connected: leave or end it for everyone?
     *
     * Leave keeps the Sunshine app — and therefore every player — running; the
     * owner walks away and the invitations stay valid. Stop is the old
     * behaviour: the app is cancelled and everyone is disconnected. Neither is
     * the obvious default, so the dialog has no primary action and no implicit
     * dismiss: the backdrop and Escape cancel, they do not pick.
     */
    _askShareExit() {
        if (this._shareExitOverlay) return;

        const overlay = document.createElement('div');
        overlay.className = 'share-popin-overlay';
        overlay.innerHTML = `
            <div class="share-popin share-exit-popin" role="dialog" aria-modal="true">
                <h3>${escapeHtml(t('sharing.exitTitle'))}</h3>
                <p class="share-exit-body">${escapeHtml(t('sharing.exitBody'))}</p>
                <ul class="share-exit-options">
                    <li><strong>${escapeHtml(t('sharing.exitLeave'))}</strong> — ${escapeHtml(t('sharing.exitLeaveDesc'))}</li>
                    <li><strong>${escapeHtml(t('sharing.exitStop'))}</strong> — ${escapeHtml(t('sharing.exitStopDesc'))}</li>
                </ul>
                <div class="share-popin-actions share-popin-actions-split">
                    <button class="btn btn-secondary share-exit-leave" type="button">${escapeHtml(t('sharing.exitLeave'))}</button>
                    <button class="btn btn-danger share-exit-stop" type="button">${escapeHtml(t('sharing.exitStop'))}</button>
                </div>
            </div>
        `;
        (this._rootEl || document.body).appendChild(overlay);
        this._shareExitOverlay = overlay;

        const close = () => {
            if (!this._shareExitOverlay) return;
            this._shareExitOverlay.remove();
            this._shareExitOverlay = null;
            document.removeEventListener('keydown', onKey, true);
        };
        const onKey = (e) => {
            if (e.key !== 'Escape') return;
            e.preventDefault();
            e.stopPropagation();
            close();
        };
        // Capture: the stream's own Escape handling must not see this one.
        document.addEventListener('keydown', onKey, true);

        overlay.addEventListener('click', (e) => {
            if (e.target === overlay) close();
        });
        overlay.querySelector('.share-exit-leave').addEventListener('click', () => {
            close();
            this._handleManualQuit({ keepHostSession: true });
        });
        overlay.querySelector('.share-exit-stop').addEventListener('click', () => {
            close();
            this._handleManualQuit({ keepHostSession: false, quitApp: true });
        });
    }

    /**
     * CRT power-off transition — collapses the screen into a bright phosphor
     * scan line, then a single dot, like an old terminal monitor losing power.
     * Cyberpunk-tinted (cyan/yellow phosphor over green). Calls `done` once the
     * ~600ms animation completes (guarded so it fires exactly once).
     */
    _playPowerOff(done) {
        let fired = false;
        const finish = () => {
            if (fired) return;
            fired = true;
            try {
                done();
            } catch (e) {}
        };

        const crt = document.createElement('div');
        crt.className = 'crt-poweroff';
        // Scope the phosphor line to the frame area and collapse the real frame
        // (canvas + video) with it, so the streamed image implodes into the
        // line instead of staying fully visible behind an overlay.
        const area = this.canvasArea;
        if (area) {
            area.appendChild(crt);
        } else {
            (this._rootEl || document.body).appendChild(crt);
        }

        crt.addEventListener('animationend', finish, { once: true });
        requestAnimationFrame(() => {
            crt.classList.add('is-active');
            if (area) area.classList.add('crt-collapsing');
        });
        // Fallback in case animationend doesn't fire (e.g. reduced motion).
        setTimeout(finish, 700);
    }

    async quit(opts = {}) {
        // silent: suppress the "Stream end" toast (used by transport fallback
        // relaunch, which shows its own warning toast instead).
        const silent = opts.silent === true;
        // takenOver: our Sunshine session was already reclaimed by another
        // device — do NOT call the backend /quit (it acts on the GLOBAL active
        // relay, which is now the new owner's session: quitting would kill it).
        const takenOver = opts.takenOver === true;
        // retire: seamless quality switching promoted ANOTHER live view — this
        // one steps down quietly: keep the display state (fullscreen) for the
        // successor and never touch the successor's backend slot.
        const retire = opts.retire === true;
        // keepHostSession: the owner chose Leave over Stop — a normal exit for
        // them (fullscreen released, toast shown), but the Sunshine app and
        // every guest on it carry on. Implied by retire, which is the same
        // promise made by the seamless switcher.
        const keepHostSession = retire || opts.keepHostSession === true;
        // quitApp: close the app on the host too. Only an explicit choice asks
        // for it — "Stop everything", or the "Quit the app when the stream
        // stops" setting. Without it, a host whose app outlives the stream
        // keeps it running for a later resume (the backend decides by host).
        const quitApp = !keepHostSession && opts.quitApp === true;
        // dualFailed: this was a seamless standby that the host said it was
        // streaming and never sent a picture for — the backend remembers the
        // host as unable to run two sessions (issue #36).
        const dualFailed = opts.dualFailed === true;
        // Guard: prevent re-entrant calls (e.g. from WS onClose -> setTimeout)
        if (this._quitting) return;
        this._quitting = true;
        try {
            await this._quitTeardown({
                silent,
                takenOver,
                retire,
                keepHostSession,
                quitApp,
                dualFailed,
            });
        } catch (err) {
            // A throw half-way used to skip destroy(): the exit screen stayed
            // up over a page whose keys were already unbound, and every later
            // quit() returned at the guard above.
            console.error('[StreamView] Quit teardown failed:', err);
        } finally {
            this._quitDone();
        }
    }

    /** What this view's /quit tells the server. */
    _quitBody({ keepHostSession, quitApp, dualFailed }) {
        const body = { session_slot: this._sessionSlot };
        if (this._slotUniqueId) body.client_uniqueid = this._slotUniqueId;
        if (keepHostSession) body.keep_host_session = true;
        if (quitApp) body.quit_app = true;
        if (dualFailed) body.dual_failed = true;
        // Its host is going to sleep: the server looks for that at once.
        if (this._hostSuspended) body.suspending = true;
        return body;
    }

    /** quit()'s body: everything between the guard and the hand-back. */
    async _quitTeardown({ silent, takenOver, retire, keepHostSession, quitApp, dualFailed }) {
        // Exit fullscreen if active (before unbinding events).
        // Covers both standard Fullscreen API and iOS webkitExitFullscreen.
        // Also exit CSS fallback fullscreen if active.
        if (!retire) {
            this._exitCssFallbackFullscreen();
            this._exitMobileFullscreen();
            this._leaveNativeFullscreen();
        }

        this.stopRenderLoop();
        this.unbindEvents();

        // Tear down the video worker (if active): stop its pipeline, then
        // terminate so the decoder/OffscreenCanvas are released.
        if (this._videoWorker) {
            try {
                this._videoWorker.postMessage({ type: 'stop' });
            } catch (e) {}
            try {
                this._videoWorker.terminate();
            } catch (e) {}
            this._videoWorker = null;
        }

        // Stop tracking output size and release the renderer (GPU resources).
        if (this._resizeObserver) {
            try {
                this._resizeObserver.disconnect();
            } catch (e) {}
            this._resizeObserver = null;
        }
        this._teardownMediaRectInvalidation();
        if (this._renderer) {
            try {
                this._renderer.dispose();
            } catch (e) {}
            this._renderer = null;
        }

        // Clear stats overlay timer
        if (this._overlayInterval) {
            clearInterval(this._overlayInterval);
            this._overlayInterval = null;
        }
        if (this._noVideoTimer) {
            clearTimeout(this._noVideoTimer);
            this._noVideoTimer = null;
        }
        this._endPlayWait();
        if (this._overlayEl) {
            this._overlayEl.style.display = 'none';
        }

        // Hide shortcuts slide immediately (session is ending)
        this._hideShortcutsSlide();

        // Remove the transient hint (fullscreen-exit tip) and its timer.
        if (this._transientHintTimer) {
            clearTimeout(this._transientHintTimer);
            this._transientHintTimer = null;
        }
        if (this._transientHintEl) {
            this._transientHintEl.remove();
            this._transientHintEl = null;
        }

        // Hide startup overlay if still visible
        this._hideStartupOverlay();

        // Clear ping timer
        if (this._pingInterval) {
            clearInterval(this._pingInterval);
            this._pingInterval = null;
        }
        if (this._stallWatch) {
            clearInterval(this._stallWatch);
            this._stallWatch = null;
        }
        if (this._inputStateInterval) {
            clearInterval(this._inputStateInterval);
            this._inputStateInterval = null;
        }
        this._stopMediaStatsPolling();

        // Clear IDR request timer
        if (this._idrTimeout) {
            clearTimeout(this._idrTimeout);
            this._idrTimeout = null;
        }

        // Remove the mobile orientation listeners + any pending re-check
        this._teardownOrientation();

        // Clean up fullscreen change listener
        if (this._onFullscreenChange) {
            document.removeEventListener('fullscreenchange', this._onFullscreenChange);
            if (this.videoEl) {
                this.videoEl.removeEventListener('webkitbeginfullscreen', this._onFullscreenChange);
                this.videoEl.removeEventListener('webkitendfullscreen', this._onFullscreenChange);
            }
            this._onFullscreenChange = null;
        }

        // The reminder's fade and the volume control go with the header.
        if (this._gamingFadeTimer) {
            clearTimeout(this._gamingFadeTimer);
            this._gamingFadeTimer = null;
        }
        if (this._volumeCtl) {
            this._volumeCtl.remove();
            this._volumeCtl = null;
        }
        if (this._micBtn) {
            this._micBtn.remove();
            this._micBtn = null;
        }

        // Remove mobile fullscreen button
        if (this._mobileFsBtn) {
            this._mobileFsBtn.remove();
            this._mobileFsBtn = null;
        }

        // Remove virtual keyboard button + capture, drop viewport listeners
        this._clearLongPress();
        if (this._onViewportResize && window.visualViewport) {
            window.visualViewport.removeEventListener('resize', this._onViewportResize);
            window.visualViewport.removeEventListener('scroll', this._onViewportResize);
            this._onViewportResize = null;
        }
        if (this._onWindowScroll) {
            window.removeEventListener('scroll', this._onWindowScroll);
            this._onWindowScroll = null;
        }
        if (this._onDocKeepFocus) {
            document.removeEventListener('touchstart', this._onDocKeepFocus, { capture: true });
            document.removeEventListener('mousedown', this._onDocKeepFocus, { capture: true });
            this._onDocKeepFocus = null;
        }
        if (this._kbdCapture) {
            this._kbdCapture.blur();
            this._kbdCapture.remove();
            this._kbdCapture = null;
        }
        if (this._kbdBtn) {
            this._kbdBtn.remove();
            this._kbdBtn = null;
        }
        if (this._padBtn) {
            this._padBtn.remove();
            this._padBtn = null;
        }
        this._destroyTouchPad();
        if (this._gamepadDialog) {
            this._gamepadDialog.close();
            this._gamepadDialog = null;
        }
        if (this._kbToolbar) {
            this._kbToolbar.remove();
            this._kbToolbar = null;
        }
        // The special-keys bar just went away — recompute the bottom inset the
        // toasts sit above (a standby leg never owned it).
        if (!this._standby) this._releaseKbdInset();
        if (this.streamEl) {
            this.streamEl.style.height = '';
            this.streamEl.style.top = '';
            this.streamEl.style.bottom = '';
        }

        if (document.pointerLockElement === this.inputEl) {
            document.exitPointerLock();
        }

        // CRITICAL: Mark decoder not configured BEFORE nulling it. During the
        // await below the WS is still open and frames may arrive.  Without this,
        // decodeFrame() sees decoderConfigured=true but decoder=null -> crash.
        this.decoderConfigured = false;
        this.nalParser.reset();

        // Close VideoDecoder
        if (this.decoder) {
            try {
                this.decoder.close();
            } catch (e) {
                /* ignore */
            }
            this.decoder = null;
        }

        // Close AudioPipeline
        if (this.audioPipeline) {
            this.audioPipeline.close();
        }

        // Close any pending frames
        for (const frame of this.frameQueue) {
            try {
                frame.close();
            } catch (e) {
                /* ignore */
            }
        }
        this.frameQueue = [];
        this.pendingFrames = [];
        this._clearPacingTimer();

        // The microphone's indicator goes out with the stream.
        if (this._mic) this._mic.close();

        // Mark WebRTC as stopping before calling /quit so that DataChannel
        // "onclose" events from the backend closing its side are not treated
        // as unexpected errors.  Then send the HTTP request while the relay
        // is still reachable.
        this.webrtc.markStopping();

        if (takenOver) {
            // Session already reclaimed — just close our transport locally.
            this.webrtc.close();
        } else if (this._playerMode) {
            // A guest leaving frees their slot and nothing else: the owner's
            // game keeps running and their invitation stays valid until the
            // owner revokes it or the eight hours run out. A retire is the
            // guest's transport chain moving on: the next join replaces this
            // worker itself, and leaving first would free the slot while the
            // old worker still holds its ports.
            if (!retire) {
                try {
                    await BackendClient.playerLeave();
                } catch (err) {
                    console.warn('[StreamView] Leave failed:', err);
                }
            }
            this.webrtc.close();
        } else {
            try {
                // Scope the backend /quit to THIS view's slot + uniqueid so a
                // dual-stream sibling keeps streaming untouched. Retiring also
                // keeps the Sunshine app session alive (sessions share the
                // running app — a /cancel would kill the successor's stream).
                const quitExtras = this._quitBody({ keepHostSession, quitApp, dualFailed });
                const answer = await BackendClient.quitApp(this.host.uuid, quitExtras);
                this.webrtc.close();
                if (!silent) {
                    await Toast.dismissAll();
                    // Several devices on one stream: this one only left it, and
                    // the app keeps running for the others.
                    const left = leftStreamText(answer);
                    if (left) Toast.info(left);
                    // Say where the app went: still running, and where to get
                    // back to it — the viewer used to it closing would look for it.
                    else
                        Toast.success(
                            this.host && this.host.resumableApps && !quitApp
                                ? t('stream.streamEndAppRunning')
                                : t('stream.streamEnd'),
                        );
                }
            } catch (err) {
                console.warn('[StreamView] Quit failed:', err);
                this.webrtc.close();
            }
        }
    }

    /**
     * The end of every quit, whatever happened before it: the stream's DOM
     * goes and the page gets its view back. Runs once — from quit()'s finally,
     * or from the exit screen's watchdog (_handleManualQuit) when quit() is
     * still stuck somewhere.
     */
    _quitDone() {
        if (this._quitFinished) return;
        this._quitFinished = true;
        clearTimeout(this._quitWatchdog);
        try {
            this.destroy();
        } catch (err) {
            console.error('[StreamView] destroy failed:', err);
            // At least the screen: without it the exit overlay stays forever.
            try {
                if (this._rootEl) this._rootEl.remove();
            } catch (e) {}
            if (!document.querySelector('.stream-overlay')) {
                document.body.classList.remove('streaming-active');
            }
        }
        // In debug mode, what the stream printed goes to the client log now,
        // not at the next tick: the page may be closed next.
        void flushClientLog();
        // The stream's errors, if any, go to the host for its error report,
        // once the page is idle again (ErrorTrail.js).
        scheduleErrorTrail();

        // Notify MoonlightApp that streaming ended (restores apps/hosts view).
        if (this.onQuit) {
            const cb = this.onQuit;
            this.onQuit = null; // Fire once
            cb();
        }
    }

    /**
     * POC Ultra (U4): whether this page decodes the host's frames as PyroWave:
     * the host said so (/start's ultra_codec, the codec chosen in Settings), or the bench
     * key localStorage mw_ultra=pyrowave, with the host's
     * pipeline=d3d12,enc12=pyrowave. Read once per session.
     */
    _ultraMode() {
        if (this._ultraOn === undefined) {
            let on = this._ultraAsked === true;
            try {
                on = on || globalThis.localStorage?.getItem('mw_ultra') === 'pyrowave';
            } catch {
                /* the host's word stands */
            }
            // The player draws through onDecodedFrame on this thread: a
            // decode worker that owns the canvas has no room for it.
            this._ultraOn = on && ultraPlayerSupported() && !this._useWorker;
            if (on && !this._ultraOn)
                console.warn(
                    '[MW-ULTRA] mw_ultra=pyrowave asked, but ' +
                        (this._useWorker
                            ? 'the decode worker is on'
                            : 'this browser has neither WebGPU nor WebGL2'),
                );
        }
        return this._ultraOn;
    }

    /**
     * The stats card's codec: PyroWave once a PyroWave frame was drawn — the
     * launch's video_codec is the HEVC it falls back to, and the card read
     * "HEVC" over a PyroWave picture (13/10/2026). The others as they were.
     */
    _statsCodecName(codec) {
        return this._ultraFrames > 0 ? 'PyroWave' : codec.toUpperCase();
    }

    /**
     * One PyroWave frame (its packets back to back, the start-of-frame
     * header first). The player is made from the first header's size; the
     * frame it gives back takes the ordinary road from onDecodedFrame on.
     */
    _handleUltraFrame(data, backendTs, arrivalAbs, frameId) {
        this.stats.received++;
        // Its bytes in the stats' bitrate, as handleVideoFrame counts every
        // other frame's: it hands PyroWave over before that line, and the
        // card read 0.0 Mbps while the picture came (13/10/2026).
        this._totalBytes += data.length;
        if (!this._ultraPlayer) {
            if (this._ultraStarting || data.length < 8) return;
            const dv = new DataView(data.buffer, data.byteOffset, 8);
            const w0 = dv.getUint32(0, true);
            if (!(w0 >>> 31)) return; // not a start of frame: wait for one
            const width = (w0 & 0x3fff) + 1;
            const height = ((w0 >>> 14) & 0x3fff) + 1;
            this._ultraStarting = true;
            // POC Ultra U3.7 B2.1 (bench key mw_ultra_present): a canvas of the
            // same box for the player to present on itself; it takes the
            // place of this one once the player has it configured.
            const present = presentMode() && this.canvas ? this.canvas.cloneNode(false) : null;
            const player = new UltraPlayer(
                width,
                height,
                (frame, meta) => {
                    this._ultraFrames = (this._ultraFrames || 0) + 1;
                    if (!this._firstDecoderOutputLogged) {
                        this._firstDecoderOutputLogged = true;
                        console.log(
                            '[MW-ULTRA] first PyroWave frame drawn, ' + width + 'x' + height,
                        );
                    }
                    this.onDecodedFrame(frame);
                },
                { log: (m) => console.log(m), present },
            );
            player.init().then(
                (ok) => {
                    this._ultraStarting = false;
                    if (ok && player.presenting) this._showUltraCanvas(present);
                    if (ok) this._ultraPlayer = player;
                    else
                        console.warn(
                            '[MW-ULTRA] no GPU decoder (WebGPU or WebGL2): nothing will be drawn',
                        );
                },
                (e) => {
                    this._ultraStarting = false;
                    console.warn('[MW-ULTRA] the decoder did not start: ' + e.message);
                },
            );
            return;
        }
        // A chunk timestamp of its own, increasing: onDecodedFrame pairs the
        // decoded frame with this submit by it.
        const ts = (this._ultraTs = (this._ultraTs || 0) + 1);
        this._trackChunkSubmit(ts, backendTs, {
            arrived: arrivalAbs > 0 ? arrivalAbs - performance.timeOrigin : 0,
            bytes: data.length,
            key: true,
            hostTs: backendTs,
        });
        // The frame id pairs it with the pieces that came before it (by slices).
        this._ultraPlayer.push(data, ts, backendTs, frameId || undefined);
    }

    /**
     * B2.1: the player's canvas in the place of this one, whose renderer
     * stays (nothing is drawn on it any more). What maps the input and sizes
     * the picture reads this.canvas, so it follows. The click probe reads the
     * renderer's pixels: it sees no flag on this road.
     */
    _showUltraCanvas(el) {
        if (!this.canvas || !el) return;
        this.canvas.replaceWith(el);
        this.canvas = el;
        this._invalidateMediaRect();
        console.log('[MW-ULTRA] the player presents on the page (' + presentMode() + ')');
    }

    destroy() {
        if (this._ultraPlayer) {
            this._ultraPlayer.destroy();
            this._ultraPlayer = null;
        }
        if (this._remotePointer) this._remotePointer.releaseAll();
        this._exitCssFallbackFullscreen();
        this._releaseWakeLock();
        this.stopRenderLoop();
        this.unbindEvents();
        if (this._mic) this._mic.close();
        this.webrtc.close();
        if (this._latencyProbe) {
            this._latencyProbe.stop();
            if (window.mwLatency === this._latencyProbe) window.mwLatency = null;
            this._latencyProbe = null;
        }
        if (this._contentAge.running) this._contentAge.stop();
        if (window.mwContentAge === this._contentAge) window.mwContentAge = null;
        if (window.mwFrameLog === this._frameLog) window.mwFrameLog = null;
        if (window.mwAudio === this._audioStats) window.mwAudio = null;
        this._vsyncGrid.stop();
        if (window.mwVsyncGrid === this._vsyncGrid) window.mwVsyncGrid = null;
        if (this._stepper) {
            this._stepper.stop();
            if (window.mwCadenceStepper === this._stepper) window.mwCadenceStepper = null;
            this._stepper = null;
        }
        if (this._mainThreadProbe) {
            this._mainThreadProbe.stop();
            this._mainThreadProbe = null;
        }

        if (this._shareMenu) {
            this._shareMenu.destroy();
            this._shareMenu = null;
        }
        if (this._presence) {
            this._presence.destroy();
            this._presence = null;
        }
        if (this._joinedPeople) {
            this._joinedPeople.destroy();
            this._joinedPeople = null;
        }
        if (this._shareExitOverlay) {
            this._shareExitOverlay.remove();
            this._shareExitOverlay = null;
        }
        if (this._okHold) {
            clearTimeout(this._okHold.timer);
            this._okHold = null;
        }
        if (this._remoteMenu) {
            this._remoteMenu.close();
            this._remoteMenu = null;
        }
        if (this._stallPopinOverlay) {
            this._stallPopinOverlay.remove();
            this._stallPopinOverlay = null;
        }

        if (this._pingInterval) {
            clearInterval(this._pingInterval);
            this._pingInterval = null;
        }
        if (this._stallWatch) {
            clearInterval(this._stallWatch);
            this._stallWatch = null;
        }
        if (this._inputStateInterval) {
            clearInterval(this._inputStateInterval);
            this._inputStateInterval = null;
        }
        this._stopMediaStatsPolling();

        if (this._idrTimeout) {
            clearTimeout(this._idrTimeout);
            this._idrTimeout = null;
        }

        // Remove the mobile orientation listeners + any pending re-check
        this._teardownOrientation();

        // Clean up fullscreen change listener
        if (this._onFullscreenChange) {
            document.removeEventListener('fullscreenchange', this._onFullscreenChange);
            if (this.videoEl) {
                this.videoEl.removeEventListener('webkitbeginfullscreen', this._onFullscreenChange);
                this.videoEl.removeEventListener('webkitendfullscreen', this._onFullscreenChange);
            }
            this._onFullscreenChange = null;
        }

        // The reminder's fade and the volume control go with the header.
        if (this._gamingFadeTimer) {
            clearTimeout(this._gamingFadeTimer);
            this._gamingFadeTimer = null;
        }
        if (this._volumeCtl) {
            this._volumeCtl.remove();
            this._volumeCtl = null;
        }
        if (this._micBtn) {
            this._micBtn.remove();
            this._micBtn = null;
        }

        // Remove mobile fullscreen button
        if (this._mobileFsBtn) {
            this._mobileFsBtn.remove();
            this._mobileFsBtn = null;
        }

        // Remove virtual keyboard button + capture, drop viewport listeners
        this._clearLongPress();
        if (this._onViewportResize && window.visualViewport) {
            window.visualViewport.removeEventListener('resize', this._onViewportResize);
            window.visualViewport.removeEventListener('scroll', this._onViewportResize);
            this._onViewportResize = null;
        }
        if (this._onWindowScroll) {
            window.removeEventListener('scroll', this._onWindowScroll);
            this._onWindowScroll = null;
        }
        if (this._onDocKeepFocus) {
            document.removeEventListener('touchstart', this._onDocKeepFocus, { capture: true });
            document.removeEventListener('mousedown', this._onDocKeepFocus, { capture: true });
            this._onDocKeepFocus = null;
        }
        if (this._kbdCapture) {
            this._kbdCapture.blur();
            this._kbdCapture.remove();
            this._kbdCapture = null;
        }
        if (this._kbdBtn) {
            this._kbdBtn.remove();
            this._kbdBtn = null;
        }
        if (this._padBtn) {
            this._padBtn.remove();
            this._padBtn = null;
        }
        this._destroyTouchPad();
        if (this._gamepadDialog) {
            this._gamepadDialog.close();
            this._gamepadDialog = null;
        }
        if (this._kbToolbar) {
            this._kbToolbar.remove();
            this._kbToolbar = null;
        }
        // The special-keys bar just went away — recompute the bottom inset the
        // toasts sit above (a standby leg never owned it).
        if (!this._standby) this._releaseKbdInset();
        if (this.streamEl) {
            this.streamEl.style.height = '';
            this.streamEl.style.top = '';
            this.streamEl.style.bottom = '';
        }

        if (document.pointerLockElement === this.inputEl) {
            document.exitPointerLock();
        }

        if (this.decoder) {
            try {
                this.decoder.close();
            } catch (e) {
                /* ignore */
            }
            this.decoder = null;
        }
        this.decoderConfigured = false;
        this.nalParser.reset();

        if (this.audioPipeline) {
            this.audioPipeline.close();
        }

        for (const frame of this.frameQueue) {
            try {
                frame.close();
            } catch (e) {
                /* ignore */
            }
        }
        this.frameQueue = [];
        this.pendingFrames = [];
        this._clearPacingTimer();

        const el = this._rootEl;
        if (el) el.remove();

        // Restore the underlying app now that the stream overlay is gone — but
        // ONLY if no sibling overlay is still streaming. Dual-stream (seamless
        // quality step, transport/network switch) retires the old view while
        // the successor plays: dropping the class there un-hides the hosts page
        // behind the live overlay, which then shows through every gap the
        // overlay does not paint — the strip the soft keyboard leaves between
        // the shrunk stream and the special-keys bar, or a rotation reflow.
        if (!document.querySelector('.stream-overlay')) {
            document.body.classList.remove('streaming-active');
        }
    }
}

// Mix the keyboard + touch input subsystems into StreamView.prototype. Their
// methods live in separate files for readability but operate on the StreamView
// instance (`this`). Class prototype methods are non-enumerable, so copy them
// explicitly (Object.assign would skip them).
for (const Mixin of [
    StreamViewKeyboard,
    StreamViewTouch,
    StreamViewTouchPad,
    StreamViewPen,
    StreamViewNativeTouch,
    StreamViewFullscreen,
]) {
    for (const name of Object.getOwnPropertyNames(Mixin.prototype)) {
        if (name === 'constructor') continue;
        Object.defineProperty(
            StreamView.prototype,
            name,
            Object.getOwnPropertyDescriptor(Mixin.prototype, name),
        );
    }
}
