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

import { toCustom, migratePreset } from './StreamPreset.js';
import { isAutoMode, readResolutionChoice } from './StreamResolution.js';

const STORAGE_KEY = 'mw-streaming-settings';

/**
 * @p stored with a choice made while a stream plays (ui/liveSettings.js) put in
 * it, as the Settings page would store it: Custom, since a preset puts its own
 * values over what is stored beside it. Only what was chosen changes; under a
 * preset, a resolution left alone stays on Auto rather than the rung it came to.
 * @param {object} stored
 * @param {import('../ui/liveSettings.js').LiveChoice} choice
 * @returns {object} a new object
 */
export function withLiveChoice(stored, { height, fps, mbps, codec }) {
    const was = migratePreset(stored || {});
    const s = toCustom(was);
    if (isAutoMode(readResolutionChoice(was).mode)) s.stream_resolution = 'auto';
    if (height !== undefined) {
        s.stream_resolution = height === 'auto' ? 'auto' : 'fixed';
        if (height !== 'auto') s.stream_height = height;
        // As a choice in the Resolution list does.
        s.stream_aspect = 'auto';
    }
    if (fps !== undefined) s.stream_fps = fps === 'auto' ? 0 : fps;
    if (mbps !== undefined) {
        s.stream_bitrate_auto = mbps === 'auto';
        if (mbps !== 'auto') s.stream_bitrate = mbps * 1000;
    }
    if (codec !== undefined) {
        s.video_codec = codec;
        // Either would have the next launch ask for another codec.
        if (codec === 'h264') s.hdr_enabled = false;
        if (codec === 'h264' || codec === 'av1') s.chroma_444_enabled = false;
    }
    return s;
}

/**
 * Keep a choice for the next streams of this browser.
 * @param {import('../ui/liveSettings.js').LiveChoice} choice
 * @param {Storage|null} [storage]
 */
export function saveLiveChoice(
    choice,
    storage = typeof localStorage !== 'undefined' ? localStorage : null,
) {
    if (!storage) return;
    try {
        const stored = JSON.parse(storage.getItem(STORAGE_KEY) || '{}');
        storage.setItem(STORAGE_KEY, JSON.stringify(withLiveChoice(stored, choice)));
    } catch (e) {
        // Unreadable or full: the stream has its settings all the same.
        console.warn('[MW] Stream settings not kept:', e);
    }
}
