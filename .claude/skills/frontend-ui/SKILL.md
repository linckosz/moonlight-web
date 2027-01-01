---
name: frontend-ui
description: The browser application outside the video path - page boot, views and dialogs, StreamView's mixin files, escaping, CSS, settings storage, TV remote navigation, PWA shell, type checking, the no-build rule. Load it before changing frontend/ code that is not decode, render, audio, input or transport.
user-invocable: false
---

# Frontend UI

One page (`frontend/index.html`) served as static files by the server, running plain ES6
modules with no build step. `frontend/js/app.js` owns navigation: one main view (the host
list) and overlays (admin, settings, the stream). Everything a user reads or clicks outside
the picture itself lives in `frontend/js/ui/`.

## Map

| Path | Owns |
|---|---|
| `frontend/index.html` | The only shell: header, `#main-content`, footer, PWA meta. Served for every frontend route (`/admin`, `/p/<token>`). `?v=__MW_VERSION__` is replaced by the server |
| `frontend/js/bootWatch.js` | A plain `async` script, outside the module graph: reloads once when a module never arrives, then shows a message. Stands down on `window.mwBooted` |
| `frontend/js/app.js` | Entry point. The navigation model is its header comment; `_openOverlay` / `_closeOverlay`; the boot order is at the bottom of the file |
| `frontend/js/ui/*View.js` | A page: `constructor(container, ...)`, `render()`, `destroy()` (`HostListView`, `SettingsView`, `AdminView`, `LoginView`, `SetupView`) |
| `frontend/js/ui/*Dialog.js`, `Toast.js` | Things that open over a page. `ConfirmDialog.js` exports `confirmAction` and `noticeDialog`; `PairDialog` has `show()` / `close()` |
| `frontend/js/ui/StreamView.js` | The stream overlay. Its keyboard, touch, on-screen pad, pen, native touch and fullscreen methods live in `StreamViewKeyboard.js`, `StreamViewTouch.js`, `StreamViewTouchPad.js`, `StreamViewPen.js`, `StreamViewNativeTouch.js`, `StreamViewFullscreen.js` |
| `frontend/js/ui/SettingsView.js` | The settings page; one JSON object in `localStorage` under `mw-streaming-settings` |
| `frontend/js/ui/viewMode.js` | Simple / Advanced for the settings and admin pages (`applyViewMode`, `readViewMode`) |
| `frontend/js/ui/RemoteNav.js` | Arrows and pads on a TV: spatial move, layers, focus memory |
| `frontend/js/ui/icons.js` | `Icons`: inline SVG strings using `currentColor`, sized by CSS |
| `frontend/js/models/` | `Host.js`, `App.js`: what the API returns, as objects |
| `frontend/js/util/escapeHtml.js` | The one HTML escaper |
| `frontend/js/util/BrowserDetect.js` | `IS_TV`, `IS_IOS`, `IS_ANDROID`, `IS_WEBKIT`, `IS_GECKO`, `IS_TOUCH_DEVICE` and the capability probes |
| `frontend/js/util/VersionGuard.js` | Reloads a page left open across an update |
| `frontend/css/` | `tokens.css` (design tokens), `base.css`, `layout.css`, `components.css`, `views/<page>.css`, `stream.css`, `securing.css`, `fonts.css` |
| `frontend/js/vendor/` | The only third-party code: `opus-decoder.min.js`, `qrcodegen-v1.8.0-es5.js` |
| `frontend/js/types/`, `frontend/tsconfig.json` | Ambient declarations and the `checkJs` configuration |
| `frontend/manifest.webmanifest`, `frontend/assets/` | Home-screen install: fullscreen, landscape, icons |
| `frontend/owner-handoff.html`, `frontend/js/ownerHandoff.js` | A second, standalone page with its own stylesheet (`css/views/handoff.css`) |

## Invariants

- **No build step, no framework, no runtime dependency.** `frontend/package.json` holds
  development tooling only. Third-party code is a file copied unmodified into
  `frontend/js/vendor/`, which ESLint and `tsc` skip (`eslint.config.js`, `tsconfig.json`).
- **No inline script, no remote script, stylesheet or font.** The page policy allows
  scripts, stylesheets and fonts from this origin only (`Content-Security-Policy` in
  `backend/src/server/HttpServer.cpp`); fonts are served from this machine (`css/fonts.css`) so that a guest's address never reaches a third party.
- **Every path in the shell is root-absolute** (`/css/...`, `/js/...`, `/locales/...`). The
  same shell answers `/p/<token>`, where a relative path resolves under `/p/` and 404s.
- **Every value interpolated into an HTML template goes through `escapeHtml`**, attributes
  included: app names, box-art addresses and device names come from hosts and other
  browsers. Pinned by `frontend/test/escapeHtml.test.js`. Use `textContent` when there is
  no markup.
