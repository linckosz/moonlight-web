/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, afterEach } from 'vitest';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';

import {
    COMPACT_BAR_PX,
    MIN_NAME_TEXT_PX,
    fitStreamBrand,
    planStreamBrand,
    rowLimit,
} from '../js/ui/streamBrandFit.js';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');

/**
 * The stream bar's mark (title, machine, version) gives up room to the
 * controls centred in the bar: the version first, then the title, then the
 * end of the name, and the name only once too little of it is left to read.
 */

// An iPhone 13 held sideways, as measured on the bench (05/11): the title
// 141 px, "DualRTX" 76 px with its 16 px of padding, a dev build's version
// 96 px, 12 px between the parts.
const PHONE = { title: 141, name: 76, namePad: 16, version: 96, gap: 12 };

describe('what the mark keeps', () => {
    it('keeps everything where there is room', () => {
        expect(planStreamBrand({ ...PHONE, room: 400 })).toEqual({
            name: 'full',
            version: true,
            title: true,
        });
    });

    it('gives up the version before any of the name', () => {
        expect(planStreamBrand({ ...PHONE, room: 229 })).toEqual({
            name: 'full',
            version: false,
            title: true,
        });
    });

    it('gives up the title before any of the name', () => {
        expect(planStreamBrand({ ...PHONE, room: 228 })).toEqual({
            name: 'full',
            version: false,
            title: false,
        });
        expect(planStreamBrand({ ...PHONE, room: PHONE.name })).toEqual({
            name: 'full',
            version: false,
            title: false,
        });
    });

    it('cuts the name while enough of it is left to read', () => {
        const room = PHONE.namePad + MIN_NAME_TEXT_PX;
        expect(planStreamBrand({ ...PHONE, room })).toEqual({
            name: 'cut',
            version: false,
            title: false,
        });
    });

    it('shows nothing rather than "D…"', () => {
        const room = PHONE.namePad + MIN_NAME_TEXT_PX - 1;
        expect(planStreamBrand({ ...PHONE, room })).toEqual({
            name: 'none',
            version: false,
            title: false,
        });
    });

    it('keeps the version when there is no name to show', () => {
        expect(planStreamBrand({ ...PHONE, name: 0, namePad: 0, room: 260 })).toEqual({
            name: 'none',
            version: true,
            title: true,
        });
    });

    it('hides the title, without a name, once it does not fit', () => {
        expect(planStreamBrand({ ...PHONE, name: 0, namePad: 0, room: 140 })).toEqual({
            name: 'none',
            version: false,
            title: false,
        });
    });
});

/** A laid-out rect of `width` at `left`. */
function at(el, left, width) {
    el.getBoundingClientRect = () => ({
        left,
        right: left + width,
        top: 0,
        bottom: 30,
        width,
        height: 30,
        x: left,
        y: 0,
    });
}

/** The bar as an iPhone 13 draws it sideways: 844 px, 47 px of inset a side. */
function bar() {
    const header = document.createElement('div');
    header.className = 'stream-header';
    header.style.padding = '0 47px';
    header.innerHTML = `
        <div class="stream-brand" style="column-gap: 12px">
            <span class="stream-brand-title">MoonlightWeb</span>
            <span class="instance-menu"><span class="instance-name"
                style="padding: 3px 8px">DualRTX</span></span>
            <span class="version">v0.4.2</span>
        </div>`;
    document.body.appendChild(header);
    Object.defineProperty(header, 'clientWidth', { value: 844 });
    const brand = /** @type {HTMLElement} */ (header.querySelector('.stream-brand'));
    const name = /** @type {HTMLElement} */ (header.querySelector('.instance-name'));
    // The keyboard button before it: the mark starts at 104.
    at(brand, 104, 300);
    at(/** @type {HTMLElement} */ (header.querySelector('.stream-brand-title')), 104, 141);
    Object.defineProperty(name, 'scrollWidth', { value: 76 });
    at(/** @type {HTMLElement} */ (header.querySelector('.version')), 0, 60);
    return {
        brand,
        title: /** @type {HTMLElement} */ (header.querySelector('.stream-brand-title')),
        box: /** @type {HTMLElement} */ (header.querySelector('.instance-menu')),
        version: /** @type {HTMLElement} */ (header.querySelector('.version')),
    };
}

