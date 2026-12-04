/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Simple and Advanced on the Settings and Admin pages (viewMode.js): Simple
 * until this browser chooses otherwise, one choice per page, always Simple on
 * a TV. Simple only hides rows: nothing is moved or restyled.
 */
import { describe, it, expect, beforeEach, vi } from 'vitest';

const platform = { tv: false };
vi.mock('../js/util/BrowserDetect.js', () => ({
    get IS_TV() {
        return platform.tv;
    },
}));
vi.mock('../js/i18n/i18n.js', () => ({ t: (key) => 'text:' + key }));

import {
    ADVANCED,
    SIMPLE,
    applyViewMode,
    hiddenBySimple,
    mountViewModeSwitch,
    readViewMode,
    writeViewMode,
} from '../js/ui/viewMode.js';

const page = () => {
    document.body.innerHTML = `
        <div class="settings-view">
            <div class="settings-header"><h2>Title</h2><button class="view-close-btn">x</button></div>
            <div class="settings-section" id="s1">
                <h3 class="settings-section-title">One</h3>
                <div class="settings-field"><input id="a" /></div>
                <div class="settings-field"><input id="b" /></div>
            </div>
            <div class="settings-section" id="s2">
                <h3 class="settings-section-title">Two</h3>
                <p class="settings-section-desc">desc</p>
                <div class="settings-field"><input id="c" /></div>
            </div>
        </div>`;
    return document.querySelector('.settings-view');
};
const adv = (sel) => document.querySelector(sel).hasAttribute('data-mw-adv');

describe('viewMode: the choice', () => {
    beforeEach(() => {
        localStorage.clear();
        platform.tv = false;
    });

    it('is Simple until this browser chooses', () => {
        expect(readViewMode('settings')).toBe(SIMPLE);
        expect(readViewMode('admin')).toBe(SIMPLE);
    });

    it('is kept for each page apart', () => {
        writeViewMode('settings', ADVANCED);
        expect(readViewMode('settings')).toBe(ADVANCED);
        expect(readViewMode('admin')).toBe(SIMPLE);
        writeViewMode('settings', SIMPLE);
        expect(readViewMode('settings')).toBe(SIMPLE);
    });

    it('is Simple when the storage cannot be read', () => {
        const get = vi.spyOn(Storage.prototype, 'getItem').mockImplementation(() => {
            throw new Error('blocked');
        });
        const set = vi.spyOn(Storage.prototype, 'setItem').mockImplementation(() => {
            throw new Error('blocked');
        });
        expect(() => writeViewMode('settings', ADVANCED)).not.toThrow();
        expect(readViewMode('settings')).toBe(SIMPLE);
        get.mockRestore();
        set.mockRestore();
    });

    it('is always Simple on a TV, whatever was stored', () => {
        writeViewMode('settings', ADVANCED);
        platform.tv = true;
        expect(readViewMode('settings')).toBe(SIMPLE);
    });
});

describe('viewMode: hiding the rows', () => {
    beforeEach(() => {
        localStorage.clear();
        platform.tv = false;
    });

    it('marks the listed rows, and Simple is a class on the page root', () => {
        const root = page();
        applyViewMode(root, SIMPLE, [{ sel: '#a', up: '.settings-field' }]);
        expect(adv('#s1 .settings-field:first-of-type')).toBe(true);
        expect(
            document.querySelector('#b').closest('.settings-field').hasAttribute('data-mw-adv'),
        ).toBe(false);
        expect(root.classList.contains('mw-simple')).toBe(true);
        applyViewMode(root, ADVANCED, [{ sel: '#a', up: '.settings-field' }]);
        expect(root.classList.contains('mw-simple')).toBe(false);
    });

    it('finds a row by a function when no selector names it', () => {
        const root = page();
        applyViewMode(root, SIMPLE, [{ find: (r) => r.querySelector('#c') }]);
        expect(adv('#c')).toBe(true);
    });

    it('hides a section left with nothing to show, title and description included', () => {
        const root = page();
        applyViewMode(root, SIMPLE, [{ sel: '#c', up: '.settings-field' }]);
        expect(adv('#s2')).toBe(true);
        expect(adv('#s1')).toBe(false);
        // One of two rows hidden: the section stays.
        applyViewMode(root, SIMPLE, [
            { sel: '#c', up: '.settings-field' },
            { sel: '#a', up: '.settings-field' },
        ]);
        expect(adv('#s1')).toBe(false);
    });

    it('shows the section again when a row of Simple is drawn in it', () => {
        const root = page();
        const rows = [{ sel: '#c', up: '.settings-field' }];
        applyViewMode(root, SIMPLE, rows);
        expect(adv('#s2')).toBe(true);
        const field = document.createElement('div');
        field.className = 'settings-field';
        document.querySelector('#s2').appendChild(field);
        applyViewMode(root, SIMPLE, rows);
        expect(adv('#s2')).toBe(false);
    });

    it('says whether Simple hides an element', () => {
        const root = page();
        applyViewMode(root, SIMPLE, [{ sel: '#c', up: '.settings-field' }]);
        expect(hiddenBySimple(document.querySelector('#c'))).toBe(true);
        expect(hiddenBySimple(document.querySelector('#a'))).toBe(false);
        applyViewMode(root, ADVANCED, [{ sel: '#c', up: '.settings-field' }]);
        expect(hiddenBySimple(document.querySelector('#c'))).toBe(false);
    });
});

describe('viewMode: the switch', () => {
    beforeEach(() => {
        localStorage.clear();
        platform.tv = false;
    });

    it('puts two buttons before the close button, the mode pressed', () => {
        page();
        const header = document.querySelector('.settings-header');
        const group = mountViewModeSwitch(header, SIMPLE, () => {});
        expect(group.nextElementSibling.classList.contains('view-close-btn')).toBe(true);
        const [simple, advanced] = group.querySelectorAll('button');
        expect(simple.textContent).toBe('text:common.viewSimple');
        expect(advanced.textContent).toBe('text:common.viewAdvanced');
        expect(simple.getAttribute('aria-pressed')).toBe('true');
        expect(advanced.getAttribute('aria-pressed')).toBe('false');
        expect(advanced.classList.contains('btn-secondary')).toBe(true);
        expect(group.getAttribute('aria-label')).toBe('text:common.viewModeLabel');
    });

    it('calls back with the mode clicked, and not for the one already on', () => {
        page();
        const onChange = vi.fn();
        const group = mountViewModeSwitch(
            document.querySelector('.settings-header'),
            SIMPLE,
            onChange,
        );
        const [simple, advanced] = group.querySelectorAll('button');
        simple.click();
        expect(onChange).not.toHaveBeenCalled();
        advanced.click();
        expect(onChange).toHaveBeenCalledWith(ADVANCED);
        expect(advanced.getAttribute('aria-pressed')).toBe('true');
    });

    it('is not shown on a TV', () => {
        page();
        platform.tv = true;
        expect(
            mountViewModeSwitch(document.querySelector('.settings-header'), SIMPLE, () => {}),
        ).toBe(null);
        expect(document.querySelector('.view-mode-switch')).toBeNull();
    });
});
