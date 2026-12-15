/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

// No locale is loaded in the TNR: render the key so the assertions can name it.
vi.mock('../js/i18n/i18n.js', () => ({
    t: (key, params) => (params ? key + ' ' + JSON.stringify(params) : key),
}));
vi.mock('../js/util/pairingCrypto.js', async (importOriginal) => ({
    ...(await importOriginal()),
    signBoothProof: vi.fn(async () => 'SIG'),
}));

import { BackendClient } from '../js/api/BackendClient.js';
import { signBoothProof } from '../js/util/pairingCrypto.js';
import {
    JoinedPeople,
    LEVELS,
    levelErrorText,
    levelWithin,
    readLevels,
} from '../js/ui/JoinedPeople.js';
import { StreamView } from '../js/ui/StreamView.js';

/**
 * In a booth with several devices on one stream (multi_session_enabled, issue
 * #68), whoever started the stream sets what the devices that join it may do:
 * a People button in their header, a window with the level of the next
 * devices and of each one already there, never above the server's limit.
 */

/** A BackendError as BackendClient throws it. */
function refusal(status, body) {
    const e = new Error(body.error);
    e.statusCode = status;
    e.responseBody = body;
    return e;
}

const LEVELS_ANSWER = {
    default_level: 'gamer',
    ceiling: 'gamer',
    seats: [
        { slot: 9, label: 'LAPTOP-SAM', level: 'viewer', streaming: true },
        { slot: 10, label: '', level: 'gamer', streaming: false },
    ],
};

function header() {
    const root = document.createElement('div');
    root.innerHTML = '<div class="stream-header"><button id="btn-stream-quit"></button></div>';
    return root;
}

const flush = () => new Promise((r) => setTimeout(r, 0));

describe("the levels' own rule", () => {
    it("is the server's: a level within the ceiling gives nothing it does not", () => {
        const within = {
            viewer: ['viewer'],
            gamer: ['viewer', 'gamer'],
            desktop: ['viewer', 'desktop'],
            full: ['viewer', 'gamer', 'desktop', 'full'],
        };
        for (const ceiling of LEVELS)
            for (const level of LEVELS)
                expect(levelWithin(level, ceiling)).toBe(within[ceiling].includes(level));
        // A ceiling that is not one of the four is a viewer's.
        expect(levelWithin('viewer', 'nonsense')).toBe(true);
        expect(levelWithin('gamer', 'nonsense')).toBe(false);
        expect(levelWithin('owner', 'full')).toBe(false);
    });

    it('reads the answer field by field, and nothing else', () => {
        expect(readLevels(null)).toEqual({ defaultLevel: 'viewer', ceiling: 'viewer', seats: [] });
        const read = readLevels({
            default_level: 'root',
            ceiling: 'desktop',
            seats: [
                { slot: 9, label: 'A', level: 'full', token: 'x' },
                { slot: '10', label: 'B', level: 'gamer' },
                { slot: 11, label: 7, level: 'god', plain_http: 'yes' },
                { slot: 12, label: 'TV', level: 'gamer', plain_http: true },
                null,
            ],
        });
        expect(read).toEqual({
            defaultLevel: 'desktop',
            ceiling: 'desktop',
            seats: [
                { slot: 9, label: 'A', level: 'full', plainHttp: false },
                { slot: 11, label: '', level: 'viewer', plainHttp: false },
                { slot: 12, label: 'TV', level: 'gamer', plainHttp: true },
            ],
        });
    });

    it('says a refused key apart from any other refusal', () => {
        for (const error of ['pairing_key_required', 'owner_proof_required', 'owner_proof_refused'])
            expect(levelErrorText(refusal(403, { error }))).toBe('multiSession.peopleNeedsPairing');
        for (const error of ['above_ceiling', 'not_owner', 'no_stream', 'not_found'])
            expect(levelErrorText(refusal(400, { error }))).toBe('multiSession.peopleRefused');
        expect(levelErrorText(new Error('offline'))).toBe('multiSession.peopleRefused');
    });
});

