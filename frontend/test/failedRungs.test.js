/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, expect, it } from 'vitest';
import { MAX_FAILED_RUNGS, noteFailedRung } from '../js/stream/FailedRungs.js';

describe('noteFailedRung', () => {
    it('notes a rung with its whole milliseconds', () => {
        expect(noteFailedRung([], 'webrtc-dc-udp', 8000.4)).toEqual([
            { rung: 'webrtc-dc-udp', ms: 8000 },
        ]);
    });

    it('keeps a rung once, at its last time', () => {
        let list = noteFailedRung([], 'webrtc-dc-udp', 100);
        list = noteFailedRung(list, 'webrtc-dc-tcp', 200);
        list = noteFailedRung(list, 'webrtc-dc-udp', 300);
        expect(list).toEqual([
            { rung: 'webrtc-dc-tcp', ms: 200 },
            { rung: 'webrtc-dc-udp', ms: 300 },
        ]);
    });

    it('lets the oldest go past the most the host reads', () => {
        let list = [];
        for (let i = 0; i < MAX_FAILED_RUNGS + 2; i++) list = noteFailedRung(list, 'r' + i, i);
        expect(list).toHaveLength(MAX_FAILED_RUNGS);
        expect(list[0].rung).toBe('r2');
    });

    it('ignores what is no rung, and a time that is no time', () => {
        const list = [{ rung: 'wss', ms: 1 }];
        expect(noteFailedRung(list, undefined, 5)).toBe(list);
        expect(noteFailedRung(list, '', 5)).toBe(list);
        expect(noteFailedRung([], 'wss', NaN)).toEqual([{ rung: 'wss', ms: 0 }]);
        expect(noteFailedRung([], 'wss', -4)).toEqual([{ rung: 'wss', ms: 0 }]);
    });

    it('does not change the list it is given', () => {
        const list = [{ rung: 'wss', ms: 1 }];
        noteFailedRung(list, 'webrtc-dc-udp', 2);
        expect(list).toEqual([{ rung: 'wss', ms: 1 }]);
    });
});
