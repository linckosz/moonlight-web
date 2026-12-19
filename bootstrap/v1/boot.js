/*
 * MoonlightWeb — bootstrap. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * The whole of what the introduction server ever runs in anyone's browser.
 *
 * It opens a connection to the machine named in the address, pulls the
 * application down through it, hands it to a service worker, and gets out of the
 * way. After that this file is not involved in anything: the application runs
 * from the user's own machine, over a connection this page checked the identity
 * of before creating any DTLS state.
 *
 * It is small on purpose, and it is published on purpose. It is the one piece of
 * the author's code a browser loads from a server, so the honest mitigation is
 * not "trust us" — it is that these bytes are few enough to read, identical for
 * everyone, and published with their digests so what is served can be compared
 * against what was released.
 *
 * What that does NOT cover, stated plainly: a compromised server can serve
 * different bytes to a chosen victim and the good ones to whoever is checking.
 * The comparison catches the untargeted case, which is nearly all of them. It is
 * not a guarantee and must never be described as one.
 */

import {
    Tunnel,
    appLinkFromLocation,
    hostIdFromLocation,
    hostKeyFromLocation,
    knownInstances,
    forgetInstance,
    landingPathFromLocation,
    shareTokenFromLocation,
    rememberLastHost,
    shellFetchOrder,
    storeShellFile,
    SHELL_CACHE,
} from './tunnel.js';
import {
    appVersionOf,
    cacheMatchesList,
    cacheMatchesManifest,
    fetchList,
    interfacePolicy,
    isRelease,
    judgeFile,
    officialDigest,
} from './official.js';

const ui = {
    stage: document.getElementById('stage'),
    detail: document.getElementById('detail'),
    bar: document.getElementById('bar'),
    status: document.getElementById('status'),
    note: document.getElementById('note'),
    instances: document.getElementById('instance-menu'),
    forget: document.getElementById('forget'),
    reload: document.getElementById('reload'),
};

function say(stage, detail) {
    // The heading is the failure voice and is hidden while this works; the line
    // under the bar carries the same words in the meantime.
    if (ui.stage) ui.stage.textContent = stage;
    if (ui.detail) ui.detail.textContent = detail || stage || '';
}

/* ── The meter ────────────────────────────────────────────────────────────
 *
 * What the bar shows is not what the work has done. It is
 *
 *     0.7 × (work actually done)  +  0.3 × (min(elapsed, 1.2s) / 1.2s)
 *
 * and it never goes backwards. The time term is there for one reason: a bar
 * that only tracks work sits frozen through every phase that has no percentage
 * to report — opening the connection, checking the machine's identity — and a
 * frozen bar reads as a hang. This way it always moves, and it still cannot
 * reach the end before the work does, because the work owns the larger share.
 *
 * Then the page stays for a moment longer than it strictly needs to: 300 ms at
 * a full bar so the completion is actually seen, and 1.6 s on screen in total.
 * That is a deliberate cost — a warm start could hand over sooner — paid so the
 * one moment where this page can say what it is doing is long enough to read.
 * Keep it honest: the seal closes when the connection is genuinely established
 * and the interface genuinely came down it, never on a timer alone.
 */
const WORK_WEIGHT = 0.7;
const TIME_WEIGHT = 0.3;
const TIME_SPAN_MS = 1200;
/* The bar eases into its new value rather than jumping to it, so it arrives this
   long after the number does. Waited out before the hold, or the moment at a
   full bar would be spent watching the bar still travelling. */
const BAR_EASE_MS = 260;
const HOLD_FULL_MS = 300;
const MIN_VISIBLE_MS = 1600;
/* How long a handover reload stays on the record, so that another one counts as
   a loop rather than as a person refreshing the page.

   Time alone cannot tell those apart — a loop here costs a whole pass through
   this file, connection included, exactly like a deliberate refresh does. What
   separates them is that the application DELETES this note when it starts (see
   SecuringOverlay's HANDOVER_KEY, which is cleared the same way and for the same
   reason). So a note that is still here means the reload did not reach the
   application, and this window is only a backstop for a tab that never got
   there and was left sitting. */
const RELOAD_GUARD_MS = 60000;

const startedAt = performance.now();
let work = 0; // real progress, 0…1
let shown = 0; // what the bar displays, monotonic
let secured = false;
let ticking = true;

/** Milestone reached. Monotonic: a later, smaller number is ignored. */
function progress(fraction) {
    work = Math.max(work, Math.min(1, fraction));
}

function markSecured() {
    secured = true;
    document.body.dataset.state = 'secured';
    if (ui.status) ui.status.textContent = 'Secured';
}

/** Compute and paint one frame. Idempotent, so anything may call it. */
function render() {
    if (!ticking) return;
    const elapsed = performance.now() - startedAt;
    const target = WORK_WEIGHT * work + TIME_WEIGHT * Math.min(elapsed / TIME_SPAN_MS, 1);
    shown = Math.max(shown, target);
    if (ui.bar) ui.bar.style.width = `${(shown * 100).toFixed(1)}%`;
    if (shown >= 0.999 && !secured) markSecured();
}

/*
 * Two clocks, and the second one is not a nicety.
 *
 * requestAnimationFrame is the smooth one, and it does not run AT ALL in a
 * hidden tab. Since the handover waits for this bar to finish, a link opened in
 * a background tab — or a session restored at startup, where every tab but one
 * begins hidden — would sit here forever with the bar frozen at zero and never
 * start the application. The page would look like it had crashed the moment it
 * was finally looked at.
 *
 * So a timer runs the same frame as well. Browsers throttle it to about once a
 * second while hidden, which nobody sees, and it is enough to carry the
 * sequence to the end. Whoever changes the pacing here must keep something
 * ticking that a hidden tab still gets.
 */
function raf() {
    if (!ticking) return;
    render();
    requestAnimationFrame(raf);
}
requestAnimationFrame(raf);
let heartbeat = setInterval(render, 250);

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

/** Wait for the bar to actually reach the end, then let it be seen there. */
async function settle() {
    progress(1);
    // Polled on a timer, for the reason above: awaiting a frame here would be
    // awaiting one that a hidden tab never delivers.
    while (!secured) await sleep(50);
    await sleep(BAR_EASE_MS + HOLD_FULL_MS);
    const remaining = MIN_VISIBLE_MS - (performance.now() - startedAt);
    if (remaining > 0) await sleep(remaining);
    clearInterval(heartbeat);
    ticking = false;
}

