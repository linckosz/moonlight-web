/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
/*
 * The Internet-access agreement is shown on four surfaces built from four
 * different toolchains — an Inno Setup script, an Objective-C installer pane, a
 * POSIX shell one-liner and this catalogue — so it cannot live in one module the
 * way PrivacyNotice.js does for the statistics notice. It is copied by hand
 * instead, and it has already drifted: for months the wizard promised a DNS
 * record the installer no longer created, and the admin toggle described the
 * introduction server in the future tense after the line had shipped.
 *
 * What is recorded as consent is the text that was on screen, so a surface that
 * drifts records an agreement to something else. These tests pin the two
 * relations that make the copies one text: the installer and the wizard say the
 * same words, and the wizard and the admin toggle — which open differently, one
 * describing a capability and the other the act of enabling it — end on the same
 * sentences, the ones that name who learns what.
 */
import { describe, it, expect } from 'vitest';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';

const HERE = dirname(fileURLToPath(import.meta.url));
const REPO = join(HERE, '..', '..');
const LANGS = ['en', 'fr', 'zh', 'ja', 'pt', 'ru', 'de'];

const ISS = readFileSync(join(REPO, 'backend', 'installer', 'moonlightweb.iss'), 'utf8');

function locale(lang) {
    return JSON.parse(readFileSync(join(REPO, 'frontend', 'locales', `${lang}.json`), 'utf8'));
}

// One CustomMessages line, minus its "<lang>.<key>=" prefix. Inno writes them
// one per line, so the value ends at the newline.
function customMessage(lang, key) {
    const line = ISS.split(/\r?\n/).find((l) => l.startsWith(`${lang}.${key}=`));
    if (!line) throw new Error(`missing CustomMessage ${lang}.${key}`);
    return line.slice(`${lang}.${key}=`.length);
}

// Longest suffix two strings have in common, trimmed to start on a word.
function commonSuffix(a, b) {
    let n = 0;
    while (n < a.length && n < b.length && a[a.length - 1 - n] === b[b.length - 1 - n]) n += 1;
    return a.slice(a.length - n);
}

describe('Internet consent text', () => {
    it.each(LANGS)('installer and setup wizard say the same thing (%s)', (lang) => {
        // %n is Inno's line break; the catalogue runs the same sentences on.
        const fromIss = customMessage(lang, 'InternetPageBody').replace(/%n%n|%n/g, ' ');
        expect(locale(lang).setup.internetBody).toBe(fromIss);
    });

    it.each(LANGS)('setup and admin end on the same disclosure (%s)', (lang) => {
        const l = locale(lang);
        const shared = commonSuffix(l.setup.internetBody, l.admin.internetInfo1);
        // The tail has to be the disclosure itself, not just a shared full stop.
        expect(shared).toContain('STUN');
        expect(shared).toMatch(/\b80\b/);
        expect(shared.length).toBeGreaterThan(120);
    });

    it.each(LANGS)('no surface still promises a retired mechanism (%s)', (lang) => {
        const l = locale(lang);
        for (const text of [
            l.setup.internetBody,
            l.admin.internetInfo1,
            customMessage(lang, 'InternetPageBody'),
        ]) {
            // The DNS record and the per-instance certificate are gone from
            // every client, so no surface may still promise them.
            expect(text).not.toMatch(/future update|future mise à jour|未来的更新/);
            expect(text).not.toMatch(/PowerDNS/);
        }
    });

    it('both installer buttons are translated everywhere', () => {
        for (const lang of LANGS) {
            expect(customMessage(lang, 'InternetBtnSkip')).toBeTruthy();
            expect(customMessage(lang, 'InternetBtnAccept')).toBeTruthy();
            expect(locale(lang).setup.internetSkip).toBeTruthy();
            expect(locale(lang).setup.internetAccept).toBeTruthy();
        }
    });
});

// The macOS installer pane and the Linux install script are English only and
// cannot be checked word for word against the catalogue: the pane is shorter,
// to fit its window, and the script wraps for a terminal. What they can share
// is every fact about the ports and the parties, so these phrases are pinned in
// all three, and a change to the ports has to touch them together.
describe('Internet consent on the macOS pane and the Linux script', () => {
    // The pane's body, with its string literals joined back into one text.
    function macBody() {
        const src = readFileSync(
            join(REPO, 'backend', 'installer', 'macos', 'plugin', 'MWCommon.h'),
            'utf8',
        );
        const start = src.indexOf('MWInternetConsentBody(void)');
        const end = src.indexOf('}', start);
        if (start < 0 || end < 0) throw new Error('MWInternetConsentBody not found');
        return [...src.slice(start, end).matchAll(/@"([^"]*)"/g)].map((m) => m[1]).join('');
    }

    // The script's question, with its `say` lines joined back into one text.
    function shellPrompt() {
        const src = readFileSync(join(REPO, 'website', 'install.sh'), 'utf8');
        const start = src.indexOf('ask_internet() {');
        const end = src.indexOf('Skip decides nothing', start);
        if (start < 0 || end < 0) throw new Error('ask_internet prompt not found');
        return [...src.slice(start, end).matchAll(/say " {2}([^"$]+)"/g)]
            .map((m) => m[1].trim())
            .join(' ');
    }

    const SURFACES = {
        'macOS pane': macBody,
        'install.sh': shellPrompt,
        'admin page': () => locale('en').admin.internetInfo1,
    };

    const FACTS = ['every stream shares', 'TCP 443', 'port 80 stays closed', 'Google, Cloudflare'];

    it.each(Object.keys(SURFACES))('%s names the ports and the parties', (name) => {
        const text = SURFACES[name]();
        for (const phrase of FACTS) expect(text).toContain(phrase);
    });

    it.each(Object.keys(SURFACES))('%s no longer describes one port per session', (name) => {
        const text = SURFACES[name]();
        expect(text).not.toMatch(/single port|per session|80\/443/);
    });
});