describe('the mark on the bar', () => {
    afterEach(() => {
        document.body.innerHTML = '';
    });

    it('stops short of the microphone docked left of Fullscreen', () => {
        const b = bar();
        // The microphone starts at 345: the mark must end by 333.
        fitStreamBrand(b.brand, 333);
        expect(b.version.style.display).toBe('none');
        expect(b.title.style.display).toBe('');
        expect(b.box.style.display).toBe('');
        expect(b.brand.style.visibility).toBe('');
    });

    it('keeps the name, not the title, when both no longer fit', () => {
        const b = bar();
        fitStreamBrand(b.brand, 331);
        expect(b.title.style.display).toBe('none');
        expect(b.box.style.display).toBe('');
        expect(b.version.style.display).toBe('none');
        expect(b.brand.style.maxWidth).toBe('');
        expect(b.brand.style.visibility).toBe('');
    });

    it('cuts the name to the room it has', () => {
        const b = bar();
        fitStreamBrand(b.brand, 104 + 16 + 50);
        expect(b.title.style.display).toBe('none');
        expect(b.box.style.display).toBe('');
        expect(b.brand.style.maxWidth).toBe(`${16 + 50}px`);
    });

    it('shows nothing where only a letter of the name would show', () => {
        const b = bar();
        fitStreamBrand(b.brand, 104 + 16 + 20);
        expect(b.box.style.display).toBe('none');
        expect(b.brand.style.visibility).toBe('hidden');
    });

    it('shows the whole mark again once there is room', () => {
        const b = bar();
        fitStreamBrand(b.brand, 104 + 16 + 20);
        expect(b.brand.style.visibility).toBe('hidden');
        fitStreamBrand(b.brand, 200);
        expect(b.brand.style.visibility).toBe('');
        expect(b.title.style.display).toBe('none');
        // Within the CSS's 40 % too: 300 px of a 750 px bar.
        at(b.version, 0, 40);
        fitStreamBrand(b.brand, 700);
        expect(b.brand.style.visibility).toBe('');
        expect(b.title.style.display).toBe('');
        expect(b.box.style.display).toBe('');
        expect(b.version.style.display).toBe('');
        expect(b.brand.style.maxWidth).toBe('');
    });

    it('gives up its name when the buttons leave it no room', () => {
        // A phone held upright: no Fullscreen button, so no limit, and the
        // buttons beside the mark leave it nothing.
        const b = bar();
        at(b.brand, 104, 0);
        Object.defineProperty(b.brand, 'scrollWidth', { value: 300 });
        fitStreamBrand(b.brand, null);
        expect(b.box.style.display).toBe('none');
        expect(b.brand.style.visibility).toBe('hidden');
    });

    it('cuts the name to what the buttons leave it', () => {
        const b = bar();
        at(b.brand, 104, 16 + 50);
        Object.defineProperty(b.brand, 'scrollWidth', { value: 300 });
        fitStreamBrand(b.brand, null);
        expect(b.title.style.display).toBe('none');
        expect(b.box.style.display).toBe('');
        expect(b.brand.style.maxWidth).toBe(`${16 + 50}px`);
        expect(b.brand.style.visibility).toBe('');
    });

    it('leaves a mark the CSS hides alone', () => {
        const b = bar();
        at(b.brand, 0, 0);
        fitStreamBrand(b.brand, 200);
        expect(b.brand.style.visibility).toBe('');
        expect(b.version.style.display).toBe('');
    });
});

/**
 * The owner's Buy me a coffee cup gives way to the mark: seen leftmost, with
 * the title cut (a phone held sideways, an iPad, 30/11/2026).
 */
