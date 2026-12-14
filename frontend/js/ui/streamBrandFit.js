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
 * The mark on the stream bar (machine name, title, version) against the
 * controls centred in the same bar.
 *
 * The mark stops at 40 % of the bar, which is short of the Fullscreen button
 * on its own. It is not short of the group around it: the microphone and the
 * volume dock on that button's left. The version then ran under the
 * microphone. So the mark gives up what it has to, least useful first:
 *   1. the version — the application's own header and menu still show it;
 *   2. the title — the user knows which application this is, not always
 *      which of their machines;
 *   3. the end of the machine's name, cut with an ellipsis;
 *   4. the whole name, last, once too little of it is left to be read; the
 *      mark keeps its place so the buttons do not move.
 * Without a name, the title goes once it does not fit.
 *
 * The owner's Buy me a coffee cup, when the bar carries it, gives way before
 * any of that but the version: if the mark would lose its title or any of the
 * machine's name with the cup shown, and less without it, the cup goes.
 */

/**
 * Below this many pixels of text, a cut name is not read but guessed: "D…"
 * is no name. About five characters of the bar's font.
 */
export const MIN_NAME_TEXT_PX = 40;

/**
 * Below this bar width the controls leave the middle and form one row on the
 * right, icons only (.stream-header.is-compact): a phone, or a desktop window
 * with its inspector open, where the centred Fullscreen ran under the others.
 */
export const COMPACT_BAR_PX = 700;

/**
 * Where the mark must stop in a compact bar: `gap` short of the leftmost
 * control laid out in it, the mark itself left aside.
 * @param {HTMLElement | null} header
 * @param {HTMLElement | null} brand
 * @param {number} gap
 * @returns {number | null}  a viewport x; null when no control is laid out
 */
export function rowLimit(header, brand, gap) {
    if (!header) return null;
    let left = Infinity;
    for (const child of header.children) {
        if (child === brand) continue;
        const r = child.getBoundingClientRect();
        if (r.width > 0 && r.left < left) left = r.left;
    }
    return Number.isFinite(left) ? left - gap : null;
}

/**
 * What the mark keeps in `room` pixels, from where it starts.
 * @param {{room: number, title: number, name: number, namePad: number,
 *          version: number, gap: number}} m
 *   widths in px: `name` is the full name with its padding, `namePad` that
 *   padding alone; 0 for a part the mark does not carry.
 * @returns {{name: 'full' | 'cut' | 'none', version: boolean, title: boolean}}
 */
export function planStreamBrand(m) {
    const { room, title, name, namePad, version, gap } = m;
    const withName = name > 0 ? title + gap + name : title;
    if (withName + (version > 0 ? gap + version : 0) <= room) {
        return { name: name > 0 ? 'full' : 'none', version: version > 0, title: true };
    }
    if (withName <= room) return { name: name > 0 ? 'full' : 'none', version: false, title: true };
    if (!(name > 0)) return { name: 'none', version: false, title: title <= room };
    if (name <= room) return { name: 'full', version: false, title: false };
    if (room - namePad >= MIN_NAME_TEXT_PX) return { name: 'cut', version: false, title: false };
    return { name: 'none', version: false, title: false };
}

/**
 * Fits the bar's mark within its 40 % and left of `limit` (a viewport x;
 * null when nothing sits in the middle of the bar). Measured from scratch
 * each time, so a part hidden by the last pass is weighed again once there is
 * room for it — the cup too.
 * @param {HTMLElement | null | undefined} brand  the bar's .stream-brand
 * @param {number | null} limit
 * @param {HTMLElement | null} [cup]  the bar's Buy me a coffee button
 */
export function fitStreamBrand(brand, limit, cup = null) {
    if (cup) cup.style.display = '';
    const plan = fitOnce(brand, limit);
    // No cup, the CSS hides it (a small screen), or the mark loses nothing.
    if (!cup || !plan || !(cup.getBoundingClientRect().width > 0)) return;
    const hasName = !!brand?.querySelector('.instance-name');
    if (plan.title && (plan.name === 'full' || !hasName)) return;
    cup.style.display = 'none';
    const without = fitOnce(brand, limit);
    if (without && kept(without) > kept(plan)) return;
    // Taking the cup away gave the mark nothing back: it stays.
    cup.style.display = '';
    fitOnce(brand, limit);
}

/**
 * How much of the title and the name a plan keeps. The version does not
 * count: it is the one part the cup does not give way to.
 * @param {{name: 'full' | 'cut' | 'none', title: boolean}} plan
 */
function kept(plan) {
    return (plan.title ? 1 : 0) + (plan.name === 'full' ? 2 : plan.name === 'cut' ? 1 : 0);
}

/**
 * One pass of the fit, with the cup as it is.
 * @param {HTMLElement | null | undefined} brand
 * @param {number | null} limit
 * @returns {ReturnType<typeof planStreamBrand> | null}  null when the mark is
 *   not laid out
 */
function fitOnce(brand, limit) {
    if (!brand) return null;
    const titleEl = /** @type {HTMLElement | null} */ (brand.querySelector('.stream-brand-title'));
    const nameBox = /** @type {HTMLElement | null} */ (brand.querySelector('.instance-menu'));
    const nameEl = /** @type {HTMLElement | null} */ (brand.querySelector('.instance-name'));
    const versionEl = /** @type {HTMLElement | null} */ (brand.querySelector('.version'));
    brand.style.maxWidth = '';
    brand.style.visibility = '';
    if (titleEl) titleEl.style.display = '';
    if (nameBox) nameBox.style.display = '';
    if (versionEl) versionEl.style.display = '';
    const bar = brand.parentElement;
    if (!titleEl || !bar) return null;
    const box = brand.getBoundingClientRect();
    // The buttons keep their size and the mark takes what they leave, down to
    // nothing (a phone held upright): its parts then run past its box.
    const squeezed = brand.scrollWidth > Math.ceil(box.width);
    // Hidden by the CSS (a narrow bar) or the header gone (fullscreen).
    if (!(box.width > 0) && !squeezed) return null;
    // The CSS's own 40 % cap cuts the name too, with or without a limit.
    const bs = getComputedStyle(bar);
    const barWidth =
        bar.clientWidth - (parseFloat(bs.paddingLeft) || 0) - (parseFloat(bs.paddingRight) || 0);
    let room = barWidth * 0.4;
    if (limit != null) room = Math.min(room, limit - box.left);
    if (squeezed) room = Math.min(room, box.width);
    const cs = getComputedStyle(brand);
    const gap = parseFloat(cs.columnGap) || 0;
    let namePad = 0;
    if (nameEl) {
        const ns = getComputedStyle(nameEl);
        namePad = (parseFloat(ns.paddingLeft) || 0) + (parseFloat(ns.paddingRight) || 0);
    }
    const plan = planStreamBrand({
        room,
        title: titleEl.getBoundingClientRect().width,
        // scrollWidth: the whole name, even while the bar shows it cut.
        name: nameEl ? nameEl.scrollWidth : 0,
        namePad,
        version: versionEl ? versionEl.getBoundingClientRect().width : 0,
        gap,
    });
    if (versionEl && !plan.version) versionEl.style.display = 'none';
    if (nameBox && plan.name === 'none') nameBox.style.display = 'none';
    if (plan.name === 'cut') brand.style.maxWidth = `${Math.max(0, Math.floor(room))}px`;
    if (!plan.title && plan.name !== 'none') titleEl.style.display = 'none';
    // Nothing left to show. Not display: the mark's margin is what keeps the
    // buttons on the right.
    if (!plan.title && plan.name === 'none') brand.style.visibility = 'hidden';
    return plan;
}
