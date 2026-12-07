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
 * MoonlightWeb — Host data model
 */
import { t } from '../i18n/i18n.js';
import { Icons } from '../ui/icons.js';

export class Host {
    constructor(data) {
        this.uuid = data.uuid || '';
        this.name = data.name || 'Unknown Host';
        // A name given here, in MoonlightWeb. Wins over the reported one wherever
        // the host is shown, and is kept apart from it so the rename dialog can
        // still offer what the host calls itself when the field is cleared.
        this.customName = data.customName || '';
        this.state = data.state || 'unknown';
        // Machine answers at the IP level but the GameStream server isn't running
        // (host powered on, MoonlightWeb/Sunshine not started). Backend-derived.
        this.reachable = data.reachable === true;
        this.pairState = data.pairState || 'unknown';
        this.port = data.port || 47989;
        this.gpuModel = data.gpuModel || '';
        this.gfeVersion = data.gfeVersion || '';
        this.appVersion = data.appVersion || '';
        // The app outlives the stream here (Sunshine and its forks): Stop only
        // disconnects, and the running app's card offers to resume or quit it,
        // as in Moonlight. Declared by the server from the host's backend.
        this.resumableApps = data.resumableApps === true;
        // Each device runs its own app here (MultiSeat: a seat per device), so
        // the host's currentGameId — the machine's own — says nothing about
        // this one: it starts at 0, and the host list puts in what this
        // device's seat runs (HostListView._refreshDeviceRunning).
        this.runningAppPerDevice = data.runningAppPerDevice === true;
        this.currentGameId = this.runningAppPerDevice ? 0 : data.currentGameId || 0;
        // Several devices on one stream (issue #68): how many other devices
        // stream this host, and whether this one may end them (stop-session).
        // Said only to the administrator and to the owner of a stream there.
        this.othersStreaming =
            Number.isInteger(data.others_streaming) && data.others_streaming > 0
                ? data.others_streaming
                : 0;
        this.stopOffered = data.stop_offered === true;
        this.displayModes = data.displayModes || [];
        this.serverCodecModeSupport = data.serverCodecModeSupport || 1;
        // The backend never sends host addresses or the MAC: the browser talks
        // only to this server, and Wake-on-LAN is sent server-side. All we get
        // is whether waking is possible at all.
        this.wakeSupported = data.wakeSupported === true;
        // Backend flag: this host is the very machine MoonlightWeb runs on.
        this.isLocalHost = data.isLocalHost === true;

        // The server holds a way to bounce this host's streaming service without
        // asking anyone for a password — its own Sunshine, or a backend control
        // API that offers it. False everywhere else, and the menu says nothing.
        this.restartSupported = data.restartSupported === true;

        // Which backend drives this host. Empty for a plain GameStream host,
        // which is the default and what every Sunshine card stays. The token is
        // never sent to the browser — backendConfigured only says one is stored.
        this.backendType = data.backendType || '';
        // The OS the server worked out this host runs: 'windows', 'linux',
        // 'macos', or 'unknown' when it could not tell. The stream reads it for
        // what differs between them: Cmd ↔ Ctrl, the desktop switch chord, the
        // Start menu a lone Windows key opens, the pinch's Ctrl+wheel.
        this.hostOs = data.hostOs || '';
        // The native host only: {state: 'ok'|'no_display'|'session_disconnected'|
        // 'no_capture_permission'|'unavailable', input_permission,
        // virtual_display: {supported, installed, enabled, active, name},
        // hid: 'ok'|'driver_missing'|'setup'|'unsupported' (hidHelpFor)}.
        // Computed by the server — the card never guesses whether the machine
        // behind it has a screen, or a "MoonlightWeb Virtual Display" to open.
        this.nativeDisplay = data.nativeDisplay || null;
        this.backendApiUrl = data.backendApiUrl || '';
        this.backendConfigured = data.backendConfigured === true;

        // This host shares a screen through its own native co-op — the player
        // joins the owner's lobby rather than opening a second view of one
        // desktop. Read from the backend's declared capabilities rather than
        // from its name: what the UI needs to know is what the host can do.
        this.supportsLobbies = data.capabilities?.lobbies === true;

        // The server found a MultiSeat control API on this host by itself. It is
        // what lets the UI offer that setup to the people who have it and stay
        // completely absent for everyone else — nobody names their own server.
        this.multiSeatDetected = data.multiSeatDetected === true;

        // The server found no Sunshine-family management API on this host, so
        // whatever runs it has a control API only its owner can point us at.
        // What this drives is an OFFER, never a label: the observation does not
        // name the product, and the product names itself once the address is
        // given.
        this.mayHaveControlApi = data.mayHaveControlApi === true;

        // The machine at this host's address did not show the certificate of the
        // pairing, so the server sends it nothing. Not a verdict on the pairing:
        // the server's next check clears it once the right machine answers.
        this.certificateChanged = data.certificateChanged === true;
    }

    get isOnline() {
        return this.state === 'online';
    }
    get isPaired() {
        return this.pairState === 'paired';
    }
    get isLocked() {
        return this.isOnline && !this.isPaired;
    }
    get isAvailable() {
        return this.isOnline && this.isPaired && !this.certificateChanged;
    }

