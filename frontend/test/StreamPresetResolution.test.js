/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The resolution rules of the Performance and Balanced presets (Bruno,
 * 11/11/2026): what each asks of a native host for a given screen, network
 * and host shape, and what it asks of a host that cannot say its size. The
 * worked examples of the preset plan (§2.3) are the cases below; a native
 * host then fits its display in the box, never upscaled, and raises a frame
 * of another shape to the floor (frameForDisplay, test_selector.cpp).
 */
import { describe, it, expect } from 'vitest';
import {
    AUTO_RAISED_MAX_HEIGHT,
    BALANCED_MAX_RATIO,
    PERFORMANCE_MAX_HEIGHT_INTERNET,
    PERFORMANCE_MAX_HEIGHT_LAN,
    balancedRatio,
    bitrateReference,
    fitPixelBudget,
    isAutoMode,
    presetBox,
    presetFixedHeight,
    readResolutionChoice,
    resolveStreamSize,
    virtualDisplaySize,
} from '../js/util/StreamResolution.js';

const s1080 = { width: 1920, height: 1080 };
const s1200 = { width: 1920, height: 1200 };
const s1440 = { width: 2560, height: 1440 };
const s1600 = { width: 2560, height: 1600 };
const s2160 = { width: 3840, height: 2160 };

const native = (mode, ctx) => resolveStreamSize({ mode }, { nativeHost: true, ...ctx });

describe('the presets’ modes', () => {
    it('are stored and read like any other mode', () => {
        expect(readResolutionChoice({ stream_resolution: 'auto-perf' }).mode).toBe('auto-perf');
        expect(readResolutionChoice({ stream_resolution: 'auto-balanced' }).mode).toBe(
            'auto-balanced',
        );
    });

    it('leave the size to us, as Auto does', () => {
        expect(isAutoMode('auto')).toBe(true);
        expect(isAutoMode('auto-perf')).toBe(true);
        expect(isAutoMode('auto-balanced')).toBe(true);
        for (const named of ['device', 'custom', 'fixed', undefined])
            expect(isAutoMode(named)).toBe(false);
    });

    it('hold Balanced’s ratio between 1 and 4/3', () => {
        expect(balancedRatio(true)).toBe(1.25);
        expect(balancedRatio(false)).toBe(1.25);
        expect(balancedRatio(true, 1.5)).toBe(BALANCED_MAX_RATIO);
        expect(balancedRatio(true, 0.8)).toBe(1);
        expect(balancedRatio(false, 1.2)).toBe(1.2);
    });
});

describe('Performance on a native host', () => {
    it('stops at 1080 lines on the LAN, 768 over the Internet, at the host’s shape', () => {
        const lan = native('auto-perf', { device: s1440, lan: true });
        expect(lan).toMatchObject({ height: 1080, aspect: '1920:1080', fitBox: true });
        expect(lan.allowUpscale).toBe(false);
        expect(lan.minHeight).toBe(1080);
        const away = native('auto-perf', { device: s1440, lan: false });
        expect(away).toMatchObject({ height: 768, aspect: '1366:768', minHeight: 768 });
        expect(PERFORMANCE_MAX_HEIGHT_LAN).toBe(1080);
        expect(PERFORMANCE_MAX_HEIGHT_INTERNET).toBe(768);
    });

    it('is this screen when it is smaller, and 720 lines on a TV', () => {
        const small = native('auto-perf', { device: { width: 1366, height: 768 }, lan: true });
        expect(small).toMatchObject({ height: 768, minHeight: 768 });
        const tv = native('auto-perf', { device: s1080, lan: true, tv: true });
        expect(tv).toMatchObject({ height: 720, aspect: '1280:720', minHeight: 720 });
    });

    it('keeps 1080 lines of a 16:9 host on a 16:10 screen', () => {
        // The box is the host's shape, not the screen's: 1920x1080, not 1728x1080.
        expect(native('auto-perf', { device: s1200, lan: true })).toMatchObject({
            height: 1080,
            aspect: '1920:1080',
            minHeight: 1080,
        });
    });

    it('asks a phone for 1080 lines of its 1440-line box', () => {
        expect(native('auto-perf', { device: s1440, touch: true, lan: true })).toMatchObject({
            height: 1080,
            minHeight: 1080,
            followsScreen: false,
        });
    });
});