function fail(message, hint, heading = 'Not connected') {
    ticking = false;
    clearInterval(heartbeat);
    document.body.dataset.state = 'failed';
    say(heading, message);
    if (ui.note) ui.note.textContent = hint || '';
    // Every path into here ends on a page the person is left looking at, and on
    // most of them the machine in the address is exactly the one that cannot
    // help them. This is the moment the caption becomes a way out.
    paintInstances(true);
    paintForget(true);
    paintReload(heading);
    // Failing while put away: the failure is for whoever comes back, who will
    // get a fresh attempt instead (see "Coming back to a page that had failed").
    if (document.visibilityState === 'hidden') {
        failedWhenHidden = true;
        lookLikeOpening();
    }
}

/** Back to work after a failure the page had already shown: the bar runs again
 *  from where it stopped, and leaving is no longer on offer. */
function resume() {
    // Recovered: coming back to this page is no reason to start it over.
    failedWhenHidden = false;
    document.body.dataset.state = 'working';
    if (ui.note) ui.note.textContent = '';
    paintInstances(false);
    paintForget(false);
    ticking = true;
    heartbeat = setInterval(render, 250);
    requestAnimationFrame(raf);
}

/* ── Coming back to a page that had failed ────────────────────────────────
 *
 * A phone keeps a tab it has put away, and shows it again as it was when the
 * person comes back — on iOS often first as the picture it took on the way out,
 * while the page itself wakes or reloads behind it. A failure from the last
 * visit was then the first thing the next one saw: "Not connected" for a couple
 * of seconds over a machine that was switched on by now, before the page
 * started over (01/11/2026, Chrome on an iPhone).
 *
 * So a failure does not outlive the page being put away. The moment it is
 * hidden, the page goes back to its opening look — that is what the phone's
 * picture shows next time — and the moment it is shown again, it starts over:
 * a fresh attempt now, rather than whenever the slow retries below would have
 * got round to it. The same goes for a page the browser brings back from its
 * back-forward cache. */
let failedWhenHidden = false;

function lookLikeOpening() {
    document.body.dataset.state = 'working';
    if (ui.note) ui.note.textContent = '';
    paintInstances(false);
    paintForget(false);
}

document.addEventListener('visibilitychange', () => {
    if (document.visibilityState === 'hidden') {
        if (document.body.dataset.state !== 'failed') return;
        failedWhenHidden = true;
        lookLikeOpening();
        return;
    }
    if (failedWhenHidden) location.reload();
});

window.addEventListener('pageshow', (event) => {
    if (event.persisted && (failedWhenHidden || document.body.dataset.state === 'failed'))
        location.reload();
});

/* ── The machine, and the way to another one ───────────────────────────────
 *
 * This page is the one that says "your machine did not answer", and until now
 * that was where it stopped. It is a bad place to stop: the person reading it
 * very likely has two or three machines, the other ones are switched on, and
 * nothing on screen offered a way to any of them. So the register the
 * application keeps — every machine this browser has actually reached, by name —
 * is read here and offered beside the product name.
 *
 * It has two modes, and which one is showing says something true about the page.
 *
 *   READING, while the connection is being made. A caption, nothing more: no
 *      arrow, no hover, nothing that invites a click. Leaving here is not on
 *      offer yet because arriving has not failed yet, and a control that says
 *      "go somewhere else" over a progress bar reads as "this is not working" a
 *      second and a half before anyone knows whether it is. The label is the
 *      machine the address names, and NOTHING AT ALL when this browser has
 *      never met it — an empty caption is the honest one, since at this point
 *      the identifier is a perfectly good address that simply has not answered
 *      yet. Saying "No server found" over a working connection is a lie with a
 *      timer on it.
 *
 *   CHOOSING, once it has failed. Now leaving is the only useful thing left, so
 *      the caption becomes a menu — provided there is somewhere to go, which is
 *      exactly `others.length` and covers both shapes of the rule: a named
 *      machine needs a second one to be worth a menu, an unknown identifier
 *      needs only one.
 *
 * An unknown identifier gets a label in both modes, and it is not the same one,
 * because a label describes what the control is rather than what went wrong —
 * the page has already said "Not connected" once and does not need to say it
 * twice. With nothing to switch to, the caption is dead text and "No server
 * found" is the whole truth of it. With a menu under it, that sentence would be
 * a plain contradiction of the machines listed a centimetre below, so the button
 * says what pressing it does: "Choose a machine".
 *
 * Except once the machine has answered. That is so once the connection is
 * made, whatever fails after it — its interface refused or cut off, the worker
 * refused or too old, the application not starting — and already when it
 * answered but the network carried no direct connection. The dead caption
 * stays empty rather than deny it (27/10/2026).
 *
 * Nothing here adds to that register or renames a row in it. Only the
 * application can, because only the application ever gets close enough to a
 * machine to be told what it calls itself. The one write this page makes is
 * the removal below, and only when the person asks for it.
 */

/** Neither name nor identifier is ours; both are drawn as text, never as HTML. */
function setText(el, value) {
    el.textContent = value;
    return el;
}

function makeIcon(paths) {
    const ns = 'http://www.w3.org/2000/svg';
    const svg = document.createElementNS(ns, 'svg');
    svg.setAttribute('viewBox', '0 0 24 24');
    svg.setAttribute('fill', 'none');
    svg.setAttribute('stroke', 'currentColor');
    svg.setAttribute('stroke-width', '2');
    svg.setAttribute('stroke-linecap', 'round');
    svg.setAttribute('stroke-linejoin', 'round');
    svg.setAttribute('aria-hidden', 'true');
    for (const d of paths) {
        const path = document.createElementNS(ns, 'path');
        path.setAttribute('d', d);
        svg.appendChild(path);
    }
    return svg;
}

const ICON_MONITOR = () =>
    makeIcon([
        'M4 3h16a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2Z',
        'M8 21h8',
        'M12 17v4',
    ]);
const ICON_CARET = () => makeIcon(['M6 9l6 6 6-6']);

let closeMenu = null;
/* The machine this page is for, so that a repaint after the outcome is known
   does not have to be handed it again from wherever the failure happened. */
let paintedHostId = null;
/* Set once the connection to that machine is made: it has answered. */
let answered = false;

/**
 * @param {boolean} choosing  false while connecting (a caption), true once that
 *                            has failed (a menu, if there is anywhere to go).
 */
