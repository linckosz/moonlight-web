/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * Where each stream has a PIN of its own (multi_session_pin_mode "stream",
 * issue #68): what the page signs, the window of whoever runs the stream, the
 * one of a device that only sees the PIN, the six-digit join window, and what
 * a device is told of its role. The PIN shows on a click, in that window only.
 */
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

vi.mock('../js/i18n/i18n.js', () => ({
    t: (key, params) => (params ? key + ' ' + JSON.stringify(params) : key),
    getLanguage: () => 'en',
    setLanguage: vi.fn(),
    AVAILABLE_LANGUAGES: [{ code: 'en', label: 'English' }],
}));
vi.mock('../js/util/pairingCrypto.js', async (importOriginal) => ({
    ...(await importOriginal()),
    signStreamProof: vi.fn(async () => 'SIG'),
    signShareOwnerProof: vi.fn(async () => 'BOARD'),
}));

import { MoonlightApp } from '../js/app.js';
import { BackendClient } from '../js/api/BackendClient.js';
import {
    signShareOwnerProof,
    signStreamProof,
    streamDigestInput,
} from '../js/util/pairingCrypto.js';
import { AdminView } from '../js/ui/AdminView.js';
import { JoinedPeople, readStream, streamErrorText } from '../js/ui/JoinedPeople.js';
import { showMultiSessionJoinDialog } from '../js/ui/MultiSessionJoinDialog.js';
import { joinErrorText, joinedEndToast, sentAwayBody } from '../js/ui/MultiSessionText.js';
import { StreamView } from '../js/ui/StreamView.js';
import { Toast } from '../js/ui/Toast.js';

const hex = (bytes) => Array.from(bytes, (b) => b.toString(16).padStart(2, '0')).join('');
const flush = () => new Promise((r) => setTimeout(r, 0));

function refusal(status, error) {
    return Object.assign(new Error(error), { statusCode: status, responseBody: { error } });
}

const ALL = {
    read_pin: true,
    new_pin: true,
    name_owner: true,
    remove: true,
    lower: true,
    give_link: true,
};
const NONE = Object.fromEntries(Object.keys(ALL).map((k) => [k, false]));

// Wider than a JSON number: numbers of streams and devices travel as strings.
let streamNo = 0;
const STREAM = () => `1844674407370955${String(1000 + streamNo)}`;
const SAM = {
    slot: 9,
    seat: '9007199254740993',
    label: 'LAPTOP-SAM',
    level: 'gamer',
    entry_level: 'full',
    highest_level: 'gamer',
    streaming: true,
    present: true,
    may_own: true,
};
/** The one who started the stream, as another owner of it is told. */
const STARTER = {
    slot: -1,
    seat: '9007199254740995',
    label: 'PC-A',
    level: 'full',
    streaming: true,
    present: true,
    starter: true,
    owner: true,
    may_own: true,
};

const holder = (over = {}) => ({
    booth: false,
    per_stream: true,
    rights: ALL,
    stream: STREAM(),
    generation: 3,
    pin_asked: true,
    ceiling: 'full',
    default_level: 'full',
    seats: [SAM],
    ...over,
});
const onlyOnIt = () => ({ booth: false, per_stream: true, rights: NONE });

const savedFlags = {};
beforeEach(() => {
    streamNo += 1; // each test, a stream of its own
    savedFlags.multiSession = BackendClient.multiSession;
    savedFlags.perStream = BackendClient.multiSessionPinPerStream;
    savedFlags.adminLocked = BackendClient.adminLocked;
    BackendClient.multiSession = true;
    BackendClient.multiSessionPinPerStream = true;
    BackendClient.adminLocked = false;
    vi.clearAllMocks();
});
afterEach(() => {
    BackendClient.multiSession = savedFlags.multiSession;
    BackendClient.multiSessionPinPerStream = savedFlags.perStream;
    BackendClient.adminLocked = savedFlags.adminLocked;
    document.body.innerHTML = '';
    vi.restoreAllMocks();
});

describe('the bytes a request on a stream is signed over', () => {
    // The same vectors are pinned in backend/tests/test_owner_proof.cpp.
    it('match the host’s, byte for byte', () => {
        const nonce = new Uint8Array([1, 2, 3]);
        expect(
            hex(
                streamDigestInput('H', nonce, {
                    action: 'stream_level',
                    value: 'viewer',
                    hostUuid: 'U',
                    stream: '7',
                    seat: '9',
                }),
            ),
        ).toBe(
            '000000114d572d42494e442d76317c73747265616d' +
                '0000000148' +
                '00000003010203' +
                '0000000c73747265616d5f6c6576656c' +
                '00000006766965776572' +
                '0000000155' +
                '0000000137' +
                '0000000139',
        );
        // Every field is there, an empty one too.
        expect(
            hex(
                streamDigestInput('H', nonce, {
                    action: 'stream_pin_read',
                    hostUuid: 'U',
                    stream: '7',
                }),
            ),
        ).toBe(
            '000000114d572d42494e442d76317c73747265616d' +
                '0000000148' +
                '00000003010203' +
                '0000000f73747265616d5f70696e5f72656164' +
                '00000000' +
                '0000000155' +
                '0000000137' +
                '00000000',
        );
    });
});

describe('the requests', () => {
    let post;
    const answering = (challenge) => {
        post = vi
            .spyOn(BackendClient, 'post')
            .mockImplementation(async (path) =>
                path === '/api/share/owner-proof' ? challenge : {},
            );
    };
    const CHALLENGE = { required: true, nonce: 'N', host_id: 'HID' };
    const PROOF = { nonce: 'N', sig: 'SIG' };
    const seat = { slot: 9, seat: '12' };

    it.each([
        [
            'reads the PIN',
            () => BackendClient.streamPin('host A', '7', 'read'),
            { action: 'stream_pin_read', hostUuid: 'host A', stream: '7' },
            '/api/hosts/host%20A/stream-pin',
            { action: 'read', stream: '7' },
        ],
        [
            'draws a new one',
            () => BackendClient.streamPin('host A', '7', 'new'),
            { action: 'stream_pin_new', hostUuid: 'host A', stream: '7' },
            '/api/hosts/host%20A/stream-pin',
            { action: 'new', stream: '7' },
        ],
        [
            'makes a device an owner',
            () => BackendClient.setStreamOwner('host A', '7', seat, true),
            { action: 'stream_owner_name', hostUuid: 'host A', stream: '7', seat: '12' },
            '/api/hosts/host%20A/stream-owner',
            { owner: true, stream: '7', seat: '12' },
        ],
        [
            'takes that back',
            () => BackendClient.setStreamOwner('host A', '7', seat, false),
            { action: 'stream_owner_withdraw', hostUuid: 'host A', stream: '7', seat: '12' },
            '/api/hosts/host%20A/stream-owner',
            { owner: false, stream: '7', seat: '12' },
        ],
        [
            "stops a device's stream",
            () => BackendClient.removeFromStream('host A', '7', seat),
            { action: 'stream_remove', hostUuid: 'host A', stream: '7', seat: '12' },
            '/api/hosts/host%20A/stream-stop',
            { stream: '7', seat: '12' },
        ],
        [
            "sets a device's level",
            () => BackendClient.setStreamLevel('host A', '7', 'viewer', seat),
            {
                action: 'stream_level',
                value: 'viewer',
                hostUuid: 'host A',
                stream: '7',
                seat: '12',
            },
            '/api/hosts/host%20A/joined/9/level',
            { level: 'viewer', stream: '7', seat: '12' },
        ],
        [
            'sets the level of the one who started the stream',
            () => BackendClient.setStreamLevel('host A', '7', 'viewer', { ...seat, slot: -1 }),
            {
                action: 'stream_level',
                value: 'viewer',
                hostUuid: 'host A',
                stream: '7',
                seat: '12',
            },
            '/api/hosts/host%20A/stream-level',
            { level: 'viewer', stream: '7', seat: '12' },
        ],
        [
            'sets the level of the next ones',
            () => BackendClient.setStreamLevel('host A', '7', 'gamer', null),
            {
                action: 'stream_level',
                value: 'gamer',
                hostUuid: 'host A',
                stream: '7',
                seat: '',
            },
            '/api/hosts/host%20A/joined/level',
            { level: 'gamer', stream: '7' },
        ],
    ])('%s, signed for that very thing', async (_what, call, act, path, body) => {
        answering(CHALLENGE);
        await call();
        expect(signStreamProof).toHaveBeenCalledWith('HID', 'N', act);
        expect(post).toHaveBeenLastCalledWith(path, { ...body, owner_proof: PROOF });
        // With no key, on the host's own PC, it goes without a proof.
        answering({ required: false });
        await call();
        expect(post).toHaveBeenLastCalledWith(path, body);
    });

    it('names the app it streams, when it knows it', async () => {
        const get = vi.spyOn(BackendClient, 'get').mockResolvedValue({});
        await BackendClient.joinedLevels('host A', 7);
        expect(get).toHaveBeenLastCalledWith('/api/hosts/host%20A/joined?app_id=7');
        await BackendClient.joinedLevels('host A');
        expect(get).toHaveBeenLastCalledWith('/api/hosts/host%20A/joined');
    });

    it("signs a link's lifetime and its end there, and only there", async () => {
        answering(CHALLENGE);
        const proof = { nonce: 'N', sig: 'BOARD' };
        await BackendClient.shareTtl(3, 3600);
        expect(signShareOwnerProof).toHaveBeenLastCalledWith('HID', 'N', 'ttl', 3);
        expect(post).toHaveBeenLastCalledWith('/api/share/slots/3/ttl', {
            ttl_secs: 3600,
            owner_proof: proof,
        });
        await BackendClient.shareDeactivate(3);
        expect(signShareOwnerProof).toHaveBeenLastCalledWith('HID', 'N', 'deactivate', 3);
        expect(post).toHaveBeenLastCalledWith('/api/share/slots/3/deactivate', {
            owner_proof: proof,
        });
        await BackendClient.shareDelete(3);
        expect(post).toHaveBeenLastCalledWith('/api/share/slots/3/deactivate', {
            forget: true,
            owner_proof: proof,
        });

        BackendClient.multiSessionPinPerStream = false;
        signShareOwnerProof.mockClear();
        await BackendClient.shareTtl(3, 3600);
        expect(post).toHaveBeenLastCalledWith('/api/share/slots/3/ttl', { ttl_secs: 3600 });
        await BackendClient.shareDeactivate(3);
        expect(post).toHaveBeenLastCalledWith('/api/share/slots/3/deactivate');
        expect(signShareOwnerProof).not.toHaveBeenCalled();
    });

    it('learns from the status which PIN there is', async () => {
        const get = vi.spyOn(BackendClient, 'get').mockResolvedValue({
            authenticated: true,
            multi_session: true,
            multi_session_pin_per_stream: true,
            multi_session_pin_required: true,
        });
        await BackendClient.getAuthStatus();
        expect(BackendClient.multiSessionPinPerStream).toBe(true);
        get.mockResolvedValue({ authenticated: true, multi_session: true });
        await BackendClient.getAuthStatus();
        expect(BackendClient.multiSessionPinPerStream).toBe(false);
    });
});

describe('what the server says of a stream', () => {
    it('is read field by field, its numbers as text', () => {
        const read = readStream(
            holder({
                seats: [
                    { ...SAM, owner: true },
                    STARTER,
                    { slot: 10, seat: 12, label: 'a number' },
                    { slot: 11, seat: '0', label: 'none' },
                    { slot: 12, seat: '13', this_pc: true, highest_level: 'root' },
                    null,
                ],
            }),
        );
        expect(read.stream).toBe(STREAM());
        expect(read.rights.giveLink).toBe(true);
        expect(
            read.seats.map((s) => [s.slot, s.seat, s.owner, s.mayOwn, s.starter, s.thisPc]),
        ).toEqual([
            [9, SAM.seat, true, true, false, false],
            [-1, STARTER.seat, true, true, true, false],
            [12, '13', false, false, false, true],
        ]);
        expect(read.seats.map((s) => s.highestLevel)).toEqual(['gamer', 'viewer', 'viewer']);
    });

    it('gives no right that is not a plain yes, nor any without a stream', () => {
        const vague = readStream(holder({ rights: { remove: 1, read_pin: 'true' } }));
        expect(Object.values(vague.rights)).not.toContain(true);
        for (const stream of [undefined, 7, '', '07', '7x'])
            expect(Object.values(readStream(holder({ stream })).rights)).not.toContain(true);
        expect(Object.values(readStream(null).rights)).not.toContain(true);
    });

    it('says a refused key apart', () => {
        for (const e of ['pairing_key_required', 'owner_proof_required', 'owner_proof_refused'])
            expect(streamErrorText(refusal(403, e), 'other')).toBe(
                'multiSession.streamNeedsPairing',
            );
        expect(streamErrorText(refusal(403, 'not_owner'), 'other')).toBe('other');
        expect(streamErrorText(new Error('offline'), 'other')).toBe('other');
    });
});

describe('the window of an owner of the stream', () => {
    let people;
    let head;
    let rights;
    let lines;
    let toast;

    beforeEach(() => {
        rights = [];
        lines = [];
        toast = vi.spyOn(Toast, 'info').mockImplementation(() => {});
        for (const level of ['log', 'info', 'warn', 'error', 'debug'])
            vi.spyOn(console, level).mockImplementation((...a) => lines.push(a));
    });
    afterEach(() => {
        if (people) people.destroy();
        people = null;
    });

    async function mounted(answer, opts = {}) {
        const look = vi.spyOn(BackendClient, 'joinedLevels');
        if (answer instanceof Error) look.mockRejectedValue(answer);
        else look.mockResolvedValue(answer);
        const root = document.createElement('div');
        root.innerHTML = '<div class="stream-header"><button id="quit"></button></div>';
        document.body.append(root);
        head = /** @type {HTMLElement} */ (root.querySelector('.stream-header'));
        people = new JoinedPeople(head, root.querySelector('#quit'), 'host-A', {
            onRights: (r) => rights.push(r),
            ...opts,
        });
        return people.mount();
    }
    const then = async (answer) => {
        if (answer instanceof Error) BackendClient.joinedLevels.mockRejectedValue(answer);
        else BackendClient.joinedLevels.mockResolvedValue(answer);
        await people.refresh();
    };
    const button = () => /** @type {HTMLElement} */ (head.querySelector('.stream-people'));
    const win = () => /** @type {HTMLElement} */ (document.querySelector('.ms-people-overlay'));
    const code = () => win()?.querySelector('.ms-stream-pin-code');
    const named = (text) =>
        /** @type {HTMLButtonElement} */ (
            [...win().querySelectorAll('button')].find((b) => b.textContent === text)
        );
    const open = async () => {
        button().click();
        await flush();
    };
    const said = () => toast.mock.calls.map((c) => c[0]);

    it('shows the PIN on a click, and forgets it when it closes', async () => {
        await mounted(holder());
        const ask = vi
            .spyOn(BackendClient, 'streamPin')
            .mockResolvedValue({ pin: '048213', generation: 3 });
        await open();
        expect(code()).toBeNull();
        expect(ask).not.toHaveBeenCalled();

        named('multiSession.streamPinShow').click();
        await flush();
        expect(ask).toHaveBeenCalledWith('host-A', STREAM(), 'read');
        expect(code().textContent).toBe('048213');
        expect(win().textContent.split('048213')).toHaveLength(2);

        people.close();
        expect(document.body.textContent).not.toContain('048213');
        expect(JSON.stringify([people._pin, people._painted])).not.toContain('048213');
        await open();
        expect(code()).toBeNull();
        expect(JSON.stringify(lines)).not.toContain('048213');
        expect(JSON.stringify(toast.mock.calls)).not.toContain('048213');
        expect(JSON.stringify({ ...localStorage })).not.toContain('048213');
    });

    it('keeps nothing of a PIN that comes once the window is closed', async () => {
        await mounted(holder());
        let answer;
        vi.spyOn(BackendClient, 'streamPin').mockReturnValue(new Promise((r) => (answer = r)));
        await open();
        named('multiSession.streamPinShow').click();
        people.close();
        answer({ pin: '048213', generation: 3 });
        await flush();
        expect(people._pin).toBe('');
        await open();
        expect(code()).toBeNull();
    });

    it('draws it again, and follows one drawn by a device that joined', async () => {
        await mounted(holder());
        const ask = vi
            .spyOn(BackendClient, 'streamPin')
            .mockResolvedValue({ pin: '111111', generation: 4 });
        await open();
        named('admin.joinPinRegenerate').click();
        await flush();
        expect(ask).toHaveBeenLastCalledWith('host-A', STREAM(), 'new');
        expect(code().textContent).toBe('111111');

        // The same PIN still: not asked again.
        await then(holder({ generation: 4 }));
        expect(ask).toHaveBeenCalledTimes(1);
        ask.mockResolvedValue({ pin: '222222', generation: 5 });
        await then(holder({ generation: 5 }));
        expect(ask).toHaveBeenLastCalledWith('host-A', STREAM(), 'read');
        expect(code().textContent).toBe('222222');
        // It cannot be read any more: gone, never an old one.
        ask.mockRejectedValue(refusal(403, 'not_owner'));
        await then(holder({ generation: 6 }));
        expect(code()).toBeNull();
    });

    it('says a refusal, and takes six digits only for a PIN', async () => {
        await mounted(holder());
        const ask = vi
            .spyOn(BackendClient, 'streamPin')
            .mockRejectedValue(refusal(403, 'owner_proof_refused'));
        await open();
        named('multiSession.streamPinShow').click();
        await flush();
        expect(win().querySelector('.ms-join-msg').textContent).toBe(
            'multiSession.streamNeedsPairing',
        );
        ask.mockResolvedValue({ pin: '<img src=x>', generation: 3 });
        named('multiSession.streamPinShow').click();
        await flush();
        expect(code()).toBeNull();
        expect(win().querySelector('img')).toBeNull();
    });

    it('copies the PIN, or selects it', async () => {
        await mounted(holder());
        vi.spyOn(BackendClient, 'streamPin').mockResolvedValue({ pin: '048213', generation: 3 });
        const success = vi.spyOn(Toast, 'success').mockImplementation(() => {});
        const writeText = vi.fn(async () => {});
        Object.defineProperty(navigator, 'clipboard', {
            value: { writeText },
            configurable: true,
        });
        await open();
        named('multiSession.streamPinShow').click();
        await flush();
        named('common.copy').click();
        await flush();
        expect(writeText).toHaveBeenCalledWith('048213');
        expect(success).toHaveBeenCalledWith('admin.pinCopied');
        writeText.mockRejectedValue(new Error('denied'));
        named('common.copy').click();
        await flush();
        expect(said()).toContain('admin.pinSelected');
    });

    it('sets who is an owner, a level, and stops a stream, each by its number', async () => {
        await mounted(
            holder({
                booth: true,
                ceiling: 'gamer',
                default_level: 'gamer',
                seats: [
                    SAM,
                    { slot: 10, seat: '21', label: 'TV', level: 'viewer', plain_http: true },
                    { slot: 11, seat: '22', label: '', level: 'viewer', this_pc: true },
                ],
            }),
        );
        await open();
        const rows = [...win().querySelectorAll('.ms-people-device')];
        expect(rows).toHaveLength(3);
        // A TV on plain HTTP and the host's PC that joined own no stream.
        expect(rows.map((r) => !!r.querySelector('input[type=checkbox]'))).toEqual([
            true,
            false,
            false,
        ]);
        expect(rows[2].textContent).toContain('multiSession.peopleThisPc');
        expect(rows[0].textContent).not.toContain('multiSession.peopleThisPc');
        const greyed = [...rows[0].querySelector('select').options]
            .filter((o) => o.disabled)
            .map((o) => o.value);
        expect(greyed).toEqual(['desktop', 'full']);

        const sam = expect.objectContaining({ slot: 9, seat: SAM.seat });
        const owns = vi.spyOn(BackendClient, 'setStreamOwner').mockResolvedValue(holder());
        const box = /** @type {HTMLInputElement} */ (rows[0].querySelector('input'));
        box.checked = true;
        box.dispatchEvent(new Event('change'));
        await flush();
        expect(box.getAttribute('aria-label')).toBe(
            'multiSession.peopleOwnerNamed {"name":"LAPTOP-SAM"}',
        );
        expect(owns).toHaveBeenCalledWith('host-A', STREAM(), sam, true);

        const level = vi.spyOn(BackendClient, 'setStreamLevel').mockResolvedValue(holder());
        const pick = /** @type {HTMLSelectElement} */ (
            win().querySelector('.ms-people-device select')
        );
        pick.value = 'viewer';
        pick.dispatchEvent(new Event('change'));
        await flush();
        expect(level).toHaveBeenLastCalledWith('host-A', STREAM(), 'viewer', sam);

        const remove = vi
            .spyOn(BackendClient, 'removeFromStream')
            .mockRejectedValue(refusal(404, 'not_found'));
        /** @type {HTMLElement} */ (win().querySelector('.ms-people-away')).click();
        await flush();
        expect(remove).toHaveBeenCalledWith('host-A', STREAM(), sam);
        expect(win().querySelector('.ms-join-msg').textContent).toBe(
            'multiSession.peopleSendAwayRefused',
        );
    });

    it('ticks a device named after its link dropped, and takes that back', async () => {
        const away = { ...SAM, streaming: false, owner: false, owner_awaited: true };
        await mounted(holder({ seats: [away] }));
        await open();
        const box = () =>
            /** @type {HTMLInputElement} */ (win().querySelector('.ms-people-device input'));
        expect(box().checked).toBe(true);
        expect(box().disabled).toBe(false);
        const owns = vi.spyOn(BackendClient, 'setStreamOwner').mockResolvedValue(holder());
        box().checked = false;
        box().dispatchEvent(new Event('change'));
        await flush();
        expect(owns).toHaveBeenCalledWith(
            'host-A',
            STREAM(),
            expect.objectContaining({ seat: SAM.seat }),
            false,
        );
        // Not back in time.
        await then(holder({ seats: [{ ...away, owner_awaited: false, present: false }] }));
        expect(box().checked).toBe(false);
        expect(box().disabled).toBe(true);
    });

    it('sets the next ones’ level in a booth only', async () => {
        await mounted(holder({ booth: true }));
        await open();
        const level = vi.spyOn(BackendClient, 'setStreamLevel').mockResolvedValue(holder());
        const next = /** @type {HTMLSelectElement} */ (
            win().querySelector('.ms-people-next select')
        );
        next.value = 'viewer';
        next.dispatchEvent(new Event('change'));
        await flush();
        expect(level).toHaveBeenCalledWith('host-A', STREAM(), 'viewer', null);
        await then(holder());
        expect(win().querySelector('.ms-people-next')).toBeNull();
    });

    it('shows no PIN where none is asked', async () => {
        await mounted(holder({ pin_asked: false }));
        await open();
        expect(named('multiSession.streamPinShow')).toBeUndefined();
        expect(win().textContent).toContain('multiSession.streamPinOff');
        expect(win().querySelector('input[type=checkbox]')).not.toBeNull();
        expect(win().querySelector('.ms-people-away')).not.toBeNull();
    });

    it('sets the level of the one who started the stream while it is no owner', async () => {
        const away = { ...STARTER, owner: false, highest_level: 'gamer' };
        await mounted(holder({ seats: [away] }), { joined: true });
        await open();
        const pick = () =>
            /** @type {HTMLSelectElement} */ (win().querySelector('.ms-people-device select'));
        expect(pick().value).toBe('full');
        const off = [...pick().options].filter((o) => o.disabled).map((o) => o.value);
        expect(off).toEqual(expect.arrayContaining(['desktop', 'full']));
        expect(off).not.toContain('gamer');
        // Greyed by what this owner may give, not by the server's limit alone.
        expect(pick().textContent).toContain('multiSession.peopleAboveYours');
        expect(pick().textContent).not.toContain('multiSession.peopleAboveCeiling');
        const level = vi.spyOn(BackendClient, 'setStreamLevel').mockResolvedValue(holder());
        pick().value = 'viewer';
        pick().dispatchEvent(new Event('change'));
        await flush();
        const starter = expect.objectContaining({ slot: -1, seat: STARTER.seat });
        expect(level).toHaveBeenCalledWith('host-A', STREAM(), 'viewer', starter);
        // An owner again: its full level is back, and the list goes.
        await then(holder({ seats: [STARTER] }));
        expect(pick()).toBeNull();
    });

    it('lists the one who started the stream for another owner, its equal', async () => {
        const host = { ...STARTER, seat: '31', label: '', this_pc: true, owner: false };
        await mounted(holder({ seats: [STARTER, SAM] }), { joined: true });
        await open();
        const row = () => win().querySelector('.ms-people-device');
        expect(row().querySelector('.ms-people-name').textContent).toBe('PC-A');
        // An owner that started it has no level to set.
        expect(row().querySelector('select')).toBeNull();
        const box = () => /** @type {HTMLInputElement} */ (row().querySelector('input'));
        expect(box().checked).toBe(true);

        const starter = expect.objectContaining({ slot: -1, seat: STARTER.seat });
        const stop = vi.spyOn(BackendClient, 'removeFromStream').mockResolvedValue(holder());
        /** @type {HTMLElement} */ (row().querySelector('.ms-people-away')).click();
        await flush();
        expect(stop).toHaveBeenCalledWith('host-A', STREAM(), starter);

        // The host's PC that started it may be an owner again.
        await then(holder({ seats: [host] }));
        expect(row().querySelector('.ms-people-name').textContent).toBe('sharing.presenceHost');
        expect(row().textContent).not.toContain('multiSession.peopleThisPc');
        expect(box().checked).toBe(false);
        const owns = vi
            .spyOn(BackendClient, 'setStreamOwner')
            .mockRejectedValue(refusal(409, 'last_owner'));
        box().checked = true;
        box().dispatchEvent(new Event('change'));
        await flush();
        expect(owns).toHaveBeenCalledWith(
            'host-A',
            STREAM(),
            expect.objectContaining({ seat: '31' }),
            true,
        );
        expect(win().querySelector('.ms-join-msg').textContent).toBe(
            'multiSession.peopleOwnerRefused',
        );
        // As the server has it.
        expect(box().checked).toBe(false);
    });

    it('comes and goes with what the server lets this device do, and says so once', async () => {
        await mounted(onlyOnIt(), { joined: true });
        expect(button()).toBeNull();
        expect(said()).toEqual([]);

        await then(holder());
        expect(button()).not.toBeNull();
        await then(holder());
        expect(said()).toEqual(['multiSession.youRunStream']);
        await open();
        await then(onlyOnIt());
        expect(button()).toBeNull();
        expect(win()).toBeNull();
        await then(onlyOnIt());
        expect(said()).toEqual(['multiSession.youRunStream', 'multiSession.youRunStreamNoMore']);

        await then(holder());
        await then(holder());
        expect(said().filter((s) => s === 'multiSession.youRunStream')).toHaveLength(2);
        expect(button()).not.toBeNull();
        expect(rights.map((r) => r.giveLink)).toEqual([false, true, false, true]);

        // Another view of the same stream (a relaunch): not said again.
        people.destroy();
        toast.mockClear();
        await mounted(holder(), { joined: true });
        expect(said()).toEqual([]);
        // Off that stream: nothing is left of it.
        await then(refusal(403, 'not_owner'));
        expect(button()).toBeNull();
        expect(rights.at(-1).giveLink).toBe(false);
    });

    it('tells the one who started the stream too, once it is taken back from it', async () => {
        await mounted(holder());
        expect(said()).toEqual([]);
        await then(onlyOnIt());
        expect(said()).toEqual(['multiSession.youRunStreamNoMore']);
        expect(button()).toBeNull();
        expect(rights.at(-1).giveLink).toBe(false);
        await then(holder());
        expect(said().at(-1)).toBe('multiSession.youRunStream');
    });

    it('tells a device that owns the stream from its first look, never the one who started', async () => {
        await mounted(holder(), { joined: true });
        expect(said()).toEqual(['multiSession.youRunStream']);
        people.destroy();
        streamNo += 1;
        toast.mockClear();
        await mounted(holder());
        expect(said()).toEqual([]);
        expect(rights.at(-1).giveLink).toBe(true);
    });

    it('leaves arrivals to the guests’ count on a device that joined', async () => {
        const more = holder({ seats: [SAM, { ...SAM, slot: 10, seat: '21', label: 'B' }] });
        await mounted(holder(), { joined: true });
        toast.mockClear();
        await then(more);
        expect(said()).toEqual([]);
        people.destroy();
        await mounted(holder());
        await then(more);
        expect(said()).toEqual(['multiSession.peopleJoinedToast {"name":"B"}']);
    });

    it('lets the one who streams a host of separate sessions share, and no one else', async () => {
        expect(await mounted(refusal(409, 'no_stream'))).toBe(true);
        expect(button()).toBeNull();
        expect(rights.at(-1).giveLink).toBe(true);
        people.destroy();
        rights.length = 0;
        await mounted(refusal(409, 'no_stream'), { joined: true });
        expect(rights).toEqual([]);
        people.destroy();
        // A stream there was, and is over: nothing to share.
        await mounted(holder());
        await then(refusal(409, 'no_stream'));
        await then(refusal(409, 'no_stream'));
        expect(rights.at(-1).giveLink).toBe(false);
    });

    it('takes that Share back at a refusal, and says each once', async () => {
        await mounted(refusal(409, 'no_stream'));
        await then(refusal(409, 'no_stream'));
        expect(rights.map((r) => r.giveLink)).toEqual([true]);
        await then(refusal(403, 'not_owner'));
        await then(refusal(403, 'not_owner'));
        expect(rights.map((r) => r.giveLink)).toEqual([true, false]);
        // On a stream after that: by its own rights.
        await then(holder());
        expect(rights.at(-1).giveLink).toBe(true);
        await then(refusal(403, 'not_owner'));
        expect(rights.at(-1).giveLink).toBe(false);
    });

    it('keeps its last look through a hiccup', async () => {
        await mounted(holder());
        await then(new Error('offline'));
        expect(button()).not.toBeNull();
        expect(rights.at(-1).giveLink).toBe(true);
    });

    it('is not there on a server without it', async () => {
        expect(await mounted(refusal(404, 'not_found'))).toBe(false);
    });

    it('repaints only what changed, so a PIN can be selected', async () => {
        await mounted(holder());
        vi.spyOn(BackendClient, 'streamPin').mockResolvedValue({ pin: '048213', generation: 3 });
        await open();
        named('multiSession.streamPinShow').click();
        await flush();
        const shown = code();
        await then(holder());
        expect(code()).toBe(shown);
        await then(holder({ seats: [] }));
        expect(win().querySelector('.ms-people-none')).not.toBeNull();
        expect(code()).not.toBe(shown);
    });
});

describe('the stream view', () => {
    const view = (over = {}) => ({
        _playerMode: false,
        _joined: false,
        _guestUi: false,
        _plainHttp: false,
        _joinedPeople: null,
        _shareMenu: null,
        _mayGiveLink: false,
        _appId: 7,
        _rootEl: Object.assign(document.createElement('div'), {
            innerHTML: '<div class="stream-header"><button id="btn-stream-quit"></button></div>',
        }),
        host: { uuid: 'host-A' },
        _positionGamingOverlay: vi.fn(),
        _mountShareMenu: vi.fn(function () {
            this._shareMenu = { destroy: vi.fn() };
        }),
        ...over,
    });
    const mount = async (v) => {
        StreamView.prototype._mountJoinedPeople.call(v);
        await flush();
        return v;
    };

    it('asks for a device that joined too, never for an invited guest', async () => {
        const look = vi.spyOn(BackendClient, 'joinedLevels').mockResolvedValue(onlyOnIt());
        const v = await mount(view({ _playerMode: true, _joined: true }));
        expect(look).toHaveBeenCalledWith('host-A', 7);
        expect(v._joinedPeople).not.toBeNull();
        v._joinedPeople.destroy();
        look.mockClear();
        await mount(view({ _playerMode: true, _guestUi: true }));
        await mount(view({ _plainHttp: true }));
        expect(look).not.toHaveBeenCalled();
    });

    it('shows one People button at a time on a device that joined', async () => {
        const look = vi.spyOn(BackendClient, 'joinedLevels').mockResolvedValue(onlyOnIt());
        const standAside = vi.fn();
        const v = await mount(
            view({ _playerMode: true, _joined: true, _presence: { standAside } }),
        );
        expect(standAside).not.toHaveBeenCalled();
        look.mockResolvedValue(holder());
        await v._joinedPeople.refresh();
        await v._joinedPeople.refresh();
        expect(standAside.mock.calls).toEqual([[true]]);
        look.mockResolvedValue(onlyOnIt());
        await v._joinedPeople.refresh();
        expect(standAside.mock.calls).toEqual([[true], [false]]);
        // The view closes: its count may be gone first.
        look.mockResolvedValue(holder());
        await v._joinedPeople.refresh();
        v._presence = null;
        expect(() => v._joinedPeople.destroy()).not.toThrow();
    });

    it('keeps the number of people on that button, whatever the device may do', async () => {
        const presence = { standAside: vi.fn(), count: 3 };
        const alone = holder({ seats: [] });
        const look = vi.spyOn(BackendClient, 'joinedLevels').mockResolvedValue(alone);
        const v = await mount(view({ _playerMode: true, _joined: true, _presence: presence }));
        const number = () =>
            v._joinedPeople.btn.querySelector('.stream-presence-count').textContent;
        expect(number()).toBe('3');
        v._joinedPeople.setCount(4);
        expect(number()).toBe('4');
        look.mockResolvedValue(holder());
        await v._joinedPeople.refresh();
        expect(number()).toBe('4');
        look.mockResolvedValue(alone);
        await v._joinedPeople.refresh();
        expect(number()).toBe('4');
        v._joinedPeople.destroy();
    });

    it('has the Share button for as long as this browser may share', async () => {
        const look = vi.spyOn(BackendClient, 'joinedLevels').mockResolvedValue(holder());
        const v = await mount(view());
        expect(v._mountShareMenu).toHaveBeenCalledTimes(1);
        const menu = v._shareMenu;
        look.mockRejectedValue(refusal(403, 'not_owner'));
        await v._joinedPeople.refresh();
        expect(menu.destroy).toHaveBeenCalled();
        expect(v._shareMenu).toBeNull();
        expect(v._mayGiveLink).toBe(false);
        v._joinedPeople.destroy();
        // Not before it is known.
        const w = view();
        StreamView.prototype._mountShareMenu.call(w);
        expect(w._shareMenu).toBeNull();
    });

    it('tells a device sent away why its stream ended', () => {
        const notice = { type: 'session-ended', reason: 'sent_away' };
        const v = { _playerMode: true, _handleForcedExit: vi.fn() };
        StreamView.prototype._handleSessionEnded.call(v, notice);
        expect(v._handleForcedExit).toHaveBeenCalledWith(
            'player.endedTitle',
            'multiSession.sentAway',
        );
        expect(joinedEndToast(notice, 'Gaming PC')).toBe('multiSession.sentAway');
        // The one who started the stream, stopped by another owner.
        const own = { _playerMode: false, _handleCalmExit: vi.fn() };
        StreamView.prototype._handleSessionEnded.call(own, notice);
        expect(own._handleCalmExit).toHaveBeenLastCalledWith(
            'stream.stoppedOnHostTitle',
            'multiSession.stoppedByOwner',
        );
        StreamView.prototype._handleSessionEnded.call(own, { type: 'session-ended' });
        expect(own._handleCalmExit).toHaveBeenLastCalledWith(
            'stream.stoppedOnHostTitle',
            'stream.stoppedOnHostBody',
        );
        expect(sentAwayBody({ reason: 'idle' })).toBe('');
        expect(sentAwayBody(undefined)).toBe('');
    });
});

describe('the join window', () => {
    const shown = (over = {}) => {
        showMultiSessionJoinDialog({
            hostName: 'Gaming PC',
            ownerName: 'LAPTOP-SAM',
            theirApp: 'Desktop',
            pinRequired: true,
            streamPin: true,
            onJoin: async () => {},
            ...over,
        });
        const el = /** @type {HTMLElement} */ (document.querySelector('.ms-join-overlay'));
        return {
            el,
            input: () => /** @type {HTMLInputElement} */ (el.querySelector('.player-pin-input')),
            join: /** @type {HTMLButtonElement} */ (el.querySelector('.ms-join-btn')),
            msg: () => el.querySelector('.ms-join-msg').textContent,
        };
    };
    const type = (input, text) => {
        input.value = text;
        input.dispatchEvent(new Event('input'));
    };

    it('asks six digits, and says whose PIN it is', async () => {
        const onJoin = vi.fn(async () => {});
        const w = shown({ onJoin });
        expect(w.el.textContent).toContain('multiSession.inUseStreamPin');
        type(w.input(), '04821');
        expect(w.join.disabled).toBe(true);
        type(w.input(), '0482137');
        expect(w.input().value).toBe('048213');
        w.join.click();
        await flush();
        expect(onJoin).toHaveBeenCalledWith('048213');
    });

    it('still asks the four of a server with one PIN', () => {
        const w = shown({ streamPin: false });
        expect(w.input().maxLength).toBe(4);
        expect(w.el.textContent).toContain('multiSession.inUsePin');
    });

    it('says the PIN has just changed, and empties the field', async () => {
        expect(joinErrorText(refusal(401, 'pin_changed'))).toEqual({
            text: 'multiSession.pinChanged',
            lockoutSeconds: 0,
        });
        const w = shown({ onJoin: vi.fn().mockRejectedValue(refusal(401, 'pin_changed')) });
        type(w.input(), '048213');
        w.join.click();
        await flush();
        expect(w.msg()).toBe('multiSession.pinChanged');
        expect(w.input().value).toBe('');
        expect(w.join.disabled).toBe(true);
    });

    it('asks for the PIN after all when the place it had is gone', async () => {
        const onJoin = vi.fn().mockRejectedValueOnce(refusal(401, 'pin_invalid'));
        const w = shown({ pinRequired: false, onJoin });
        expect(w.input()).toBeNull();
        w.join.click();
        await flush();
        expect(onJoin).toHaveBeenCalledWith('');
        expect(w.msg()).toBe('multiSession.pinRequired');
        expect(w.join.disabled).toBe(true);
        onJoin.mockResolvedValue(undefined);
        type(w.input(), '048213');
        w.join.click();
        await flush();
        expect(onJoin).toHaveBeenLastCalledWith('048213');
        expect(document.querySelector('.ms-join-overlay')).toBeNull();
    });

    it('goes by what the server said of that very stream', async () => {
        const savedList = MoonlightApp.hostListView;
        MoonlightApp.hostListView = null;
        vi.spyOn(BackendClient, 'getAuthStatus').mockResolvedValue({});
        const saved = BackendClient.multiSessionPinRequired;
        const fieldFor = async (info) => {
            document.body.innerHTML = '';
            await MoonlightApp._showJoinPrompt({ uuid: 'h', name: 'Gaming PC' }, info);
            return document.querySelector('.player-pin-input');
        };
        BackendClient.multiSessionPinRequired = true;
        expect(await fieldFor({ app_id: 7, pin_required: false })).toBeNull();
        expect((await fieldFor({ app_id: 7 })).maxLength).toBe(6);
        BackendClient.multiSessionPinRequired = false;
        expect(await fieldFor({ app_id: 7, pin_required: true })).not.toBeNull();
        BackendClient.multiSessionPinRequired = saved;
        MoonlightApp.hostListView = savedList;
    });
});

describe('the admin block', () => {
    it('is the switch alone, and shows no code whatever the answer holds', async () => {
        document.body.innerHTML = '<div></div>';
        const view = new AdminView(document.body, () => {});
        vi.spyOn(BackendClient, 'getJoinPin').mockResolvedValue({
            enabled: true,
            per_stream: true,
            pin: '4821',
        });
        await view._loadJoinPin();
        view.container.innerHTML = view._renderJoinPin();
        const block = document.querySelector('#admin-join-pin');
        expect(/** @type {HTMLInputElement} */ (block.querySelector('input')).checked).toBe(true);
        expect(block.querySelector('#admin-join-pin-code')).toBeNull();
        expect(block.querySelector('button')).toBeNull();
        expect(block.textContent).not.toContain('4821');
        expect(block.textContent).toContain('admin.joinPinDescPerStream');
        expect(block.textContent).toContain('admin.joinPinHintPerStream');
        view.destroy();
    });
});
