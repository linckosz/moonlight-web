/**
 * Simple and Advanced on the Settings and Admin pages.
 *
 * Simple hides the settings most people never touch; Advanced shows the page
 * as it always was. Nothing is moved or restyled: each page lists its
 * advanced rows, they get a `data-mw-adv` attribute after the page is drawn,
 * and one CSS rule hides them while the page root holds `mw-simple`. A
 * section left with nothing to show is hidden with its title.
 *
 * The choice is this browser's, one per page. Simple until it is changed. A
 * TV is always Simple and shows no switch: its remote has enough to walk
 * through as it is.
 */

import { t } from '../i18n/i18n.js';
import { IS_TV } from '../util/BrowserDetect.js';

export const SIMPLE = 'simple';
export const ADVANCED = 'advanced';

/** A section whose rows are all advanced is hidden with its title in Simple. */
export const HIDE_EMPTY_SECTIONS = true;

const STORAGE_PREFIX = 'mw_view_mode_';
const ADV_ATTR = 'data-mw-adv';
const SIMPLE_CLASS = 'mw-simple';

/** The page's mode: what this browser chose for it, Simple by default. */
export function readViewMode(page) {
    if (IS_TV) return SIMPLE;
    try {
        return localStorage.getItem(STORAGE_PREFIX + page) === ADVANCED ? ADVANCED : SIMPLE;
    } catch {
        return SIMPLE;
    }
}

export function writeViewMode(page, mode) {
    try {
        localStorage.setItem(STORAGE_PREFIX + page, mode === ADVANCED ? ADVANCED : SIMPLE);
    } catch {
        // Private window or blocked storage: the choice lasts until the page closes.
    }
}

/**
 * Marks the page's advanced rows and sets its mode.
 *
 * @param {Element} root the page root (.settings-view, .admin-view)
 * @param {string} mode SIMPLE or ADVANCED
 * @param {Array<{sel?: string, find?: (root: Element) => Element | null, up?: string}>} rows
 *   each advanced row: `sel` (or `find`, for a row no selector names) finds an
 *   element in it, and `up` (when given) climbs to the row to hide. A row is
 *   hidden in Simple whatever it is set to.
 */
export function applyViewMode(root, mode, rows) {
    if (!root) return;
    for (const row of rows) {
        const found = row.find ? row.find(root) : root.querySelector(row.sel);
        const el = found && row.up ? found.closest(row.up) : found;
        if (el) el.setAttribute(ADV_ATTR, '');
    }
    if (HIDE_EMPTY_SECTIONS) {
        for (const section of root.querySelectorAll('.settings-section')) {
            if (section.hasAttribute(ADV_ATTR) && section.dataset.mwAdvAuto !== '1') continue;
            const rest = [...section.children].filter(
                (c) =>
                    !c.matches('.settings-section-title, .settings-section-desc') &&
                    !c.classList.contains('u-hidden'),
            );
            const empty = rest.length > 0 && rest.every((c) => c.hasAttribute(ADV_ATTR));
            if (empty) {
                section.setAttribute(ADV_ATTR, '');
                section.dataset.mwAdvAuto = '1';
            } else if (section.dataset.mwAdvAuto === '1') {
                section.removeAttribute(ADV_ATTR);
                delete section.dataset.mwAdvAuto;
            }
        }
    }
    root.classList.toggle(SIMPLE_CLASS, mode !== ADVANCED);
}

/**
 * The two buttons, put in the page's header before its close button. None on
 * a TV.
 *
 * @param {Element} header the page's header (.settings-header, .admin-header)
 * @param {string} mode the page's mode
 * @param {(mode: string) => void} onChange called with the mode clicked
 */
export function mountViewModeSwitch(header, mode, onChange) {
    if (!header || IS_TV) return null;
    const group = document.createElement('div');
    group.className = 'view-mode-switch';
    group.setAttribute('role', 'group');
    group.setAttribute('aria-label', t('common.viewModeLabel'));
    for (const [value, key] of [
        [SIMPLE, 'common.viewSimple'],
        [ADVANCED, 'common.viewAdvanced'],
    ]) {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.dataset.mode = value;
        btn.textContent = t(key);
        group.appendChild(btn);
    }
    const paint = (m) => {
        for (const btn of group.querySelectorAll('button')) {
            const on = btn.dataset.mode === m;
            btn.className = 'btn btn-small' + (on ? '' : ' btn-secondary');
            btn.setAttribute('aria-pressed', on ? 'true' : 'false');
        }
    };
    paint(mode);
    group.addEventListener('click', (e) => {
        const btn = /** @type {HTMLElement} */ (e.target).closest('button[data-mode]');
        if (!btn || btn.getAttribute('aria-pressed') === 'true') return;
        paint(btn.dataset.mode);
        onChange(btn.dataset.mode);
    });
    const close = header.querySelector('.view-close-btn');
    header.insertBefore(group, close);
    return group;
}

/** Whether Simple hides this element (itself or a row or section around it). */
export function hiddenBySimple(el) {
    if (!el) return false;
    const root = el.closest('.' + SIMPLE_CLASS);
    if (!root) return false;
    const adv = el.closest('[' + ADV_ATTR + ']');
    return !!adv && root.contains(adv);
}