function paintInstances(choosing) {
    const mount = ui.instances;
    if (!mount) return;

    const instances = knownInstances();
    const current = paintedHostId ? instances.find((e) => e.id === paintedHostId) : null;
    const others = instances.filter((e) => e.id !== paintedHostId);

    if (closeMenu) closeMenu();
    closeMenu = null;
    mount.replaceChildren();

    if (!choosing || others.length === 0) {
        // An identifier this browser has never reached names nothing it can
        // show — and only a page that has given up may say so out loud, never
        // once the machine has answered.
        const label = current ? current.name : choosing && !answered ? 'No server found' : '';
        if (!label) {
            mount.hidden = true;
            return;
        }
        mount.hidden = false;
        mount.className = 'instance-menu';
        const span = setText(document.createElement('span'), label);
        span.className = 'instance-name';
        span.title = label;
        mount.appendChild(span);
        return;
    }

    const label = current ? current.name : 'Choose a machine';
    mount.hidden = false;

    mount.className = 'instance-menu has-menu';

    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'instance-btn';
    btn.setAttribute('aria-haspopup', 'menu');
    btn.setAttribute('aria-expanded', 'false');
    btn.title = 'Switch to another machine';
    const name = setText(document.createElement('span'), label);
    name.className = 'instance-name';
    btn.appendChild(name);
    const caret = document.createElement('span');
    caret.className = 'instance-caret';
    caret.appendChild(ICON_CARET());
    btn.appendChild(caret);

    const panel = document.createElement('div');
    panel.className = 'instance-panel';
    panel.setAttribute('role', 'menu');
    panel.hidden = true;
    const title = setText(document.createElement('p'), 'Your machines');
    title.className = 'instance-panel-title';
    panel.appendChild(title);

    for (const entry of others) {
        const item = document.createElement('button');
        item.type = 'button';
        item.className = 'instance-item';
        item.setAttribute('role', 'menuitem');
        const icon = document.createElement('span');
        icon.className = 'instance-item-icon';
        icon.appendChild(ICON_MONITOR());
        item.appendChild(icon);
        const label2 = setText(document.createElement('span'), entry.name);
        label2.className = 'instance-item-name';
        item.appendChild(label2);
        // The identifier is what the address is built from, not the stored URL:
        // that URL was written by another page and this one is about to
        // navigate to it. Same origin, same shape, nothing to trust.
        item.addEventListener('click', () => {
            location.href = `/${entry.id}`;
        });
        panel.appendChild(item);
    }

    mount.appendChild(btn);
    mount.appendChild(panel);

    const onDocClick = (e) => {
        if (!mount.contains(e.target)) closeMenu();
    };
    const onKeyDown = (e) => {
        if (e.key === 'Escape') {
            closeMenu();
            btn.focus();
        }
    };

    closeMenu = () => {
        document.removeEventListener('click', onDocClick);
        document.removeEventListener('keydown', onKeyDown);
        panel.hidden = true;
        btn.setAttribute('aria-expanded', 'false');
        mount.classList.remove('is-open');
    };

    btn.addEventListener('click', (e) => {
        e.stopPropagation();
        if (!panel.hidden) {
            closeMenu();
            return;
        }
        panel.hidden = false;
        btn.setAttribute('aria-expanded', 'true');
        mount.classList.add('is-open');
        document.addEventListener('click', onDocClick);
        document.addEventListener('keydown', onKeyDown);
    });
}

/* ── Forgetting the machine that did not answer ────────────────────────────
 *
 * A browser that has been to many machines keeps every one of them in its
 * menu, including the one that was retired, sold or reinstalled under a new
 * identifier. Opening it lands here, on "Not connected", for good — and the
 * row stays in every menu after that. So this page, which is exactly where
 * that machine shows itself to be gone, offers to drop it.
 *
 * Discreet on purpose: the usual reason for this page is a machine that is
 * merely switched off, and the offer must not read as the thing to do about
 * it. Only offered for a machine that is in the list — there is nothing to
 * remove otherwise — and the removal is from this browser only: the machine,
 * its pairing and its address are untouched, and opening that address again
 * once it answers puts it back.
 *
 * Once it is done the page stops calling that machine: the person has just
 * said they are done with it, and a handover a minute later would put the row
 * straight back.
 */
let forgotten = false;

function paintForget(show) {
    const btn = ui.forget;
    if (!btn) return;
    const listed = !!paintedHostId && knownInstances().some((e) => e.id === paintedHostId);
    btn.hidden = !show || forgotten || !listed;
}

if (ui.forget) {
    ui.forget.addEventListener('click', () => {
        if (!paintedHostId) return;
        forgetInstance(paintedHostId);
        forgotten = true;
        dropOverdue();
        paintForget(false);
        if (ui.note) ui.note.textContent = 'Removed from this browser’s list of machines.';
        paintInstances(true);
    });
}

/* ── Starting over by hand ─────────────────────────────────────────────────
 *
 * Beside "Not connected", in the same quiet voice as the removal above: a
 * reload of the page, for whoever would rather not wait for its own tries
 * (connectWhenReachable). Pressing F5 does the same, and a phone has no F5,
 * nor any reload that is not tucked away in a menu.
 *
 * Only under "Not connected", and only for an address that names a machine.
 * "Not opened" is a verdict on what the machine serves, and a reload would
 * only ask for it again; an address that names nothing names nothing a second
 * time either.
 */
function paintReload(heading) {
    if (ui.reload) ui.reload.hidden = heading !== 'Not connected' || !paintedHostId;
}

if (ui.reload) ui.reload.addEventListener('click', () => location.reload());

const STAGE_WORDS = {
    identity: 'Preparing this browser…',
    calling: 'Looking for your machine…',
    binding: 'Checking it is really yours…',
    connecting: 'Opening a direct connection…',
    ready: 'Connected.',
};

// Where each stage sits on the bar. Guesses, but ordered ones: the share left
// to the download is the part with a real denominator, and it is the largest.
const STAGE_PROGRESS = {
    identity: 0.06,
    calling: 0.12,
    binding: 0.22,
    connecting: 0.3,
    ready: 0.38,
};
const MANIFEST_AT = 0.45;
const SHELL_AT = 0.92;
/* How many of the application's files are fetched at once (see fetchShell). */
const SHELL_FETCH_WORKERS = 12;

/**
 * What the cache currently holds, if anything usable.
 *
 * Two things have to match, and both for the same reason — the cache is a copy
 * of ONE machine's interface at ONE version:
 *
 *   the host   two machines are reached through the same origin here, so an
 *              unstamped cache would serve the first machine's application for
 *              the second. Same product, possibly a different build.
 *   the version  an update on the host has to reach the browser.
 *
 * Stored in localStorage rather than in the cache itself because it must be
 * readable before deciding whether to open the cache at all.
 */
function cachedStamp() {
    try {
        return JSON.parse(localStorage.getItem('mw-shell-stamp') || 'null');
    } catch {
        return null;
    }
}

function writeStamp(hostId, version) {
    try {
        localStorage.setItem('mw-shell-stamp', JSON.stringify({ hostId, version }));
    } catch {
        /* the application still runs; only the next start pays for it again */
    }
}

