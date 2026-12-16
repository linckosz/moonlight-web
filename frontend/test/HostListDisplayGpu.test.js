/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The GPU under a native host's display cards (01/11/2026: DualRTX has two
 * GPUs of one name, and nothing said which screen was on which). Pinned down:
 * the line names the GPU, numbered between namesakes, and only where the host
 * sent one. Where the card offers a choice, every viewer gets the list — a
 * physical display's GPUs that encode it, the virtual display's GPUs by name,
 * "Auto" first — whose pick stays in this browser, per host and card, and is
 * never sent to the host from the list; a pick the card no longer offers
 * reads as Auto. While a stream runs on that screen, the list says its GPU
 * and cannot be changed. Every name reaches the page as text.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';

vi.mock('../js/api/BackendClient.js', () => ({
    BackendClient: {
        adminLocked: false,
        getAppList: vi.fn(),
        post: vi.fn(),
    },
}));
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key, p = {}) => {
        if (key === 'apps.gpuNumbered') return `${p.name} · n° ${p.n}`;
        if (key === 'apps.gpuAutoNamed') return `Auto (${p.name})`;
        if (key === 'apps.gpuRunning') return `Streaming on ${p.name}`;
        return key;
    },
}));
vi.mock('../js/ui/Toast.js', () => ({ Toast: { error: vi.fn(), info: vi.fn() } }));

import { HostListView } from '../js/ui/HostListView.js';
import { App } from '../js/models/App.js';
import { BackendClient } from '../js/api/BackendClient.js';
import { _resetOffers, pickToSend, storedPick, storePick } from '../js/util/encodeGpuPick.js';

const UUID = 'moonlightweb-native-host';
const RTX = 'NVIDIA GeForce RTX 5060 Ti';
const AMD = 'AMD Radeon(TM) Graphics';

const display = (extra = {}) => ({
    id: 1,
    name: 'Display 1',
    boxArt: false,
    device: { os: 'windows', display: 'external', model: 'M27Q', key: 'k1', ...extra },
});

const virtualDisplay = (extra = {}) => ({
    id: 1000,
    name: 'MoonlightWeb Virtual Display',
    boxArt: false,
    device: {
        os: 'windows',
        display: 'virtual',
        model: 'MoonlightWeb Virtual Display',
        key: 'moonlightweb-virtual-display',
        owned: true,
        gpuChoice: { options: [RTX, AMD], auto: null },
        ...extra,
    },
});

const encoders = [
    { name: RTX, number: 1 },
    { name: RTX, number: 2 },
    { name: AMD, number: 1 },
];
const physical = (extra = {}) =>
    display({
        gpu: RTX,
        gpuNumber: 1,
        gpuChoice: { options: encoders, auto: { name: RTX, number: 1 } },
        ...extra,
    });

