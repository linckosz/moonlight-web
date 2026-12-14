/*
 * MoonlightWeb — TNR suite. Copyright (C) 2026 Bruno Martin.
 * GPLv3 — see repository LICENSE.
 *
 * The stream join PIN of a stream this device starts (multi_session_enabled,
 * issue #68). A launch from a click that the server answers pin_required
 * opens the PIN window; its Start sends the same start again with the four
 * digits, the sound and the fullscreen taken in that click. A wrong PIN or too
 * many tries are said in the window; Cancel ends the launch without a word.
 * A start the page makes again on its own never opens the window: it says it
 * is the same stream, and a refusal ends the stream. A standby refused for the
 * PIN leaves the live stream as it is.
 */
import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

const order = vi.hoisted(() => []);
vi.mock('../js/audio/iosAudioUnlock.js', async (importOriginal) => ({
    ...(await importOriginal()),
    prepareForLaunch: vi.fn(() => order.push('sound')),
    release: vi.fn(),
}));
// No locale is loaded in the TNR: the window's sentence gets words of its own,
// so the names it carries can be found in it. Every other key renders as is.
vi.mock('../js/i18n/i18n.js', async (importOriginal) => {
    const real = await importOriginal();
    return {
        ...real,
        t: (key, params) =>
            key === 'multiSession.startPinBody'
                ? `To start ${params.app} on ${params.host}, enter the PIN.`
                : real.t(key, params),
    };
});

const { MoonlightApp } = await import('../js/app.js');
const { Host } = await import('../js/models/Host.js');
const { BackendClient } = await import('../js/api/BackendClient.js');
const { Toast } = await import('../js/ui/Toast.js');
const { t } = await import('../js/i18n/i18n.js');
const iosAudioUnlock = await import('../js/audio/iosAudioUnlock.js');

const HOST = { uuid: 'host-1', name: 'Desk', state: 'online', pairState: 'paired' };
const APP = { id: 7, name: 'Desktop' };
const refusal = (statusCode, error, more = {}) =>
    Object.assign(new Error(error), { statusCode, responseBody: { error, ...more } });
const asked = () => refusal(401, 'pin_required');

const win = () => document.querySelector('.ms-join-overlay');
const field = () => win().querySelector('input');
const typeAndStart = (pin) => {
    field().value = pin;
    field().dispatchEvent(new Event('input'));
    win().querySelector('.ms-join-btn').click();
};
const settle = () => new Promise((resolve) => setTimeout(resolve, 20));

let saved;
let lines;
let launch;

const said = () => lines.map((a) => a.map((x) => String(x?.stack || x)).join(' ')).join('\n');

beforeEach(() => {
    saved = { ...MoonlightApp };
    localStorage.clear();
    document.body.innerHTML = '<div id="app"></div>';
    lines = [];
    for (const m of ['log', 'info', 'warn', 'error', 'debug'])
        vi.spyOn(console, m).mockImplementation((...a) => lines.push(a));
    for (const m of ['error', 'info', 'warning', 'success'])
        vi.spyOn(Toast, m).mockImplementation(() => {});
    vi.spyOn(Toast, 'dismissAll').mockImplementation(async () => {});
    vi.spyOn(MoonlightApp, 'transition').mockImplementation((s) => {
        MoonlightApp.state = s;
    });
    vi.spyOn(MoonlightApp, '_enterLaunchFullscreen').mockImplementation(() => {
        order.push('fullscreen');
    });
    vi.spyOn(MoonlightApp, '_startStreamView').mockImplementation(() => {});
    vi.spyOn(MoonlightApp, '_noteLiveQuality').mockImplementation(() => {});
    vi.spyOn(MoonlightApp, '_onStreamingQuit').mockImplementation(() => {});
    vi.spyOn(MoonlightApp, '_probeUdpCached').mockImplementation(async () => null);
    vi.spyOn(BackendClient, 'getStreamingSettings').mockResolvedValue({ viewer_lan: false });
    MoonlightApp.state = 'app_list';
    MoonlightApp._startupAborted = false;
    MoonlightApp.hostListView = {
        confirmAppExists: vi.fn(async () => true),
        clearLaunching: vi.fn(),
        start: vi.fn(),
        stop: vi.fn(),
    };
    order.length = 0;
    iosAudioUnlock.prepareForLaunch.mockClear();
    iosAudioUnlock.release.mockClear();
});
afterEach(() => {
    vi.restoreAllMocks();
    Object.assign(MoonlightApp, saved);
    localStorage.clear();
    document.body.innerHTML = '';
});

