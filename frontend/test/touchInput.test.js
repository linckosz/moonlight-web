/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Native touch (issue #70): the saved choice, and the fingers given to the host.
 */
import { describe, it, expect, beforeEach } from 'vitest';
import {
    MAX_CONTACTS,
    NativeTouches,
    launchTouchMode,
    savedTouchMode,
    touchModeOf,
    touchModesFor,
} from '../js/stream/TouchInput.js';

const at = (identifier, x, y, force) => ({ identifier, x, y, force });

describe('the saved touch input', () => {
    it('reads the list when there is one', () => {
        expect(touchModeOf({ touch_mode: 'native' })).toBe('native');
        expect(touchModeOf({ touch_mode: 'screen', touch_screen: false })).toBe('screen');
        expect(touchModeOf({ touch_mode: 'trackpad', touch_screen: true })).toBe('trackpad');
    });

    it('reads a save from before the list by its old box', () => {
        expect(touchModeOf({ touch_screen: true })).toBe('screen');
        expect(touchModeOf({ touch_screen: false })).toBe('trackpad');
        expect(touchModeOf({})).toBe('trackpad');
        expect(touchModeOf(null)).toBe('trackpad');
        expect(touchModeOf(undefined)).toBe('trackpad');
    });

    it('takes nothing it does not know for a choice', () => {
        expect(touchModeOf({ touch_mode: 'NATIVE', touch_screen: true })).toBe('screen');
        expect(touchModeOf({ touch_mode: 3 })).toBe('trackpad');
        expect(touchModeOf({ touch_mode: { toString: () => 'native' } })).toBe('trackpad');
    });
});

// Anything but a true flag is no debug mode.
const NOT_DEBUG = [false, undefined, null, 'true', 1, {}];

describe('native touch, in debug mode only', () => {
    it('is listed in debug mode only', () => {
        expect(touchModesFor(true)).toEqual(['trackpad', 'screen', 'native']);
        for (const debug of NOT_DEBUG) {
            expect(touchModesFor(debug), String(debug)).toEqual(['trackpad', 'screen']);
        }
    });

    it('plays a saved native touch as Touch Screen Mode outside debug mode', () => {
        expect(launchTouchMode({ touch_mode: 'native' }, true)).toBe('native');
        for (const debug of NOT_DEBUG) {
            expect(launchTouchMode({ touch_mode: 'native' }, debug), String(debug)).toBe('screen');
        }
    });

    it('plays the other choices as saved, in debug mode or not', () => {
        for (const debug of [true, false]) {
            expect(launchTouchMode({ touch_mode: 'screen' }, debug)).toBe('screen');
            expect(launchTouchMode({ touch_mode: 'trackpad' }, debug)).toBe('trackpad');
            expect(launchTouchMode({ touch_screen: true }, debug)).toBe('screen');
            expect(launchTouchMode({}, debug)).toBe('trackpad');
            expect(launchTouchMode(null, debug)).toBe('trackpad');
        }
    });

    it('saves the list as it is in debug mode', () => {
        expect(savedTouchMode('native', 'trackpad', true)).toBe('native');
        expect(savedTouchMode('screen', 'native', true)).toBe('screen');
        expect(savedTouchMode('trackpad', 'native', true)).toBe('trackpad');
    });

    it('outside debug mode, keeps a saved native touch while the list shows it as Touch Screen Mode', () => {
        for (const debug of NOT_DEBUG) {
            expect(savedTouchMode('screen', 'native', debug), String(debug)).toBe('native');
        }
    });

    it('outside debug mode, never saves native touch from the list', () => {
        for (const debug of NOT_DEBUG) {
            for (const saved of ['trackpad', 'screen', 'native']) {
                expect(savedTouchMode('native', saved, debug), `${debug} ${saved}`).toBe('screen');
            }
        }
    });

    it('outside debug mode, saves any other choice from the list', () => {
        for (const saved of ['trackpad', 'screen', 'native']) {
            expect(savedTouchMode('trackpad', saved, false)).toBe('trackpad');
        }
        expect(savedTouchMode('screen', 'trackpad', false)).toBe('screen');
        expect(savedTouchMode('screen', 'screen', false)).toBe('screen');
        expect(savedTouchMode('bogus', 'native', false)).toBe('trackpad');
    });
});

describe('the fingers given to the host', () => {
    let sent;
    let fingers;

    beforeEach(() => {
        sent = [];
        fingers = new NativeTouches((m) => sent.push(m));
    });

    it('numbers each finger with the smallest number free, from down to up', () => {
        fingers.down([at(41, 0.1, 0.2), at(42, 0.5, 0.5)]);
        expect(sent).toEqual([
            {
                type: 'touch',
                event: 'down',
                points: [
                    { id: 0, x: 0.1, y: 0.2 },
                    { id: 1, x: 0.5, y: 0.5 },
                ],
            },
        ]);
        expect(fingers.anyDown).toBe(true);
        fingers.up([at(41, 0.1, 0.2)]);
        expect(sent[1]).toEqual({
            type: 'touch',
            event: 'up',
            points: [{ id: 0, x: 0.1, y: 0.2 }],
        });
        // Its number is free again; finger 42 keeps its own.
        fingers.down([at(43, 0.3, 0.3)]);
        expect(sent[2].points[0].id).toBe(0);
        fingers.move([at(42, 0.6, 0.5)]);
        expect(sent[3]).toEqual({
            type: 'touch',
            event: 'move',
            points: [{ id: 1, x: 0.6, y: 0.5 }],
        });
    });

    it('sends a pressure only where the browser measured one', () => {
        fingers.down([at(1, 0.5, 0.5, 0), at(2, 0.5, 0.5, 0.42), at(3, 0.5, 0.5, 7)]);
        const [none, some, much] = sent[0].points;
        expect('p' in none).toBe(false);
        expect(some.p).toBe(0.42);
        expect(much.p).toBe(1);
        fingers.move([at(1, 0.5, 0.5, NaN)]);
        expect('p' in sent[1].points[0]).toBe(false);
    });

    it('rounds the place to what the host can use', () => {
        fingers.down([at(1, 1 / 3, 2 / 3)]);
        expect(sent[0].points[0]).toEqual({ id: 0, x: 0.33333, y: 0.66667 });
    });

    it('ignores an eleventh finger until it lifts', () => {
        const ten = Array.from({ length: MAX_CONTACTS }, (_, i) => at(100 + i, 0.5, 0.5));
        fingers.down(ten);
        expect(sent[0].points.map((p) => p.id)).toEqual([0, 1, 2, 3, 4, 5, 6, 7, 8, 9]);
        fingers.down([at(200, 0.5, 0.5)]);
        expect(sent.length).toBe(1);
        expect(fingers.owns(200)).toBe(true);
        fingers.move([at(200, 0.6, 0.5)]);
        // A number freed meanwhile is not handed to it: it stays ignored.
        fingers.up([at(100, 0.5, 0.5)]);
        fingers.move([at(200, 0.7, 0.5)]);
        expect(sent.length).toBe(2);
        fingers.up([at(200, 0.7, 0.5)]);
        expect(sent.length).toBe(2);
        expect(fingers.owns(200)).toBe(false);
    });

    it('ignores a finger put down over the bars, and keeps one that slides off at the edge', () => {
        fingers.down([at(1, -0.01, 0.5), at(2, 0.5, 1.2), at(3, NaN, 0.5)]);
        expect(sent).toEqual([]);
        expect(fingers.owns(1) && fingers.owns(2) && fingers.owns(3)).toBe(true);
        fingers.down([at(4, 0.9, 0.5)]);
        fingers.move([at(4, 1.4, -0.2)]);
        expect(sent[1].points[0]).toEqual({ id: 0, x: 1, y: 0 });
        fingers.up([at(4, 1.4, -0.2)]);
        expect(sent[2].points[0]).toEqual({ id: 0, x: 1, y: 0 });
    });

    it('cancels by number alone', () => {
        fingers.down([at(1, 0.5, 0.5), at(2, 0.4, 0.4)]);
        fingers.cancel([at(2)]);
        expect(sent[1]).toEqual({ type: 'touch', event: 'cancel', points: [{ id: 1 }] });
        expect(fingers.owns(2)).toBe(false);
        fingers.cancel([at(9)]);
        expect(sent.length).toBe(2);
    });

    it('cancels everything at once, and the fingers stay ignored until they lift', () => {
        fingers.down([at(1, 0.5, 0.5), at(2, 0.4, 0.4)]);
        fingers.cancelAll();
        expect(sent[1]).toEqual({ type: 'touch', event: 'cancel', points: [{ id: 0 }, { id: 1 }] });
        expect(fingers.anyDown).toBe(false);
        // Nothing comes back under them: no move, no up, no second cancel.
        fingers.move([at(1, 0.6, 0.5)]);
        fingers.up([at(2, 0.4, 0.4)]);
        fingers.cancelAll();
        expect(sent.length).toBe(2);
        expect(fingers.owns(1)).toBe(true);
        expect(fingers.owns(2)).toBe(false);
        fingers.up([at(1, 0.6, 0.5)]);
        expect(fingers.owns(1)).toBe(false);
        // A new finger is a new contact.
        fingers.down([at(1, 0.2, 0.2)]);
        expect(sent[2]).toMatchObject({ event: 'down', points: [{ id: 0 }] });
    });

    it('sends nothing for a finger it does not hold', () => {
        fingers.move([at(5, 0.5, 0.5)]);
        fingers.up([at(5, 0.5, 0.5)]);
        fingers.cancel([at(5)]);
        fingers.cancelAll();
        expect(sent).toEqual([]);
    });

    it('takes a down repeated for a finger it holds for nothing new', () => {
        fingers.down([at(1, 0.5, 0.5)]);
        fingers.down([at(1, 0.6, 0.5)]);
        expect(sent.length).toBe(1);
    });

    it('never sends more than ten points, nor a number past nine', () => {
        const many = Array.from({ length: 30 }, (_, i) => at(i, 0.5, 0.5));
        fingers.down(many);
        fingers.move(many);
        fingers.up(many);
        for (const m of sent) {
            expect(m.points.length).toBeLessThanOrEqual(MAX_CONTACTS);
            for (const p of m.points) expect(p.id).toBeLessThan(MAX_CONTACTS);
        }
    });
});
