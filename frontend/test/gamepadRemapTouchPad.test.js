/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The on-screen controller in a guest's controller dialog, and what they chose
 * kept for their next visit.
 */
import { describe, it, expect, beforeEach, afterEach, vi } from 'vitest';
import { GamepadRemapDialog, padPickerKind } from '../js/ui/GamepadRemapDialog.js';
import { guestTouchPadMode, rememberGuestTouchPadMode } from '../js/ui/PlayerJoinView.js';

const realPad = (index, id) => ({
    index,
    id,
    mapping: 'standard',
    connected: true,
    buttons: Array.from({ length: 17 }, () => ({ pressed: false, value: 0 })),
    axes: [0, 0, 0, 0],
});

describe('the on-screen controller in the controller dialog', () => {
    let pads;
    let dialog;

    const open = (touchPad, onPadChange = vi.fn()) => {
        dialog = new GamepadRemapDialog({ padKey: null, mode: 'test', touchPad, onPadChange });
        dialog.open();
        return onPadChange;
    };
    const picker = () =>
        document.querySelector('.gamepad-remap-pad select:not(.gamepad-remap-kind-select)');
    const pick = (value) => {
        picker().value = value;
        picker().dispatchEvent(new Event('change'));
    };

    beforeEach(() => {
        pads = [];
        Object.defineProperty(navigator, 'getGamepads', {
            value: () => pads,
            configurable: true,
            writable: true,
        });
        vi.stubGlobal('requestAnimationFrame', () => 1);
        vi.stubGlobal('cancelAnimationFrame', vi.fn());
        vi.stubGlobal(
            'fetch',
            vi.fn(async () => ({ ok: false, json: async () => ({}) })),
        );
    });
    afterEach(() => {
        if (dialog) dialog.close();
        document.body.innerHTML = '';
        vi.unstubAllGlobals();
    });

    const touchButton = () => document.querySelector('.gamepad-remap-pad .gamepad-remap-touch');

    it('is a button with no real pad, so a phone picks it in one tap', () => {
        const onPick = vi.fn();
        open({ label: 'On screen', active: false, onPick });
        expect(picker()).toBeNull();
        expect(touchButton().textContent).toBe('On screen');
        touchButton().click();
        expect(onPick).toHaveBeenCalledTimes(1);
        expect(dialog.isOpen).toBe(false);
    });

    it('becomes a button when the only real pad is unplugged', () => {
        const onPick = vi.fn();
        const touchPad = { label: 'On screen', active: false, onPick };
        pads = [
            realPad(0, 'Xbox Wireless Controller (STANDARD GAMEPAD Vendor: 045e Product: 02fd)'),
        ];
        open(touchPad);
        expect(picker().options.length).toBe(2);
        pads = [];
        dialog._syncPads();
        expect(picker()).toBeNull();
        touchButton().click();
        expect(onPick).toHaveBeenCalledTimes(1);
        expect(touchPad.active).toBe(true);
        expect(dialog.isOpen).toBe(false);
    });

    it('is shown by name while in use with no real pad', () => {
        open({ label: 'On screen', active: true, onPick: vi.fn() });
        expect(picker()).toBeNull();
        expect(touchButton()).toBeNull();
        expect(document.querySelector('.gamepad-remap-pad .gamepad-remap-name').textContent).toBe(
            'On screen',
        );
    });

    it('comes first, before the real pads', () => {
        pads = [
            realPad(0, 'Xbox Wireless Controller (STANDARD GAMEPAD Vendor: 045e Product: 02fd)'),
        ];
        open({ label: 'On screen', active: false, onPick: vi.fn() });
        expect(picker().options.length).toBe(2);
        expect(picker().options[0].textContent).toBe('On screen');
    });

    it('stays selected while in use: a pad lying there does not take over', () => {
        pads = [
            realPad(0, 'Xbox Wireless Controller (STANDARD GAMEPAD Vendor: 045e Product: 02fd)'),
        ];
        const onPadChange = open({ label: 'On screen', active: true, onPick: vi.fn() });
        expect(picker().value).toBe('touch-pad');
        expect(onPadChange).not.toHaveBeenCalled();
        expect(dialog._selectedPad()).toBeNull();
    });

    it('calls back and closes when picked', () => {
        const onPick = vi.fn();
        pads = [
            realPad(0, 'Xbox Wireless Controller (STANDARD GAMEPAD Vendor: 045e Product: 02fd)'),
        ];
        const onPadChange = open({ label: 'On screen', active: false, onPick });
        onPadChange.mockClear();
        pick('touch-pad');
        expect(onPick).toHaveBeenCalledTimes(1);
        expect(onPadChange).not.toHaveBeenCalled();
        expect(dialog.isOpen).toBe(false);
    });

    it('gives way to a real pad when one is picked', () => {
        const onPick = vi.fn();
        pads = [
            realPad(0, 'Xbox Wireless Controller (STANDARD GAMEPAD Vendor: 045e Product: 02fd)'),
        ];
        const onPadChange = open({ label: 'On screen', active: true, onPick });
        const real = picker().options[1].value;
        pick(real);
        expect(onPadChange).toHaveBeenCalledWith(real);
        expect(onPick).not.toHaveBeenCalled();
        expect(dialog._selectedPad()).toBe(pads[0]);
    });

    it('changes nothing for whoever is not offered it', () => {
        pads = [
            realPad(0, 'Xbox Wireless Controller (STANDARD GAMEPAD Vendor: 045e Product: 02fd)'),
        ];
        open(null);
        expect(picker()).toBeNull();
    });
});

describe('how the dialog offers its devices', () => {
    it('offers nothing with no device', () => {
        expect(padPickerKind(0, false, false)).toBe('none');
    });
    it('lists them when there is a choice', () => {
        expect(padPickerKind(2, false, false)).toBe('select');
        expect(padPickerKind(1, true, false)).toBe('select');
        expect(padPickerKind(1, true, true)).toBe('select');
    });
    it('names a single real pad', () => {
        expect(padPickerKind(1, false, false)).toBe('name');
    });
    it('names the on-screen controller alone in use', () => {
        expect(padPickerKind(0, true, true)).toBe('touchName');
    });
    it('makes the on-screen controller alone and unused a button', () => {
        expect(padPickerKind(0, true, false)).toBe('touchButton');
    });
});

describe("a guest's choice", () => {
    beforeEach(() => localStorage.clear());
    afterEach(() => localStorage.clear());

    it('starts at auto, and is kept next to the rest of their preferences', () => {
        expect(guestTouchPadMode()).toBe('auto');
        localStorage.setItem('mw_player_prefs', JSON.stringify({ padKey: 'name:x' }));
        rememberGuestTouchPadMode('always');
        expect(guestTouchPadMode()).toBe('always');
        const saved = JSON.parse(localStorage.getItem('mw_player_prefs'));
        expect(saved.padKey).toBe('name:x');
        rememberGuestTouchPadMode('auto');
        expect(guestTouchPadMode()).toBe('auto');
    });

    it('survives a storage it cannot read', () => {
        localStorage.setItem('mw_player_prefs', '{not json');
        expect(guestTouchPadMode()).toBe('auto');
    });
});
