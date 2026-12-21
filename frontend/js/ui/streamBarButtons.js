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

import { escapeHtml } from '../util/escapeHtml.js';

/**
 * Where the touch buttons go in the stream bar's flow: the gamepad button,
 * then the keyboard button, then Share and Stop. The mark on the left (title,
 * machine) keeps the room before them.
 *
 * The keyboard button is made with the view and the gamepad button only once
 * the stream shows, so whichever comes second finds its place from the other.
 * Share is put before Stop later still, and so lands after both.
 *
 * The gamepad button is the pads dialog's (#btn-stream-pad) or, on a touch
 * screen, the on-screen controller's (#btn-stream-touchpad).
 */

/**
 * Puts the keyboard button right of the gamepad button, or before Stop while
 * there is none.
 * @param {HTMLElement} header  the view's .stream-header
 * @param {HTMLElement} kbd
 */
export function placeKeyboardButton(header, kbd) {
    const pads = header.querySelectorAll(':scope > #btn-stream-pad, :scope > #btn-stream-touchpad');
    const pad = pads[pads.length - 1];
    if (pad) {
        pad.after(kbd);
        return;
    }
    header.insertBefore(kbd, header.querySelector(':scope > #btn-stream-quit'));
}

/**
 * Puts the gamepad button left of the keyboard button, or before Stop when the
 * bar has none.
 * @param {HTMLElement} header  the view's .stream-header
 * @param {HTMLElement} pad
 */
export function placeGamepadButton(header, pad) {
    const kbd = header.querySelector(':scope > #btn-stream-keyboard');
    header.insertBefore(pad, kbd || header.querySelector(':scope > #btn-stream-quit'));
}

/**
 * The text key of the bar's way out. A guest on an invitation leaves a stream
 * that is someone else's: Leave. The owner, and a signed-in device that joined
 * the owner's stream, stop their own stream: Stop (Stop Streaming where there
 * is room). Either way only this device's stream ends.
 * @param {{playerMode?: boolean, joined?: boolean, compact?: boolean}} who
 * @returns {string}
 */
export function quitLabelKey({ playerMode = false, joined = false, compact = false } = {}) {
    if (playerMode && !joined) return 'player.leave';
    return compact ? 'stream.stop' : 'stream.stopStreaming';
}

/**
 * A button of the stream bar with an icon and a label; on a narrow bar the icon
 * alone shows.
 * @param {{id: string, icon: string, label: string, hint: string, onPress: () => void}} opts
 *        `label` and `hint` are plain text
 * @returns {HTMLButtonElement}
 */
export function barButton({ id, icon, label, hint, onPress }) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.id = id;
    btn.className = 'btn btn-secondary stream-bar-btn';
    btn.title = hint;
    btn.setAttribute('aria-label', label);
    btn.innerHTML = `${icon}<span class="stream-bar-label">${escapeHtml(label)}</span>`;
    btn.addEventListener('click', (e) => {
        e.stopPropagation();
        // Space in the game would press it again.
        btn.blur();
        onPress();
    });
    return btn;
}
