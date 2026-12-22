/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, afterEach } from 'vitest';
import { saveLiveChoice, withLiveChoice } from '../js/util/liveSettingsStore.js';
import { migratePreset } from '../js/util/StreamPreset.js';

/** Settings chosen while a stream plays, kept for the next ones. */

afterEach(() => {
    vi.restoreAllMocks();
    localStorage.clear();
});

/** What the next launch reads of them. */
const next = (stored, choice) => migratePreset(withLiveChoice(stored, choice));

describe('withLiveChoice', () => {
    it('survives the preset it was made under, which holds its own values', () => {
        const s = next({ stream_preset: 'balanced' }, { height: 1440, fps: 120, mbps: 50 });
        expect(s).toMatchObject({
            stream_preset: 'custom',
            stream_resolution: 'fixed',
            stream_height: 1440,
            stream_fps: 120,
            stream_bitrate_auto: false,
            stream_bitrate: 50000,
        });
    });

    it('changes only what was chosen: the rest of a preset stays, Auto included', () => {
        for (const stream_preset of ['performance', 'balanced', 'quality']) {
            const was = migratePreset({ stream_preset });
            const s = next({ stream_preset }, { mbps: 30 });
            expect(s.stream_resolution).toBe('auto');
            expect(s.stream_fps).toBe(0);
            expect(s.video_codec).toBe('auto');
            expect(s.video_enhancement).toBe(was.video_enhancement);
        }
    });

    it('keeps a resolution named before', () => {
        const stored = { stream_preset: 'custom', stream_resolution: 'fixed', stream_height: 720 };
        expect(next(stored, { fps: 30 })).toMatchObject({
            stream_resolution: 'fixed',
            stream_height: 720,
            stream_fps: 30,
        });
    });

    it('goes back to Auto', () => {
        const stored = withLiveChoice({}, { height: 720, fps: 30, mbps: 10, codec: 'av1' });
        expect(
            next(stored, { height: 'auto', fps: 'auto', mbps: 'auto', codec: 'auto' }),
        ).toMatchObject({
            stream_resolution: 'auto',
            stream_fps: 0,
            stream_bitrate_auto: true,
            video_codec: 'auto',
        });
    });

    it('drops what would have the next launch ask another codec', () => {
        const stored = { hdr_enabled: true, chroma_444_enabled: true };
        const flags = (codec) => {
            const s = next(stored, { codec });
            return [s.video_codec, s.hdr_enabled, s.chroma_444_enabled];
        };
        expect(flags('h264')).toEqual(['h264', false, false]);
        expect(flags('av1')).toEqual(['av1', true, false]);
        expect(flags('hevc')).toEqual(['hevc', true, true]);
    });
});

describe('saveLiveChoice', () => {
    it('writes over nothing stored, and leaves unreadable settings to Settings', () => {
        saveLiveChoice({ fps: 60 });
        expect(JSON.parse(localStorage.getItem('mw-streaming-settings')).stream_fps).toBe(60);
        vi.spyOn(console, 'warn').mockImplementation(() => {});
        localStorage.setItem('mw-streaming-settings', '{broken');
        saveLiveChoice({ fps: 30 });
        expect(localStorage.getItem('mw-streaming-settings')).toBe('{broken');
        saveLiveChoice({ fps: 30 }, null);
    });
});
