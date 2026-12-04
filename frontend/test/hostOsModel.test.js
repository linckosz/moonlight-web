/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The host's OS, from /api/hosts to the stream. The server sends it as
 * `hostOs`; the host list turns each entry into a Host, and that Host is what
 * the stream is given. A Host that dropped the field left every host of
 * unknown OS: Cmd ↔ Ctrl never swapped, and the desktop switch, the lone
 * Windows key and the pinch all took every host for Windows.
 */
import { describe, it, expect } from 'vitest';
import { Host } from '../js/models/Host.js';
import { StreamView } from '../js/ui/StreamView.js';
import { swapApplies } from '../js/util/ShortcutSwap.js';

/** A /api/hosts entry as the server writes it (NvComputer::toJson). */
function apiHost(hostOs, extra = {}) {
    return {
        uuid: 'a1b2c3',
        name: 'DESK',
        state: 'online',
        pairState: 'paired',
        reachable: true,
        backendType: 'native',
        hostOs,
        ...extra,
    };
}

describe('the host OS on the Host model', () => {
    it('keeps what the server sends', () => {
        expect(new Host(apiHost('windows')).hostOs).toBe('windows');
        expect(new Host(apiHost('linux')).hostOs).toBe('linux');
        expect(new Host(apiHost('macos')).hostOs).toBe('macos');
        expect(new Host(apiHost('unknown')).hostOs).toBe('unknown');
    });

    it('is empty when the server sent nothing', () => {
        const data = apiHost(undefined);
        delete data.hostOs;
        expect(new Host(data).hostOs).toBe('');
    });

    it('swaps Cmd and Ctrl from a Mac on a Windows host from the list', () => {
        const host = new Host(apiHost('windows'));
        expect(swapApplies(true, true, host.hostOs)).toBe(true);
        expect(swapApplies(true, false, host.hostOs)).toBe(false);
    });

    it('swaps them from a PC on a Mac host from the list', () => {
        const host = new Host(apiHost('macos'));
        expect(swapApplies(true, false, host.hostOs)).toBe(true);
        expect(swapApplies(true, true, host.hostOs)).toBe(false);
    });

    it('swaps nothing on a host of unknown OS', () => {
        expect(swapApplies(true, true, new Host(apiHost('unknown')).hostOs)).toBe(false);
    });

    it('tells the stream a Mac host has no Start menu on Cmd alone', () => {
        expect(StreamView.metaAloneOpensStart(new Host(apiHost('macos')))).toBe(false);
        expect(StreamView.metaAloneOpensStart(new Host(apiHost('windows')))).toBe(true);
        expect(StreamView.metaAloneOpensStart(new Host(apiHost('linux')))).toBe(true);
    });
});