/* ── Only the official interface ──────────────────────────────────────────
 *
 * Every machine reached through here shares this one origin, and so does the
 * interface each of them serves: whatever it runs, it runs beside the pairing
 * keys and the sessions of every other machine this browser knows (D26). The
 * machine itself cannot be vouched for — it is its owner's, key and disk
 * included — but the code it sends can. So every file is held against the list
 * of the release the machine says it runs (official.js), before it is stored:
 * a file that differs stops the start with nothing of it run, and a file that
 * is not part of the interface is never stored, so never served.
 *
 * How strictly depends on where this page was served from (interfacePolicy):
 * the staging server refuses, and production too while PRODUCTION_ENFORCES is
 * set; otherwise production only reports. A build between two releases has no
 * list; the staging server lets it through, and its own hashes keep the cache
 * honest as before.
 */
const policy = interfacePolicy(location.hostname);

/** The machine serves an interface that is not the official one. */
function refusal(why) {
    const err = new Error('This machine serves a modified interface.');
    err.hint = 'MoonlightWeb only opens the official one, so nothing from it was run.';
    err.refused = true;
    err.why = why;
    return err;
}

/** Said in the console of a production page while it only reports. */
function reportOnly(why) {
    console.warn(
        `[MW] Interface check: ${why} — this machine will be refused once production enforces the check`,
    );
}

/**
 * What this machine's interface is held against.
 *
 * @returns {Promise<{version: string|null, list: Map<string, string>|null, enforce: boolean}>}
 *   `list` null where none applies; `enforce` whether a difference stops the start
 */
async function officialCheck(manifestVersion) {
    const version = appVersionOf(manifestVersion);
    let list = null;
    try {
        list = await fetchList(version);
    } catch (e) {
        // The introduction server could not say, which is no verdict on the
        // machine: a refusal here would be a lie.
        if (policy.enforce)
            throw new Error(`this page could not check it (${e.message}) — reload the page`);
        console.warn(`[MW] Interface check skipped: ${e.message}`);
        return { version, list: null, enforce: false };
    }
    if (list) return { version, list, enforce: policy.enforce };

    const why = `version ${version || manifestVersion} is not an official release`;
    if (!isRelease(version) && policy.unreleasedAllowed) {
        console.info(
            `[MW] Interface check: ${version || manifestVersion} is a build between releases, let through here`,
        );
    } else if (policy.enforce) {
        throw refusal(why);
    } else {
        reportOnly(why);
    }
    return { version, list: null, enforce: false };
}

/**
 * Whether the cache holds what this machine's interface should be: the official
 * one, file for file, where a list applies — this machine's own hashes
 * otherwise, as before. Where production only reports, the list's verdict is
 * said and the hashes decide, unless `report` is false: the download has
 * just said it, and the console would show the same line twice.
 */
async function shellIsTrusted(cache, files, manifest, check, { report = true } = {}) {
    if (check.list) {
        const { ok, differs } = await cacheMatchesList(cache, check.list, location.origin, {
            prune: check.enforce,
        });
        if (check.enforce) return ok;
        if (report && differs.length)
            reportOnly(`${differs.join(', ')} differ from the official ${check.version}`);
    }
    return cacheMatchesManifest(cache, files, manifest.sha256);
}

/** The code the machine answers a session cookie of another pairing key with. */
const KEY_MISMATCH = 'session_key_mismatch';

/**
 * Is this the machine refusing our session cookie because it belongs to another
 * pairing key? A 401 carrying exactly that code, nothing else: any other answer,
 * or a body that does not read, is left to the ordinary failure. Read from a
 * clone, so the caller still has the response whole.
 */
async function isKeyMismatch(response) {
    if (response?.status !== 401) return false;
    try {
        const body = await response.clone().json();
        return body?.error === KEY_MISMATCH;
    } catch {
        return false;
    }
}

/**
 * Tell the application, for this machine and this tab only, that its PIN screen
 * is shown because this browser has a new pairing key. The application reads it
 * once and removes it (see keyRenewed in frontend/js/util/pairingCrypto.js).
 */
function markKeyRenewed(hostId) {
    try {
        sessionStorage.setItem(`mw-key-renewed:${hostId}`, '1');
    } catch {
        /* no storage: the PIN screen comes all the same, without the sentence */
    }
}

/**
 * Pull the application down and put it where the service worker will find it.
 *
 * Skipped entirely when the cache already holds this machine's interface at this
 * version — which is the ordinary case, and the difference between an app that
 * opens and one that downloads itself every time.
 *
 * The file list comes from the host rather than from anything published here.
 * Guessing it by reading index.html would miss every module a script imports at
 * runtime, and hard-coding it here would make this page need a release every
 * time the application gained a file. What each of those files must BE is what
 * is published here, per release.
 */