describe('a launch from a click the server asks the stream join PIN of', () => {
    const start = (codec, opts = {}) =>
        MoonlightApp.launchApp(new Host(HOST), APP, codec, undefined, {
            skipSelfStreamWarn: true,
            runningChecked: true,
            ...opts,
        });

    it('opens the PIN window, and starts again with the PIN typed, from its click', async () => {
        launch = vi
            .spyOn(BackendClient, 'launchApp')
            .mockRejectedValueOnce(asked())
            .mockImplementationOnce(async () => {
                order.push('sent');
                return { status: 'streaming' };
            });
        const done = start();
        await vi.waitFor(() => expect(win()).not.toBeNull());

        // What the window says is text, and its field is not one a browser keeps.
        expect(win().querySelector('h3').textContent).toBe(t('multiSession.startPinTitle'));
        expect(win().querySelector('.pairing-instruction').textContent).toBe(
            t('multiSession.startPinBody', { app: 'Desktop', host: 'Desk' }),
        );
        expect(win().querySelector('.pairing-instruction b').textContent).toBe('Desktop');
        expect(win().querySelector('.ms-join-btn').textContent).toBe(t('multiSession.start'));
        expect(field().hasAttribute('name')).toBe(false);
        expect(field().getAttribute('autocomplete')).toBe('off');
        expect(field().inputMode).toBe('numeric');

        order.length = 0;
        typeAndStart('1234');
        await done;

        // The sound and the fullscreen in the click, before the start goes.
        expect(order).toEqual(['sound', 'fullscreen', 'sent']);
        expect(launch).toHaveBeenCalledTimes(2);
        expect(launch.mock.calls[0][3]).toEqual({});
        expect(launch.mock.calls[1][3]).toEqual({ pin: '1234' });
        // The same settings, which never hold the PIN.
        expect(launch.mock.calls[1][2]).toBe(launch.mock.calls[0][2]);
        expect('pin' in launch.mock.calls[1][2]).toBe(false);
        expect(JSON.stringify(MoonlightApp._lastStreamingSettings)).not.toContain('1234');
        expect(win()).toBeNull();
        expect(MoonlightApp._startStreamView).toHaveBeenCalledTimes(1);
        expect(said()).not.toContain('1234');
    });

    it('shows the names of the app and the host as text, never as markup', async () => {
        launch = vi.spyOn(BackendClient, 'launchApp').mockRejectedValueOnce(asked());
        const appName = '<img src=x onerror=alert(1)>';
        const done = MoonlightApp.launchApp(
            new Host({ ...HOST, name: '<i>Desk</i>' }),
            { id: 7, name: appName },
            undefined,
            undefined,
            { skipSelfStreamWarn: true, runningChecked: true },
        );
        await vi.waitFor(() => expect(win()).not.toBeNull());
        const sentence = win().querySelector('.pairing-instruction');
        expect(sentence.textContent).toBe(`To start ${appName} on <i>Desk</i>, enter the PIN.`);
        expect(sentence.querySelector('b').textContent).toBe(appName);
        expect(win().querySelector('img')).toBeNull();
        expect(win().querySelector('i')).toBeNull();

        win().querySelector('.ms-join-cancel').click();
        await done;
    });

    it('says a wrong PIN in the window, which stays, its field emptied', async () => {
        launch = vi
            .spyOn(BackendClient, 'launchApp')
            .mockRejectedValueOnce(asked())
            .mockRejectedValueOnce(refusal(401, 'pin_invalid', { remaining: 2 }))
            .mockResolvedValueOnce({ status: 'streaming' });
        const done = start();
        await vi.waitFor(() => expect(win()).not.toBeNull());

        typeAndStart('1111');
        await vi.waitFor(() =>
            expect(win().querySelector('.ms-join-msg').textContent).toBe(
                t('multiSession.wrongPin', { n: 2 }),
            ),
        );
        expect(field().value).toBe('');
        expect(Toast.error).not.toHaveBeenCalled();

        typeAndStart('2222');
        await done;
        expect(launch).toHaveBeenCalledTimes(3);
        expect(launch.mock.calls[2][3]).toEqual({ pin: '2222' });
        expect(win()).toBeNull();
        expect(said()).not.toContain('1111');
        expect(said()).not.toContain('2222');
    });

    it('shuts the window for the time the server holds the tries back', async () => {
        launch = vi
            .spyOn(BackendClient, 'launchApp')
            .mockRejectedValueOnce(asked())
            .mockRejectedValueOnce(refusal(429, 'rate_limited', { lockout_seconds: 30 }));
        const done = start();
        await vi.waitFor(() => expect(win()).not.toBeNull());

        typeAndStart('1111');
        await vi.waitFor(() =>
            expect(win().querySelector('.ms-join-msg').textContent).toBe(
                t('multiSession.tooManyTries', { s: 30 }),
            ),
        );
        expect(field().disabled).toBe(true);
        expect(field().value).toBe('');

        win().querySelector('.ms-join-cancel').click();
        await done;
        expect(launch).toHaveBeenCalledTimes(2);
    });

    it('ends the launch on Cancel, without a word: the card back, the sound let go', async () => {
        launch = vi.spyOn(BackendClient, 'launchApp').mockRejectedValueOnce(asked());
        const done = start();
        await vi.waitFor(() => expect(win()).not.toBeNull());
        field().value = '12';

        win().querySelector('.ms-join-cancel').click();
        await done;

        expect(win()).toBeNull();
        expect(launch).toHaveBeenCalledTimes(1);
        expect(Toast.error).not.toHaveBeenCalled();
        expect(MoonlightApp.hostListView.clearLaunching).toHaveBeenCalledWith();
        expect(MoonlightApp.hostListView.start).toHaveBeenCalled();
        expect(iosAudioUnlock.release).toHaveBeenCalled();
        expect(MoonlightApp.state).toBe('app_list');
    });

    it('closes the window on any other refusal, which goes the way of a failed launch', async () => {
        let windowThen;
        const join = vi.spyOn(MoonlightApp, '_showJoinPrompt').mockImplementation(() => {
            windowThen = win();
        });
        launch = vi
            .spyOn(BackendClient, 'launchApp')
            .mockRejectedValueOnce(asked())
            .mockRejectedValueOnce(
                refusal(409, 'stream_in_use', { owner: 'LAPTOP-SAM', app_id: 7 }),
            );
        const done = start();
        await vi.waitFor(() => expect(win()).not.toBeNull());

        typeAndStart('1234');
        await done;

        expect(join).toHaveBeenCalledTimes(1);
        expect(windowThen).toBeNull();
        expect(win()).toBeNull();
    });

    it('opens no window for a first start held back, and says why', async () => {
        launch = vi
            .spyOn(BackendClient, 'launchApp')
            .mockRejectedValueOnce(refusal(429, 'rate_limited', { lockout_seconds: 30 }));
        await start();
        await settle();
        expect(win()).toBeNull();
        expect(Toast.error).toHaveBeenCalledWith(t('multiSession.tooManyTries', { s: 30 }));
    });

    // Only the launch this page has in flight opens the window.
    it('opens no window once the launch was stopped', async () => {
        launch = vi.spyOn(BackendClient, 'launchApp').mockImplementationOnce(async () => {
            MoonlightApp._startupAborted = true;
            throw asked();
        });
        await start();
        await settle();
        expect(win()).toBeNull();
        expect(launch).toHaveBeenCalledTimes(1);
    });

    // A launch stopped while its window is open: Start then sends nothing,
    // takes no sound and no fullscreen, and the launch ends without a word.
    it.each([
        ['stopped', () => (MoonlightApp._startupAborted = true)],
        ['no longer launching', () => (MoonlightApp.state = 'app_list')],
    ])('sends no PIN from the window of a launch %s', async (_name, stop) => {
        launch = vi.spyOn(BackendClient, 'launchApp').mockRejectedValueOnce(asked());
        const done = start();
        await vi.waitFor(() => expect(win()).not.toBeNull());
        stop();
        order.length = 0;

        typeAndStart('1234');
        await done;

        expect(launch).toHaveBeenCalledTimes(1);
        expect(order).toEqual([]);
        expect(win()).toBeNull();
        expect(Toast.error).not.toHaveBeenCalled();
        expect(MoonlightApp.hostListView.clearLaunching).toHaveBeenCalledWith();
        expect(said()).not.toContain('1234');
    });

    it.each([
        ['another codec', 'h264', {}],
        ['a rung lower', undefined, { autoCeilingRetried: true }],
    ])(
        'says a start made again for %s is the same stream, and opens no window',
        async (_name, codec, opts) => {
            launch = vi.spyOn(BackendClient, 'launchApp').mockRejectedValueOnce(asked());
            await start(codec, opts);
            await settle();
            expect(launch.mock.calls[0][3]).toEqual({ sameStream: true });
            expect(win()).toBeNull();
            expect(Toast.error).toHaveBeenCalledWith(t('multiSession.pinAgain'));
            expect(MoonlightApp.state).toBe('app_list');
        },
    );
});

