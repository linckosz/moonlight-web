---
name: dev-instance
description: How to run, inspect and stop an isolated development instance of the server (--dev) next to an installed one - ports, logs, operator commands, what must never be touched. Load it before starting the server to check a change by hand, or when helping a user diagnose their own installation.
user-invocable: false
---

# The development instance

`--dev` starts an isolated instance: its own data folder, its own ports, no single-instance
lock. It runs beside an installed MoonlightWeb without touching it. Always use it for work on
the code.

## Start

```bash
# Windows
build/MoonlightWeb.exe --dev --log build/dev.log
# Linux / macOS
./build/MoonlightWeb --dev --log build/dev.log
```

Start it in the background and note its process id: it is the only process you may stop.

| | Value with `--dev` |
|---|---|
| HTTPS | `48443` — open `https://localhost:48443` |
| HTTP | `48080` (redirects to HTTPS) |
| Signaling base | `48501` |
| Log | the `--log` file; the first lines also go to the default log folder of the dev data folder |

The data folder of a `--dev` instance is named after the product with `-dev` added:

| System | Data folder with `--dev` |
|---|---|
| Windows | `%APPDATA%\MoonlightWeb\MoonlightWeb-dev\` |
| macOS | `~/Library/Application Support/MoonlightWeb/MoonlightWeb-dev/` |
| Linux | `~/.local/share/MoonlightWeb/MoonlightWeb-dev/` |

It holds `server.json`, `logs/` and `cert/`, among others. These files hold secrets
(sessions, tokens, a password hash, a private key): never print or copy them; for diagnosis
read only `logs/`. The installed server uses the sibling folder `MoonlightWeb`: never open
it unless the user allowed it. A binary of the DEV edition
(`-DMW_EDITION=dev`) uses `MoonlightWebDev-dev` in the same place. The name is set in
`backend/src/common/Edition.cpp` (`dataNameFor`).

If the log names another port, use that one. The certificate is self-signed: a browser
warning on the LAN is expected.

All options are in wiki chapter 18.

## Inspect

These talk to the running instance over its local channel, on this machine only. Add `--dev`
to reach the development instance.

| Command | Gives |
|---|---|
| `--status` | URLs, whether the remote line is up, host state |
| `--new-pin` | a new access PIN for one remote browser |
| `--local-request "GET <path>"` | one request to an allowed status route |

Reaching the instance from a phone on the LAN needs firewall rules
(`scripts/dev-firewall-allow.ps1`, run once as administrator). That is the user's action:
explain it, never run it yourself.

## After a change

- Frontend: reload the page with a hard refresh. Still the old code: clear the site data in
  the browser's developer tools, then reload.
- Backend: stop your instance, rebuild, start it again.

## Never

- Never stop, restart, update or reconfigure an installed MoonlightWeb, a GameStream host
  (Sunshine and compatibles) or anything else you did not start.
- Never start without `--dev` on a machine that has MoonlightWeb installed.
- Never print or store a PIN, a session cookie or the output of `--print-link`: that link
  signs its holder in. Do not run `--print-link` at all unless the user asks for it.
- Never turn Internet Access on, and never run `--enable-internet`, on a development
  instance. On a fork the instance is LAN-only (`MW_LAN_ONLY=1`) and must show the
  `[LAN-only]` line at startup; if it does not, stop and report it.
- Never read `.env`.

## Helping a user with their own installation

When a user asks for help with a connection problem and allows you to look at the MoonlightWeb
on their machine:

- Read only: `--status`, the log files, the settings shown by the admin page. Change nothing
  without asking for that exact change.
- Logs can hold addresses and device names. Quote only the lines needed, and never copy them
  into a file that could be committed or into an issue without the user's agreement.
- Give one test at a time, say what each result would mean, and wait for the result before
  the next one. Wiki chapter 10 describes how a browser reaches the server from outside.