    // The native host with nothing attached AND no "MoonlightWeb Virtual
    // Display" installed: online and paired by construction, but with nothing
    // to show — the card says what is missing instead of an app grid. With
    // the virtual display installed, a headless host is an ordinary card
    // whose one app is that display. Checked before isAvailable wherever a
    // grid would be painted.
    get needsVirtualDisplay() {
        return (
            this.backendType === 'native' &&
            this.nativeDisplay?.state === 'no_display' &&
            !this.nativeDisplay?.virtual_display?.installed
        );
    }

    // Whether this host can have "MoonlightWeb Virtual Display" at all. The
    // server says no where none is shipped (Windows ARM64, a Linux desktop
    // without the portal's virtual monitor): the card then never sends the
    // owner to an installer that has nothing to offer.
    get canHaveVirtualDisplay() {
        return this.nativeDisplay?.virtual_display?.supported !== false;
    }

    // The native host on Windows, whose session Remote Desktop left without a
    // screen (mstsc closed): no cable or virtual display brings one back, only
    // the session returning to the PC's screen. The card says so instead of an
    // app grid — unless returnsFromRemoteDesktop.
    get leftByRemoteDesktop() {
        return (
            this.backendType === 'native' && this.nativeDisplay?.state === 'session_disconnected'
        );
    }

    // leftByRemoteDesktop, with the admin's setting on: the card's one app is
    // "This PC's screen", and opening it brings the session back to the PC's
    // screen, locked, then streams it.
    get returnsFromRemoteDesktop() {
        return this.leftByRemoteDesktop && this.nativeDisplay?.remote_desktop_return === true;
    }

    // leftByRemoteDesktop, and the card's one app is "This PC's sign-in
    // screen" instead: it streams the PC's sign-in screen, where the user
    // signs in with their own account, and Windows brings the session back.
    // A kiosk never shows it (HostListView), and the host refuses it there.
    get opensSignInScreen() {
        return this.leftByRemoteDesktop && this.nativeDisplay?.sign_in_screen === true;
    }

    // leftByRemoteDesktop, and the sign-in screen would be offered, but
    // somebody is signed in on the PC: the card says so in place of the app
    // (never who), since the host would refuse the stream.
    get signInHeldBySomebody() {
        return this.leftByRemoteDesktop && this.nativeDisplay?.sign_in_held === true;
    }

    // A Mac whose Screen Recording grant is gone: the card stays, and says
    // which switch to flip instead of painting a grid that cannot stream.
    get needsCapturePermission() {
        return (
            this.backendType === 'native' && this.nativeDisplay?.state === 'no_capture_permission'
        );
    }

    // A Mac whose Accessibility grant is gone: it streams a picture and takes
    // none of the viewer's input, with no word from macOS about it.
    get lacksInputPermission() {
        return this.backendType === 'native' && this.nativeDisplay?.input_permission === false;
    }

    /** The server's virtual display capability for this card, or null. */
    get virtualDisplay() {
        return this.backendType === 'native' ? this.nativeDisplay?.virtual_display || null : null;
    }

    // Offline but the machine still answers at the IP level → the host is up,
    // it just isn't running the GameStream server. Shown as "Unavailable"
    // (no Wake-on-LAN — the machine is already awake).
    get isUnavailable() {
        return !this.isOnline && this.reachable;
    }

    // Wake-on-LAN is offered for offline hosts whose MAC the server knows —
    // but only when the machine is actually down (not merely service-down).
    get canWake() {
        return !this.isOnline && !this.reachable && this.wakeSupported;
    }

    get displayName() {
        // A name given here wins: it is the one the user chose to recognise this
        // machine by, and it is the only one that exists for a host that has
        // never answered.
        if (this.customName) return this.customName;
        // Never fall back to the IP address — internal addresses stay hidden.
        if (this.name && this.name !== 'UNKNOWN') return this.name;
        return 'Unknown Host';
    }

    /** What the host calls itself, ignoring any alias — shown as the rename
     *  dialog's placeholder so clearing the field has a visible meaning. */
    get reportedName() {
        if (this.name && this.name !== 'UNKNOWN') return this.name;
        return 'Unknown Host';
    }

    get displayGpu() {
        return this.gpuModel || '';
    }

    get statusLabel() {
        if (this.needsVirtualDisplay || this.leftByRemoteDesktop) return t('hosts.statusNoDisplay');
        if (this.isUnavailable) return t('hosts.statusUnavailable');
        if (!this.isOnline) return t('hosts.statusOffline');
        if (this.certificateChanged) return t('hosts.statusCertificateChanged');
        if (this.isPaired) return t('hosts.statusReady');
        return t('hosts.statusNotPaired');
    }

    get statusClass() {
        if (this.needsVirtualDisplay || this.leftByRemoteDesktop) return 'nodisplay';
        if (this.isUnavailable) return 'unavailable';
        if (!this.isOnline) return 'offline';
        if (this.certificateChanged) return 'locked';
        if (this.isPaired) return 'ready';
        return 'locked';
    }

    get statusIcon() {
        if (this.needsVirtualDisplay || this.leftByRemoteDesktop) return Icons.unavailable; // no screen to stream
        if (this.isUnavailable) return Icons.unavailable; // reachable, service down
        if (!this.isOnline) return Icons.power; // power off
        if (this.certificateChanged) return Icons.lock; // nothing goes to it
        if (this.isPaired) return Icons.check; // checkmark
        return Icons.lock; // lock
    }
}