describe('a stream the page starts again on its own, refused for the PIN', () => {
    const outgoing = () => ({
        onQuit: () => {},
        captureViewState: () => null,
        captureLastFrameAsync: async () => null,
        quit: vi.fn(async () => {}),
        _firstFrameRendered: true,
    });

    beforeEach(() => {
        MoonlightApp._lastStreamHost = { uuid: 'host-1' };
        MoonlightApp._lastStreamApp = { id: 7 };
        MoonlightApp._lastStreamingSettings = {};
        MoonlightApp._degradeOverrides = {};
        MoonlightApp._transportChain = ['webrtc-dc-udp', 'webrtc-dc-tcp', 'wss'];
        MoonlightApp._transportIndex = 0;
        MoonlightApp._relaunching = false;
        MoonlightApp._standbyView = null;
        MoonlightApp._launchRetried = false;
        MoonlightApp._firstTransportRetried = false;
        MoonlightApp._reconnectOf = null;
        MoonlightApp._nav = { ...(MoonlightApp._nav || {}), overlay: 'streaming' };
    });

    it('ends on a transport relaunch, with no window and no other transport', async () => {
        launch = vi.spyOn(BackendClient, 'launchApp').mockRejectedValue(asked());
        MoonlightApp.streamView = outgoing();
        await MoonlightApp._relaunchTransport(1);
        await settle();
        expect(launch).toHaveBeenCalledTimes(1);
        expect(win()).toBeNull();
        expect(Toast.error).toHaveBeenCalledWith(t('multiSession.pinAgain'));
        expect(Toast.warning).not.toHaveBeenCalled();
        expect(MoonlightApp._onStreamingQuit).toHaveBeenCalledTimes(1);
    });

    it('ends on a restart after a crash as well', async () => {
        launch = vi.spyOn(BackendClient, 'launchApp').mockRejectedValue(asked());
        MoonlightApp._reconnectOf = 'stream-1';
        MoonlightApp.streamView = outgoing();
        await MoonlightApp._relaunchTransport(0);
        await settle();
        expect(launch).toHaveBeenCalledTimes(1);
        expect(launch.mock.calls[0][2].reconnect_of).toBe('stream-1');
        expect(win()).toBeNull();
        expect(Toast.error).toHaveBeenCalledWith(t('multiSession.pinAgain'));
    });

    it.each([
        ['a quality change', {}],
        ['a feed switch', { feedSwitch: true }],
    ])('keeps the live stream on %s, with no legacy relaunch', async (_name, opts) => {
        launch = vi.spyOn(BackendClient, 'launchApp').mockRejectedValue(asked());
        const legacy = vi.spyOn(MoonlightApp, '_relaunchTransport').mockResolvedValue(undefined);
        const failed = vi.spyOn(MoonlightApp, '_onTransportFailed').mockImplementation(() => {});
        MoonlightApp._activeSlot = 0;
        await MoonlightApp._seamlessRelaunch(1, opts);
        expect(launch).toHaveBeenCalledTimes(1);
        expect(launch.mock.calls[0][2].standby).toBe(true);
        expect(legacy).not.toHaveBeenCalled();
        expect(failed).not.toHaveBeenCalled();
        expect(win()).toBeNull();
        expect(MoonlightApp._standbyLaunching).toBe(false);
    });
});
