---
name: code-style
description: The house style for MoonlightWeb code - C++17/Qt on the server, vanilla ES6 modules in the browser, comments, naming, error handling, formatting tools. Load it before writing or reviewing code in this repository.
user-invocable: false
---

# House style

Clean, simple, robust. The reader of this code is a contributor with no context: write so
that they can change it without breaking it.

## Everywhere

- **Smallest change that solves the problem.** No speculative abstraction, no option nobody
  asked for, no refactor riding along with a fix.
- **No new dependency** (library, npm package, submodule, CDN) without the maintainer's
  agreement. The frontend ships with no build step and no framework; that is a feature.
- **Match the file you are in**: naming, layout, error handling, log style.
- **Errors are handled where something can be done about them**, and logged once. No silent
  catch, no empty `catch {}`.
- **No dead code, no commented-out code, no leftover debug logging.**
- **Nothing personal in code, comments, tests or fixtures**: no real address, machine name,
  account name or home-directory path. Use documentation ranges (`192.0.2.x`, `example.com`).

## Comments

- English, one or two lines.
- Explain a **constraint or a reason** the code cannot show: why this order, what breaks
  otherwise, which device or browser needs it. Not what the next line does.
- A workaround names what it works around. If it looks like a bug, say that it is not.
- No history in comments ("changed from", "used to"): that is what the commit message is for.
- No mention of tickets, sessions, tools or people that a reader outside the project cannot
  open.

## C++ (server, `backend/`)

- C++17, Qt 6.11. Formatting is `backend/.clang-format`, checked by CI with clang-format
  19.1.7; lint hints in `backend/.clang-tidy`. Format only the files you changed, and keep
  only the hunks on lines you wrote.
- Ownership is explicit: a `QObject` has a parent or a clear owner; a raw pointer that can
  outlive its target is a `QPointer`. Deletion of a `QObject` that may be inside a signal goes
  through `deleteLater()`.
- Cross-thread work goes through queued signals or `QMetaObject::invokeMethod`, never through
  a shared object touched from two threads. Say in a comment which thread a method runs on
  when it is not the object's own.
- Never block the HTTP dispatch: no nested `QEventLoop`, no synchronous network wait.
- Sequencing between objects' lifetimes follows the invariants in `AGENTS.md` (shim before
  relay, new session after `destroyed()`).
- Validate everything that comes from a socket, a file or a command line before use: length,
  range, encoding. Parsing code gets a test.
- A secret is never an argument on a command line and never a log line. Read it from standard
  input or from the environment.
- Platform-specific code stays behind the existing platform split, not behind new `#ifdef`s
  scattered in shared code.

## JavaScript (browser, `frontend/`)

- Vanilla ES6 modules, no framework, no transpiler, no bundler. Prettier
  (`frontend/.prettierrc.json`) and ESLint decide the layout: run `npm run format:fix`, then
  `npm run check`.
- Every string interpolated into HTML goes through the project's `escapeHtml` helper. Prefer
  `textContent` to `innerHTML` when there is no markup.
- User-visible text is never written in a `.js` file: it is a key in `frontend/locales/`,
  present in **every** language file. The check fails otherwise.
- WebSocket and API addresses are built from `window.location.host`, never hard-coded.
- No reorder buffer and no audio gain in JavaScript (see the invariants).
- Feature-detect a browser capability; do not sniff the user agent unless the existing
  `BrowserDetect` module already carries that case.
- Pure logic lives in a module without DOM access, so it can be unit-tested; DOM and device
  glue stays thin.
- A listener, a timer or an object URL that is created is released when its view goes away.

## Scripts, CI and installers

These run on other people's machines with their rights. Quote every variable, fail on error,
download nothing that is not pinned to a version or a hash, and never print a secret. Any
change here needs a security review before it is proposed.

## Commit messages

Conventional Commits, in English: `feat(stream): …`, `fix(webrtc): …`, `docs: …`, `test: …`.
The subject says what changes for the user or the reader, as a sentence. The body gives the
reason when it is not obvious. Look at `git log` for the tone. Add an
`Assisted-by: <tool and model>` trailer when an AI tool helped, and no `Co-Authored-By:` line
for the tool.