describe('the requests', () => {
    afterEach(() => vi.restoreAllMocks());

    it("read the host's own route", async () => {
        const get = vi.spyOn(BackendClient, 'get').mockResolvedValue(LEVELS_ANSWER);
        await BackendClient.joinedLevels('host A');
        expect(get).toHaveBeenCalledWith('/api/hosts/host%20A/joined');
    });

    it("sign each level with this browser's key, for the level action only", async () => {
        const post = vi
            .spyOn(BackendClient, 'post')
            .mockImplementation(async (path) =>
                path === '/api/share/owner-proof' ? { nonce: 'N', host_id: 'HID' } : LEVELS_ANSWER,
            );
        await BackendClient.setJoinedLevel('host-A', 'gamer');
        expect(signBoothProof).toHaveBeenLastCalledWith('HID', 'N', 'joined_level', 'host-A');
        expect(post).toHaveBeenLastCalledWith('/api/hosts/host-A/joined/level', {
            level: 'gamer',
            owner_proof: { nonce: 'N', sig: 'SIG' },
        });
        await BackendClient.setJoinedLevel('host-A', 'viewer', 9);
        expect(post).toHaveBeenLastCalledWith('/api/hosts/host-A/joined/9/level', {
            level: 'viewer',
            owner_proof: { nonce: 'N', sig: 'SIG' },
        });
        // A slot that is not a number never makes a path.
        await BackendClient.setJoinedLevel('host-A', 'viewer', /** @type {any} */ ('9/x'));
        expect(post).toHaveBeenLastCalledWith('/api/hosts/host-A/joined/level', expect.anything());
    });

    it('send no proof where the browser has none', async () => {
        const post = vi
            .spyOn(BackendClient, 'post')
            .mockImplementation(async (path) =>
                path === '/api/share/owner-proof' ? {} : LEVELS_ANSWER,
            );
        await BackendClient.setJoinedLevel('host-A', 'full', 10);
        expect(post).toHaveBeenLastCalledWith('/api/hosts/host-A/joined/10/level', {
            level: 'full',
        });
    });
});

describe('the People button and its window', () => {
    let people;
    afterEach(() => {
        if (people) people.destroy();
        people = null;
        document.body.innerHTML = '';
        vi.restoreAllMocks();
    });

    async function mounted(answer = LEVELS_ANSWER) {
        vi.spyOn(BackendClient, 'joinedLevels').mockResolvedValue(answer);
        const root = header();
        document.body.append(root);
        const head = /** @type {HTMLElement} */ (root.querySelector('.stream-header'));
        people = new JoinedPeople(head, root.querySelector('#btn-stream-quit'), 'host-A');
        expect(await people.mount()).toBe(true);
        return head;
    }

    it('is not there when the server has no such window for this browser', async () => {
        for (const status of [404, 403]) {
            vi.spyOn(BackendClient, 'joinedLevels').mockRejectedValue(
                refusal(status, { error: 'not_found' }),
            );
            const root = header();
            const p = new JoinedPeople(
                /** @type {HTMLElement} */ (root.querySelector('.stream-header')),
                null,
                'host-A',
            );
            expect(await p.mount()).toBe(false);
            expect(root.querySelector('.stream-people')).toBeNull();
        }
    });

    it('counts the devices that joined, before Stop', async () => {
        const head = await mounted();
        const btn = /** @type {HTMLElement} */ (head.querySelector('.stream-people'));
        expect(btn.nextElementSibling?.id).toBe('btn-stream-quit');
        expect(btn.querySelector('.stream-presence-count')?.textContent).toBe('2');
        expect(btn.getAttribute('aria-label')).toBe('multiSession.peopleTitle');
    });

    it('shows each level, those above the limit greyed, and names as text', async () => {
        const head = await mounted({
            ...LEVELS_ANSWER,
            seats: [{ slot: 9, label: '<img src=x onerror=alert(1)>', level: 'viewer' }],
        });
        /** @type {HTMLElement} */ (head.querySelector('.stream-people')).click();
        const win = /** @type {HTMLElement} */ (document.querySelector('.ms-people-overlay'));
        expect(win).not.toBeNull();
        expect(win.querySelector('img')).toBeNull();
        const rows = win.querySelectorAll('.ms-people-row');
        expect(rows).toHaveLength(2);
        expect(rows[1].querySelector('.ms-people-name')?.textContent).toBe(
            '<img src=x onerror=alert(1)>',
        );
        const next = /** @type {HTMLSelectElement} */ (rows[0].querySelector('select'));
        expect(next.value).toBe('gamer');
        const disabled = [...next.options].filter((o) => o.disabled).map((o) => o.value);
        expect(disabled).toEqual(['desktop', 'full']);
    });

    it('names a device the server gave no name to as the board does', async () => {
        const head = await mounted();
        /** @type {HTMLElement} */ (head.querySelector('.stream-people')).click();
        const names = [...document.querySelectorAll('.ms-people-list .ms-people-name')].map(
            (e) => e.textContent,
        );
        expect(names).toEqual(['LAPTOP-SAM', 'sharing.playerN {"n":2}']);
    });

    it('says when nobody joined yet', async () => {
        const head = await mounted({ ...LEVELS_ANSWER, seats: [] });
        expect(head.querySelector('.stream-presence-count')?.textContent).toBe('');
        /** @type {HTMLElement} */ (head.querySelector('.stream-people')).click();
        expect(document.querySelector('.ms-people-none')?.textContent).toBe(
            'multiSession.peopleNone',
        );
    });

    it('sends the level picked, for one device or for the next ones', async () => {
        const head = await mounted();
        const set = vi.spyOn(BackendClient, 'setJoinedLevel').mockResolvedValue({
            ...LEVELS_ANSWER,
            seats: [{ slot: 9, label: 'LAPTOP-SAM', level: 'gamer' }],
        });
        /** @type {HTMLElement} */ (head.querySelector('.stream-people')).click();
        const seat = /** @type {HTMLSelectElement} */ (
            document.querySelector('.ms-people-row[data-slot="9"] select')
        );
        seat.value = 'gamer';
        seat.dispatchEvent(new Event('change'));
        await flush();
        expect(set).toHaveBeenLastCalledWith('host-A', 'gamer', 9);
        // What the server answered is what is shown.
        expect(document.querySelectorAll('.ms-people-list .ms-people-row')).toHaveLength(1);
        expect(head.querySelector('.stream-presence-count')?.textContent).toBe('1');

        const next = /** @type {HTMLSelectElement} */ (
            document.querySelector('.ms-people-next select')
        );
        next.value = 'viewer';
        next.dispatchEvent(new Event('change'));
        await flush();
        expect(set).toHaveBeenLastCalledWith('host-A', 'viewer', null);
    });

    it('says a refusal, then shows what the server holds', async () => {
        const head = await mounted();
        vi.spyOn(BackendClient, 'setJoinedLevel').mockRejectedValue(
            refusal(403, { error: 'owner_proof_refused' }),
        );
        /** @type {HTMLElement} */ (head.querySelector('.stream-people')).click();
        const seat = /** @type {HTMLSelectElement} */ (
            document.querySelector('.ms-people-row[data-slot="9"] select')
        );
        seat.value = 'gamer';
        seat.dispatchEvent(new Event('change'));
        await flush();
        expect(document.querySelector('.ms-people .ms-join-msg')?.textContent).toBe(
            'multiSession.peopleNeedsPairing',
        );
        expect(
            /** @type {HTMLSelectElement} */ (
                document.querySelector('.ms-people-row[data-slot="9"] select')
            ).value,
        ).toBe('viewer');
    });

    it('closes on Escape, and leaves nothing behind', async () => {
        const head = await mounted();
        /** @type {HTMLElement} */ (head.querySelector('.stream-people')).click();
        document.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape' }));
        expect(document.querySelector('.ms-people-overlay')).toBeNull();
        /** @type {HTMLElement} */ (head.querySelector('.stream-people')).click();
        people.destroy();
        people = null;
        expect(document.querySelector('.ms-people-overlay')).toBeNull();
        expect(head.querySelector('.stream-people')).toBeNull();
    });

    it("keeps the game's keys out of the window", async () => {
        const head = await mounted();
        /** @type {HTMLElement} */ (head.querySelector('.stream-people')).click();
        const closeBtn = document.querySelector('.ms-people-close');
        expect(StreamView.isLocalKeyboardTarget(closeBtn)).toBe(true);
    });
});