describe('the Buy me a coffee cup beside the mark', () => {
    afterEach(() => {
        document.body.innerHTML = '';
    });

    /** The bar, with a 32 px cup and its 12 px margin `before` the mark or after it. */
    function withCup(before) {
        const b = bar();
        const cup = document.createElement('button');
        cup.className = 'stream-support-btn';
        if (before) b.brand.before(cup);
        else b.brand.after(cup);
        at(cup, 104, 32);
        // A cup ahead of the mark pushes it right by its width and margin.
        const shown = () => cup.style.display !== 'none';
        b.brand.getBoundingClientRect = () => {
            const left = before && shown() ? 148 : 104;
            return {
                left,
                right: left + 300,
                top: 0,
                bottom: 30,
                width: 300,
                height: 30,
                x: left,
                y: 0,
            };
        };
        cup.getBoundingClientRect = () => {
            const width = shown() ? 32 : 0;
            return {
                left: 104,
                right: 104 + width,
                top: 0,
                bottom: 30,
                width,
                height: 30,
                x: 104,
                y: 0,
            };
        };
        return { ...b, cup };
    }

    it('stays when only the version has to go', () => {
        const b = withCup(true);
        // Without the cup the mark keeps everything; with it, all but the version.
        fitStreamBrand(b.brand, 148 + 229, b.cup);
        expect(b.cup.style.display).toBe('');
        expect(b.title.style.display).toBe('');
        expect(b.box.style.display).toBe('');
    });

    it('goes when it would cost the mark its title', () => {
        const b = withCup(true);
        fitStreamBrand(b.brand, 340, b.cup);
        expect(b.cup.style.display).toBe('none');
        expect(b.title.style.display).toBe('');
        expect(b.box.style.display).toBe('');
        expect(b.brand.style.maxWidth).toBe('');
    });

    it('goes when it would cut the name', () => {
        const b = withCup(true);
        // With the cup: 72 px, the name cut. Without: 116 px, the whole name.
        fitStreamBrand(b.brand, 220, b.cup);
        expect(b.cup.style.display).toBe('none');
        expect(b.box.style.display).toBe('');
        expect(b.brand.style.maxWidth).toBe('');
    });

    it('stays when taking it away gives the mark nothing back', () => {
        const b = withCup(false);
        fitStreamBrand(b.brand, 331, b.cup);
        expect(b.cup.style.display).toBe('');
        expect(b.title.style.display).toBe('none');
    });

    it('comes back once there is room again', () => {
        const b = withCup(true);
        fitStreamBrand(b.brand, 340, b.cup);
        expect(b.cup.style.display).toBe('none');
        fitStreamBrand(b.brand, 700, b.cup);
        expect(b.cup.style.display).toBe('');
        expect(b.title.style.display).toBe('');
    });

    it('is left alone where the CSS hides it', () => {
        const b = withCup(true);
        b.cup.getBoundingClientRect = () => ({
            left: 0,
            right: 0,
            top: 0,
            bottom: 0,
            width: 0,
            height: 0,
            x: 0,
            y: 0,
        });
        fitStreamBrand(b.brand, 340, b.cup);
        expect(b.cup.style.display).toBe('');
    });
});

describe('the Buy me a coffee cup on a small screen', () => {
    const css = readFileSync(join(root, 'css', 'stream.css'), 'utf8').replace(
        /\/\*[\s\S]*?\*\//g,
        '',
    );
    const blocks = [...css.matchAll(/@media([^{]+)\{([^@]*?\})\s*\}/g)]
        .map((m) => ({ cond: m[1].trim(), body: m[2] }))
        .filter((b) => b.body.includes('.stream-support-btn'));

    it('is hidden whichever way the screen is held, keyboard open or not', () => {
        const hide = blocks.filter((b) => /display:\s*none/.test(b.body));
        expect(hide).toHaveLength(1);
        expect(hide[0].cond).toContain('(max-width: 767px)');
        expect(hide[0].cond).toContain('(max-height: 520px)');
        // An open iPhone keyboard leaves the page wider than tall.
        expect(hide[0].cond).not.toContain('orientation');
    });

    it('is never moved ahead of the other controls', () => {
        expect(blocks.some((b) => /order:/.test(b.body))).toBe(false);
    });
});

/**
 * A narrow bar (a phone, or a window with its inspector open) puts every
 * control in one row on the right, icons only: the centred Fullscreen ran
 * under the controller's button (11/12/2026).
 */
