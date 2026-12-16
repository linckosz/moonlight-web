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
 * encodeGpuPick — the GPU this browser picked on a display card of the native
 * host, kept here and nowhere else.
 *
 * A physical display's card offers the GPUs that can encode it, each
 * `{ name, number }` (the number tells two GPUs of one name apart); the
 * virtual display's card offers the GPUs that can draw it, by name. Each
 * browser keeps its own pick, per host and card, and sends it with the start
 * of a stream (`encodeGpu`): the server takes it only if it still offers it.
 * A pick the card no longer offers is not sent — the stream goes Auto — and
 * stays kept, in case the GPU comes back.
 */

const KEY = 'mw-encode-gpu';
/** The most picks kept: a few hosts, a few screens each. */
const MAX_PICKS = 64;
/** As the server takes them (EncodeGpuAsk). */
const MAX_NAME = 128;
const MAX_NUMBER = 16;

/** The offers last seen on each card, by `uuid/appId`: what a pick is held to. */
const offers = new Map();

function slot(uuid, appId) {
    return `${uuid}/${appId}`;
}

function validName(name) {
    return typeof name === 'string' && name !== '' && name.length <= MAX_NAME;
}

/** A pick as it is kept: `{ name }` or `{ name, number }`, nothing else. */
function clean(pick) {
    if (!pick || typeof pick !== 'object' || !validName(pick.name)) return null;
    if (pick.number === undefined) return { name: pick.name };
    return Number.isInteger(pick.number) && pick.number >= 1 && pick.number <= MAX_NUMBER
        ? { name: pick.name, number: pick.number }
        : null;
}

function readAll() {
    try {
        const raw = JSON.parse(localStorage.getItem(KEY) || '{}');
        return raw && typeof raw === 'object' && !Array.isArray(raw) ? raw : {};
    } catch {
        return {};
    }
}

/** The pick kept for the card @p appId of host @p uuid, or null for Auto. */
export function storedPick(uuid, appId) {
    return clean(readAll()[slot(uuid, appId)]);
}

/** Keep @p pick for that card; null goes back to Auto. */
export function storePick(uuid, appId, pick) {
    const all = readAll();
    const key = slot(uuid, appId);
    delete all[key];
    const kept = clean(pick);
    if (kept) all[key] = kept;
    const keys = Object.keys(all);
    for (const old of keys.slice(0, Math.max(0, keys.length - MAX_PICKS))) delete all[old];
    try {
        localStorage.setItem(KEY, JSON.stringify(all));
    } catch {
        /* private mode: the pick lasts this page */
    }
}

/** Whether @p option, one entry of a card's `gpuChoice.options`, is @p pick. */
export function sameGpu(option, pick) {
    if (!pick) return false;
    if (typeof option === 'string') return option === pick.name;
    return (
        Boolean(option) &&
        typeof option === 'object' &&
        option.name === pick.name &&
        option.number === pick.number
    );
}

/** What the card @p appId of host @p uuid offers now (its `device.gpuChoice`
 *  options), as the grid last drew it; an empty list forgets it. */
export function rememberOffer(uuid, appId, options) {
    if (Array.isArray(options) && options.length) offers.set(slot(uuid, appId), options);
    else offers.delete(slot(uuid, appId));
}

/** What a start of the card @p appId on host @p uuid sends as `encodeGpu`:
 *  the kept pick when the card offers it now, null (Auto) otherwise. */
export function pickToSend(uuid, appId) {
    const pick = storedPick(uuid, appId);
    const options = offers.get(slot(uuid, appId));
    if (!pick || !options) return null;
    return options.some((o) => sameGpu(o, pick)) ? pick : null;
}

/** For the tests. */
export function _resetOffers() {
    offers.clear();
}
