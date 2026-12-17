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

import { t } from '../i18n/i18n.js';
import {
    IS_MOBILE,
    IS_MOBILE_OR_TABLET,
    IS_TABLET,
    IS_IOS,
    IS_STANDALONE,
} from '../util/BrowserDetect.js';

/** @typedef {import('./StreamView.js').StreamView} StreamViewInstance */

/**
 * When to re-read the device orientation after a rotation signal, in ms.
 * Rotation animations run ~300ms; the last probe is the safety net for slow
 * devices. See _scheduleOrientationSync().
 */
const ORIENTATION_SYNC_DELAYS = [60, 160, 320, 600];

/**
 * How long the header stays down over a CSS-fullscreen picture, in ms (#62).
 * Each press in it starts the count again.
 */
const FS_BAR_MS = 4000;

/**
 * How long the header takes to slide back up, in ms (stream.css
 * `stream-fs-bar-out`). It takes no tap on the way, and is gone by then plus
 * a margin even if the end of its slide is never reported.
 */
const FS_BAR_OUT_MS = 200;
const FS_BAR_OUT_MARGIN_MS = 100;

/**
 * How far a finger slides up on the header, in CSS px, more up than sideways,
 * to put it away.
 */
const FS_BAR_SWIPE_PX = 30;

/** Whether the user asks for as little motion as possible. */
function reducedMotion() {
    return !!(window.matchMedia && window.matchMedia('(prefers-reduced-motion: reduce)').matches);
}

/**
 * A native fullscreen that ends sooner than this after it began, without the
 * page asking (_fsExitAsked), was taken back by the browser (iPad Chrome, #62),
 * in ms. The same span keeps the orientation read while it settles from
 * leaving fullscreen on iOS.
 */
const FS_DROPPED_MS = 1000;

/**
 * On an iPad the handle's top edge sits this far from the top of the page, in
 * CSS px (#62), whatever the safe area says (it changes with the status bar).
 * Measured on an iPad held sideways (1024×768, status bar shown, controller
 * up, 01/12/2026): iPadOS's multitasking dots end about 11 px down, the
 * controller's round button starts at 52.9 px. As low as it goes under the
 * dots while staying clear of the button, as measured on an iPad: the 20 px
 * handle at 29 ends about 4 px above the button, further on the larger iPads.
 * At the very top a finger meant for it caught the dots. It keeps
 * FS_HANDLE_GAP from the round button wherever a layout brings that button
 * higher. Its size as the CSS draws it, for a handle not laid out yet.
 */
const FS_HANDLE_IPAD_TOP = 29;
const FS_HANDLE_GAP = 6;
const FS_HANDLE_WIDTH = 44;
const FS_HANDLE_HEIGHT = 20;
/**
 * On a phone (CSS `.is-phone`) the tab sits 20 px from the top (stream.css):
 * held sideways, an iPhone drops taps above y = 20. It also takes taps in an
 * unseen area around it (`.is-phone::before`): FS_HANDLE_HIT_X on each side,
 * from FS_HANDLE_HIT_TOP above it (none: from its own top, never above 20),
 * FS_HANDLE_HIT_HEIGHT tall. That area, not the drawn tab, is what must
 * stay clear of the controller: where it would cover one of its controls, the
 * tab goes down below them, still in the middle, where nothing else is.
 */
const FS_HANDLE_HIT_X = 10;
const FS_HANDLE_HIT_TOP = 0;
const FS_HANDLE_HIT_HEIGHT = 44;

/**
 * The handle can be slid along the top edge (#83). A press that moves less
 * than this many CSS px is a tap, which brings the header down. Where it was
 * left is kept per browser, as a fraction of the picture's width, under this
 * key: a comfort of this viewer only, which a cleared storage just resets to
 * the centre.
 */
const FS_HANDLE_DRAG_PX = 6;
const FS_HANDLE_X_KEY = 'mw.fsHandleX';

/**
 * Whether this device can be held in landscape by the page itself.
 *
 * screen.orientation.lock() works on Android browsers, and only while the page
 * is fullscreen. WebKit defines the method and refuses every call, so iOS and
 * iPadOS are left out by name rather than by trying: a refusal there would
 * arrive after the page had already gone fullscreen in portrait.
 */
export function canLockLandscape() {
    // `lock` is missing from TypeScript's DOM types (removed in lib.dom 4.x).
    const orientation = /** @type {any} */ ((window.screen || {}).orientation);
    return (
        IS_MOBILE_OR_TABLET && !IS_IOS && !!orientation && typeof orientation.lock === 'function'
    );
}

/**
 * Fullscreen on a phone is landscape, fixed: the stream fills the screen
 * sideways and turning the phone no longer turns the picture. Asked whenever
 * the page goes fullscreen — the browser releases the lock by itself when it
 * leaves. Resolves false when the lock was refused.
 * @returns {Promise<boolean>}
 */
export function lockLandscape() {
    if (!canLockLandscape() || !document.fullscreenElement) return Promise.resolve(false);
    const orientation = /** @type {any} */ (window.screen.orientation);
    return orientation.lock('landscape').then(
        () => true,
        (err) => {
            console.warn('[StreamView] Landscape lock refused:', err && err.message);
            return false;
        },
    );
}

/**
 * Fullscreen / wake-lock / gaming-mode-exit subsystem for StreamView.
 *
 * Covers the standard Fullscreen API, the iOS CSS fallback, the Screen Wake
 * Lock, mobile orientation handling and the transient on-screen hints.
 *
 * Extracted from StreamView; plain prototype methods (`this` = the StreamView
 * instance), copied onto StreamView.prototype at the bottom of StreamView.js.
 */
