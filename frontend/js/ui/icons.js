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

/* Inline SVG icon set — replaces font-dependent glyphs (⏻ ✔ 🔒 ⌨ ⛶) that
 * render inconsistently across OS/browsers. Each icon is a stroke icon using
 * currentColor, sized by CSS (.icon = 1em). Drop straight into innerHTML. */

const svg = (body) =>
    `<svg class="icon" viewBox="0 0 24 24" fill="none" stroke="currentColor" ` +
    `stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">${body}</svg>`;

export const Icons = {
    // Power (was ⏻) — offline status + Wake-on-LAN button
    power: svg('<path d="M18.36 6.64a9 9 0 1 1-12.73 0"/><line x1="12" y1="2" x2="12" y2="12"/>'),
    // Command — shortcuts to send to the streamed PC
    command: svg(
        '<path d="M18 3a3 3 0 0 0-3 3v12a3 3 0 1 0 3-3H6a3 3 0 1 0 3 3V6a3 3 0 1 0-3 3h12a3 3 0 0 0 0-6z"/>',
    ),
    // Activity — the stats card of the stream
    activity: svg('<polyline points="22 12 18 12 15 21 9 3 6 12 2 12"/>'),
    // Sliders — settings of the running stream
    sliders: svg(
        '<path d="M4 21v-7M4 10V3M12 21v-9M12 8V3M20 21v-5M20 12V3M1 14h6M9 8h6M17 16h6"/>',
    ),
    // Moon — suspend the streamed PC
    moon: svg('<path d="M21 12.8A9 9 0 1 1 11.2 3a7 7 0 0 0 9.8 9.8z"/>'),
    // Check (was ✔) — paired / ready status
    check: svg('<polyline points="20 6 9 17 4 12"/>'),
    // Lock (was 🔒) — online but not paired
    lock: svg(
        '<rect x="3" y="11" width="18" height="11" rx="2" ry="2"/><path d="M7 11V7a5 5 0 0 1 10 0v4"/>',
    ),
    // Alert circle — host reachable at the IP level but GameStream server down
    // ("Unavailable" status).
    unavailable: svg(
        '<circle cx="12" cy="12" r="10"/><line x1="12" y1="8" x2="12" y2="12"/>' +
            '<line x1="12" y1="16" x2="12.01" y2="16"/>',
    ),
    // Keyboard (was ⌨) — on-screen keyboard toggle
    keyboard: svg(
        '<rect x="2" y="6" width="20" height="12" rx="2"/><path d="M6 10h0M10 10h0M14 10h0M18 10h0M6 14h0M9 14h6M18 14h0"/>',
    ),
    // Gamepad — a share guest's controller check / remap button
    gamepad: svg(
        '<path d="M6.5 7h11a4.5 4.5 0 0 1 4.4 5.4l-.9 4.4a2.6 2.6 0 0 1-4.5 1.2L14.6 16H9.4l-1.9 2a2.6 2.6 0 0 1-4.5-1.2l-.9-4.4A4.5 4.5 0 0 1 6.5 7z"/>' +
            '<path d="M7.5 10.5v3M6 12h3"/><path d="M15.5 11h0M17.5 13h0"/>',
    ),
    // Two people — who is in a shared session, in a guest's stream header
    users: svg(
        '<path d="M16 21v-2a4 4 0 0 0-4-4H6a4 4 0 0 0-4 4v2"/><circle cx="9" cy="7" r="4"/>' +
            '<path d="M22 21v-2a4 4 0 0 0-3-3.87M16 3.13a4 4 0 0 1 0 7.75"/>',
    ),
    // Maximize (was ⛶) — fullscreen button
    fullscreen: svg(
        '<path d="M8 3H5a2 2 0 0 0-2 2v3M21 8V5a2 2 0 0 0-2-2h-3M3 16v3a2 2 0 0 0 2 2h3M16 21h3a2 2 0 0 0 2-2v-3"/>',
    ),
    // Kebab (⋮) — per-host options menu (remove, …)
    menu: svg(
        '<circle cx="12" cy="5" r="1.4" fill="currentColor"/>' +
            '<circle cx="12" cy="12" r="1.4" fill="currentColor"/>' +
            '<circle cx="12" cy="19" r="1.4" fill="currentColor"/>',
    ),
    // User-plus — a free player slot in the Share menu, nobody invited yet
    userPlus: svg(
        '<path d="M15 21v-2a4 4 0 0 0-4-4H6a4 4 0 0 0-4 4v2"/><circle cx="8.5" cy="7" r="4"/>' +
            '<line x1="19" y1="8" x2="19" y2="14"/><line x1="22" y1="11" x2="16" y2="11"/>',
    ),
    // Link — an invite link is live, the guest has not joined yet
    link: svg(
        '<path d="M10 13a5 5 0 0 0 7.54.54l3-3a5 5 0 0 0-7.07-7.07l-1.72 1.71"/>' +
            '<path d="M14 11a5 5 0 0 0-7.54-.54l-3 3a5 5 0 0 0 7.07 7.07l1.71-1.71"/>',
    ),
    // Play — the invited player is streaming right now
    play: svg('<polygon points="7 4 20 12 7 20 7 4" fill="currentColor" stroke-width="1.5"/>'),
    // Monitor — an invitation bound to one machine (the sharing board's
    // "binded" state): the link now answers to that device and no other.
    monitor: svg(
        '<rect x="2" y="3" width="20" height="14" rx="2"/><line x1="8" y1="21" x2="16" y2="21"/>' +
            '<line x1="12" y1="17" x2="12" y2="21"/>',
    ),
    // Pencil — rename a row on the sharing board
    pencil: svg('<path d="M12 20h9"/><path d="M16.5 3.5a2.12 2.12 0 0 1 3 3L7 19l-4 1 1-4Z"/>'),
    // Chevron down — the header's instance name is a menu, not a label. This is
    // the only thing on screen that says so before it is hovered, so it appears
    // exactly when there is somewhere else to go and never otherwise.
    chevronDown: svg('<polyline points="6 9 12 15 18 9"/>'),
    // Refresh — mint a new link and PIN, killing the old pair
    refresh: svg(
        '<polyline points="23 4 23 10 17 10"/><polyline points="1 20 1 14 7 14"/>' +
            '<path d="M3.51 9a9 9 0 0 1 14.85-3.36L23 10M1 14l4.64 4.36A9 9 0 0 0 20.49 15"/>',
    ),
    // Speaker — the stream header's volume control: loud, quiet, muted
    volumeHigh: svg(
        '<polygon points="11 5 6 9 2 9 2 15 6 15 11 19 11 5"/>' +
            '<path d="M19.07 4.93a10 10 0 0 1 0 14.14M15.54 8.46a5 5 0 0 1 0 7.07"/>',
    ),
    volumeLow: svg(
        '<polygon points="11 5 6 9 2 9 2 15 6 15 11 19 11 5"/>' +
            '<path d="M15.54 8.46a5 5 0 0 1 0 7.07"/>',
    ),
    volumeMuted: svg(
        '<polygon points="11 5 6 9 2 9 2 15 6 15 11 19 11 5"/>' +
            '<line x1="23" y1="9" x2="17" y2="15"/><line x1="17" y1="9" x2="23" y2="15"/>',
    ),
    // Magnifier — Native touch's Zoom button: the fingers zoom the picture here
    zoom: svg(
        '<circle cx="11" cy="11" r="7"/><line x1="21" y1="21" x2="16" y2="16"/><path d="M11 8v6M8 11h6"/>',
    ),
    // Microphone — the stream header's mute button for the viewer's own mic
    mic: svg(
        '<rect x="9" y="2" width="6" height="12" rx="3"/>' +
            '<path d="M19 10v1a7 7 0 0 1-14 0v-1"/><line x1="12" y1="18" x2="12" y2="22"/>',
    ),
    micOff: svg(
        '<line x1="2" y1="2" x2="22" y2="22"/>' +
            '<path d="M15 9.34V5a3 3 0 0 0-5.68-1.33M9 9v2a3 3 0 0 0 5.12 2.12"/>' +
            '<path d="M19 10v1a7 7 0 0 1-.11 1.23M16.95 16.95A7 7 0 0 1 5 11v-1"/>' +
            '<line x1="12" y1="18" x2="12" y2="22"/>',
    ),
};
