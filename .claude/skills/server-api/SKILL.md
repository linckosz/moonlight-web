---
name: server-api
description: The HTTP server and REST API of MoonlightWeb - HttpServer, routing, the access decision, sessions and PINs, TLS and plain-HTTP LAN mode, rate limits, the local channel, the control tunnel, settings, log export and error reports. Load it before touching backend/src/server, a route or a setting.
user-invocable: false
---

# Server and REST API

`backend/src/server/` is a hand-written Qt HTTP/1.1 server (no QtHttpServer): two listeners,
one router, one access decision shared by every way a request can arrive. It serves the
frontend, the REST API in `docs/wiki/08-REST-API.md`, and proxies the WebSocket surfaces to
internal servers. Mistakes here are security bugs first: read `security-checklist` too.

## Map

| File (under `backend/src/server/` unless said) | Owns |
|---|---|
| `HttpServer` | listeners, keep-alive, WebSocket proxying, `serveRequest()` (the access decision and dispatch), async answers and their 30 s timeout (`m_PendingAsyncSockets`) |
| `HttpParser` | stateless parser of one complete request; sets `malformed` |
| `RestRouter` | exact paths and `:param` segments; `get/post/del` (sync) and `getAsync/postAsync/delAsync` |
| `routes/*.cpp` | one `register...Routes()` per group: `AuthRoutes`, `AuthStatusRoute`, `PinProofRoutes`, `HostKeyRoute`, `PairRequestRoutes`, `LanHttpRoutes`, `HostRoutes`, `HostWrites.h`, `HostAppRoutes`, `ShareRoutes`, `JoinRoutes`, `JoinPinRoutes`, `SystemRoutes`, `LogRoutes`, `ErrorRoutes`, `FeedbackRoutes`, `AppLinkRoutes`, `LaunchGate` |
| `StaticFileHandler` | the bundled frontend, ETags, and the file list a tunnel browser pulls in one pass |
| `RequestGuard` | pure origin, CSRF and DNS-rebinding rules (`evaluate()`), admin key rule, `localChannelRoute()` |
| `SessionGate.h` | `openWithoutSession()`: the API paths that need no session |
| `ConnectionGuard` | per-address connection flood and 401 flood, temporary bans checked at accept |
| `AuthManager` | access PIN, certificate-file token, host key, sessions (`sessions.json`, digests only), remote admin password (PBKDF2), rate-limit buckets |
| `SessionCookie.h` | how `mw_session` is written and expired |
| `common/PinBinding`, `routes/PinProofRoutes` | MW-PIN-v1: the PIN proved by SPAKE2, bound to the channel; design in `docs/design/tls-key-proof.md` |
| `StartPin`, `MultiSessionPin` | the stream join PIN on start and join, and its tries; depth in `multisession-sharing` |
| `common/OwnerAccount` | the Windows account the install was made by (a SID in a machine-wide registry key) |
| `CertManager` | finds, loads or generates certificates; public and local (SNI) configurations; hot reload |
| `LanHttp`, `LanHttpPairing`, `routes/LanHttpRoutes` | plain HTTP for the TVs listed in `lan_http_clients`: who, under which name, which routes, which cookie |
| `LocalChannel`, `LocalRequest` | named pipe or Unix socket for the tray, the command line and `--local-request`; not HTTP, no cookie |
| `ControlChannel` | `/ws/control`, the single-tab WebSocket |
| `ControlTunnel` (`TunnelFrame.h`, `TunnelPeerPolicy.h`) | host end of the WebRTC tunnel a remote browser arrives on; feeds `serveRequest()` |
| `AppSettings` | typed access to `server.json`; `seedDocumentedDefaults()` |
| `LogArchive`, `LogScrubber`, `ClientLogLines` | the Download logs archive, what is hidden in it, the browsers' console lines |
| `ErrorReports`, `Feedback` | error reports sent after a stream; the owner's feedback message through the relay |

## Invariants

- No nested `QEventLoop` in HTTP dispatch. A handler that must wait takes a
  `ResponseCallback` and answers later. A nested loop lets the 30 s timeout fire under the
  handler and the socket die while its frames are on the stack (crash). Stated in
  `docs/wiki/02-Architecture.md` section 2.5; the worked case is the comment above
  `/api/setup/apply` in `routes/SystemRoutes.cpp`, which defers to a later turn. Nothing
  checks it mechanically: review is the guard. The `QEventLoop` uses in `main.cpp` belong to
  the one-shot commands, not to dispatch.
- One pipeline. A request off the tunnel, the local channel or a listed TV goes through
  `HttpServer::serveRequest()` with its `Arrival`; never build a second path to the router.
- A tunnel request never gets the local-address exemption. `serveRequest()` forces it shut;
  `viaTunnel`, `lanHttp`, `localChannel`, `isLocal` and `isHostMachine` are set by
  `HttpServer` only, never from anything a request carries.
- Every `/api/` request passes `RequestGuard::evaluate` before routing. Writes to admin
  routes need `X-MW-Admin-Key`; `GET /api/admin/token` is answered in `HttpServer`, not in
  the router, so it cannot be reached ahead of the screening.