export class StreamViewFullscreen {
    /** @this {StreamViewInstance} */
    _initMobileFullscreen() {
        // Mobile or tablet only (excludes touchscreen laptops via User-Agent detection)
        if (!IS_MOBILE_OR_TABLET) return;

        // Baseline for the rotation diffing in _syncOrientationState(): the
        // orientation the stream starts in. Every later sync compares against
        // it, so a read taken before the rotation settled is a no-op instead of
        // a wrong decision.
        this._lastLandscape = this._isDeviceLandscape();

        // Orientation change: three signals, all funnelled into one deferred
        // re-check (see _scheduleOrientationSync() for why it is deferred).
        this._onOrientationChange = () => this._scheduleOrientationSync();

        // 1. Media query — fires on every viewport reshape, rotation included.
        this._orientationMql = window.matchMedia('(orientation: landscape)');
        this._orientationMql.addEventListener('change', this._onOrientationChange);
        // 2. screen.orientation — the device signal, and the source
        //    _isDeviceLandscape() actually reads. Absent on iOS before 16.4.
        const screenOrientation = (window.screen || {}).orientation;
        if (screenOrientation && typeof screenOrientation.addEventListener === 'function') {
            try {
                screenOrientation.addEventListener('change', this._onOrientationChange);
                this._screenOrientation = screenOrientation;
            } catch (e) {
                /* older WebKit exposes the object without the event */
            }
        }
        // 3. window.orientationchange — legacy fallback for those iOS versions.
        window.addEventListener('orientationchange', this._onOrientationChange);

        // Fullscreen change listener (button visibility, the landscape lock
        // that goes with fullscreen on a phone, and the way back to the header).
        this._onFullscreenChange = () => {
            if (document.fullscreenElement) {
                this._holdLandscape();
                this._enterTouchFullscreen();
            } else {
                this._releaseLandscape();
                this._leaveTouchFullscreen();
            }
            this._updateMobileFsButtonVisibility();
        };
        // The launch click may have gone fullscreen before this view existed
        // ("Start streams in fullscreen", app.js _enterLaunchFullscreen).
        if (document.fullscreenElement) {
            this._holdLandscape();
            this._enterTouchFullscreen();
        }
        document.addEventListener('fullscreenchange', this._onFullscreenChange);
        if (this.videoEl) {
            this.videoEl.addEventListener('webkitbeginfullscreen', this._onFullscreenChange);
            this.videoEl.addEventListener('webkitendfullscreen', this._onFullscreenChange);
        }

        // No auto-fullscreen on launch: the user enters fullscreen only by
        // tapping the button (shown in landscape). Just set the initial state.
        this._updateMobileFsButtonVisibility();
    }

    /**
     * Re-check the device orientation after a rotation signal — deferred, and
     * more than once.
     *
     * The media query flips as soon as the viewport is reshaped, and the
     * viewport is reshaped BEFORE `screen.orientation.type` is updated. Reading
     * it straight from the handler therefore answers with the orientation the
     * device has just left, which is how the Fullscreen button ended up one
     * rotation behind: still hidden after turning to landscape, then shown
     * after turning back to portrait. Re-reading over the next few hundred
     * milliseconds catches the settled value whichever signal fired first, and
     * _syncOrientationState() discards the reads that still show the old one.
     * @this {StreamViewInstance}
     */
    _scheduleOrientationSync() {
        this._clearOrientationSync();

        const step = () => {
            // Applied: the remaining probes have nothing left to do.
            if (this._syncOrientationState()) this._clearOrientationSync();
        };

        this._orientationSyncTimers = ORIENTATION_SYNC_DELAYS.map((ms) => setTimeout(step, ms));
        if (typeof requestAnimationFrame === 'function') {
            this._orientationSyncRaf = requestAnimationFrame(step);
        }
    }

    /**
     * Drop any pending orientation re-check.
     * @this {StreamViewInstance}
     */
    _clearOrientationSync() {
        if (this._orientationSyncRaf) {
            cancelAnimationFrame(this._orientationSyncRaf);
            this._orientationSyncRaf = null;
        }
        for (const id of this._orientationSyncTimers || []) clearTimeout(id);
        this._orientationSyncTimers = null;
    }

    /**
     * Apply the device orientation — but only when it actually changed since
     * the last one we applied, so a probe that fired too early (still reading
     * the previous orientation) does nothing.
     *
     * Landscape: do NOT auto-enter fullscreen — just reveal the button so the
     * user keeps the header until they explicitly tap it. Portrait: always
     * leave fullscreen.
     *
     * @returns {boolean} true when the orientation changed and was applied.
     * @this {StreamViewInstance}
     */
    _syncOrientationState() {
        const landscape = this._isDeviceLandscape();
        if (landscape === this._lastLandscape) return false;
        // iOS, just after going fullscreen: the read can say portrait while
        // the page is still being reshaped (#62, iPad Chrome). Not applied
        // then; a look once that moment is over keeps a real turn upright.
        const settling = performance.now() - (this._touchFsEnteredAt || 0);
        if (!landscape && IS_IOS && this._touchFullscreen && settling < FS_DROPPED_MS) {
            if (!this._orientationSettleTimer) {
                this._orientationSettleTimer = setTimeout(
                    () => {
                        this._orientationSettleTimer = null;
                        this._scheduleOrientationSync();
                    },
                    FS_DROPPED_MS - settling + 50,
                );
            }
            return false;
        }
        this._lastLandscape = landscape;
        // iPadOS puts the soft keyboard away on a turn, the focus left on the
        // field: the field lets it go too, so the keyboard button goes dark (#62).
        if (IS_IOS && this._kbdVisible) this._hideVirtualKeyboard();

        if (!landscape) this._exitMobileFullscreen();
        else if (this._fullscreenOnStart && this._fullscreenOnStartDone) {
            // An iPhone has no lock and no Fullscreen API: with "Start streams
            // in fullscreen" on, landscape IS fullscreen there — filling the
            // page needs no gesture — and portrait leaves it, above.
            if (typeof document.documentElement.requestFullscreen !== 'function') {
                this._enterCssFallbackFullscreen();
            }
        }
        this._updateMobileFsButtonVisibility();
        return true;
    }

    /**
     * Hold the phone's picture in landscape while fullscreen (see
     * lockLandscape). Where it cannot be held — refused, or a device that has
     * no lock — a phone upright does not stay fullscreen: portrait is always
     * the page with its header.
     * @this {StreamViewInstance}
     */
    _holdLandscape() {
        if (!IS_MOBILE_OR_TABLET || this._standby) return;
        lockLandscape().then((held) => {
            if (held || this._isDeviceLandscape()) return;
            // iOS has no lock at all, and what it reads as the orientation at
            // the moment the page goes fullscreen is not one to act on (#62,
            // iPad Chrome): turning the device upright still leaves fullscreen
            // (_syncOrientationState).
            if (IS_IOS) {
                console.info('[StreamView] Fullscreen entered while reading portrait: kept');
                return;
            }
            this._exitMobileFullscreen();
        });
    }

    /**
     * Native fullscreen on a phone or a tablet (iPad Safari, Android): the
     * header is gone there as in CSS fullscreen, so the same handle brings it
     * back, and the header it brings holds the controller's button (#62).
     * @this {StreamViewInstance}
     */
    _enterTouchFullscreen() {
        if (this._touchFullscreen || this._standby || !this._rootEl) return;
        this._touchFullscreen = true;
        this._touchFsEnteredAt = performance.now();
        this._fsExitAsked = false;
        this._rootEl.classList.add('stream-touch-fs');
        this._syncWinBar();
        this._mountFsHandle();
        if (this._hideFsHandle) this._showTransientHint(t('stream.fsThreeFingerHint'), FS_BAR_MS);
    }

