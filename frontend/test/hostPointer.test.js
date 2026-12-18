/*
 * MoonlightWeb - TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 - see repository LICENSE.
 */
import { describe, it, expect } from 'vitest';
import { HostPointer, hostPointerWanted } from '../js/stream/HostPointer.js';
import { StreamView } from '../js/ui/StreamView.js';

/**
 * The host's pointer drawn where the host has it: for a page whose mouse is
 * captured on a shared feed (the feed's picture never carries the pointer),
 * and for a page without the mouse on the host, which keeps its own arrow too.
 */
describe('HostPointer', () => {
    it('is wanted with the mouse captured, or without the mouse', () => {
        expect(hostPointerWanted({ pointerLocked: true, mouseAllowed: true })).toBe(true);
        expect(hostPointerWanted({ pointerLocked: false, mouseAllowed: false })).toBe(true);
        expect(hostPointerWanted({ pointerLocked: true, mouseAllowed: false })).toBe(true);
        expect(hostPointerWanted({ pointerLocked: false, mouseAllowed: true })).toBe(false);
        // Not told yet reads as having the mouse.
        expect(hostPointerWanted({ pointerLocked: false, mouseAllowed: undefined })).toBe(false);
    });

    it('draws only the reports sent for it, and only while wanted', () => {
        const p = new HostPointer();
        expect(p.noteReport({ x: 1, y: 2, visible: true, follow: true })).toBe(false);
        expect(p.pos).toBe(null);
        p.setWanted(true);
        // A touch screen's correction is not one to draw from.
        expect(p.noteReport({ x: 1, y: 2, visible: true })).toBe(false);
        expect(p.pos).toBe(null);
        expect(p.noteReport({ x: 10.5, y: 20, visible: true, follow: true })).toBe(true);
        expect(p.pos).toEqual({ x: 10.5, y: 20 });
        // Not a number: kept where it was.
        expect(p.noteReport({ x: 'a', y: 2, visible: true, follow: true })).toBe(false);
        expect(p.noteReport({ x: NaN, y: 2, visible: true, follow: true })).toBe(false);
        expect(p.pos).toEqual({ x: 10.5, y: 20 });
    });

    it('hides when the host hides it, and forgets it when no longer wanted', () => {
        const p = new HostPointer();
        p.setWanted(true);
        p.noteReport({ x: 5, y: 5, visible: true, follow: true });
        expect(p.noteReport({ x: 0, y: 0, visible: false, follow: true })).toBe(true);
        expect(p.pos).toBe(null);
        expect(p.noteReport({ x: 0, y: 0, visible: false, follow: true })).toBe(false);
        p.noteReport({ x: 7, y: 7, visible: true, follow: true });
        expect(p.setWanted(true)).toBe(false);
        expect(p.setWanted(false)).toBe(true);
        expect(p.pos).toBe(null);
        p.setWanted(true);
        p.noteReport({ x: 7, y: 7, visible: true, follow: true });
        p.reset();
        expect(p.pos).toBe(null);
        expect(p.wanted).toBe(true);
    });
});

describe('StreamView: the host is told when the page draws its pointer', () => {
    function view({ pointerLocked = false, mouseAllowed = true } = {}) {
        const sent = [];
        const v = {
            pointerLocked,
            _mouseAllowed: mouseAllowed,
            _hostPointer: new HostPointer(),
            _hostPointerEl: null,
            _sentCursorFollow: null,
            _hostCursorPng: null,
            _hostPointerImg: null,
            _sendToHost: (msg) => sent.push(msg),
            _placeHostPointer: StreamView.prototype._placeHostPointer,
            _hostPointerShapeChanged: StreamView.prototype._hostPointerShapeChanged,
        };
        const sync = () => StreamView.prototype._syncHostPointer.call(v);
        return { v, sent, sync };
    }

    it('says it once, then only when it changes', () => {
        const { v, sent, sync } = view();
        sync();
        expect(sent).toEqual([{ type: 'cursorfollow', on: false }]);
        sync();
        expect(sent.length).toBe(1);
        // The mouse captured: the page draws it.
        v.pointerLocked = true;
        sync();
        expect(sent[1]).toEqual({ type: 'cursorfollow', on: true });
        expect(v._hostPointer.wanted).toBe(true);
        // Released: it stops, and forgets where it was.
        v._hostPointer.noteReport({ x: 1, y: 1, visible: true, follow: true });
        v.pointerLocked = false;
        sync();
        expect(sent[2]).toEqual({ type: 'cursorfollow', on: false });
        expect(v._hostPointer.pos).toBe(null);
    });

    it('draws it for a viewer without the mouse, mouse captured or not', () => {
        const { v, sent, sync } = view({ mouseAllowed: false });
        sync();
        expect(sent).toEqual([{ type: 'cursorfollow', on: true }]);
        // The owner gives the mouse: the arrow is the viewer's again.
        v._mouseAllowed = true;
        sync();
        expect(sent[1]).toEqual({ type: 'cursorfollow', on: false });
    });

    it('says it again on a new link', () => {
        const { v, sent, sync } = view({ pointerLocked: true });
        sync();
        v._sentCursorFollow = null;
        sync();
        expect(sent).toEqual([
            { type: 'cursorfollow', on: true },
            { type: 'cursorfollow', on: true },
        ]);
    });
});