- **User-visible text is a catalog key**, read with `t()` or, in `index.html`, with
  `data-i18n` / `data-i18n-attr`. See the `i18n` skill.
- **`destroy()` releases what the view created**: timers, listeners, object URLs. `app.js`
  calls it when an overlay closes.
- **A new file under `frontend/` ships to users** unless excluded in both lists: the
  `install(DIRECTORY ...)` rule in `backend/CMakeLists.txt` and `isDevOnly()` in
  `backend/src/server/StaticFileHandler.cpp`. Change both together.
- **Anything that opens over a page is named in `LAYER_SELECTOR`** (`RemoteNav.js`), or a
  TV's arrows leave it. If it takes typing while a stream runs, it is also listed in
  `StreamView.isLocalKeyboardTarget`, or the keys go to the host.
- **Pure logic lives in a module without DOM access** and is added to `coverage.include`
  in `frontend/vitest.config.js` with its test.

## Known traps

- `StreamView` is assembled at run time: the loop at the bottom of `StreamView.js` copies
  each mixin's prototype methods with `Object.defineProperty` (`Object.assign` would skip
  them). A new mixin file is added to that loop **and** to
  `frontend/js/types/streamview-mixins.d.ts`, which also declares the state a mixin owns.
- `npm run typecheck` is advisory: it is not part of `npm run check` and CI does not run it.
  Do not treat its output as a gate, and do not silence it by loosening `tsconfig.json`.
- Two `StreamView` instances can be alive at once (the standby slot of a seamless quality
  change, owned by `app.js`). Do not keep stream state in module-level variables or look
  elements up by a global id inside a view.
- The host list is rebuilt every few seconds and the settings page on every change. State
  kept on a DOM node is lost; an element that must keep the focus on a TV needs a stable
  `id` or `data-nav-key` (`navKey` in `RemoteNav.js`).
- TV browsers: Back never reaches the page, OK arrives as Enter with an empty `code`, and
  a remote can be handed to the Gamepad API once a stream read the pads. All measured and
  written in the header of `RemoteNav.js`. `readViewMode` always answers Simple on a TV.
- A TV is detected by its screen (Android with `maxTouchPoints` 0), not only by its user
  agent (`detectTv` in `BrowserDetect.js`). `IS_TOUCH_DEVICE` is false there.
- iOS: the Fullscreen API is refused on a canvas, so `StreamViewFullscreen.js` has a CSS
  fallback, and it must never call `webkitEnterFullscreen()`. The installed page
  (`apple-mobile-web-app-capable`) is what gives a true fullscreen there.
- Safari and Firefox block audible autoplay where Chrome lets it through
  (`frontend/js/util/audioAutoplay.js`). Do not move the start of sound away from the
  user's click.
- `frontend/` registers no service worker. The only one, `bootstrap/sw.js`, serves these
  same files when the page was reached through the introduction server
  (`network-reachability`). There every file is checked against the release's list in
  `bootstrap/v1/interfaces/` (CI job `interface-lists`), and `manifest.webmanifest` is
  rewritten by the machine (`backend/src/server/HomeScreenShell.cpp`).
- CSS files are linked one by one in `index.html`. A new stylesheet needs its `<link>`
  there, with `?v=__MW_VERSION__`, or it is never loaded.

## Before you change it

1. Read the header comment of the file you touch; the constraint is usually there.
2. `cd frontend && npm run format:fix && npm run check` (Prettier, ESLint, catalog check).
3. `npm test`. Suites by area: `RemoteNav.test.js`, `ViewMode.test.js`, `Settings*.test.js`,
   `Admin*.test.js`, `HostList*.test.js`, `Login*.test.js`, `ConfirmDialog.test.js`,
   `Toast.test.js`, `bootWatch.test.js`, `VersionGuard.test.js`, `BrowserDetect.test.js`,
   `models.test.js`, `escapeHtml.test.js` (all in `frontend/test/`).
4. A layout, focus, fullscreen or soft-keyboard change is checked on a real phone, tablet
   or TV browser. jsdom proves none of it: name the devices tried and say which were not.
5. A change to what a page looks like comes with a screenshot in the pull request
   (`CONTRIBUTING.md`).

## Read more

- `docs/wiki/04-Frontend.md`: 4.1 File architecture, 4.2 Navigation model, 4.3 StreamView,
  4.7 Quality tooling.
- `docs/wiki/07-Settings-Reference.md`: 7.4 Browser-side preferences (every `localStorage`
  key).
- Skill `ui-design`: colours, type, spacing, which button, dialogs and messages, phone and
  TV rules. Load it for anything a user sees.
- Skills: `code-style`, `testing`, `i18n`; `client-rendering`, `audio`, `input`,
  `controllers` and `webrtc` for what happens inside the stream.