    /**
     * Out of native fullscreen. A browser on iOS that gave it and took it back
     * at once, without the page asking (iPad Chrome, #62), leaves the page as
     * it was and says to tap Fullscreen again: a new tap is a new gesture, and
     * that one holds. The CSS fullscreen would not do: there it keeps the
     * browser's bars and only looks like fullscreen.
     * @this {StreamViewInstance}
     */
    _leaveTouchFullscreen() {
        if (!this._touchFullscreen) return;
        this._touchFullscreen = false;
        if (this._rootEl) this._rootEl.classList.remove('stream-touch-fs');
        this._hideFsBar();
        this._syncWinBar();
        const dropped = performance.now() - this._touchFsEnteredAt < FS_DROPPED_MS;
        const asked = this._fsExitAsked;
        this._fsExitAsked = false;
        if (IS_IOS && dropped && !asked && !this._quitting) {
            console.warn('[StreamView] The browser left fullscreen at once: tap again');
            this._showTransientHint(t('stream.fsDroppedHint'), FS_BAR_MS);
        }
    }

    /**
     * The keyboard asked in native fullscreen on iOS (#62). iPadOS has no
     * keyboard in an element's fullscreen: it left fullscreen as the field took
     * the focus and put the keyboard away at once, the button left lit. The
     * button now only leaves fullscreen, as the page's own exit, and the field
     * is not focused, so the button stays dark; out of fullscreen it opens the
     * keyboard as anywhere.
     * @returns {boolean} true when it left fullscreen instead of opening it.
     * @this {StreamViewInstance}
     */
    _leaveFullscreenForKeyboard() {
        if (!IS_IOS || !this._touchFullscreen || !document.fullscreenElement) return false;
        this._leaveNativeFullscreen();
        return true;
    }

    /**
     * Leave native fullscreen because the page asks: such an exit is never
     * taken for the browser's own (_leaveTouchFullscreen).
     * @this {StreamViewInstance}
     */
    _leaveNativeFullscreen() {
        if (!document.fullscreenElement) return;
        this._fsExitAsked = true;
        document.exitFullscreen().catch((err) => {
            console.warn('[StreamView] exitFullscreen failed:', err && err.message);
        });
    }

    /** @this {StreamViewInstance} */
    _releaseLandscape() {
        if (!canLockLandscape()) return;
        try {
            window.screen.orientation.unlock();
        } catch (e) {
            /* already released with the fullscreen */
        }
    }

    /**
     * Drop the orientation listeners and any pending re-check. Called from both
     * teardown paths (quit and standby retire).
     * @this {StreamViewInstance}
     */
    _teardownOrientation() {
        this._clearOrientationSync();
        if (this._orientationSettleTimer) clearTimeout(this._orientationSettleTimer);
        this._orientationSettleTimer = null;
        if (this._onOrientationChange) {
            if (this._orientationMql) {
                this._orientationMql.removeEventListener('change', this._onOrientationChange);
            }
            if (this._screenOrientation) {
                try {
                    this._screenOrientation.removeEventListener(
                        'change',
                        this._onOrientationChange,
                    );
                } catch (e) {
                    /* silently ignored */
                }
            }
            window.removeEventListener('orientationchange', this._onOrientationChange);
        }
        this._orientationMql = null;
        this._screenOrientation = null;
        this._onOrientationChange = null;
        this._lastLandscape = null;
    }

    /**
     * "Start streams in fullscreen" (settings), once the stream is up.
     *
     * The real fullscreen was asked on the launch click (app.js
     * _enterLaunchFullscreen) — here it is too late for one, no gesture is
     * left. What remains:
     *   - already fullscreen: take Escape into the host, as when entered here;
     *   - no Fullscreen API (iPhone): fill the page, the CSS fallback the
     *     button gives there too;
     *   - refused elsewhere (a fallback relaunch, a click too long ago): the
     *     header button stays, nothing forced.
     * The standby view of a dual stream leaves it to the live one.
     * @this {StreamViewInstance}
     */
    _applyFullscreenOnStart() {
        if (!this._fullscreenOnStart || this._standby || this._fullscreenOnStartDone) return;
        this._fullscreenOnStartDone = true;
        if (document.fullscreenElement) {
            this._syncKeyboardLock();
            this._updateMobileFsButtonVisibility();
            return;
        }
        if (typeof document.documentElement.requestFullscreen !== 'function') {
            this._enterCssFallbackFullscreen();
        }
    }

    /**
     * Mobile auto-fullscreen (orientation change / landscape launch).
     * Delegates to _requestFullscreen(): same chain, same CSS fallback.
     * @this {StreamViewInstance}
     */
    _requestMobileFullscreen() {
        this._requestFullscreen();
    }

    /**
     * Acquire a Screen Wake Lock so the device screen stays on while streaming
     * (prevents iPhone auto-lock and PC display sleep). The lock is auto-released
     * by the browser when the page is hidden, so we re-acquire it on visibility
     * change. No-op when the API is unavailable.
     * @this {StreamViewInstance}
     */
    async _acquireWakeLock() {
        if (!('wakeLock' in navigator)) return;
        // Cleared by _releaseWakeLock() so an intentional release doesn't loop.
        this._wakeReleased = false;

        try {
            this._wakeLock = await navigator.wakeLock.request('screen');
            // The lock can be dropped by the system without a visibility change
            // (notably iOS Safari auto-releases after a while). Clear our reference
            // and immediately re-request while still streaming and visible, so the
            // screen never sleeps mid-session.
            this._wakeLock.addEventListener('release', () => {
                this._wakeLock = null;
                if (!this._wakeReleased && document.visibilityState === 'visible') {
                    this._acquireWakeLock();
                }
            });
        } catch (err) {
            console.warn('[StreamView] Wake Lock request failed:', err.message);
        }

        // Re-acquire when the page becomes visible again (lock is released on hide).
        if (!this._onWakeLockVisibility) {
            this._onWakeLockVisibility = () => {
                if (document.visibilityState === 'visible' && !this._wakeLock) {
                    this._acquireWakeLock();
                }
            };
            document.addEventListener('visibilitychange', this._onWakeLockVisibility);
        }
    }