async function fetchShell(tunnel, hostId) {
    say('Checking for updates…', '');

    let manifestResponse = await tunnel.fetch('/api/app/manifest');
    // A browser with a new pairing key (its old one gone from its storage) still
    // holds the session cookie of the old one, and the machine refuses that
    // cookie on this channel. The session is dropped here, once, and the
    // interface asked for again without it: the application then opens on its
    // PIN screen, the one way to a session of this key.
    if (await isKeyMismatch(manifestResponse)) {
        tunnel.forgetSession();
        markKeyRenewed(hostId);
        manifestResponse = await tunnel.fetch('/api/app/manifest');
    }
    if (!manifestResponse.ok) throw new Error('your machine did not describe its interface');
    const manifest = await manifestResponse.json();

    progress(MANIFEST_AT);

    const files = Array.isArray(manifest.files) ? manifest.files : [];
    if (files.length === 0) throw new Error('your machine reported no interface files');

    const check = await officialCheck(manifest.version);

    const stamp = cachedStamp();
    if (stamp && stamp.hostId === hostId && stamp.version === manifest.version) {
        // Trust the stamp only as far as the cache backs it up: a browser may
        // evict a cache without telling anyone, and a stamp pointing at nothing
        // would hand the service worker an empty shelf.
        const cache = await caches.open(SHELL_CACHE);
        if (await cache.match('/index.html')) {
            if (await shellIsTrusted(cache, files, manifest, check)) {
                progress(SHELL_AT);
                return manifest.version;
            }
            console.warn(
                '[MW] The cached interface is not what your machine serves — fetching it again',
            );
        }
    }

    say('Fetching the interface…', 'from your machine, not from here');

    // Start from nothing rather than merging: a file an update removed would
    // otherwise be served forever out of a cache nobody prunes, and a cache
    // half-belonging to another machine is worse still.
    await caches.delete(SHELL_CACHE);
    const fresh = await caches.open(SHELL_CACHE);

    let done = 0;
    const differs = [];
    const unlisted = [];
    // The first thing that went wrong. Every worker stops at it, so the cache is
    // only cleared once nothing more can be written to it.
    let failure = null;
    // A dozen at a time, the largest first. One at a time is needlessly slow over
    // a channel with a round trip; all at once would put the whole application in
    // the host's send queue at the same moment, and the last request would wait
    // out its timeout behind every other answer. Four left the channel half idle
    // 115 ms away (bench of 24/10): each answer waits a round trip before it
    // starts, and more of them in flight fill those waits.
    const queue = shellFetchOrder(files, manifest.sizes);
    const worker = async () => {
        while (!failure) {
            const path = queue.shift();
            if (!path) return;
            try {
                const response = await tunnel.fetch(path);
                if (response.ok) {
                    // Judged BEFORE it is stored: the cache is shared with every
                    // tab of this origin, and none of them may be served a file
                    // that has not passed.
                    const bytes = new Uint8Array(await response.arrayBuffer());
                    const verdict = check.list
                        ? judgeFile(check.list, path, await officialDigest(path, bytes))
                        : 'unchecked';
                    if (verdict === 'differs') differs.push(path);
                    if (verdict === 'unlisted') unlisted.push(path);
                    if (verdict === 'differs' && check.enforce)
                        throw refusal(`${path} is not the file ${check.version} shipped`);
                    if (!(verdict === 'unlisted' && check.enforce) && !failure) {
                        await storeShellFile(
                            fresh,
                            path,
                            new Response(bytes, {
                                status: response.status,
                                headers: response.headers,
                            }),
                        );
                    }
                }
            } catch (e) {
                failure = failure || e;
                return;
            }
            done++;
            progress(MANIFEST_AT + (SHELL_AT - MANIFEST_AT) * (done / files.length));
            say('Fetching the interface…', `${done} of ${files.length} files`);
        }
    };
    await Promise.all(Array.from({ length: SHELL_FETCH_WORKERS }, worker));
    if (failure) {
        await caches.delete(SHELL_CACHE);
        throw failure;
    }
    if (check.list && !check.enforce && differs.length) {
        reportOnly(`${differs.join(', ')} differ from the official ${check.version}`);
    }
    if (check.list && unlisted.length) {
        // Leftovers of an earlier install, often: an installer that does not
        // remove what a release dropped leaves it on the disk, and the machine
        // lists what is on its disk.
        console.info(
            `[MW] Not part of the official ${check.version}, left out: ${unlisted.join(', ')}`,
        );
    }
    if (check.list && !differs.length)
        console.info(`[MW] Interface check: the official ${check.version}`);

    // The navigation the service worker answers is this one, so it has to be
    // there under the name the worker looks for.
    const index = await fresh.match('/index.html');
    if (!index) throw new Error('your machine did not send its main page');
    await fresh.put('/', index.clone());
    // Checked like a cached copy: another page of this origin could have
    // written over it while it came down.
    if (!(await shellIsTrusted(fresh, files, manifest, check, { report: false }))) {
        await caches.delete(SHELL_CACHE);
        throw new Error('the interface changed while it was being fetched');
    }

    writeStamp(hostId, manifest.version);
    return manifest.version;
}

/* Written by the application (HostListView's UPDATE_PENDING_KEY) the moment it
   asks the host to update itself, and removed again if that update fails.

   The installer takes the host down, which closes the connection, which sends
   the application back here — while the new build is still being installed. A
   single attempt then finds the machine offline and says "Not connected" over an
   update that is going perfectly well, and the person has to refresh by hand
   once it is done. With the note present, this page keeps calling instead, for
   as long as an install plus the host coming back can reasonably take. */
const UPDATE_PENDING_KEY = 'mw-update-pending';
const UPDATE_WAIT_MS = 10 * 60 * 1000;
const UPDATE_RETRY_MS = 3000;

function updatePendingSince() {
    try {
        return Number(sessionStorage.getItem(UPDATE_PENDING_KEY) || 0);
    } catch {
        return 0;
    }
}

function clearUpdatePending() {
    try {
        sessionStorage.removeItem(UPDATE_PENDING_KEY);
    } catch {
        /* the note expires on its own */
    }
}

/* ── An attempt that ran out of time ───────────────────────────────────────
 *
 * A call that passes its deadline is reported as a failure, and nothing stops
 * it: on a slow network — a phone on weak 5G — its channel can open a few
 * seconds later. It used to be left to itself. It then opened under a page that
 * had moved on to waiting for its next try, wrote "Connected." over the
 * failure, and went nowhere: the page had to be reloaded (11/11/2026).
 *
 * Such an attempt is now set aside, silent, until the next try. If it opens
 * before then, it is the connection, and the start carries on with it. If it
 * has not, it is put down as the next try starts: one call at a time.
 */
let overdueTunnel = null;

/** Put down whatever attempt was set aside. */
function dropOverdue() {
    if (overdueTunnel) overdueTunnel.close();
    overdueTunnel = null;
}

/** A failed attempt: put down, unless it only ran out of time (see above). */
function setAside(tunnel) {
    dropOverdue();
    if (!tunnel.overdue) {
        tunnel.close();
        return;
    }
    tunnel.onstatus = null;
    overdueTunnel = tunnel;
}

/** The attempt set aside, if and when its channel opens; never settled otherwise. */
function overdueOpens() {
    const tunnel = overdueTunnel;
    return new Promise((resolve) => {
        if (!tunnel) return;
        const take = () => {
            if (overdueTunnel !== tunnel) return;
            overdueTunnel = null;
            tunnel.onlate = null;
            resolve(tunnel);
        };
        if (tunnel.connected) take();
        else tunnel.onlate = take;
    });
}

/**
 * Connect, and while an update this tab started is under way, keep trying.
 *
 * Every failure counts during that window, not only "offline": the relay can
 * also report the host gone, or an attempt can land on the old server in its
 * last seconds and time out. Outside the window, the first failure is final, as
 * it always was.
 */
async function connectThroughUpdate(hostId) {
    const since = updatePendingSince();
    const waitUntil = since ? since + UPDATE_WAIT_MS : 0;
    // No detail: the line under the bar shows the stage when the detail is empty,
    // and that line is the only one visible while this page is working.
    const updateWords = ['Your machine is installing an update — waiting for it…', ''];
    if (Date.now() < waitUntil) say(...updateWords);

    for (;;) {
        const tunnel = new Tunnel(hostId);
        const waiting = Date.now() < waitUntil;
        tunnel.onstatus = (stage) => {
            if (!waiting) say(STAGE_WORDS[stage] || stage, '');
            if (STAGE_PROGRESS[stage]) progress(STAGE_PROGRESS[stage]);
        };
        try {
            await tunnel.connect();
            clearUpdatePending();
            return tunnel;
        } catch (e) {
            if (Date.now() >= waitUntil) {
                clearUpdatePending();
                setAside(tunnel);
                throw e;
            }
            // A failed attempt can leave its relay socket or peer connection
            // open; the next one starts from nothing.
            tunnel.close();
            say(...updateWords);
            await sleep(UPDATE_RETRY_MS);
        }
    }
}

