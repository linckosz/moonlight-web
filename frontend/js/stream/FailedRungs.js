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
 * The rungs of the transport chain this stream tried before the one it is on,
 * and how long each took to fail. Sent with the next start ("failed_rungs"):
 * the host keeps only names of its own chain (backend StreamPath.h).
 */

/** The host reads no more than this; the chain is never longer. */
export const MAX_FAILED_RUNGS = 4;

/**
 * @param {{rung: string, ms: number}[]} list what was noted so far
 * @param {string} rung the rung that just failed
 * @param {number} ms how long it ran before it failed
 * @returns {{rung: string, ms: number}[]} a new list: the rung once, at its
 *   last time, the oldest let go past MAX_FAILED_RUNGS
 */
export function noteFailedRung(list, rung, ms) {
    if (typeof rung !== 'string' || !rung) return list;
    const time = Number.isFinite(ms) && ms > 0 ? Math.round(ms) : 0;
    const out = list.filter((r) => r.rung !== rung);
    out.push({ rung, ms: time });
    return out.slice(-MAX_FAILED_RUNGS);
}