    /**
     * Release the wake lock and drop the visibility handler.
     *
     * @this {StreamViewInstance}
     */
    _releaseWakeLock() {
        // Mark intentional so the release handler doesn't re-acquire.
        this._wakeReleased = true;
        if (this._onWakeLockVisibility) {
            document.removeEventListener('visibilitychange', this._onWakeLockVisibility);
            this._onWakeLockVisibility = null;
        }
        if (this._wakeLock) {
            this._wakeLock.release().catch(() => {});
            this._wakeLock = null;
        }
    }

    /**
     * Request fullscreen for any transport mode, with CSS fallback on failure.
     *
     * IMPORTANT: never use webkitEnterFullscreen() (iOS native video player).
     * The native player swallows ALL touch/keyboard input — the user can see
     * the stream but cannot control the host. The CSS fallback keeps our DOM
     * (and therefore our input handlers) on screen, which is the only viable
     * fullscreen on iOS.
     *
     * Priority:
     *   1. document.documentElement.requestFullscreen() — standard Fullscreen API.
     *   2. _enterCssFallbackFullscreen() — fake fullscreen via CSS when the API
     *      is unavailable (iPhone) or rejected elsewhere than iOS (non-user-gesture
     *      calls).
     * The soft keyboard is put away first: iPadOS refused fullscreen with it up,
     * and closed it without telling the page (#62). A refusal on iOS, where the
     * CSS fullscreen keeps the browser's bars, says to try again instead.
     * @this {StreamViewInstance}
     */
    _requestFullscreen() {
        if (this._cssFullscreen) return;
        if (this._kbdVisible) this._hideVirtualKeyboard();

        if (document.documentElement.requestFullscreen) {
            document.documentElement
                .requestFullscreen()
                .then(() => {
                    // Success — button visibility handled by fullscreenchange
                })
                .catch((err) => {
                    console.warn('[StreamView] requestFullscreen failed:', err.message);
                    if (IS_IOS) this._showTransientHint(t('stream.fsRefusedHint'), FS_BAR_MS);
                    else this._enterCssFallbackFullscreen();
                });
            return;
        }

        // ── No fullscreen API available — CSS fallback ───────────────────────
        this._enterCssFallbackFullscreen();
    }

    /**
     * Enter CSS-based "fake" fullscreen when the Fullscreen API is unavailable
     * (iOS Safari canvas mode). Hides the header and stretches the canvas to
     * cover the viewport. Desktop leaves it with the keyboard combo; on mobile,
     * turning back to portrait leaves it, and so does the header's button,
     * once the handle has brought the header down (#62).
     * @this {StreamViewInstance}
     */
    _enterCssFallbackFullscreen() {
        if (this._cssFullscreen || this._quitting) return;
        // Portrait is never fullscreen on a phone, and the page cannot turn
        // it: the stream waits for the device to be turned (_syncOrientationState).
        if (IS_MOBILE_OR_TABLET && !this._isDeviceLandscape()) return;
        this._cssFullscreen = true;

        // Add CSS class to the stream-view container
        const streamView = this._rootEl || document.getElementById('stream-view');
        if (streamView) streamView.classList.add('stream-css-fs');
        this._syncWinBar();

        // Hide the header fullscreen button: it shows again, as the way out,
        // in the header the handle brings down (CSS .stream-fs-bar).
        if (this._mobileFsBtn) this._mobileFsBtn.style.display = 'none';
        this._labelFsButton(true);

        // iOS blocks the Fullscreen API on canvas, so the browser chrome stays
        // visible. Hint the user that an installed PWA is the only true path.
        const installHint = IS_IOS && !IS_STANDALONE && !this._installHintShown;
        if (installHint) this._showInstallHint();

        this._mountFsHandle();
        // The handle hidden by choice: say once per entry where the header went,
        // after the install hint when that one has the spot.
        if (this._hideFsHandle && IS_MOBILE_OR_TABLET) {
            const say = () => {
                if (this._cssFullscreen) {
                    this._showTransientHint(t('stream.fsThreeFingerHint'), FS_BAR_MS);
                }
            };
            if (installHint) setTimeout(say, 4500);
            else say();
        }
    }

    /**
     * The way back to the header in CSS fullscreen, and in native fullscreen on
     * a phone or a tablet (#62): a small see-through tab at the top of the
     * picture, unless the settings hide it. A tap on it, or a three-finger tap
     * anywhere, brings the header down (_showFsBar).
     * @this {StreamViewInstance}
     */
    _mountFsHandle() {
        const area = this._rootEl && this._rootEl.querySelector('.stream-canvas-area');
        if (!area) return;
        if (!this._fsBarWired) {
            this._fsBarWired = true;
            // Each press in the header gives it its 4 s again.
            const header = this._rootEl.querySelector('.stream-header');
            if (header) {
                header.addEventListener('pointerdown', () => {
                    if (this._fsBarShown()) this._armFsBarTimer();
                });
                // A finger sliding up on it puts it away, unless one of its
                // menus or the keyboard holds it.
                /** @type {{ x: number, y: number } | null} */
                let from = null;
                header.addEventListener(
                    'touchstart',
                    (e) => {
                        const p = e.touches.length === 1 ? e.touches[0] : null;
                        from = p ? { x: p.clientX, y: p.clientY } : null;
                    },
                    { passive: true },
                );
                header.addEventListener(
                    'touchend',
                    (e) => {
                        const p = e.changedTouches[0];
                        const start = from;
                        from = null;
                        if (!start || !p || !this._fsBarShown() || this._fsBarHeld()) return;
                        const up = start.y - p.clientY;
                        if (up >= FS_BAR_SWIPE_PX && up > Math.abs(p.clientX - start.x)) {
                            this._hideFsBar();
                        }
                    },
                    { passive: true },
                );
            }
        }
        if (this._hideFsHandle) return;
        if (!this._fsHandleEl) {
            const handle = document.createElement('button');
            handle.type = 'button';
            handle.className = 'stream-fs-handle';
            if (IS_MOBILE) handle.classList.add('is-phone');
            handle.addEventListener('click', (e) => {
                e.stopPropagation();
                // The click that ends a slide is not a tap.
                if (this._fsHandleSlid) {
                    this._fsHandleSlid = false;
                    return;
                }
                this._showFsBar();
            });
            this._wireFsHandleSlide(handle);
            area.appendChild(handle);
            this._fsHandleEl = handle;
        }
        this._syncFsHandlePill();
    }

