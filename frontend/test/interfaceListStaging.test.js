/*
 * MoonlightWeb — the lists of a CI staging build (scripts/interface-list.mjs
 * staging), as deploy/powerdns/deploy-stg-list.sh has production build them.
 */
import { describe, it, expect, vi, afterEach } from 'vitest';
import { mkdtempSync, readdirSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { execFileSync } from 'node:child_process';

import { buildList, staging } from '../../scripts/interface-list.mjs';

const head = execFileSync('git', ['rev-parse', 'HEAD']).toString().trim();
const base = `0.5.1.g${head.slice(0, 3)}`;
let out;

afterEach(() => {
    if (out) rmSync(out, { recursive: true, force: true });
    out = null;
    vi.restoreAllMocks();
});

describe('the lists of a staging build', () => {
    it('are two, one per stamping, each built under its own name', () => {
        vi.spyOn(console, 'log').mockImplementation(() => {});
        out = mkdtempSync(join(tmpdir(), 'mw-stg-'));
        expect(staging(base, head, out)).toBe(0);
        expect(readdirSync(out).sort()).toEqual([`${base}-stg.json`, `${base}.stg.json`].sort());
        for (const version of [`${base}-stg`, `${base}.stg`]) {
            const text = readFileSync(join(out, `${version}.json`), 'utf8');
            expect(text).toBe(buildList(version, head));
            expect(JSON.parse(text).version).toBe(version);
        }
        // index.html carries the name: the two lists differ there.
        const dash = JSON.parse(readFileSync(join(out, `${base}-stg.json`), 'utf8'));
        const dot = JSON.parse(readFileSync(join(out, `${base}.stg.json`), 'utf8'));
        expect(dash.files['/index.html']).not.toBe(dot.files['/index.html']);
    });

    it('refuse a short sha, a name not cut from it, and a missing folder', () => {
        vi.spyOn(console, 'error').mockImplementation(() => {});
        out = mkdtempSync(join(tmpdir(), 'mw-stg-'));
        const other = head[0] === 'f' ? 'e' : 'f';
        expect(staging(base, head.slice(0, 12), out)).toBe(2);
        expect(staging(`0.5.1.g${other}${head.slice(1, 3)}`, head, out)).toBe(2);
        expect(staging(`${base}-stg`, head, out)).toBe(2);
        expect(staging(base.toUpperCase(), head, out)).toBe(2);
        expect(staging(base, head, join(out, 'missing'))).toBe(2);
        expect(staging(base, 'f'.repeat(40), out)).toBe(2);
        expect(readdirSync(out)).toEqual([]);
    });
});
