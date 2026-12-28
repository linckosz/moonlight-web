---
name: architecture-map
description: One-page map of the MoonlightWeb repository - processes, the folders of backend/src and frontend/js and what each owns, how a request and a stream travel, where settings, logs, certificates and tests live, and which skill and wiki chapter cover each area. Load it first, before any domain skill.
user-invocable: false
---

# Architecture map

MoonlightWeb is one C++17 / Qt 6 executable (`backend/`, CMake target `mw-server`) that serves a
vanilla JavaScript web app (`frontend/`, ES modules, no build step) and bridges a game stream
to it. It streams either a GameStream host (Sunshine and compatibles) or the machine it runs
on. Everything is wired in `backend/src/main.cpp`, the composition root. This page is for
finding your way; `docs/wiki/02-Architecture.md` has the diagrams, the launch sequence (2.2) and
the code principles (2.5), `docs/wiki/03-Backend.md` the startup order (3.5).

## Processes

| Process | Started as | Owns |
|---|---|---|
| Main server | the executable, no mode flag | HTTP and HTTPS listeners, REST API, auth, settings, host list, the pool of stream slots (`server/SessionPool.h`), every router hole, the rendezvous line, the tray |
| Stream worker | same executable with `--stream-worker`, one per stream slot (`streaming/StreamWorkerHost` in the parent, `streaming/worker/StreamWorkerMain` in the child) | one session: the GameStream client or the native capture and encode engine, the relay, its signaling WebSocket server. JSON lines with the parent over stdin and stdout |
| Worker launcher service | `--worker-service` (Windows, `streaming/WorkerService`) | starts a stream worker as SYSTEM on the console desktop |
| Native host engine | static library `mw-native-host` (`backend/native-host/`), linked into the executable, run inside the stream worker | capture, convert, encode, audio, input injection for the machine itself |
| Linux helpers | `moonlightweb-launch`, `moonlightweb-kms` (`backend/packaging/linux/*.c`) | `moonlightweb-launch` gives the native stream worker `CAP_SYS_NICE` then becomes it; `moonlightweb-kms` holds `CAP_SYS_ADMIN` and hands the worker framebuffers |
| Tray | `TrayManager` in the main server, or a second launch that stays as a tray-only client | tray icon and menu; talks to a server that runs as a service over `server/LocalChannel` |
| One-shot commands | flags such as `--status`, `--new-pin`, `--local-request`, `--update-apply` | talk to the running server and exit; listed in `docs/wiki/18-Command-Line.md` |

## backend/src

| Folder | Owns |
|---|---|
| `main.cpp` | startup order, route registration for health, update, start, quit; session lifecycle and take-over wiring; all cross-class callbacks |
| `server/` | `HttpServer`, `HttpParser`, `RestRouter`, `StaticFileHandler`, `AuthManager`, `RequestGuard`, `ConnectionGuard`, `CertManager`, `AppSettings`, `ControlTunnel`, `ControlChannel`, `LocalChannel`, `ShareManager`, logs archive, error reports |
| `server/routes/` | one file per route group, each with a `register...Routes()` function |
| `backend/` | GameStream client: `NvHTTP`, `NvPairingManager`, `ComputerManager` (host list, mDNS scan), `IdentityManager`; `streambackend/` holds one backend per host kind behind `IStreamBackend.h` |
| `streaming/` | `Session` (one start request), `MoonlightShim`, `NativeMediaEngine`, the relays (`DataChannelRelay`, `MediaTrackRelay`, `StreamRelay`, contract in `RelayBase.h`), `SignalingServer`, `SharedFeed`, input encoding, `worker/` |
| `network/` | `InternetAccessManager`, `RendezvousClient`, `RouterPortAllocator` and UPnP, `StunClient`, `IceMux*` (ports every stream shares), `Tcp443*`, `MdnsAdvertiser`, `UpdateChecker`, `SelfUpdater`, `UpdateApply*` |
| `common/` | `Logger`, `CrashHandler`, `RunFlags`, `Edition`, `RendezvousId`, `PinBinding`, `PairingCrypto`, `PrivilegedPlace`, `Types.h` (`HttpRequest`, `HttpResponse`, `ResponseCallback`) |
| `input/` | a placeholder only; input code is in `streaming/` (`InputEncoder`, `InputCrypto`) and `backend/native-host/src/input/` |
| top-level files | `TrayManager`, `Autostart`, `DisplaySleep`, `HostTranslator`, `ViewerNotices`, `LatencyBeep`, `LatencyFlag` |