    /**
     * The handle in mouse gaming mode: a pill that says the header's combo,
     * since the captured mouse cannot click it. Out of gaming mode, the small
     * arrow again. Its tooltip says the combo either way.
     * @this {StreamViewInstance}
     */
    _syncFsHandlePill() {
        const handle = this._fsHandleEl;
        if (!handle) return;
        // In words on a Mac too: the pill is read, not pressed.
        const combo = /Mac/.test(navigator.platform) ? 'Ctrl+Option+Cmd+H' : 'Shift+Ctrl+Alt+H';
        const pill = !!this._gamingMode;
        handle.classList.toggle('is-pill', pill);
        handle.textContent = pill ? `${t('stream.headerPill')} · ${combo}` : '';
        const label = `${t('stream.fsHandle')} (${combo})`;
        handle.title = label;
        handle.setAttribute('aria-label', label);
        this._placeFsHandle();
    }

    /**
     * The header-down combo: the mouse is let go, and the header comes down
     * over the picture where the handle would bring it (nothing more: it holds
     * the buttons it always holds).
     * @this {StreamViewInstance}
     */
    _bringHeaderDown() {
        if (this.inputEl && document.pointerLockElement === this.inputEl) {
            document.exitPointerLock();
        }
        this._showFsBar();
    }

    /**
     * The handle slides left and right along the top edge (#83), under a mouse,
     * a finger or a pen, and stays where it was left (FS_HANDLE_X_KEY). It
     * never leaves the picture's area.
     * @this {StreamViewInstance}
     * @param {HTMLButtonElement} handle
     */
    _wireFsHandleSlide(handle) {
        /** @type {{ id: number, x0: number, c0: number, moving: boolean } | null} */
        let drag = null;
        handle.addEventListener('pointerdown', (e) => {
            if (e.button !== 0) return;
            const parent = handle.parentElement;
            if (!parent) return;
            const area = parent.getBoundingClientRect();
            const box = handle.getBoundingClientRect();
            drag = {
                id: e.pointerId,
                x0: e.clientX,
                c0: box.left - area.left + box.width / 2,
                moving: false,
            };
            this._fsHandleSlid = false;
            try {
                handle.setPointerCapture(e.pointerId);
            } catch (err) {
                /* a pointer the browser has released */
            }
            e.stopPropagation();
        });
        handle.addEventListener('pointermove', (e) => {
            if (!drag || e.pointerId !== drag.id) return;
            const dx = e.clientX - drag.x0;
            if (!drag.moving && Math.abs(dx) < FS_HANDLE_DRAG_PX) return;
            drag.moving = true;
            const parent = handle.parentElement;
            if (!parent) return;
            const width = parent.getBoundingClientRect().width;
            const centre = this._clampFsHandleCentre(drag.c0 + dx, width);
            handle.style.left = Math.round(centre) + 'px';
            e.stopPropagation();
        });
        const end = (/** @type {PointerEvent} */ e) => {
            if (!drag || e.pointerId !== drag.id) return;
            const moved = drag.moving;
            drag = null;
            if (!moved) return;
            this._fsHandleSlid = e.type === 'pointerup';
            const parent = handle.parentElement;
            const width = parent ? parent.getBoundingClientRect().width : 0;
            if (width > 0) {
                const box = handle.getBoundingClientRect();
                const area = /** @type {HTMLElement} */ (parent).getBoundingClientRect();
                this._saveFsHandleX((box.left - area.left + box.width / 2) / width);
            }
            e.stopPropagation();
        };
        handle.addEventListener('pointerup', end);
        handle.addEventListener('pointercancel', end);
    }

    /**
     * A centre for the handle that keeps all of it inside a width.
     * @this {StreamViewInstance}
     * @param {number} centre
     * @param {number} width
     */
    _clampFsHandleCentre(centre, width) {
        const half = FS_HANDLE_WIDTH / 2;
        if (!(width > FS_HANDLE_WIDTH)) return width / 2;
        return Math.min(width - half, Math.max(half, centre));
    }

    /**
     * Where the viewer left the handle, as a fraction of the width (0 to 1),
     * or null for the centre. Storage may be missing or refuse: the centre then.
     * @this {StreamViewInstance}
     * @returns {number | null}
     */
    _savedFsHandleX() {
        try {
            const raw = window.localStorage.getItem(FS_HANDLE_X_KEY);
            if (raw === null || raw.trim() === '') return null;
            const f = Number(raw);
            return Number.isFinite(f) && f >= 0 && f <= 1 ? f : null;
        } catch (e) {
            return null;
        }
    }

    /**
     * @this {StreamViewInstance}
     * @param {number} f fraction of the width, 0 to 1
     */
    _saveFsHandleX(f) {
        if (!Number.isFinite(f)) return;
        try {
            window.localStorage.setItem(FS_HANDLE_X_KEY, String(Math.min(1, Math.max(0, f))));
        } catch (e) {
            /* private window or blocked storage: the centre next time */
        }
    }

    /**
     * Out of fullscreen, when the settings hide the header, it gives its
     * height back to the picture and comes down as in fullscreen (#83): by the
     * handle, unless the settings hide that too, by the combo or by a
     * three-finger tap. Left unchecked, the header stays above the picture.
     * Nor when a window held upright shows a picture lying down: the black
     * bands above and below leave the header room of its own.
     * @this {StreamViewInstance}
     */
    _winBarWanted() {
        if (!this._rootEl || !this._hideHeader) return false;
        if (this._cssFullscreen || this._touchFullscreen) return false;
        const doc = /** @type {any} */ (document);
        if (doc.fullscreenElement || doc.webkitFullscreenElement) return false;
        const upright = window.innerHeight > window.innerWidth;
        return !(upright && this._pictureLiesDown());
    }

    /**
     * Whether the streamed picture is wider than tall. Before its first frame
     * the size is unknown: a desktop's, lying down, is by far the likelier.
     * @this {StreamViewInstance}
     */
    _pictureLiesDown() {
        const [w, h] = this._surfaceIntrinsic(this._displayEl());
        return !(w > 0 && h > 0) || w >= h;
    }

    /**
     * Put the out-of-fullscreen handle on or off (#83), whenever what decides
     * it may have changed: the stream's start, a fullscreen entered or left, a
     * window reshaped, a picture turned.
     * @this {StreamViewInstance}
     */
    _syncWinBar() {
        if (!this._rootEl) return;
        const on = this._winBarWanted();
        if (on === !!this._winBar) return;
        this._winBar = on;
        this._rootEl.classList.toggle('stream-win-bar', on);
        if (on) this._mountFsHandle();
        else if (!this._fsBarAllowed()) this._hideFsBar();
        // The picture's area grew or shrank by the header's height.
        this._invalidateMediaRect();
        this._updateGamingOverlay();
        this._positionStatsOverlay();
        this._placeFsHandle();
    }

