---
name: gamestream-hosts
description: External GameStream hosts in MoonlightWeb - host inventory and polling, mDNS discovery, GameStream pairing and the client identity, the NvHTTP client, the Sunshine REST client and installer, and the backend abstraction for Sunshine, Wolf and MultiSeat. Load before touching backend/src/backend.
user-invocable: false
---

# GameStream hosts

The server is a GameStream client: it finds hosts (Sunshine, Apollo, Wolf, MultiSeat seats),
pairs with them, lists their apps and launches or quits one. All of it lives in
`backend/src/backend/`; the stream itself starts where a launch answers (see
`streaming-pipeline`). MoonlightWeb acting as its own host is the `native-host` skill.

## Map

| Path | Owns |
|---|---|
| `backend/src/backend/ComputerManager.{h,cpp}` | Host inventory: mDNS windows, HTTP polling, persistence, pairing bookkeeping, box art |
| `backend/src/backend/NvHTTP.{h,cpp}` | Async GameStream HTTP/HTTPS client (`getServerInfoAsync`, `getAppListAsync`, `launchAppAsync`, `resumeAppAsync`, `quitAppAsync`), XML helpers, timeouts |
| `backend/src/backend/NvComputer.{h,cpp}`, `NvApp.h`, `NvAddress.h` | Host and app data model, `toJson()` for the REST API, default port `MW_HTTP_PORT` |
| `backend/src/backend/NvPairingManager.{h,cpp}` | The five-stage challenge-response pairing, fully asynchronous |
| `backend/src/backend/PairingChain.{h,cpp}` | Sequencing of stages 1 to 5 only, shared by `ComputerManager` and `WolfBackend`; picks the PIN (`generatePin`) |
| `backend/src/backend/PairingOwners.h` | Which session owns a pairing in flight (`kIdleMs`), pure, time passed in |
| `backend/src/backend/IdentityManager.{h,cpp}` | The persistent client identity shown to hosts, plus one identity per seat |
| `backend/src/backend/HostCertCheck.{h,cpp}` | Does the machine at an address hold the certificate the host was paired with |
| `backend/src/backend/ManualHostMerge.h`, `HostAddressInput.h` | "Add manually": parsing the typed address, what an answer may change |
| `backend/src/backend/MdnsSelf.h` | The one mDNS service asked on loopback: this machine's own Sunshine |
| `backend/src/backend/CloseWhenDoneNam.h` | A `QNetworkAccessManager` whose connections end with their request |
| `backend/src/backend/SunshineRestClient.{h,cpp}` | Sunshine's management REST API (Basic Auth): credential check, `POST /api/pin` |
| `backend/src/backend/SunshineInstaller.{h,cpp}` | Detect Sunshine; install it on macOS and Linux; start, stop, set credentials |
| `backend/src/backend/streambackend/IStreamBackend.h` | The provider interface: `LaunchRequest`, seats, `BackendCapabilities` |
| `backend/src/backend/streambackend/StreamBackendRegistry.*`, `StreamBackendSetup.*` | Type name to factory (`gamestream`, `wolf`, `multiseat`, native), registered in the server and in the stream worker |
| `backend/src/backend/streambackend/GameStreamBackend.*` | Baseline provider: one host, one seat, NvHTTP orchestration only |
| `backend/src/backend/streambackend/WolfBackend.*`, `WolfCoop.h`, `backend/src/backend/WolfApiClient.*` | Wolf: GameStream media, its own control API for pairing and session reaping |
| `backend/src/backend/streambackend/MultiSeatBackend.*`, `backend/src/backend/MultiSeatApiClient.*` | MultiSeat: seats as separate GameStream endpoints, provisioning |
| `backend/src/backend/streambackend/BackendProbe.*`, `HostOsProbe.*` | What a host is and which OS it runs, worked out without asking |
| `backend/src/network/MdnsAdvertiser.{h,cpp}` | Advertises this instance through the OS's own mDNS responder |

## Invariants

- **Never bind UDP 5353 at boot or for good.** A held socket steals unicast mDNS answers from
  other clients on the machine. `ComputerManager::init()` leaves mDNS idle;
  `startMdnsDiscovery()` opens a window of `MDNS_DISCOVERY_WINDOW_MS` that
  `onMdnsWindowEnd()` closes. Known hosts stay fresh through HTTP polling. `MdnsAdvertiser`
  goes through the OS responder for the same reason.
- **No nested `QEventLoop` in pairing or any host call made from HTTP dispatch.**
  `NvPairingManager` is callback-driven because a nested loop re-enters request dispatch and
  frees objects still on the stack. Its owner keeps it alive until the last callback.
- **Never leave a connection to a host pooled.** Sunshine's HTTPS server is single-threaded
  and Qt keeps a finished socket about 120 s. Every request goes through
  `NvHTTP::closeWhenDone()`, and `CloseWhenDoneNam` makes it the default. Do not replace it
  with `clearConnectionCache()` (reason in `NvHTTP.h`). Test: `test_close_when_done_nam.cpp`.
- **Polling stops while a stream runs** (`setStreamActivePredicate`). Polling a host
  mid-stream can wedge it. Anything that needs fresh state during a stream asks the host
  directly (`GET /api/hosts/:id/running-app`), never the last poll.
- **Every HTTPS call to a paired host checks the certificate on record**
  (`NvHTTP::requireServerCert`) before the request leaves. A refusal
  (`serverCertRefused`) is never a reason to forget the pairing.