Other backend folders: `backend/native-host/` (`src/{audio,capture,convert,core,encode,input,platform}`,
`drivers/`, `tools/`, `tests/`), `backend/tests/` (Qt test runner), `backend/installer/` (Inno
Setup, macOS package), `backend/packaging/` (Linux packages, systemd, launchd, Homebrew, AUR,
Windows service), `backend/third_party/` (submodules `moonlight-common-c`, `libdatachannel`,
`miniupnp`, `qmdnsengine`, and `patches/` applied to them), `backend/libs/windows/` (OpenSSL).

## frontend/js

| Folder | Owns |
|---|---|
| `app.js` | entry point, navigation (one main view plus overlays), congestion ladder |
| `api/` | `BackendClient.js` (every REST call), WebRTC clients (`WebRtcDataChannel.js`, `WebRtcMedia.js`), `IceServers.js`, `LanHttpApi.js` |
| `net/` | the remote-entry side: `tunnelBridge.js`, `lineKeeper.js`, `linkKey.js`, app links |
| `stream/` | decode, pacing, renderers (`renderers/`), input capture, gamepads, latency probes |
| `audio/` | audio pipeline, worklets, microphone uplink |
| `hid/` | HID passthrough of wheels and radios |
| `ui/` | one file per view or dialog (`AdminView.js`, `SettingsView.js`, `StreamView.js`, `ShareBoard.js`...) |
| `util/` | pure helpers: capabilities, auto bitrate, codec choice, `ClientLog.js`, `VersionGuard.js` |
| `i18n/`, `models/`, `types/`, `vendor/` | runtime translation loader, `Host` and `App` models, advisory types, vendored libraries |

Beside it: `frontend/css/`, `frontend/locales/*.json`, `frontend/test/` (Vitest).

## How a request travels

1. `HttpServer` accepts the socket; `ConnectionGuard` drops a banned address before TLS.
2. `HttpParser` parses the buffer; a malformed request is answered 400 and never routed.
3. An `Upgrade` goes to `handleWebSocketUpgrade`: `Origin` check, then a proxy to an internal server.
4. `HttpServer::processRequest` calls `serveRequest(req, Arrival, respond)`: `RequestGuard::evaluate`
   screens it (cross-site, body type, trusted `Host`, admin key) and the privilege flags are set.
5. A path outside `/api/` is a static file (`StaticFileHandler`).
6. An `/api/` path needs a session unless `SessionGate::openWithoutSession` names it.
7. `RestRouter::dispatchAsync` runs the handler, which answers now or later through its
   `ResponseCallback`.

A request off the rendezvous tunnel (`ControlTunnel`), the local channel (`serveLocal`) or
plain HTTP from a listed TV (`serveLanHttp`) enters at step 4 with another `Arrival`.

## How a stream travels

1. The browser posts `/api/hosts/:id/start` (registered in `main.cpp`).
2. The main server picks a slot and starts a stream worker for it.
3. In the worker, `StreamSession` launches or resumes the app on the host, then creates the
   source (`MoonlightShim` for GameStream, `NativeMediaEngine` for this machine) and the relay
   for the requested transport.
4. The answer to `/start` goes out before ICE connects; it names the signaling path.
5. The browser opens `/ws` (or `/wsN` for slot N) on the same HTTPS port; `HttpServer` proxies
   it to the worker's `SignalingServer`.
