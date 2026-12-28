---
name: pr-gate
description: The checks a change must pass before it is committed or proposed - which gate for which kind of change, the exact commands, how to read their result and what "not run" means. Load it before running tests or format checks, or before calling a change done.
user-invocable: false
---

# The gates

A gate either ran and passed, ran and failed, or did not run. Report which, for each one. A
gate that did not run is never a pass.

## Which gates for which change

| The change touches | Run |
|---|---|
| `frontend/` (JS, locales, tests) | Frontend check, frontend tests |
| `backend/src`, `backend/tests` | C++ format, backend tests |
| both | all four |
| `docs/`, `*.md` only | none; check links and that every command was copied from a real source |
| `.github/`, `scripts/`, installers, Docker | the gates of what they build, plus a security review |

When in doubt, run everything with the single command below.

## Commands

**Everything, with coverage** (Git Bash on Windows; on Linux and macOS the backend half is
skipped with a notice):

```bash
bash scripts/run-tests.sh
```

**Frontend check** — Prettier, ESLint and the translation-key check; this is CI's frontend
gate:

```bash
npm --prefix frontend ci           # once per checkout
npm --prefix frontend run check
```

**Frontend tests** — Vitest:

```bash
npm --prefix frontend test
```

Run each gate as one plain command from the repository root, exactly as written: no `cd`,
no `;`, no pipe, no `echo` of the exit status. The harness allows these forms without a
prompt and refuses compound ones. The exit status is in the tool result. Run a gate once;
when the output is cut, re-run only the failing file
(`npm --prefix frontend test -- test/<Name>.test.js`).

**Backend tests** — Qt Test, Windows only; rebuilds `backend/tests/build` from scratch each
time (a few minutes), then the coverage gate when OpenCppCoverage is installed. `QTDIR` must
point at the Qt 6.11 kit:

```bash
cmd //c backend/tests/run_coverage.bat
```

**C++ format** — clang-format 19.1.7 with `backend/.clang-format`, on the files the change
touches only. The exact commands are in `CLAUDE-LAN-DEV-SETUP.md` section 10.

## Reading the result

- Frontend check: exit status 0, and each of its three steps printed no error. Read each
  step: a non-zero status can hide which one failed.
- Frontend tests: the Vitest summary line (`Test Files … passed`, no `failed`).
- Backend tests: the line `Backend TNR: N/N checks passed`, and the coverage gate line when
  coverage ran. Search the output for whole-word `FAIL` or `FAILED`.
- Coverage: 70% on the pure-logic units that are in scope. A change that drops it below the
  gate needs a test, not a lower gate.

## Known traps

- On a Windows checkout with `core.autocrlf=true`, tests that read `frontend/index.html`
  from disk (`officialInterface.test.js`, `bootInterfaceCheck.test.js`) can fail on line
  endings alone. Report them as failing with that note; do not change the tests or the file
  to make them pass. CI runs on LF.
- A red translation-key check that only names keys the change did not add is not caused by
  the change. Report the keys; do not add placeholder translations.
- `npm run check` fails on files you did not touch: tool versions differ from the lockfile.
  Use `npm ci`, not `npm install`.
- clang-format on Windows may re-wrap an untouched line that contains a non-ASCII character
  such as `—`; CI (Linux) accepts the original. Keep only the hunks on lines the change wrote.
- On Linux and macOS the backend suite does not run locally. Report it as not run; the pull
  request's CI runs it on Windows.
- `npm run typecheck` is advisory. Report new errors on changed files; it does not block.
- A failure on an untouched checkout is not the change's doing. Report it with its output;
  do not patch around it.

## What the gates do not cover

The streaming pipeline (relays, shim, WebRTC, transports) is not unit-tested. A change there
needs a manual check on a running instance: say which devices, browsers and networks were
used, and which were not.