describe('who gets the People button', () => {
    const saved = {};
    beforeEach(() => {
        saved.adminLocked = BackendClient.adminLocked;
        saved.multiSession = BackendClient.multiSession;
        vi.spyOn(BackendClient, 'joinedLevels').mockResolvedValue(LEVELS_ANSWER);
    });
    afterEach(() => {
        BackendClient.adminLocked = saved.adminLocked;
        BackendClient.multiSession = saved.multiSession;
        vi.restoreAllMocks();
    });

    function view(playerMode = false) {
        return {
            _playerMode: playerMode,
            _plainHttp: false,
            _joinedPeople: null,
            _rootEl: header(),
            host: { uuid: 'host-A' },
            _positionGamingOverlay: vi.fn(),
        };
    }
    const mount = (v) => StreamView.prototype._mountJoinedPeople.call(v);

    it("the stream's owner, in a booth where devices may join", async () => {
        BackendClient.adminLocked = true;
        BackendClient.multiSession = true;
        const v = view();
        mount(v);
        await flush();
        expect(v._joinedPeople).not.toBeNull();
        expect(v._rootEl.querySelector('.stream-people')).not.toBeNull();
        // The People button on the bar: the mark is fitted again beside it.
        expect(v._positionGamingOverlay).toHaveBeenCalledTimes(1);
        v._joinedPeople.destroy();
    });

    it('nobody outside a booth, without multi-session, or on a joined device', async () => {
        for (const [adminLocked, multiSession, playerMode] of [
            [false, true, false],
            [true, false, false],
            [true, true, true],
        ]) {
            BackendClient.adminLocked = adminLocked;
            BackendClient.multiSession = multiSession;
            const v = view(playerMode);
            mount(v);
            await flush();
            expect(v._joinedPeople).toBeNull();
            expect(v._rootEl.querySelector('.stream-people')).toBeNull();
        }
        expect(BackendClient.joinedLevels).not.toHaveBeenCalled();
    });
});