6. Media flows worker to browser over WebRTC, or over `/ws/stream` as the last resort. If the
   transport fails, the browser starts again with the next `transport_index`.

## Where things live

- Settings: `server.json` in the Qt application data folder, or the `--config` file
  (`server/AppSettings`); keys in `docs/wiki/07-Settings-Reference.md`. Environment values
  come from a `.env` file and build-time defaults (same chapter, section 7.3). Never read `.env`.
- Logs: `logs/` under the data folder, one file per worker; elevated Windows processes write
  under the install folder (`common/PrivilegedPlace`). See `docs/wiki/03-Backend.md`, 3.6, 3.8.
- Certificates: found, loaded or generated by `server/CertManager`; a user-supplied pair is
  named by `cert_pem` and `cert_key` or dropped in the data folder's `cert/` folder.
- Sessions: `sessions.json` in the data folder, token digests only.
- Tests: `backend/tests/` (target `run_tests`, entry `main.cpp`; target `mw-security-tests`,
  entry `security_main.cpp`; `run_juice_tests` for the C ICE tests; `fuzz/`),
  `backend/native-host/tests/` (target `mw-native-tests`), `frontend/test/`, and the Go tests
  beside each service under `deploy/powerdns/`.

## Top-level folders

| Folder | What it is |
|---|---|
| `bootstrap/` | the entry page a remote browser loads before the tunnel exists (`v1/`) |
| `deploy/powerdns/` | the public infrastructure stack in Docker: DNS, Caddy, and the Go services `mw-rendezvous`, `mw-proxy`, `mw-feedback`. `certs/` and `.env` are never opened |
| `docker/`, `Dockerfile` | official container images of the server |
| `mwsr/` | the MWSR upscaler: shader sources per language and `generate.mjs` |
| `scripts/` | `run-tests.sh`, CI checks (`ci/`), bench and website tooling |
| `tolgee/` | compose file for a self-hosted translation editor; the runtime does not need it |
| `website/` | the static public site, translated copies included |
| `docs/` | `wiki/` (reference), `design/` (design notes and findings) |
| `.github/workflows/` | `ci.yml`, `release.yml`, `docker.yml`, `build-asan.yml`, `pages.yml`, `bootstrap-watch.yml` |

## Which skill, which chapter

| Area | Skill | Wiki chapter |
|---|---|---|
| HTTP server, REST, auth, settings, logs | `server-api` | 03, 06, 07, 08 |
| Reachability, router ports, rendezvous, updater | `network-reachability` | 03 (3.4), 10 |
| Session lifecycle, relays, shim, worker | `streaming-pipeline` | 05 (5.6, 5.7) |
| WebRTC, ICE, shared ports, signaling | `webrtc` | 05 (5.1) |
| Codecs, HDR, 4:4:4 | `video-codecs` | 05 (5.2, 5.3) |
| Browser decode and renderers | `client-rendering` | 04 (4.4), 15 |
| Audio both ways | `audio` | 04 (4.5), 05 (5.4) |
| Keyboard, mouse, touch, pen | `input` | 05 (5.5) |
| Gamepads, wheels, HID passthrough | `controllers` | 04 (4.8, 4.9) |
| Invited players, several devices on a stream | `multisession-sharing` | 06 (6.4b to 6.4d), 08 (8.3b) |
| Native capture and encode | `native-host` | 03 (3.3), `docs/design/native-capture-encoder.md` |
| Pairing and talking to a GameStream host | `gamestream-hosts` | 02 (2.2), 03 (3.1) |
| Views, navigation, settings pages | `frontend-ui` | 04 (4.1 to 4.3) |
| Translations | `i18n` | 04 (4.6) |
| Installers, packages, Docker | `packaging-installers` | 09 |
| Building, CI, tests | `source-build`, `ci-triage`, `testing` | 11 |