- **A paired host moves to a new address only on proof** (`NvComputer::movesOnlyWithProof`,
  `HostCertCheck`). A typed address cannot take a known host elsewhere without admin rights
  (`mergeManualHost`). Tests: `test_host_cert_check.cpp`, `test_host_backend_writes.cpp`.
- **A pairing belongs to the session that started it.** Only that session sees the PIN and
  may drive it (`PairingOwners`); others get 409. Never freed while a chain is in flight.
  Test: `test_host_writes.cpp`.
- **The default identity stays the default for plain hosts.** Sunshine keys sessions by
  `uniqueid`, Wolf by client certificate. Per-seat certificates are for Wolf and MultiSeat
  only; giving them to Sunshine hosts would force every browser to pair again
  (`IdentityManager.h`, `IStreamBackend.h`).
- **A Sunshine host keeps exactly today's behaviour.** `GameStreamBackend` reports and
  `ComputerManager` decides (pair state, app cache), so `/api/hosts/*` answers do not change.
  New behaviour is a `BackendCapabilities` flag that defaults to false.
- **Host addresses never reach the browser.** `NvComputer::toJson()` leaves them out;
  routes are keyed by `uuid`.

## Known traps

- `docs/design/pairing-signature.md` (MW-BIND-v1) and `docs/design/tls-key-proof.md` are about
  a **browser pairing with MoonlightWeb**, implemented in `backend/src/common/PairingCrypto.{h,cpp}`.
  They are not GameStream pairing, and `IdentityManager`'s key must not be reused for them
  (the design doc says so). Those belong to `server-api`.
- `serverinfo` cannot name the server product: Sunshine, Apollo and Wolf report the same
  version constants on purpose. Do not add a version comparison; read `BackendProbe.h`.
  The Sunshine REST API is looked for at the GameStream HTTP port plus one, not at a fixed port.
- Wolf cannot be probed positively. "GameStream, no Sunshine REST API" may be used to offer a
  setup, never to label the host (`BackendProbe.h`).
- `NvHTTP` timeouts are deliberate: `LAUNCH_TIMEOUT_MS` is below the browser's own `/start`
  deadline, `QUIT_TIMEOUT_MS` is long because Sunshine answers `/cancel` only once the app is
  gone, and the poll deadline is generous because aborting a slow answer wedges the host.
- A host error often arrives inside a 200 body: use `NvHTTP::responseStatusCode`.
- `PairingChain` announces the PIN when stage 1 is dispatched, not when the host has parked
  it, so `SunshineRestClient` retries while the host says nothing waits for a PIN.
- `MultiSeatBackend` and `WolfBackend` ignore the `seatId` argument on launch, resume and
  quit and resolve the seat from the device. That is intended (`MultiSeatBackend.h`).
- `MultiSeatBackend.h` states that the per-seat stream path was written against MultiSeat's
  source and not exercised. Do not document it as tested.
- `HostOsProbe` exists for one behaviour: whether the host keeps a sub-notch scroll amount.
  A low TTL proves nothing (Linux and macOS share it); Unknown quantizes on purpose.
- `MdnsSelf` takes the loopback path only for this machine's own name and Sunshine's own
  port; a service on the LAN never chooses the port of a loopback request.
- `SunshineInstaller` never installs on Windows (the installer owns that) and never on an
  ostree deployment. No Sunshine web UI password is kept for a plain host, which is why
  `restartService` is false for a plain host.
- `StreamBackendSetup` runs in two processes. The stream worker has no `ComputerManager`:
  host lookup and "pairing completed" are parameters, not captured state.

## Before you change it

- Read the header of the class you touch; the constraint is in its comments.
- Read `docs/wiki/03-Backend.md` section 3.1 and `docs/wiki/08-REST-API.md` section 8.3.
- Suites in `backend/tests/` (all called from `main.cpp`): `test_pairing_chain.cpp`,
  `test_nv_pairing_signature.cpp`, `test_host_cert_check.cpp`, `test_host_writes.cpp`,
  `test_host_backend_writes.cpp`, `test_host_persistence.cpp`, `test_host_address_input.cpp`,
  `test_close_when_done_nam.cpp`, `test_mdns_self.cpp`, `test_mdns_advertiser.cpp`,
  `test_backend_probe.cpp`, `test_host_os_probe.cpp`, `test_wolf_seat_pairing.cpp`,
  `test_wolf_coop.cpp`, `test_multiseat.cpp`.
- Not covered by a unit test: a real pairing, launch, resume and quit against a live host,
  mDNS on a real network, the Sunshine install. Try them on a development instance with a
  real host and say which host software and version; otherwise report "not tested".
- A new backend is one `IStreamBackend` subclass plus one `registerFactory()` call in
  `StreamBackendSetup.cpp`. Do not branch on the backend type at call sites.
- Changes to pairing, certificate checks or identities get the `security-checklist` skill.

## Read more

- `docs/wiki/03-Backend.md`, sections 3.1 "Module map" and 3.5 "Startup sequence".
- `docs/wiki/06-Security.md`, section 6.4 (host writes are paced) and 6.8 "Other hardening".
- `docs/wiki/08-REST-API.md`, section 8.3 "Hosts & streaming".
- `docs/upstream/inputtino-scroll-remainder.patch` for the scroll remainder on Linux hosts.
- Skills: `native-host`, `streaming-pipeline`, `server-api`, `network-reachability`,
  `multisession-sharing` (sharing on top of seats), `input` (wheel handling per host OS).