/* When the introduction server restarts — a deploy, a reboot of the machine it
   runs on — every call made in that minute fails: the server is not there, or
   it is back and the machine's own line to it is not yet. One attempt then said
   "Not connected" over something that fixes itself, and the person had to know
   to refresh.

   The page still says it at once — the failure is real while it lasts, and the
   way to another machine is offered as before — and keeps calling underneath
   for about a minute, more slowly as it goes: each call counts against the
   server's limit on attempts per address. The first one through picks the start
   up where it stopped. Only failures the transport marks `transient` are
   retried in that minute: a machine at its connection limit or a page out of
   date is a plain answer, and what needs longer than a minute to pass is left
   to the slower tries below. */
const PASSING_WAIT_MS = 60 * 1000;
const PASSING_PAUSES_MS = [2000, 3000, 5000, 5000, 10000];
const PASSING_NOTE =
    'Trying again every few seconds for a minute — this page carries on by itself as soon ' +
    'as your machine answers.';

/* ── Waiting for the machine to be reachable again ─────────────────────────
 *
 * Past that minute the page used to stop calling. Whatever came back after it —
 * the Wi-Fi after a short cut, the machine after a reboot, the router's ports —
 * went unnoticed until someone thought to refresh, and the page went on saying
 * "Not connected" over a machine that had been answering for a while. A failure
 * that takes longer than a minute to pass got no second try at all: "no direct
 * connection", from a phone on 5G or an office Wi-Fi while the router's UPnP
 * was off, failed once and for good (06/11/2026).
 *
 * So the page keeps trying under the failure for half an hour, and carries on
 * by itself with the first try that gets through. Slowly — 30 s, 45 s, a
 * minute, a minute and a half, then every two — because each try counts
 * against the introduction server's limit on attempts per address (30 a
 * minute), and a try at a machine that answers but cannot be reached costs it a
 * peer connection for the whole deadline. Half an hour of it is about fifteen
 * calls.
 *
 * Nothing is tried that cannot get through, and nothing that could is put off:
 *
 *   the network back  the browser's `online` event: a try a second later,
 *                     whatever the pause had left, since this is the likeliest
 *                     moment of all. After the half hour it starts another one:
 *                     the network changing is news, and worth the calls.
 *   no network        while the browser says it has none, no try at all; the
 *                     event above ends that.
 *   put away          no try either. A failed page starts over the moment it is
 *                     shown again (see "Coming back to a page that had
 *                     failed"), which is sooner than any pause.
 *   removed           once the person has dropped the machine from the list,
 *                     the page stops calling it (see paintForget).
 *
 * The failure stays on screen as it is, its own explanation included, since
 * that is still the best account of what is wrong. One sentence after it says
 * what the page is doing about it, and another says when it has stopped.
 */
const WATCH_MS = 30 * 60 * 1000;
const WATCH_PAUSES_MS = [30000, 45000, 60000, 90000, 120000];
/* Between the network coming back and the try: the event fires as the link
   comes up, before an address or a name server is necessarily there. */
const ONLINE_GRACE_MS = 1000;
const WATCH_NOTE =
    'This page keeps trying and carries on by itself as soon as your machine can be reached.';
const WATCH_OVER_NOTE = 'This page has stopped trying. Reload it to try again.';

/** A failure worth trying again under: one that can pass by itself. */
function mayPass(e) {
    return !!(e.transient || e.mayPass);
}

/* How many times the network has come back, and whoever is waiting for it. */
let onlineCount = 0;
let onOnline = null;
window.addEventListener('online', () => {
    onlineCount++;
    if (onOnline) onOnline();
});

/** @p ms, or until the network comes back; Infinity waits for the network alone. */
function sleepOrOnline(ms) {
    return new Promise((resolve) => {
        let timer = null;
        const done = () => {
            clearTimeout(timer);
            onOnline = null;
            resolve();
        };
        if (Number.isFinite(ms)) timer = setTimeout(done, ms);
        onOnline = done;
    });
}

/** Until the page is shown or put away, or the network comes back. */
function nextChange() {
    return new Promise((resolve) => {
        const done = () => {
            document.removeEventListener('visibilitychange', done);
            window.removeEventListener('online', done);
            resolve();
        };
        document.addEventListener('visibilitychange', done);
        window.addEventListener('online', done);
    });
}

/**
 * The wait before the next try: @p ms, or a second once the network comes back
 * (or came back since @p seen, while the last try was still out). Held for as
 * long as the browser says it has no network, or the page is put away.
 */
async function waitForNextTry(ms, seen) {
    if (onlineCount === seen) await sleepOrOnline(ms);
    let woken = onlineCount !== seen;
    for (;;) {
        if (woken) await sleep(ONLINE_GRACE_MS);
        if (navigator.onLine !== false && document.visibilityState !== 'hidden') return;
        const before = onlineCount;
        await nextChange();
        woken = onlineCount !== before;
    }
}

/** The line under the failure, rewritten in place: fail() again would close a
 *  menu the person may have open. Left alone while the page wears its opening
 *  look for being put away. */
function sayNote(text) {
    if (ui.note && document.body.dataset.state === 'failed') ui.note.textContent = text;
}

/** A try that reached the machine: the caption may no longer deny that it did. */
function noteAnswered(e) {
    if (!e.answered || answered) return;
    answered = true;
    // Only a dead caption says "No server found", and repainting it closes
    // nothing; a menu is left as it is under the person's hand.
    if (!closeMenu && document.body.dataset.state === 'failed') paintInstances(true);
}

/** The explanation under a failure: its own when it has one. */
function failureHint(e) {
    return (
        e.hint ||
        'If your machine is switched off or has no internet access, nothing here ' +
            'can reach it. That is by design, not a fault.'
    );
}

/* Written when this page hands a tab over to a machine, and never removed: the
   application does not know about it, which is the point. A tab that comes
   back here for the machine it had open has watched that machine go away
   under it — an update, a restart, a reboot — rather than typed the address of
   one that is switched off.

   That is the case the update note above covers, except when the host's own
   application is too old to write that note: 0.3.1 updating to 0.4.0 came
   back here as a plain failure, gave up after a minute, and a Windows install
   takes longer than that (18/10/2026). Such a tab keeps calling, slowly and
   with nothing new on screen, for as long as an update may take. */
const OPENED_HOST_KEY = 'mw-opened-host';
const OPENED_RETRY_MS = 10000;

function openedHostHere() {
    try {
        return sessionStorage.getItem(OPENED_HOST_KEY) || '';
    } catch {
        return '';
    }
}

function rememberOpenedHost(hostId) {
    try {
        sessionStorage.setItem(OPENED_HOST_KEY, hostId);
    } catch {
        /* a failure after a restart gives up after a minute, as before */
    }
}

/**
 * Show a failure that may pass, and keep calling under it.
 * @returns {Promise<Tunnel | null>} the tunnel once a call gets through, or null
 *   once the page has given up and shows the last failure for good
 */