    /**
     * Where the handle sits (#62). On an iPad, FS_HANDLE_IPAD_TOP from the top
     * of the page, between iPadOS's multitasking dots and the controller's round
     * button, whether the controller is up or not; elsewhere at the top, as the
     * CSS has it. It never
     * covers the controller's round button: where it would, it goes beside that
     * button, on its left (on its right when there is no room), at the same
     * height. Placed again whenever the controller places its button
     * (_placeTouchPadHandle) or the page is reshaped (_setupMediaRectInvalidation).
     * @this {StreamViewInstance}
     */
    _placeFsHandle() {
        const handle = this._fsHandleEl;
        if (!handle) return;
        handle.style.top = '';
        handle.style.left = '';
        const parent = handle.parentElement;
        if (!parent || !this._fsBarAllowed()) return;
        if (IS_IOS && IS_TABLET) handle.style.top = `${FS_HANDLE_IPAD_TOP}px`;
        // Where the viewer slid it (#83), kept inside the picture's area.
        const saved = this._savedFsHandleX();
        if (saved !== null) {
            const width = parent.getBoundingClientRect().width;
            if (width > 0) {
                const centre = this._clampFsHandleCentre(saved * width, width);
                handle.style.left = Math.round(centre) + 'px';
            }
        }
        const pad = this._touchPadView;
        const button = pad && pad.isVisible() ? pad.toggleRect() : null;
        if (!button) return;
        const area = parent.getBoundingClientRect();
        const box = handle.getBoundingClientRect();
        const w = box.width || FS_HANDLE_WIDTH;
        const h = box.height || FS_HANDLE_HEIGHT;
        const tabTop = box.top - area.top;
        const left = box.left - area.left;
        if (handle.classList.contains('is-phone')) {
            this._lowerPhoneFsHandle(handle, pad, button, left, tabTop, w);
            return;
        }
        const over =
            left < button.x + button.w &&
            left + w > button.x &&
            tabTop < button.y + button.h &&
            tabTop + h > button.y;
        if (!over) return;
        // The CSS centres the handle on its `left` (translateX(-50%)).
        let centre = button.x - FS_HANDLE_GAP - w / 2;
        if (centre - w / 2 < 0) centre = button.x + button.w + FS_HANDLE_GAP + w / 2;
        handle.style.left = Math.round(centre) + 'px';
    }

    /**
     * A phone's handle, where its tap area would cover the controller's round
     * button or one of its controls: down below them, FS_HANDLE_GAP under the
     * lowest one it meets, and again until it meets none. Beside them is no
     * place on a phone: held sideways, View and Menu flank the round button.
     * @this {StreamViewInstance}
     * @param {HTMLElement} handle
     * @param {{lastLayout?: () => any}} pad
     * @param {{x: number, y: number, w: number, h: number}} button
     * @param {number} left the tab's left edge in the picture's box
     * @param {number} tabTop the tab's top edge in the picture's box
     * @param {number} w the tab's width
     */
    _lowerPhoneFsHandle(handle, pad, button, left, tabTop, w) {
        const layout = pad.lastLayout ? pad.lastLayout() : null;
        const controls = layout && Array.isArray(layout.controls) ? layout.controls : [];
        const boxes = [button];
        for (const c of controls) {
            const slack = c.slack || 0;
            boxes.push({ x: c.x - slack, y: c.y - slack, w: c.w + 2 * slack, h: c.h + 2 * slack });
        }
        const hitLeft = left - FS_HANDLE_HIT_X;
        const hitW = w + 2 * FS_HANDLE_HIT_X;
        let top = tabTop;
        for (let pass = 0; pass < boxes.length; pass++) {
            const hitTop = top - FS_HANDLE_HIT_TOP;
            let lowest = -Infinity;
            for (const b of boxes) {
                const over =
                    hitLeft < b.x + b.w &&
                    hitLeft + hitW > b.x &&
                    hitTop < b.y + b.h &&
                    hitTop + FS_HANDLE_HIT_HEIGHT > b.y;
                if (over) lowest = Math.max(lowest, b.y + b.h);
            }
            if (lowest === -Infinity) break;
            top = lowest + FS_HANDLE_GAP + FS_HANDLE_HIT_TOP;
        }
        if (top !== tabTop) handle.style.top = Math.round(top) + 'px';
    }

    /**
     * Whether the header is down over the picture.
     * @this {StreamViewInstance}
     */
    _fsBarShown() {
        return !!(this._rootEl && this._rootEl.classList.contains('stream-fs-bar'));
    }

    /**
     * Whether the header is gone and the handle is its way back: CSS
     * fullscreen, native fullscreen on a phone or a tablet (#62) or on a
     * computer, or out of fullscreen by default (#83, _winBarWanted).
     * @this {StreamViewInstance}
     */
    _fsBarAllowed() {
        return !!(
            this._cssFullscreen ||
            this._touchFullscreen ||
            this._deskFullscreen ||
            this._winBar
        );
    }

    /**
     * Native fullscreen on a computer: the header is gone (stream.css
     * `:fullscreen`), so the handle is its way back, a pill that says the
     * combo in mouse gaming mode, and the combo brings it down. Phones and
     * tablets have their own (_enterTouchFullscreen). Synced on every
     * fullscreenchange and at the stream's start.
     * @this {StreamViewInstance}
     */
    _syncDeskFullscreen() {
        if (IS_MOBILE_OR_TABLET || !this._rootEl) return;
        const doc = /** @type {any} */ (document);
        const on = !!(doc.fullscreenElement || doc.webkitFullscreenElement);
        if (on === !!this._deskFullscreen) return;
        this._deskFullscreen = on;
        this._rootEl.classList.toggle('stream-desk-fs', on);
        if (on) this._mountFsHandle();
        else this._hideFsBar();
        this._placeFsHandle();
    }

    /**
     * Bring the header down over the fullscreen picture for FS_BAR_MS, laid
     * out as out of fullscreen: its middle and its mark are fitted again now
     * that it is there (_positionGamingOverlay), so both headers read the same.
     * @this {StreamViewInstance}
     */
    _showFsBar() {
        if (!this._fsBarAllowed() || !this._rootEl) return;
        this._endFsBarSlideOut();
        // It slides down from above the picture (stream.css `stream-fs-bar-in`).
        this._rootEl.classList.add('stream-fs-bar');
        this._watchFsBarMouse();
        this._updateGamingOverlay();
        this._armFsBarTimer();
    }