- A route is closed by default: only `SessionGate::openWithoutSession()` paths skip the
  session, only `LanHttp::route()` paths answer a TV, only `RequestGuard::localChannelRoute()`
  paths answer the local channel. A new route appears in none of these lists unless added.
- Secrets are compared in constant time and stored as digests (`AuthManager`,
  `MultiSessionPin`, `LanHttpPairing`). Never log a PIN, a token, a cookie or a key.
- `SessionCookie.h`: an ephemeral session's cookie never gains a `Max-Age`, including on
  the refresh in `/api/auth/status`.
- API answers default to `Cache-Control: no-store` (set after dispatch in `serveRequest()`).
- Entry points are built from `HttpServer::activeHttpsPort()`, not the configured port.

## Known traps

- `req.isLocal` does not mean loopback: it is loopback, or a host-key session, or a session
  that unlocked the admin password. Use `isHostMachine` for what needs the local desktop and
  `isThisMachine` for what must be asked from this machine. Fields are in `common/Types.h`.
- Under `--noadmin`, `isLocal` is false for everyone (`adminLocked`).
- A 401 feeds `ConnectionGuard`; private and loopback addresses are exempt from bans.
- The flood threshold looks high on purpose: a `Connection: close` client opens one socket
  per response.
- `cert_pem` and `cert_key` are each an environment variable name or a file path. Qt's TLS
  backend is forced to OpenSSL in `main.cpp`; without it a supplied key is dropped on Windows.
- A GET that acts on a host or hands out a credential is a POST here, so it goes through the
  cross-site gate (see pairing start and share credentials in wiki 08).
- `LogScrubber` works on the archive only; files on disk stay as written.

## Adding a route

Wiki 08 opens with the model (sync and async handlers, access levels, request requirements).

1. Add it to the matching `routes/*.cpp` (or to `main.cpp` when it needs the session
   lifecycle) with `router->get/post/del` or the `Async` variant.
2. Check access inside the handler when the path is not under `/api/admin/`: the setup,
   internet, system and local routes test `req.isLocal` or `req.isHostMachine` themselves.
3. Decide on purpose whether it joins `SessionGate`, `LanHttp::route()` or
   `localChannelRoute()`. The default answer is no.
4. Call it from `frontend/js/api/BackendClient.js`, which adds the admin key and replays once.
5. Add its row to `docs/wiki/08-REST-API.md` and a suite or checks under `backend/tests/`.

## Adding a setting

1. Typed getter (and setter) in `AppSettings.h/.cpp`; the comment names the JSON key, the
   default and when it is read.
2. A documented file-only key is seeded in `seedDocumentedDefaults()`.
3. If a page writes it: accept it in the right route of `routes/SystemRoutes.cpp`
   (`POST /api/admin/settings` or `POST /api/settings/streaming`; refuse a bad value before
   writing any key), then the view in `frontend/js/ui/` and every file in `frontend/locales/`.
4. Document it in `docs/wiki/07-Settings-Reference.md`; a command line twin goes in
   `docs/wiki/18-Command-Line.md`.
5. Cover it in `backend/tests/test_app_settings.cpp`.

## Before you change it

- Suites in `backend/tests/`, built into `run_tests` (entry `main.cpp`): `test_http_parser.cpp`,
  `test_rest_router.cpp`, `test_static_files.cpp`, `test_request_guard.cpp`,
  `test_api_csrf.cpp`, `test_connection_guard.cpp`, `test_auth_manager.cpp`,
  `test_auth_status_route.cpp`, `test_host_key_route.cpp`, `test_cert_manager.cpp`,
  `test_lan_http.cpp`, `test_lan_http_pairing.cpp`, `test_lan_http_routes.cpp`,
  `test_local_channel.cpp`, `test_local_request.cpp`, `test_control_channel.cpp`,
  `test_tunnel_frame.cpp`, `test_tunnel_peer_policy.cpp`, `test_app_settings.cpp`,
  `test_log_archive.cpp`, `test_error_reports.cpp`, `test_feedback.cpp`.
- The security binary `mw-security-tests` (entry `backend/tests/security_main.cpp`, target in
  `backend/CMakeLists.txt` under `MW_BUILD_TESTS`) runs through `ctest` in the Linux and macOS
  release jobs. It repeats the guard suites and is the only runner of `test_pin_binding.cpp`,
  `test_start_pin.cpp` and `test_multi_session_pin.cpp`: check which main calls a suite.
- Not unit-tested: the socket path itself, TLS reload on live connections, the tunnel over a
  real network, a real TV browser. Say what was tried by hand and what was not.

## Read more

`docs/wiki/03-Backend.md` (3.2, 3.4, 3.6 to 3.8), `06-Security.md` (6.2 to 6.6b),
`07-Settings-Reference.md`, `08-REST-API.md`, `18-Command-Line.md`, `SECURITY.md`,
`docs/design/tls-key-proof.md`, `docs/design/pairing-signature.md`. Related skills:
`security-checklist`, `multisession-sharing`, `network-reachability`, `gamestream-hosts`,
`frontend-ui`, `testing`.