describe('Balanced on a native host', () => {
    it('divides a 1440p screen by its ratio: 2048x1152, floor 1080', () => {
        expect(native('auto-balanced', { device: s1440, lan: true })).toMatchObject({
            height: 1152,
            aspect: '2048:1152',
            fitBox: true,
            allowUpscale: false,
            followsScreen: true,
            minHeight: 1080,
        });
        // A 16:10 screen shows a 16:9 host 2560x1440: the same frame.
        expect(native('auto-balanced', { device: s1600, lan: true })).toMatchObject({
            height: 1152,
            aspect: '2048:1152',
        });
    });

    it('never goes under 1080 lines: a 1080p screen streams 1080p', () => {
        expect(native('auto-balanced', { device: s1080 })).toMatchObject({
            height: 1080,
            aspect: '1920:1080',
            minHeight: 1080,
        });
        expect(native('auto-balanced', { device: s1200 })).toMatchObject({
            height: 1080,
            aspect: '1920:1080',
        });
    });

    it('streams a smaller screen at its own size', () => {
        expect(native('auto-balanced', { device: { width: 1366, height: 768 } })).toMatchObject({
            height: 768,
            minHeight: 768,
        });
    });

    it('stays under Auto’s ceiling on a 4K screen until a higher one is learned', () => {
        // Under the first ceiling, Balanced and Quality ask the same 1440p.
        expect(native('auto-balanced', { device: s2160 })).toMatchObject({
            height: 1440,
            aspect: '2560:1440',
            minHeight: 1080,
        });
        expect(
            native('auto-balanced', { device: s2160, autoMaxHeight: AUTO_RAISED_MAX_HEIGHT }),
        ).toMatchObject({ height: 1728, aspect: '3072:1728', minHeight: 1080 });
    });

    it('works at the host’s remembered shape', () => {
        // An ultrawide host on a 1440p screen shows 2560x1072: under the
        // floor already, so as it is.
        expect(native('auto-balanced', { device: s1440, hostAspect: '3440:1440' })).toMatchObject({
            height: 1072,
            aspect: '2560:1072',
            minHeight: 1072,
        });
    });

    it('takes another ratio when one is given, never past 4/3', () => {
        expect(native('auto-balanced', { device: s1440, ratio: 1.2 }).height).toBe(1200);
        expect(native('auto-balanced', { device: s1440, ratio: 2 }).height).toBe(1080);
        expect(
            native('auto-balanced', {
                device: s2160,
                autoMaxHeight: AUTO_RAISED_MAX_HEIGHT,
                ratio: 2,
            }).height,
        ).toBe(1616);
    });

    it('asks a phone for its 1440-line box divided: 2048x1152', () => {
        expect(native('auto-balanced', { device: s1440, touch: true })).toMatchObject({
            height: 1152,
            aspect: '2048:1152',
            followsScreen: false,
        });
    });

    it('stops at 720 lines on a TV', () => {
        expect(native('auto-balanced', { device: s1080, tv: true })).toMatchObject({
            height: 720,
            minHeight: 720,
        });
    });
});

describe('the presets on a host that cannot say its size', () => {
    const sunshine = (mode, ctx) => resolveStreamSize({ mode }, { nativeHost: false, ...ctx });

    it('ask a height, the width left to the Auto ratio, no floor', () => {
        const perfLan = sunshine('auto-perf', { device: s1440, lan: true });
        expect(perfLan).toMatchObject({ height: 1080, aspect: null, fitBox: false });
        expect(perfLan.minHeight).toBeUndefined();
        expect(sunshine('auto-perf', { device: s1440, lan: false }).height).toBe(768);
        expect(sunshine('auto-balanced', { device: s2160, lan: true }).height).toBe(1080);
        expect(sunshine('auto-perf', { device: s1080, lan: true, tv: true }).height).toBe(720);
        expect(presetFixedHeight('auto-balanced', true, true)).toBe(720);
    });

    it('fall back to that height on a native host when this screen is unknown', () => {
        expect(native('auto-perf', { device: null, lan: false }).height).toBe(768);
        expect(native('auto-balanced', { device: null }).height).toBe(1080);
    });
});

describe('the presets on "MoonlightWeb Virtual Display"', () => {
    it('make the display at the size the rule streams, at this screen’s shape', () => {
        const vd = (mode, device, rule) =>
            resolveStreamSize(
                { mode },
                { nativeHost: true, virtualDisplay: true, device, ...rule },
            );
        expect(vd('auto-balanced', s1440, { lan: true })).toMatchObject({
            height: 1152,
            aspect: '2048:1152',
            matchDisplay: true,
        });
        expect(vd('auto-balanced', s1600, { lan: true })).toMatchObject({
            height: 1280,
            aspect: '2048:1280',
        });
        expect(vd('auto-perf', s1440, { lan: false })).toMatchObject({
            height: 768,
            aspect: '1366:768',
        });
        expect(
            virtualDisplaySize({ mode: 'auto-perf' }, s1200, false, undefined, { lan: true }),
        ).toEqual({
            width: 1728,
            height: 1080,
        });
    });
});

describe('the presets’ bitrate reference and pixel budget', () => {
    it('counts what the rule asks of a 16:9 host', () => {
        expect(
            bitrateReference({ mode: 'auto-balanced' }, s1440, false, false, undefined, {
                lan: true,
            }),
        ).toEqual({ height: 1152, aspect: '2048:1152' });
        expect(
            bitrateReference({ mode: 'auto-perf' }, s1440, false, false, undefined, { lan: false }),
        ).toEqual({ height: 768, aspect: '1366:768' });
        expect(bitrateReference({ mode: 'auto-perf' }, null, false, false, undefined, {})).toEqual({
            height: 768,
            aspect: '16:9',
        });
    });

    it('lets the budget cut Balanced down to 1080 lines, never under', () => {
        const box = native('auto-balanced', {
            device: s2160,
            autoMaxHeight: AUTO_RAISED_MAX_HEIGHT,
        });
        const fit = fitPixelBudget(box, 120, {
            device: s2160,
            clientFps: 120,
            resolutionNamed: !isAutoMode('auto-balanced'),
        });
        expect(fit.capped).toBe(true);
        expect(fit.size.height).toBe(1080);
        expect(fit.size.minHeight).toBe(1080);
    });

    it('works on whole presetBox answers', () => {
        expect(presetBox('auto-balanced', { screen: null })).toBeNull();
        expect(presetBox('auto-perf', { screen: s1440, lan: true })).toEqual({
            width: 1920,
            height: 1080,
            minHeight: 1080,
        });
    });
});