    /**
     * Whether a mouse is over the header, as its own pointer events say: a
     * finger's tap leaves no hover behind to hold it. Wired once per header.
     * @this {StreamViewInstance}
     */
    _watchFsBarMouse() {
        const header = this._rootEl && this._rootEl.querySelector('.stream-header');
        if (!header || header === this._fsBarMouseHeader) return;
        this._fsBarMouseHeader = header;
        this._fsBarMouseIn = false;
        header.addEventListener('pointerenter', (e) => {
            if (e.pointerType === 'mouse') this._fsBarMouseIn = true;
        });
        header.addEventListener('pointerleave', (e) => {
            if (e.pointerType !== 'mouse') return;
            this._fsBarMouseIn = false;
            // A whole countdown again from where the mouse left it.
            if (this._fsBarShown()) this._armFsBarTimer();
        });
    }

    /**
     * (Re)start the countdown that puts the header away. It stays while the
     * soft keyboard or one of the header's menus is open, and looks again later.
     * @this {StreamViewInstance}
     */
    _armFsBarTimer() {
        if (this._fsBarTimer) clearTimeout(this._fsBarTimer);
        this._fsBarTimer = setTimeout(() => {
            this._fsBarTimer = null;
            if (!this._fsBarAllowed()) return this._hideFsBar();
            if (this._fsBarHeld()) this._armFsBarTimer();
            else this._hideFsBar();
        }, FS_BAR_MS);
    }

    /**
     * The header must stay: the keyboard is up, a menu of it is open, or the
     * mouse is over it.
     * @this {StreamViewInstance}
     */
    _fsBarHeld() {
        if (this._kbdVisible || this._fsBarMouseIn) return true;
        const header = this._rootEl && this._rootEl.querySelector('.stream-header');
        return !!(header && header.querySelector('[aria-expanded="true"]'));
    }

    /** @this {StreamViewInstance} */
    _hideFsBar() {
        if (this._fsBarTimer) clearTimeout(this._fsBarTimer);
        this._fsBarTimer = null;
        // Out of fullscreen there is nothing to slide over: gone at once.
        if (!this._fsBarAllowed()) this._endFsBarSlideOut();
        if (!this._fsBarShown()) return;
        this._rootEl.classList.remove('stream-fs-bar');
        if (this._fsBarAllowed() && !reducedMotion()) this._slideFsBarOut();
        // The middle goes back to its fullscreen state: volume hidden, the
        // reminder over the picture.
        this._updateGamingOverlay();
    }

    /**
     * The header slides back up (stream.css `stream-fs-bar-out`), taking no
     * tap on the way, and is gone at the end of its slide, or FS_BAR_OUT_MS
     * plus a margin later if that end is never reported.
     * @this {StreamViewInstance}
     */
    _slideFsBarOut() {
        const header = this._rootEl.querySelector('.stream-header');
        if (!header) return;
        this._endFsBarSlideOut();
        /** @param {AnimationEvent} e */
        const onEnd = (e) => {
            if (e.target === header) this._endFsBarSlideOut();
        };
        header.addEventListener('animationend', onEnd);
        this._fsBarOutStop = () => header.removeEventListener('animationend', onEnd);
        this._fsBarOutTimer = setTimeout(
            () => this._endFsBarSlideOut(),
            FS_BAR_OUT_MS + FS_BAR_OUT_MARGIN_MS,
        );
        this._rootEl.classList.add('stream-fs-bar-out');
    }

    /**
     * The header's slide up is over, or cut short: it is gone.
     * @this {StreamViewInstance}
     */
    _endFsBarSlideOut() {
        if (this._fsBarOutTimer) clearTimeout(this._fsBarOutTimer);
        this._fsBarOutTimer = null;
        if (this._fsBarOutStop) this._fsBarOutStop();
        this._fsBarOutStop = null;
        if (this._rootEl) this._rootEl.classList.remove('stream-fs-bar-out');
    }

    /**
     * Show a one-shot "Add to Home Screen" hint, then fade it out after 4s.
     * Sits above the CSS fullscreen canvas (z-index) and is shown once per view.
     * @this {StreamViewInstance}
     */
    _showInstallHint() {
        if (this._installHintShown) return;
        this._installHintShown = true;

        const hint = document.createElement('div');
        hint.className = 'install-hint';
        hint.textContent = t('stream.iosFullscreenHint');
        document.body.appendChild(hint);

        // Force reflow so the opacity transition runs on insert.
        void hint.offsetWidth;
        hint.classList.add('install-hint-visible');

        const dismiss = () => {
            hint.classList.remove('install-hint-visible');
            hint.addEventListener('transitionend', () => hint.remove(), { once: true });
        };

        // Dismiss immediately on tap/click.
        hint.addEventListener('click', dismiss, { once: true });

        // Otherwise fade out after 4s.
        setTimeout(dismiss, 4000);
    }

    /**
     * Sync the Escape Keyboard Lock with the current fullscreen state.
     * In fullscreen, lock Escape so it reaches the host (instead of exiting);
     * out of fullscreen, release it. Chrome/Edge only — no-op elsewhere.
     * @this {StreamViewInstance}
     */
    _syncKeyboardLock() {
        const kb = navigator.keyboard;
        if (!kb || typeof kb.lock !== 'function') return;
        // The viewer's option (issue #80's Win+D, Win+E, Alt+Tab): in fullscreen,
        // every key goes to the host in desktop mode as well.
        const allKeys = this._fullscreenAllKeys && !!document.fullscreenElement;
        if ((this._gamingMode && this._mouseFocused) || allKeys) {
            // Mouse gaming mode with the mouse captured: grab EVERY system key
            // (Meta/Windows, Alt+Tab, Escape…) so they reach the host. Only the
            // exit combo stays client-side. Effective in fullscreen (browser
            // limitation); a no-op call otherwise. lock() with no args = all keys.
            kb.lock().catch(() => {});
            this._keyboardLocked = true;
        } else if (document.fullscreenElement) {
            // Plain fullscreen (no gaming mode): only keep Escape inside the host.
            kb.lock(['Escape']).catch(() => {});
            this._keyboardLocked = true;
        } else if (this._keyboardLocked) {
            try {
                kb.unlock();
            } catch (e) {}
            this._keyboardLocked = false;
        }
    }