describe('the GPU under a native display card', () => {
    let view;
    let container;

    beforeEach(() => {
        vi.clearAllMocks();
        BackendClient.adminLocked = false;
        localStorage.clear();
        _resetOffers();
        document.body.innerHTML = '<div id="root"></div>';
        container = document.getElementById('root');
        view = new HostListView(container);
    });

    afterEach(() => {
        if (view) view.destroy();
        view = null;
        localStorage.clear();
        _resetOffers();
    });

    /** The grid of one native host, as _paintApps draws it. */
    function paint(apps) {
        container.innerHTML = `<div class="host-card" data-uuid="${UUID}"><div class="host-apps"></div></div>`;
        const cont = container.querySelector('.host-apps');
        view._paintApps(cont, { apps: apps.map((a) => new App(a, UUID)) }, UUID);
        return cont;
    }

    function choose(select, value) {
        select.value = value;
        select.dispatchEvent(new Event('change', { bubbles: true }));
    }

    it('names the GPU, with its number between two of one name', () => {
        const cont = paint([
            display({ gpu: RTX, gpuNumber: 2 }),
            { ...display({ gpu: AMD, key: 'k2' }), id: 2, name: 'Display 2' },
        ]);
        const lines = [...cont.querySelectorAll('.app-card-gpu')].map((l) => l.textContent);
        expect(lines).toEqual([`RTX 5060 Ti · n° 2`, 'Radeon Graphics']);
    });

    it('keeps the full name in the tooltip', () => {
        const cont = paint([display({ gpu: RTX, gpuNumber: 2 })]);
        expect(cont.querySelector('.app-card-gpu').title).toBe(`${RTX} · n° 2`);
    });

    it('keeps full two different names that would read the same', () => {
        const other = 'NVIDIA RTX 5060 Ti';
        const cont = paint([
            display({ gpu: RTX }),
            { ...display({ gpu: other, key: 'k2' }), id: 2, name: 'Display 2' },
        ]);
        const lines = [...cont.querySelectorAll('.app-card-gpu')].map((l) => l.textContent);
        expect(lines).toEqual([RTX, other]);
    });

    it('says nothing on a PC with one GPU', () => {
        const cont = paint([display()]);
        expect(cont.querySelector('.app-card-gpu')).toBe(null);
    });

    it('offers every viewer the GPUs that encode a display, Auto first, naming its GPU', () => {
        // Not an administrator, and a booth: the list all the same.
        view.canAdminister = false;
        BackendClient.adminLocked = true;
        const select = paint([physical()]).querySelector('.app-card-gpu-select--encode');
        expect([...select.options].map((o) => o.value)).toEqual([
            '',
            `1:${RTX}`,
            `2:${RTX}`,
            `1:${AMD}`,
        ]);
        expect(select.value).toBe('');
        expect(select.disabled).toBe(false);
        expect([...select.options].map((o) => o.textContent)).toEqual([
            'Auto (RTX 5060 Ti · n° 1)',
            'RTX 5060 Ti · n° 1',
            'RTX 5060 Ti · n° 2',
            'Radeon Graphics',
        ]);
        expect(select.getAttribute('aria-label')).toBe('apps.encodeGpuAria');
        expect(select.closest('label').title).toBe(`${RTX} · n° 1
apps.gpuChoiceHint`);
    });

    it('says plain Auto where Auto names no GPU', () => {
        const select = paint([
            physical({ gpuChoice: { options: encoders, auto: null } }),
        ]).querySelector('select');
        expect(select.options[0].textContent).toBe('apps.gpuAuto');
    });

    it("offers the virtual display's GPUs by name, Auto first", () => {
        const select = paint([virtualDisplay()]).querySelector('.app-card-gpu-select');
        expect(select.classList.contains('app-card-gpu-select--encode')).toBe(false);
        expect([...select.options].map((o) => o.value)).toEqual(['', RTX, AMD]);
        expect([...select.options].map((o) => o.textContent)).toEqual([
            'apps.gpuAuto',
            'RTX 5060 Ti',
            'Radeon Graphics',
        ]);
        expect(select.getAttribute('aria-label')).toBe('apps.gpuChoiceAria');
    });

    it('keeps a pick in this browser, per card, and sends nothing to the host', () => {
        let select = paint([physical()]).querySelector('select');
        choose(select, `2:${RTX}`);
        expect(storedPick(UUID, 1)).toEqual({ name: RTX, number: 2 });
        expect(storedPick(UUID, 1000)).toBe(null);
        expect(BackendClient.post).not.toHaveBeenCalled();
        expect(BackendClient.getAppList).not.toHaveBeenCalled();
        expect(select.closest('label').title).toBe(`${RTX} · n° 2
apps.gpuChoiceHint`);
        // Drawn again: the pick shows, and a start of the card sends it.
        select = paint([physical()]).querySelector('select');
        expect(select.value).toBe(`2:${RTX}`);
        expect(pickToSend(UUID, 1)).toEqual({ name: RTX, number: 2 });
        // Back to Auto.
        choose(select, '');
        expect(storedPick(UUID, 1)).toBe(null);
        expect(pickToSend(UUID, 1)).toBe(null);
    });

    it("keeps the virtual display's pick by name", () => {
        const select = paint([virtualDisplay()]).querySelector('select');
        choose(select, AMD);
        expect(storedPick(UUID, 1000)).toEqual({ name: AMD });
        expect(paint([virtualDisplay()]).querySelector('select').value).toBe(AMD);
        expect(pickToSend(UUID, 1000)).toEqual({ name: AMD });
    });

    it('shows Auto, and sends nothing, for a pick the card no longer offers', () => {
        storePick(UUID, 1, { name: RTX, number: 3 });
        const select = paint([physical()]).querySelector('select');
        expect(select.value).toBe('');
        expect(pickToSend(UUID, 1)).toBe(null);
        // Kept, should the GPU come back.
        expect(storedPick(UUID, 1)).toEqual({ name: RTX, number: 3 });
    });

    it('says the GPU of the stream running on the screen, and cannot be changed', () => {
        storePick(UUID, 1, { name: AMD, number: 1 });
        const select = paint([physical({ encodeGpuNow: { name: RTX } })]).querySelector('select');
        expect(select.disabled).toBe(true);
        expect([...select.options].map((o) => o.textContent)).toEqual([
            'Streaming on RTX 5060 Ti',
        ]);
        expect(select.closest('label').title).toBe(`${RTX}
apps.gpuRunningHint`);
    });

    it('puts every GPU name in as text, never as markup', () => {
        const odd = '<img src=x onerror="window.__gpuHit=1">';
        const cont = paint([
            physical({
                gpuChoice: { options: [{ name: odd, number: 1 }, ...encoders], auto: null },
            }),
        ]);
        expect(cont.querySelector('img[src="x"]')).toBe(null);
        const select = cont.querySelector('select');
        expect(select.options[1].textContent).toBe(odd);
        expect(window.__gpuHit).toBeUndefined();
        const running = paint([physical({ encodeGpuNow: { name: odd } })]);
        expect(running.querySelector('img[src="x"]')).toBe(null);
        expect(running.querySelector('select').options[0].textContent).toBe(
            `Streaming on ${odd}`,
        );
    });

    it('never stands a mixed list for either choice', () => {
        const odd = display({
            gpu: RTX,
            gpuChoice: { options: [{ name: RTX }, RTX], auto: null },
        });
        const cont = paint([odd]);
        expect(cont.querySelector('select')).toBe(null);
        expect(cont.querySelector('.app-card-gpu').textContent).toBe('RTX 5060 Ti');
    });

    it('never starts the stream from the list', () => {
        view.onLaunchApp = vi.fn();
        for (const app of [physical(), virtualDisplay()]) {
            const select = paint([app]).querySelector('select');
            select.click();
            select.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true }));
        }
        expect(view.onLaunchApp).not.toHaveBeenCalled();
    });
});
