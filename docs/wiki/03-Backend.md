[← Architecture](02-Architecture.md) · **Backend** · [Next: Frontend →](04-Frontend.md)

---

# 3. Backend (C++ / Qt)

The backend is a single windowless executable (`MoonlightWeb` / `MoonlightWeb.exe`) built from `backend/`. It embeds the web server, the GameStream client and the streaming bridge. Everything is wired in `backend/src/main.cpp` (the composition root).

## 3.1 Module map

| Directory | Classes | Responsibility |
|---|---|---|
| `src/server/` | `HttpServer`, `RestRouter`, `StaticFileHandler`, `HttpParser` | HTTP :80 (redirect) + HTTPS :443 listener, request parsing, routing, static frontend serving, WebSocket proxying |
| | `AuthManager`, `ConnectionGuard` | PIN/certificate/host-key auth, sessions, rate limiting, in-process IP banning |
| | `AppSettings`, `Provisioning` | `server.json` persistence; installer `provisioning.json` first-boot consumption |
| | `CertManager` | TLS cert discovery/loading (env var, file, CN matching), self-signed generation, hot reload |
| | `ControlChannel` | `/ws/control` single-tab dedup WebSocket server |
| | `ControlTunnel` | Host end of the WebRTC connection a remote browser arrives on — feeds `HttpServer::serveRequest()`, never its own pipeline (see [§3.4](#34-internet-access-and-the-way-in)) |
| | `routes/` | `AuthRoutes`, `HostRoutes`, `SystemRoutes` — see [REST API](08-REST-API.md) |
| `src/backend/` | `ComputerManager` | Host inventory: mDNS discovery, polling, box-art fetching, persistence. Polling is **suspended while a relay is active** (polling Sunshine's HTTP server mid-stream can wedge it). |
| | `NvHTTP`, `NvComputer`, `NvApp`, `NvAddress` | Async GameStream HTTP client + host/app data model. **Never leave a socket to Sunshine pooled**: its HTTPS server is single-threaded and Qt holds finished TLS sockets ~120 s, which wedges it for every other client. Each request either sends `Connection: close` or is marked by `NvHTTP::closeWhenDone()` — `/cancel` is issued by the long-lived parent, so a pooled one silenced the host for a full minute on 2026-08-07 and made the transport chain collapse. |
| | `NvPairingManager`, `IdentityManager` | GameStream pairing (challenge-response) + persistent RSA client identity |
| | `SunshineInstaller`, `SunshineRestClient` | On-demand Sunshine install; REST pairing (`/api/pin`) for the wizard. Sunshine liveness is probed on **port 47989** (pgrep is unreliable on macOS). |
| `src/streaming/` | see [§3.3](#33-streaming-layer) | The streaming bridge |
| `src/network/` | `InternetAccessManager`, `RendezvousClient`, `StunClient`, `UPNPClient`, `GeoIpService`, `UpdateChecker`, `SelfUpdater` | Internet access orchestration and the held line (see [§3.4](#34-internet-access-and-the-way-in)); update check + unattended self-update (see [Installers §9.4](09-Installers-and-Packaging.md#94-shared-runtime-behaviors)) |
| `src/common/` | `Logger`, `CrashHandler`, `RendezvousId`, `Types.h`, `MacActivity` | File logging (Qt messages captured via `qInstallMessageHandler`), Windows minidumps, the entry identifier's alphabet and folding rules, shared HTTP types, macOS activity assertions |
| `TrayManager`, `Autostart` | | Tray icon (server mode, or the reduced *client mode* that decorates a service running elsewhere) + login-item/autostart registration (exit code 0 = voluntary quit, supervisors don't restart) |

## 3.2 HTTP server

`HttpServer` (`src/server/HttpServer.h`) is a hand-rolled Qt TCP/SSL server (no QtHttpServer dependency):

- **Two listeners**: plain HTTP (redirects to HTTPS) and HTTPS, with port-fallback ranges so a second instance on the same machine still comes up. `activeHttpsPort()` — not the configured one — is what every entry point is built from: printing the configured 443 after a fallback would send the user to the wrong place.
- **Keep-alive** (HTTP/1.1, closed after 15 s without a request); a client that asks for `Connection: close` gets one socket per response, which is why `ConnectionGuard`'s flood threshold is generous.
- **WebSocket upgrades** are detected and raw-proxied to internal WS servers: signaling, stream relay and control channel, plus one signaling/relay pair per further stream slot (`/ws1`, `/ws1/stream`, …). The proxy cleanup lambda uses a `shared_ptr` guard (a `bool*` guard historically caused a use-after-free during `~QSslSocket` on macOS).
- **Async routes**: handlers may take a `ResponseCallback` and answer later (30 s timeout); sockets pending an async answer are tracked in `m_PendingAsyncSockets`.
- **Auth enforcement**: every `/api/*` request except `health`, `auth/*`, an invited player's `share/player/*` and, from the LAN or the host machine, `server/hostname` requires localhost or a valid `mw_session` cookie; `/api/admin/*` additionally requires localhost, a host session or a session unlocked with the admin password (nobody under `--noadmin`). 401s are reported to `ConnectionGuard`.

`CertManager` resolves the TLS certificate in priority order: explicit `cert_pem`/`cert_key` from settings (each is *either an env-var name or a file path*), then file scan, then **self-signed generation** for LAN use. A CN-matching check prevents serving a stale cert after the domain changed. `reloadTls()` swaps certs hot, so a replaced certificate is picked up without a restart. A remote browser never meets any of this: it arrives over the tunnel, inside DTLS the bootstrap has already bound to this machine's key.

## 3.3 Streaming layer

| Class | Role |
|---|---|
| `StreamWorkerHost` + `worker/StreamWorkerMain` | Parent-side handle and child-side entry point for one `--stream-worker` process (JSON lines over stdin/stdout). Everything below runs **inside that child**; the parent runs a pool of slots (the owner's live + standby, the invited players, devices streaming another host) — see [Streaming §5.6](05-Streaming-and-Transports.md#56-session-lifecycle--teardown-discipline). |
| `SharedFeed` + `FeedPublisher` / `FeedSubscriber` | **The guests' shared feed of the native host** (Windows): one `--stream-worker` of role `feed` captures and encodes the owner's display once — HEVC, intra-refresh where the GPU's route grants it — for every invited guest, whose own workers subscribe to it over a local pipe (a 128-bit token first, the pipe the user's only, the subscribers launched in the feed's own context) and carry it to their browsers; the owner's stream is untouched. `SharedFeed` (parent, main thread) launches the feed at the first guest, stops it 10 s after the last, relaunches it under the same pipe when it dies and gives up at the third death in a row (the guests rejoin on encoders of their own). `FeedArbiter` (in the feed) groups the guests' keyframe requests (250 ms, one a second at most) and merges their link reports into the worst, over a governor floor of 60 %. The feed also captures and encodes the host's sound once, in Opus, from the audio source the server gives its guests, and sends it down the same pipe as an audio message (`FeedWire` version 2: one packet of 1 to 1500 bytes, its frame size in the header, 240, 480 or 960 samples, anything else refused when read). A guest's worker opens no capture of its own: it passes on only packets of the frame size the feed's info names, and its sound waits for nobody's picture, 40 packets at most, the oldest dropped first. Guests share a feed only when they hear the same source; with the source following the focused app, they hear the app focused on the owner's display. On Linux and macOS, which have no shared feed, each guest's worker captures its own sound. `shared_feed_enabled` / `MW_SHARED_FEED=0` switch it off ([Settings §7.1](07-Settings-Reference.md)). Design: `docs/design/native-capture-encoder.md` §34. |
| `StreamSession` (`Session.cpp`) | Ephemeral orchestrator for one `/start` request: launches/resumes the app on Sunshine (per-browser `uniqueid`, `s_ActiveUniqueIds` registry decides launch-vs-resume), builds the `StreamConfig`, creates the shim + the relay for the chosen transport, answers the HTTP request with `{signalingUrl | wsUrl, transport_chain, transport_index, negotiated codec…}`, then self-deletes once streaming runs. AV1 is force-falled-back to H.264 here when needed. |
| `MoonlightShim` | The bridge into `moonlight-common-c` (`LiStartConnection` + decoder/audio/connection callbacks). Receives decoded-protocol H.264/HEVC/AV1 access units and Opus packets on moonlight's threads and hands them to the active relay. `stopConnection()` must always run **before** relay destruction (UAF otherwise). |
| `SignalingServer` | Per-session WebSocket server for SDP/ICE. Only advertises the private LAN ICE candidate to clients detected as local (never leaks the LAN IP to internet peers). |
| `DataChannelRelay` | **webrtc-dc** transport: libdatachannel PeerConnection with a video DataChannel (negotiated id 0), an **RTP Opus audio track** (like `MediaTrackRelay` — id 1 is reserved-unused) and an input DataChannel (id 2, JSON both ways: input in, stats/pong/rumble/clipboard out). Video DC is *ordered* with `maxPacketLifeTime=500 ms` (a message older than that is abandoned, so a link freeze never replays stale frames ahead of the keyframe); frames carry a `frameId` (gap detection triggers backend IDR); a time-based backlog gate (250 ms) sheds frames and asks for the keyframe the moment the buffer drains; IDR requests are throttled/coalesced (300 ms cooldown, exponential backoff only when a request produced no keyframe). |
| `MediaTrackRelay` | **webrtc-media** transport: native RTP H.264 track + Opus track (browser jitter buffer, FEC/PLC). H.264-only. Sends from the capture thread, dynamic RTP timestamps, the track declares its SSRC, so the browser's NACKs and PLIs reach the backend (`RtcpNackResponder`, a throttled `PliHandler`). |
| `StreamRelay` | **wss** transport: everything multiplexed over one WebSocket (worst network conditions, always works). Runs on a dedicated thread. |
| `FrameSender` | Dedicated send thread used by the DC relay so a slow SCTP send never blocks the moonlight callback thread. |
| `EnetControlStream` | Reliable ENet channel to Sunshine for input + control (fire-and-forget START_A/B handshake). |
| `InputEncoder`, `InputCrypto` | Browser JSON input events → binary Limelight input packets → AES-128-GCM encryption (per-session key from the RTSP handshake). |
| `HostAudioSink` | Host-side audio capture normalization (the "Steam Streaming Speakers" sink volume is normalized — a 64% sink caused the infamous "stream at 60% volume"). |
| `ClipboardBridge` | Bidirectional text clipboard sync (gated to host == backend machine). |
| `StreamConfig` | Width/height/fps/bitrate/codec-mask/HDR/4:4:4 config passed to moonlight-common-c. |

Congestion handling (mobile networks) is **frontend-driven** (`app.js`), session-only — the user's stored settings are never touched — and combined with exponential IDR backoff on both sides (the fix for the "4G IDR spiral"). The **degradation ladder** (15 s minimum between rungs): every rung cuts the bitrate (−50% on the first, −30% after, floor 2 Mbps) and, while above 720p, also drops the resolution one rung and auto-enables the upscaler (`auto`) so the drop stays discreet; then forces `webrtc-media-udp`; then caps at 60 fps; when every knob is at its floor, a plain transport restart. An **automatic upgrade** walks the same ladder back up (one knob per step: fps → transport → resolution → bitrate) after ~75 s without a congestion signal, with the stable period doubling (capped at 10 min) each time an upgrade flaps. Each step is applied through the **seamless standby relaunch** ([§5.6](05-Streaming-and-Transports.md#56-session-lifecycle--teardown-discipline)), so the quality change is not a visible reconnection. The whole ladder is **suspended while a share link is live** (`_sharePinsQuality` in `app.js`): every rung ping-pongs the owner between `/ws` and `/ws1`, and on the jittery link that made sharing interesting in the first place that became near-constant churn — with the guests carried along. A shared session keeps the profile it launched with until the owner changes it by hand.

## 3.4 Internet access, and the way in

Two pieces, one switch. `InternetAccessManager` decides what may be opened; `RendezvousClient` + `ControlTunnel` are how a browser actually arrives. Both follow `internet_access_enabled`, and that is deliberate: the line is an outbound connection announcing that this machine is online, and it shows a residential address on the socket — exactly the class of disclosure the consent describes, so refusing consent has to leave it closed like every other opening.

### `InternetAccessManager`

Runs the reachability consent as a state machine with a `phase` field driving the UI loader. **The consent is enforced end to end**: `internet_access_enabled` gates the per-session media-port mapping in the stream launch path (read live, so toggling applies to the next stream without a restart), and withdrawing it stops the rendezvous line at once. The router holes already held (`RouterPortAllocator`) stay mapped and renewed until the process exits, which removes them all.

1. `ensureIdentifiers()` — generates the 8-hex-char `unique_id`. It is **internal only**: shown on the admin page and used to recognise the sub-domain a pre-0.3 install registered; it is a public name for nothing.
2. Public IP detection: STUN first (the project's own server at `stream.{MW_DOMAIN}:3478`, public ones behind it), HTTP fallback (ipify/icanhazip); can be manual (`auto_ip_detection: false`). Feeds CGNAT detection and the NAT-hairpin test.
3. **UPnP media mapping per stream slot** — opened at the slot's first stream and kept for the next (an invited player's is released when they leave), removed at exit. Port 80 and the interface's own port are never mapped: the interface arrives through the tunnel. TCP 443 is mapped only on demand, to the streams' shared port ([§5.1](05-Streaming-and-Transports.md#one-port-for-every-stream-ice_udp_mux)).
4. **Consent versioning**: a stored consent record carries the `mechanism` its wording described. A record predating the current wording parks the manager in phase `consent_required`, and nothing is opened until the user agrees again under the text they are actually shown.

**Bring-your-own-domain**: when `domain` in `server.json` holds a valid FQDN, the manager keeps it verbatim and runs in a **network-only mode** — the zone, the certificate and the 443 forward on the router are the user's own. See [Settings Reference §7.5](07-Settings-Reference.md#75-bring-your-own-domain--certificate).

### `RendezvousClient` — the held line

`backend/src/network/RendezvousClient.{h,cpp}`. One outbound WebSocket to `https://stream.{MW_DOMAIN}` (`MW_RENDEZVOUS_URL` overrides), held open for as long as the consent stands. **The line is the reachability**: while it is up this machine is reachable at `https://stream.{MW_DOMAIN}/{rendezvous_id}`; while it is down it simply is not. Nothing is published, nothing is polled.

- `ensureIdentity()` draws a `rendezvous_token` (the ownership credential, of which the server stores only an HMAC) and a `rendezvous_id` — 26 Crockford base32 characters, a **locator, not a secret** ([Infrastructure §10.7](10-Infrastructure-Stack.md#107-the-introduction-server-mw-rendezvous)). A malformed stored value is *folded* before being redrawn: a value differing only by case or grouping is the same identifier, and redrawing it would abandon a claim still held.
- `entryUrl()` is **empty until the claim is accepted**. An identifier nobody acknowledged is an address that answers to nobody, and handing it to the tray menu or the admin page would look like success.
- Keep-alives, a watchdog, and reconnect with backoff. `onlineChanged` is what entry points follow; `isOnline()` is what the sharing board reports as `remote_reachable`.
- Only signalling crosses it — no media, no input, no credentials.

### `ControlTunnel` — the application, carried

`backend/src/server/ControlTunnel.{h,cpp}`. The instance publishes no name and opens no web port, so the browser cannot make an HTTP request to it. It loads the bootstrap from the introduction server instead, and that page opens a WebRTC connection straight here; the interface, the REST API and the streaming signalling all travel over it.

- **Not a second web server.** Requests off the tunnel go through `HttpServer::serveRequest()` — same router, same access decision. The one deliberate difference is that such a request never obtains the local-address exemption, and that rule lives inside `serveRequest()` so a future caller cannot forget it.
- **Bound by MW-BIND-v1.** The signalling is relayed by the introduction server, which is precisely the party the binding exists to keep out of the middle. A browser at the login screen holds no session yet, so it *presents* its key and the host signs against the key it was shown — which proves no peer was substituted, not who is holding the browser. Authorisation is still the PIN ([Security §6.6](06-Security.md#66-the-entry-identifier-and-mw-bind-v1)).
- Created unconditionally at startup and inert until the line announces a browser — and the line only runs with consent.
- **Up to four router holes, and they are checked.** When the line first comes up the tunnel maps one UDP+TCP port, then one more per arriving browser up to four, and pins one connection to each, then advertises the mapped port under the router's public address — without that, the only address it can offer is a reflexive one the router opened towards the STUN server, which any peer-address-filtering box drops. The candidates are `3478-3481` then `5349-5352` (STUN/TURN and its TLS half): ports a corporate firewall lets out, where it drops arbitrary high ones, and the destination port is what has to be acceptable. A port another machine on the LAN already holds is **left alone**, the entry is **read back after every write and every renewal**, and one that turns out to point elsewhere is dropped rather than advertised. Two MoonlightWeb hosts on one LAN otherwise ask for the same four entries, and a router repoints them silently — the first host keeps offering an address that now reaches the second, its tunnel still works over a permissive network, and it fails on exactly the corporate networks these ports were chosen for (seen 2026-09-09). The read-back also takes the lease: MiniUPnPd up to 1.9 answers a renewal without making it, so an entry of this host's still counting down its old lease is removed and added again, UDP and TCP (issue #37). A hole held for hours is written again behind the answer whenever a stream or a browser is handed it, and the admin page's Force refresh renews them all. Without an IGD, or with every candidate taken, connections fall back to an ephemeral port and their reflexive address.

## 3.5 Startup sequence (`main.cpp`)

1. Qt app + icon, message handler → `Logger`, `CrashHandler::install` (Windows minidumps).
2. `loadEnvFile()` (`.env` next to exe, else project root; supports multi-line PEM values) then `applyEmbeddedEnvDefaults()` (CI-baked `MW_*` fallbacks).
3. CLI parse (`--port`, `--log`, `--ws-port`, `--autostart`, `--noadmin` — booth mode, see [Security §6.2.2](06-Security.md#622-booth-mode---noadmin) — `--config` — the settings file, applied before anything reads it, see [Settings §7.1](07-Settings-Reference.md#71-serverjson-location) — `--debug` and `--verbose` (§3.8), and `--stream-worker`, which re-enters as a stream child process and skips everything below).
4. **Force Qt TLS backend to OpenSSL** (Windows Schannel cannot import PEM keys → a user-supplied certificate would silently be dropped in favour of the self-signed one).
5. `AppSettings` + `seedDocumentedDefaults()`; **single-instance `QLockFile`** — a second launch asks the running instance to focus the admin page (`/api/local/focus`) and exits 0, *or* stays alive as a **tray-only client** when the instance holding the lock has no desktop to draw on (Windows service in session 0, systemd unit) — see [Installers §9.4](09-Installers-and-Packaging.md#94-shared-runtime-behaviors).
6. `HttpServer` + domain/cert config; `ComputerManager.init()`; `IdentityManager` (RSA identity); eager OpenSSL init (avoids a libdatachannel DTLS init race).
7. `AuthManager` (+ first-boot certificate token), route registration (health/update/hostname/auth/hosts/start/quit/system).
8. Relay lifecycle wiring: take-over logic, revoked-session kill-switch, deferred start (see [Architecture §2.2](02-Architecture.md)).
9. `server.start()` (port fallback ranges), persist actual ports, `InternetAccessManager` wiring (rebind callback, `Provisioning::applyOnce`, auto-start if enabled).
10. `RendezvousClient` (started when the consent stands) and `ControlTunnel` (created unconditionally, inert until the line announces a browser).
11. Desktop-shortcut self-heal, `ControlChannel`, `TrayManager`, browser auto-open (`/setup` on first run for macOS/Linux, `/admin` otherwise; suppressed with `--autostart` or headless). The `/admin` open waits up to ~6 s for the line so it can use the remote entry link with a single-use host key, and falls back to loopback — which is what a machine with no internet does immediately.

Step 0, before `QApplication` even exists: `selectHeadlessPlatform()` swaps the xcb QPA plugin for **offscreen** when Linux offers no display server, so the same binary runs unchanged on a server or in a container (see [Installers §9.3.1](09-Installers-and-Packaging.md#headless-server-installs--931)). The operator CLI (§3.7) branches right after `AppSettings`, before the instance lock.

## 3.6 Data on disk

All under `QStandardPaths::AppDataLocation` (e.g. `%APPDATA%\MoonlightWeb\MoonlightWeb\` on Windows):

| File | Content |
|---|---|
| `server.json` | All server settings — see [Settings Reference](07-Settings-Reference.md) |
| `sessions.json` | Persisted auth sessions (SHA-256 token hashes only) |
| `logs/moonlightweb.log` | Rolling log (all Qt messages captured) |
| `logs/moonlightweb-worker-<pid>.log` | One per `--stream-worker` child (a shared file would interleave and race on rotation) |
| `logs/moonlightweb-client.log` | The browsers' consoles, in debug mode (§3.8), rolled like the server log |
| `crashes/*.dmp` | Windows minidumps |
| `provisioning.status.json` | The live checklist the installer and the `/setup` wizard both drive, plus the `admin_url` the installer's post-install action opens |
| `moonlightweb.lock` | Single-instance lock |
| `moonlightweb-tray.lock` | Tray-client lock — one tray per desktop session, whoever owns the server |

On Windows, a process that runs with more rights than its user (the stream worker the launcher service starts as SYSTEM, the service itself, the elevated helpers, a server started as administrator) keeps its logs and minidumps under the install directory instead (`common/PrivilegedPlace`):

| Directory | Content |
|---|---|
| `host-data\logs\<SID>\` | That account's logs and bench traces: written by SYSTEM and administrators, readable by the account. *Download logs* reads it along with the per-user `logs/`. |
| `host-data\crashes\` | Minidumps, for administrators only. |

A helper elevated through another administrator's account logs under that administrator's SID, so its logs are not in the user's *Download logs* archive. When the directory the exe runs from is one its user can change, as a build folder is for an elevated `--dev`, there is no `host-data` to use: such a process and its stream workers write no log file and install no minidump handler, and their log lines go to the console only. The uninstaller deletes the minidumps, and the logs when the configuration is removed. On Linux and macOS, a process running as root writes in its data directory only when that directory and every one above it belong to root and nobody else may write to them; otherwise it writes no file and says so on stderr.

## 3.7 Headless operator CLI

On a server there is no browser on the machine, and the admin API is localhost-only — so the two ends never meet. A few flags close the gap by driving the **already-running** instance through the very endpoints the admin page calls, printing the result as text and exiting. They branch **before** the single-instance `QLockFile` (they are queries against another process, not a second server) and route the log echo to stderr so stdout carries only the report.

Every option of `moonlightweb`, with the `server.json` key it stands for, is in [Command Line](18-Command-Line.md). The commands below are the ones an operator reaches for first.

| Flag | Endpoint(s) | Prints |
|---|---|---|
| `--status` | `server/status`, `setup/status`, `auth/status`, `internet/status`, `internet/upnp-probe` | Loopback/LAN URLs, the remote entry link (and whether its line is up — an address that exists but is not being held is a link that would fail), access PIN, Sunshine state, and — while Internet Access is off — whether a UPnP router answered or a port forward has to be typed in by hand |
| `--new-pin` | `POST /api/admin/pin/generate` | A fresh access PIN. Deliberately the non-revoking endpoint (`/api/auth/regenerate` destroys every session) |
| `--enable-internet [--yes]` | `POST /api/internet/enable` | Prints the consent text, requires `yes` on a TTY (or `--yes`), sends that exact text as `consent_message` so the consent record keeps what was shown, then the router verdict |
| `--set-admin-password` / `--clear-admin-password [--yes]` | `POST /api/admin/password` | Sets or removes the remote admin password ([Security §6.2.1](06-Security.md#621-remote-admin-password-lan-internet-on-request)) |
| `--allow-viewer-microphone on\|off` | `POST /api/settings/streaming` (`viewer_mic_allowed`) | Whether the host accepts a viewer's microphone; `off` also closes the ones of the streams running ([Settings](07-Settings-Reference.md)), read back |

The loopback port is read from this user's `server.json` (or from the `--config` file given to the command), then falls back to 443 — running the CLI as a different user than the service (a `sudo`-less `moonlightweb --status` against a root-owned unit) reads a different file, or none. Peer verification is off for these calls: the certificate on 127.0.0.1 is the self-signed LAN one, and no certificate authenticates a loopback socket better than the kernel already does.

## 3.8 Diagnostics: debug mode, verbose logs, the logs archive

Two modes, one box. **Admin → Advanced → Debug mode** (kept in `server.json` as `debug_mode`) turns debug mode on, and debug mode brings verbose logs with it: one switch records everything a bug report needs. `--debug` does the same for one run, leaves the file alone and locks the box on; `--verbose` turns verbose logs alone on for one run, a developer's switch with no box. Off by default, except in the DEV edition, whose testers send us logs: there it starts on until the box is unticked. `verbose_logs`, the second box until the two merged, is still read: where it is true, debug mode is on; the first save of the box removes it. State and switches live in `common/RunFlags`.

- **Normal log.** The Logger drops DEBUG lines (`Logger::setMinLevel`, Info by default), in the server and in every stream worker, so a worker's DEBUG never reaches the server's log through the stderr relay either. What used to fill the log moved to DEBUG: the per-host `poll serverinfo` trace and `TLS connection established` (about 80 % of a server log). A host coming and going is one INFO line instead (`[NETWORK] <host> is online (<address>)`, once at startup, then on each change). The few DEBUG lines that explained a problem moved up to INFO: the Sunshine REST probe verdict, the native console probe's own account when it fails, the address a launch goes to.
- **Verbose logs.** DEBUG comes back, plus libdatachannel's own log (`[rtc]`, ICE/DTLS/SCTP, installed only when asked) and Qt's network categories. The worker is told through its config line. Pages learn it from `/api/health` and turn on their pipeline diagnostics (`[perf]` lines once a second, as `mw_perf_diag` does, whether the stats card is shown or not). The launch URL's `rikey`, the session's input key, is hidden in the log.
- **Debug mode.** The options a debug build shows (`debug_mode` beside `debug_build` in `GET /api/settings/streaming`: the VE shader list, the stream aspect, the gamepad profile). Every page's console is captured from its first module (`util/ClientLog.js`) and sent every 5 s, when a stream ends and as the page goes away (a beacon) — `POST /api/logs/client` for a session, `POST /api/share/player/log` for a guest — into `logs/moonlightweb-client.log`, one line per console line with the page's id, the kind of user, the address and the page's own clock.
- **Out of debug mode**, an owner's page still sends its warnings and errors, so the archive always holds the browser's side of a problem; the server keeps only those levels whatever the page sends (the client log's floor is Warning, set on every batch). A guest's page sends nothing (404). Either way, per sender (its session, by a digest of its cookie; a guest's slot; the host machine's address) and per minute, the client log takes at most 3000 lines and 1 MB in debug mode, 120 lines and 64 KB out of it (`ClientLogBudget`); the excess is dropped and counted once a minute. Each line is cut to 2 KB and kept on one line (a line break shows as ` ⏎ `, other control characters as U+FFFD), so none can pass for one of the server's; a link fragment's `k=`/`n=`, a `code=`, `pin=`, `token=` and the like, a Cookie or Authorization header and an `mw_` cookie are hidden by the page and again by the server (`hideClientSecrets`). A refused send backs off (5 s doubling to 5 min); a batch the server finds too large is counted and let go. The file itself is bounded by the logger's rotation (5 MB a file, seven days, 128 MB in all).
- **Logs archive.** Always offered (Advanced → *Download logs*), admin only: `POST /api/logs/archive` builds a .zip on a thread of its own (`LogArchive`, `ZipWriter`), `GET /api/logs/archive` reports its progress, `GET /api/logs/archive/download` hands it over. It holds the **latest non-empty file of each kind** — the server log (the `--log` file when there is one), the last worker's, the client log, the probe's, the last of each bench trace (`click-trace-*.csv`, `relay-*.csv`)… — never the whole directory; a log that rotates (the server's, the client's) comes with its previous generations, three files in all (`LogArchive::kGenerationsKept`), plus an `about.txt` (version, OS, Qt, modes). Zip because every OS opens it without installing anything and GitHub accepts it as an attachment; names are UTF-8-flagged, and the archive's own name carries no machine name.
- **Scrubbing.** The archive is made to be posted, so every file, `about.txt` included, goes through one `LogScrubber` before it goes in; the files on disk are left as written. Hidden as `(hidden)`: PINs, passwords, tokens and keys (`rikey`, the pairing handshake, ICE credentials, the tunnel's host key, PEM blocks), cookies and Authorization headers, the client's unique id, the rendezvous and share links, keyboard diagnostics, window titles, geolocation, e-mail and MAC addresses. Replaced, the same value by the same stand-in across the whole archive so a reader can still follow one machine or address, each stand-in in braces (a label, not part of an address), under the range's own octets with `x` for the hidden ones:
  - **Machines** by capital letters: `{A}` is always this PC, the hosts and the other machines the log names `{B}`, `{C}`… in order of appearance. A machine's names (the host list's names and aliases, LAN names such as `Kids-iPad.local`, Tailscale names) and its LAN addresses get the same letter: `{B} is online (192.168.x.{B}:47989)`. This PC's addresses are every interface's (`QNetworkInterface`), a host's are the ones the host list knows. A second address of one machine under the same prefix is `{A2}` (the LAN card and a VirtualBox adapter must still be told apart).
  - **LAN addresses of no known machine** (private ranges, CGNAT/Tailscale, link-local, ULA) by a small letter for their /24 (/64 in IPv6) and a number for the address: `192.168.x.{a1}`, `10.x.x.{b2}`, `100.x.x.{c1}`, `fd::{d1}`, `fe80::{e1}`; letters go on as aa, ab… past z; `.0` and `.255` keep their number (`{a0}`, `{a255}`).
  - **Public addresses** by a number under a prefix no address has: `256.x.x.{1}`, `2xxx::{1}`. Never by a machine's letter: machines behind one router share its public address.
  - The instance's name and the OS account by `instance-name` and `user`, as are home paths; the instance's moonlightweb.top subdomain by `instance`. Loopback, multicast and `0.0.0.0` stay: they are the same on every machine. At the source, the access PIN and the pairing PIN are no longer logged at all.

---

[← Architecture](02-Architecture.md) · [Home](Home.md) · [Next: Frontend →](04-Frontend.md)
