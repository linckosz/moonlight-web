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

/** Host systems whose Sleep key this does not press. '' and 'unknown' are neither. */
const OTHER_OS = new Set(['linux', 'macos']);

/**
 * Whether the stream bar offers Suspend: to whoever owns the stream, on a
 * Sunshine host not known to run something else than Windows. MoonlightWeb runs
 * on a native host itself, and a Wolf or MultiSeat host serves other people.
 * @param {{playerMode?: boolean, plainHttp?: boolean,
 *          host?: {backendType?: string, hostOs?: string}|null}} who
 * @returns {boolean}
 */
export function canSuspendHost({ playerMode = false, plainHttp = false, host = null } = {}) {
    if (playerMode || plainHttp || !host) return false;
    if (host.backendType && host.backendType !== 'gamestream') return false;
    return !OTHER_OS.has(String(host.hostOs || '').toLowerCase());
}

/**
 * What the Run box is given. Windows ignores an injected Sleep key, so the host
 * is asked by its own call; not rundll32's, which hibernates where hibernation
 * is on.
 */
export const SUSPEND_COMMAND =
    'powershell Add-Type -As System.Windows.Forms;' +
    "[Windows.Forms.Application]::SetSuspendState('Suspend',$false,$false)";

/** How long each step is left to show on the host, in ms. */
export const SUSPEND_WAIT = Object.freeze({ runBox: 1000, typed: 600, sent: 300 });

/** What the Run box takes at most. */
export const RUN_BOX_MAX = 259;

/**
 * Suspend the host through its Run box: Win+R, the command, Enter.
 * @param {{shortcut: (id: string) => void, text: (text: string) => void,
 *          alive: () => boolean, wait?: (ms: number) => Promise<void>}} io
 *        `alive` is asked before each step: false stops there
 * @returns {Promise<boolean>} whether every step was sent
 */
export async function suspendThroughRunBox({
    shortcut,
    text,
    alive,
    wait = (ms) => new Promise((resolve) => setTimeout(resolve, ms)),
}) {
    const steps = [
        [() => shortcut('run'), SUSPEND_WAIT.runBox],
        [() => text(SUSPEND_COMMAND), SUSPEND_WAIT.typed],
        [() => shortcut('enter'), SUSPEND_WAIT.sent],
    ];
    for (const [send, ms] of steps) {
        if (!alive()) return false;
        send();
        await wait(ms);
    }
    return true;
}