async function connectThroughRestart(hostId, first) {
    const startedAt = Date.now();
    let last = first;
    // What a restart of the introduction server looks like: every few seconds,
    // for a minute.
    if (first.transient) {
        fail(first.message, PASSING_NOTE);
        const giveUpAt = startedAt + PASSING_WAIT_MS;
        for (let i = 0; ; i++) {
            const pause = PASSING_PAUSES_MS[Math.min(i, PASSING_PAUSES_MS.length - 1)];
            if (Date.now() + pause > giveUpAt) break;
            await sleep(pause);
            // One call at a time, whatever the last one left behind.
            dropOverdue();
            if (forgotten) return null;
            const tunnel = new Tunnel(hostId);
            try {
                await tunnel.connect();
                return tunnel;
            } catch (e) {
                setAside(tunnel);
                last = e;
                if (!e.transient) break;
                // The words can change underneath — the server back, the
                // machine not yet. Only the words: fail() again would close a
                // menu the person may have open.
                say('Not connected', e.message);
            }
        }
    }
    return connectWhenReachable(hostId, last, startedAt);
}

/**
 * Past that minute, or straight away for a failure that takes longer to pass:
 * the failure on screen as it is, and a try now and then under it until one
 * gets through (see "Waiting for the machine to be reachable again").
 */
async function connectWhenReachable(hostId, first, startedAt) {
    let last = first;
    if (last.answered) answered = true;
    if (!mayPass(last)) {
        dropOverdue();
        fail(last.message, failureHint(last));
        return null;
    }
    fail(last.message, `${failureHint(last)} ${WATCH_NOTE}`);

    // The machine this tab had open is called every 10 s for as long as an
    // update of it may take (see OPENED_HOST_KEY), and then like any other.
    const openedHere = openedHostHere() === hostId;
    let watchUntil = startedAt + WATCH_MS;
    let slow = 0;
    for (;;) {
        if (forgotten) {
            dropOverdue();
            return null;
        }
        const seen = onlineCount;
        const updating =
            openedHere &&
            last.transient &&
            Date.now() + OPENED_RETRY_MS < startedAt + UPDATE_WAIT_MS;
        const pause = updating
            ? OPENED_RETRY_MS
            : WATCH_PAUSES_MS[Math.min(slow, WATCH_PAUSES_MS.length - 1)];
        const due = Date.now() + pause <= watchUntil;
        if (!due) sayNote(`${failureHint(last)} ${WATCH_OVER_NOTE}`);
        // The wait ends early if the attempt that ran out of time opens after all.
        const late = await Promise.race([
            waitForNextTry(due ? pause : Infinity, seen),
            overdueOpens(),
        ]);
        if (forgotten) {
            dropOverdue();
            if (late) late.close();
            return null;
        }
        if (late) return late;
        dropOverdue();
        if (!due) {
            // The network came back after the half hour: another one.
            watchUntil = Date.now() + WATCH_MS;
            slow = 0;
            sayNote(`${failureHint(last)} ${WATCH_NOTE}`);
        } else if (!updating) {
            slow++;
        }

        const tunnel = new Tunnel(hostId);
        try {
            await tunnel.connect();
            return tunnel;
        } catch (e) {
            setAside(tunnel);
            if (forgotten) {
                dropOverdue();
                return null;
            }
            last = e;
            noteAnswered(e);
            if (!mayPass(e)) {
                dropOverdue();
                fail(e.message, failureHint(e));
                return null;
            }
            say('Not connected', e.message);
            sayNote(`${failureHint(e)} ${WATCH_NOTE}`);
        }
    }
}

/**
 * The revision of the service worker this page needs where the check is
 * enforced: the first that serves only the files this page checked (sw.js,
 * SW_REVISION). A worker older than this answers nothing when asked.
 */
const WORKER_REVISION = 2;
/**
 * How long an older worker has to make way for the current one. The browser
 * activates the new worker only once the old one has finished what it was
 * doing, and that worker gives a request it handed to a page up to 30 s
 * (sw.js, CLIENT_TIMEOUT_MS): one in flight from another tab must not make this
 * start say "out of date".
 */
const WORKER_UPDATE_MS = 35000;

/** The revision @p worker answers with, or 0 for one too old to answer. */
function workerRevision(worker) {
    return new Promise((resolve) => {
        const channel = new MessageChannel();
        const timer = setTimeout(() => resolve(0), 1000);
        channel.port1.onmessage = (event) => {
            clearTimeout(timer);
            resolve(Number(event.data?.revision) || 0);
        };
        worker.postMessage({ type: 'mw-sw-revision' }, [channel.port2]);
    });
}

/**
 * The worker in charge, once it is one this page may hand over to: an older
 * one is asked to update, and its successor takes over at once (sw.js,
 * skipWaiting). The browser looks for that update by itself after a
 * navigation, so this usually answers on the first try — the wait is only for
 * the first start after a release of this file.
 *
 * @returns {Promise<ServiceWorker|null>} null if none came within the time
 */
async function currentWorker(registration) {
    const giveUpAt = Date.now() + WORKER_UPDATE_MS;
    for (;;) {
        const active = registration.active;
        if (active && (await workerRevision(active)) >= WORKER_REVISION) return active;
        if (Date.now() >= giveUpAt) return null;
        try {
            await registration.update();
        } catch {
            /* asked again on the next turn */
        }
        await sleep(500);
    }
}