    /**
     * Single "give me back control" action bound to the gaming-mode exit combo.
     * Releases the mouse pointer lock, drops the full keyboard lock and leaves
     * fullscreen (standard or CSS fallback) — whichever are currently active.
     * @this {StreamViewInstance}
     */
    _exitGamingMode() {
        if (document.pointerLockElement === this.inputEl) {
            document.exitPointerLock();
        }
        const kb = navigator.keyboard;
        if (this._keyboardLocked && kb && typeof kb.unlock === 'function') {
            try {
                kb.unlock();
            } catch (e) {}
            this._keyboardLocked = false;
        }
        if (document.fullscreenElement) {
            this._leaveNativeFullscreen();
        } else if (this._cssFullscreen) {
            this._exitCssFallbackFullscreen();
        }
    }

    /**
     * Show a 2s transient tip explaining how to exit fullscreen, since Escape
     * is now forwarded to the host. Same transparent style as the install hint.
     * @this {StreamViewInstance}
     */
    _showFullscreenExitHint() {
        const isMac = /Mac/.test(navigator.platform);
        const combo = isMac ? 'Ctrl + Option + Cmd + X' : 'Shift + Ctrl + Alt + X';
        this._showTransientHint(t('stream.exitFullscreenHint', { combo }), 2000);
    }

    /**
     * Display a transparent on-screen hint for `ms`, reusing a single element.
     * Repeated calls reset the text and the auto-dismiss timer (no stacking).
     * @this {StreamViewInstance}
     */
    _showTransientHint(text, ms) {
        let hint = this._transientHintEl;
        if (!hint) {
            hint = document.createElement('div');
            hint.className = 'install-hint';
            // Click/tap to dismiss the hint (e.g. the fullscreen-exit reminder).
            hint.addEventListener('click', (e) => {
                e.stopPropagation();
                hint.classList.remove('install-hint-visible');
                if (this._transientHintTimer) clearTimeout(this._transientHintTimer);
            });
            document.body.appendChild(hint);
            this._transientHintEl = hint;
        }
        hint.textContent = text;
        void hint.offsetWidth;
        hint.classList.add('install-hint-visible');
        if (this._transientHintTimer) clearTimeout(this._transientHintTimer);
        this._transientHintTimer = setTimeout(() => {
            hint.classList.remove('install-hint-visible');
        }, ms);
    }

    /**
     * Exit CSS fallback fullscreen. Restores header and canvas area.
     * @this {StreamViewInstance}
     */
    _exitCssFallbackFullscreen() {
        if (!this._cssFullscreen) return;
        this._cssFullscreen = false;

        // Remove CSS class from the stream-view container
        const streamView = this._rootEl || document.getElementById('stream-view');
        if (streamView) streamView.classList.remove('stream-css-fs');
        this._hideFsBar();
        this._syncWinBar();

        // Restore header fullscreen button visibility (per current orientation)
        this._updateMobileFsButtonVisibility();
    }

    /**
     * Exit fullscreen on mobile.
     *
     * Tries both APIs:
     *   1. webkitExitFullscreen() — exits native video player fullscreen (iOS Safari).
     *   2. document.exitFullscreen() — standard Fullscreen API exit.
     *   3. _exitCssFallbackFullscreen() — CSS fallback exit.
     * @this {StreamViewInstance}
     */
    _exitMobileFullscreen() {
        // Also clean up CSS fallback fullscreen if active
        this._exitCssFallbackFullscreen();

        // iOS Safari: exit native video player fullscreen
        if (this.videoEl && typeof this.videoEl.webkitExitFullscreen === 'function') {
            try {
                this.videoEl.webkitExitFullscreen();
            } catch (e) {
                /* silently ignored */
            }
        }

        // Standard Fullscreen API exit
        this._leaveNativeFullscreen();
    }

    /**
     * How the device is being held — not the shape of the viewport.
     *
     * `matchMedia('(orientation: landscape)')` compares viewport width to
     * height, and on iOS the soft keyboard shrinks the layout viewport until a
     * phone held upright measures wider than tall. It then answers "landscape"
     * in portrait, which is exactly how the Fullscreen button turned up on a
     * portrait iPhone with the on-screen keyboard open. `screen.orientation`
     * describes the device, so it is the one to ask; the older
     * `window.orientation` angle covers iOS before 16.4, and the media query
     * is the last resort.
     * @this {StreamViewInstance}
     */
    _isDeviceLandscape() {
        const type = ((window.screen && window.screen.orientation) || {}).type;
        if (typeof type === 'string' && type) return type.startsWith('landscape');
        if (typeof window.orientation === 'number') return Math.abs(window.orientation) === 90;
        return !!(window.matchMedia && window.matchMedia('(orientation: landscape)').matches);
    }

    /**
     * Show/hide the header fullscreen button (placed next to the Stop button).
     *
     * Desktop: always visible (unless already in fullscreen).
     * Mobile/tablet: in landscape only. A phone's bar upright has no room
     * for it: centred over the bar, it sat on the keyboard, Share and Stop
     * buttons (realme, Android, 20/10/2026) — even where the page could turn
     * the picture itself (canLockLandscape). The user rotates first.
     * @this {StreamViewInstance}
     */
    _updateMobileFsButtonVisibility() {
        if (!this._mobileFsBtn) return;

        const inFullscreen =
            !!document.fullscreenElement ||
            (this.videoEl && this.videoEl.webkitDisplayingFullscreen) ||
            this._cssFullscreen;
        this._labelFsButton(!!inFullscreen);
        if (inFullscreen) {
            // Out of sight with the header; shown again, as the way out, in the
            // header the handle brings down (CSS .stream-fs-bar, #62).
            this._mobileFsBtn.style.display = 'none';
        } else if (!IS_MOBILE_OR_TABLET) {
            // Desktop: always available
            this._mobileFsBtn.style.display = '';
        } else {
            this._mobileFsBtn.style.display = this._isDeviceLandscape() ? '' : 'none';
        }

        // Reposition the reminder (header vs top-center, where it then fades)
        // and the stats card (under the header vs top corner).
        this._updateGamingOverlay();
        this._positionStatsOverlay();
    }

    /**
     * The header's button says which way it goes: into fullscreen, or out of
     * it from the header brought down over the picture (#62).
     * @param {boolean} inFullscreen
     * @this {StreamViewInstance}
     */
    _labelFsButton(inFullscreen) {
        if (!this._mobileFsBtn) return;
        const label = this._mobileFsBtn.querySelector('.fs-label');
        if (label)
            label.textContent = t(inFullscreen ? 'stream.exitFullscreen' : 'stream.fullscreen');
        this._mobileFsBtn.title = t(
            inFullscreen ? 'stream.exitFullscreen' : 'stream.enterFullscreen',
        );
        // Its name when a compact bar shows the icon alone (.is-compact).
        this._mobileFsBtn.setAttribute('aria-label', this._mobileFsBtn.title);
    }
}