describe('the compact bar', () => {
    const css = readFileSync(join(root, 'css', 'stream.css'), 'utf8').replace(
        /\/\*[\s\S]*?\*\//g,
        '',
    );
    const rule = (selector) => {
        const at = css.indexOf(selector);
        return at < 0 ? '' : css.slice(at, css.indexOf('}', at));
    };

    afterEach(() => {
        document.body.innerHTML = '';
    });

    it('starts under the width a phone or a docked inspector leaves', () => {
        expect(COMPACT_BAR_PX).toBe(700);
    });

    it('takes Fullscreen and the sound group out of the middle', () => {
        const placed = rule('.stream-header.is-compact .btn-stream-fs,');
        expect(placed).toContain('.stream-header.is-compact .stream-volume');
        expect(placed).toContain('.stream-header.is-compact .btn-stream-mic.is-docked');
        expect(placed).toMatch(/position:\s*relative/);
        expect(placed).toMatch(/transform:\s*none/);
        expect(rule('.stream-header.is-compact .btn-stream-fs .fs-label')).toMatch(
            /display:\s*none/,
        );
        expect(rule('.stream-header.is-compact .stream-brand')).toMatch(/order:\s*-1/);
    });

    it('stops the mark short of the leftmost control in the row', () => {
        const header = document.createElement('div');
        header.innerHTML = `
            <div class="stream-brand"></div>
            <button id="fs"></button>
            <button id="pad"></button>
            <button id="cup"></button>`;
        document.body.appendChild(header);
        const brand = /** @type {HTMLElement} */ (header.querySelector('.stream-brand'));
        at(brand, 14, 200);
        at(/** @type {HTMLElement} */ (header.querySelector('#fs')), 230, 34);
        at(/** @type {HTMLElement} */ (header.querySelector('#pad')), 272, 34);
        // Hidden by the CSS: it does not count.
        at(/** @type {HTMLElement} */ (header.querySelector('#cup')), 0, 0);
        expect(rowLimit(header, brand, 12)).toBe(218);
    });

    it('sets no limit when nothing is laid out beside the mark', () => {
        const header = document.createElement('div');
        header.innerHTML = '<div class="stream-brand"></div>';
        document.body.appendChild(header);
        const brand = /** @type {HTMLElement} */ (header.querySelector('.stream-brand'));
        expect(rowLimit(header, brand, 12)).toBeNull();
        expect(rowLimit(null, brand, 12)).toBeNull();
    });
});

describe('the machine first', () => {
    const view = readFileSync(join(root, 'js', 'ui', 'StreamView.js'), 'utf8');
    const css = readFileSync(join(root, 'css', 'stream.css'), 'utf8').replace(
        /\/\*[\s\S]*?\*\//g,
        '',
    );

    it('puts the name before the title and the version', () => {
        const mark = view.slice(view.indexOf('<div class="stream-brand"'));
        const name = mark.indexOf('instance-name');
        expect(name).toBeGreaterThan(0);
        expect(name).toBeLessThan(mark.indexOf('stream-brand-title'));
        expect(mark.indexOf('stream-brand-title')).toBeLessThan(mark.indexOf('"version"'));
    });

    it('shows the name alone on a phone held upright', () => {
        const start = css.indexOf('@media (max-width: 767px) and (orientation: portrait)');
        expect(start).toBeGreaterThan(0);
        const block = css.slice(start, css.indexOf('@media', start + 1));
        expect(block).toMatch(/\.stream-brand:has\(\.instance-name\)\s*\{\s*display:\s*flex/);
        expect(block).toMatch(
            /\.stream-brand \.stream-brand-title,\s*\.stream-brand \.version\s*\{\s*display:\s*none/,
        );
    });

    it('never mounts the coffee cup on a phone or a tablet', () => {
        const mount = view.slice(view.indexOf('_mountSupportButton() {'));
        const guard = mount.slice(0, mount.indexOf('return;'));
        expect(guard).toContain('IS_MOBILE_OR_TABLET');
    });
});

/**
 * On a phone held upright the bar is short of room: the mark gives way, and
 * every button keeps its size.
 */
describe('the buttons keep their size', () => {
    const view = readFileSync(join(root, 'js', 'ui', 'StreamView.js'), 'utf8');
    const css = readFileSync(join(root, 'css', 'stream.css'), 'utf8').replace(
        /\/\*[\s\S]*?\*\//g,
        '',
    );
    const rule = (selector) => {
        const at = css.indexOf(selector);
        return at < 0 ? '' : css.slice(at, css.indexOf('}', at));
    };

    it('lets only the mark shrink in the bar', () => {
        expect(rule('.stream-header > :not(.stream-brand)')).toMatch(/flex-shrink:\s*0/);
        expect(rule('.stream-brand {')).toMatch(/min-width:\s*0/);
    });

    it('fits the mark again once the controls are on the bar', () => {
        const reveal = view.slice(view.indexOf('_revealStreamControls() {'));
        const body = reveal.slice(0, reveal.indexOf('\n    }\n'));
        expect(body.indexOf('this._positionGamingOverlay()')).toBeGreaterThan(
            body.indexOf('this._mountSupportButton()'),
        );
    });

    it('fits it again when the People button comes', () => {
        const mount = view.slice(view.indexOf('_mountJoinedPeople() {'));
        const body = mount.slice(0, mount.indexOf('\n    }\n'));
        expect(body).toMatch(
            /mounted && this\._joinedPeople === people\) this\._positionGamingOverlay\(\)/,
        );
    });
});