async function main() {
    const hostId = hostIdFromLocation();

    // The caption first — the name of the machine being called, when this
    // browser knows it. fail() is what turns it into a way out; nothing else
    // has to, because every ending that is not a failure is a handover.
    paintedHostId = hostId;
    paintInstances(false);

    if (!hostId) {
        fail(
            'This address does not name a machine.',
            'A MoonlightWeb link ends in a 26-character identifier. Your machine shows ' +
                'its own on its settings page and in its tray menu.',
        );
        return;
    }

    if (!('serviceWorker' in navigator)) {
        fail(
            'This browser cannot run the application this way.',
            'Service workers are unavailable — often because the page is in a private ' +
                'window, or because they are disabled in the browser’s settings.',
        );
        return;
    }

    let tunnel;
    try {
        tunnel = await connectThroughUpdate(hostId);
    } catch (e) {
        // The failure names its own explanation when it has a better one than
        // "your machine is off" — a connection that was refused by the network
        // rather than never answered has nothing to do with the machine.
        if (!mayPass(e)) {
            // Final: nothing is left running under it.
            dropOverdue();
            if (e.answered) answered = true;
            fail(e.message, failureHint(e));
            return;
        }
        tunnel = await connectThroughRestart(hostId, e);
        if (!tunnel) return;
        if (forgotten) {
            tunnel.close();
            return;
        }
        resume();
    }
    // Whatever fails from here on, a machine answered.
    answered = true;

    if (tunnel.firstContact) {
        // Said once, and said honestly: this is the connection the pinning
        // cannot protect, so the only defence available is the user's own eyes.
        console.info(
            '[MW] First connection to this machine — its identity key has been remembered. ' +
                'You can compare it with the fingerprint shown on the machine itself.',
        );
    }

    try {
        await fetchShell(tunnel, hostId);
    } catch (e) {
        if (e.refused) {
            // Nothing of it was run, and nothing more is asked of it.
            console.warn(`[MW] Refused: ${e.why}`);
            tunnel.close();
            fail(e.message, e.hint, 'Not opened');
            return;
        }
        fail(`The interface did not come through: ${e.message}.`, '');
        return;
    }

    say('Starting…', '');
    let registration;
    try {
        await navigator.serviceWorker.register('/sw.js', { scope: '/' });
        registration = await navigator.serviceWorker.ready;
    } catch (e) {
        fail(`This browser refused to install the application: ${e.message}.`, '');
        return;
    }
    // Asked while the bar catches up, which it does for over a second anyway.
    const worker = policy.enforce ? currentWorker(registration) : null;

    // Everything real is done. The rest is the bar catching up, its moment at
    // the end, and the floor on how briefly this page may exist.
    await settle();

    // Tell the worker the cache was just checked: it hands the cached
    // interface only to a navigation that follows one (sw.js, R1). In its
    // memory, not in storage, which every page of this origin can write.
    //
    // Where the check is enforced, only a worker that serves nothing but the
    // checked files is told: an older one would hand a file the cache lacks
    // to the machine for (sw.js, SW_REVISION). Elsewhere the older word goes
    // too, so the worker in place keeps opening as it always did.
    const current = worker ? await worker : registration.active;
    if (worker && !current) {
        fail('This page is out of date — reload it.', '');
        return;
    }
    try {
        current?.postMessage({ type: 'mw-shell-verified' });
        if (!worker) current?.postMessage({ type: 'mw-shell-checked' });
    } catch {
        /* the navigation below comes back here, and says so if it loops */
    }

    // Remembered so that stream.{domain} on its own — no identifier — opens the
    // machine this browser last used, rather than an application with nothing
    // behind it.
    rememberLastHost(hostId);

    // The application draws this same seal on every start, because every later
    // start makes the same connection with nothing to download. Leave it a note
    // saying the seal has just been shown, or the first visit to a machine
    // would show it twice in a row. The application reads this once and deletes
    // it, so only this handover is covered — a refresh a second later shows the
    // seal, which is the point of it being there at all.
    try {
        sessionStorage.setItem('mw-seal', String(Date.now()));
    } catch {
        /* worst case the seal is shown twice; nothing breaks */
    }
    rememberOpenedHost(hostId);

    // The identifier moves from the path to the fragment. The application uses
    // ordinary absolute paths for its own routes and its own assets, and a
    // prefix in the path would break every one of them; a fragment is invisible
    // to all of it and still survives a reload.
    //
    // A host key rides along when the link carried one — it arrived in the
    // fragment and it stays there, because this page hands over by navigating
    // and a query would put it in the introduction server's next request line.
    // The application spends it and strips it; nothing here reads it.
    //
    // An invitation token rides along the same way and for the same reason, with
    // one difference: it is not spent. It is what the guest's page IS, so it
    // stays in the fragment and survives every reload of that page.
    //
    // The path, freed by that same move, is where the link says which page it
    // meant. The machine's own tray asks for /admin outright; an invitation does
    // not have to ask, because a token is only ever for the guest page and
    // landingPathFromLocation() reads that off it. Everything else asks for
    // nothing and lands at the root, which is what every link did before this.
    //
    // A link straight to one app (go=, issue #63) rides along too, for the same
    // reason as the key: the fragment is the one part of an address the
    // introduction server never sees. Not with an invitation: a guest's page
    // opens what it was invited to and nothing else.
    const key = hostKeyFromLocation();
    const share = shareTokenFromLocation();
    const appLink = share ? null : appLinkFromLocation();
    const landing = landingPathFromLocation() || '/';
    const target =
        `${landing}#${hostId}` +
        (key ? `&k=${encodeURIComponent(key)}` : '') +
        (share ? `&t=${encodeURIComponent(share)}` : '') +
        (appLink ? `&go=${appLink}` : '');

    // Handing over to an address that differs from this one only by its
    // fragment — or not at all — is not a navigation. It is a jump within the
    // page: nothing loads, and this one would sit on a finished seal forever.
    //
    // That is the ordinary case after a hard refresh, and it is the whole
    // reason this branch exists. A hard refresh is precisely the reload that
    // bypasses the service worker, so it lands here rather than on the
    // application — and the address it lands on is the application's own, which
    // this page is trying to hand over to.
    //
    // Note what is compared, because comparing the whole address is the trap:
    // the application does not keep the identifier in the address bar. Its
    // router rewrites the URL to a bare "/" whenever it returns to the host list
    // (history.replaceState in app.js), fragment and all. So after any use of
    // the application the address is "/" while the target is "/#<id>", which
    // differ — and yet replace() still loads nothing, because a fragment is all
    // that separates them. Everything up to the fragment is what decides
    // whether a document is fetched.
    const targetUrl = new URL(target, location.href);
    const sameDocument =
        targetUrl.origin === location.origin &&
        targetUrl.pathname === location.pathname &&
        targetUrl.search === location.search;

    if (sameDocument) {
        // Guarded, because a reload that landed back here would do it all
        // again. The note is removed by the application the moment it starts,
        // so finding one still here means the last reload never reached it —
        // looping would only flash the seal forever. Say so and stop.
        let previous = 0;
        try {
            previous = Number(sessionStorage.getItem('mw-handover-reload') || 0);
        } catch {
            /* no session storage; only the guard is lost */
        }
        if (previous && Date.now() - previous < RELOAD_GUARD_MS) {
            fail(
                'The application is installed but did not start.',
                'Close this tab and open your machine’s link again.',
            );
            return;
        }
        try {
            sessionStorage.setItem('mw-handover-reload', String(Date.now()));
        } catch {
            /* nothing kept; the reload below still happens */
        }

        // Put the fragment in place before reloading, since the reload is what
        // actually loads and it has to load the right address. replaceState
        // rather than replace(): it rewrites the URL without a history entry
        // and without a fragment navigation on the way out.
        if (targetUrl.hash !== location.hash) {
            try {
                history.replaceState(history.state, '', target);
            } catch {
                /* the fragment stays as it was; the identifier is in session
                   storage either way, which is where the application looks
                   when the address carries none */
            }
        }

        location.reload();
        return;
    }

    location.replace(target);
}

main().catch((e) => fail(e.message, ''));
