---
paths:
  - "frontend/**"
---

# Frontend rules

- No build step, no framework, no npm runtime dependency, no CDN. Third-party code is an
  unmodified file in `frontend/js/vendor/` and needs the maintainer's agreement.
- No inline script and no remote script, stylesheet or font: the page policy refuses them.
- Every value interpolated into HTML goes through `escapeHtml`
  (`frontend/js/util/escapeHtml.js`), attributes included. Translated text too.
- No user-visible text in a `.js` or `.html` file: a key in `frontend/locales/`, present in
  all eight language files.
- Paths in `index.html` and in `fetch()` are root-absolute; the same shell is served at
  `/admin` and `/p/<token>`. WebSocket addresses are built from `window.location.host`.
- No reorder buffer. JavaScript never boosts or processes audio: volume stays in 0..1.
- A view releases its timers, listeners and object URLs in `destroy()`.
- A new overlay or dialog is added to `LAYER_SELECTOR` in `frontend/js/ui/RemoteNav.js`,
  or a TV remote cannot stay inside it.
- A new `StreamView` mixin file is added to the loop at the bottom of `StreamView.js` and
  to `frontend/js/types/streamview-mixins.d.ts`.
- A new file here ships to users unless excluded in both `backend/CMakeLists.txt`
  (`install(DIRECTORY ...)`) and `isDevOnly()` in `StaticFileHandler.cpp`.
- Before calling it done: `npm run format:fix`, `npm run check`, `npm test`. What only a
  real phone, tablet or TV can show is reported as tried or "not tested".

For depth, load the `frontend-ui` skill; for code style, the `code-style` skill; for what
the user sees (colours, buttons, dialogs, phone and TV), the `ui-design` skill. Inside the
stream: `client-rendering`, `audio`, `input`, `controllers`, `webrtc`.
