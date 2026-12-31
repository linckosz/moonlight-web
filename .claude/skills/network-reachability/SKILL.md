---
name: network-reachability
description: How a MoonlightWeb server is reached from outside its LAN - Internet Access consent, UPnP router holes, STUN, shared ports and TCP 443, mDNS, the rendezvous line and its Go service, the public stack, GeoIP and the self-updater. Load it before touching backend/src/network or deploy/powerdns.
user-invocable: false
---

# Network reachability

An instance opened to the Internet publishes no name and opens no web port. It holds one
outbound WebSocket to the introduction server (the rendezvous line), maps a few router ports
for its tunnel and its streams, and nothing else. `backend/src/network/` is that router and
line half, plus update checks and the self-updater. All of it follows one consent switch,
`internet_access_enabled`.

## Map

| File (under `backend/src/network/` unless said) | Owns |
|---|---|
| `InternetAccessManager` | the consent state machine (`phase`), public address detection, hairpin verdict, checks every 5 minutes; publishes nothing |
| `UPNPClient` | UPnP IGD through miniupnpc (submodule `backend/third_party/miniupnp`); the only port-mapping protocol here, there is no NAT-PMP or PCP client |
| `RouterPortAllocator`, `RouterPortCore`, `RouterPortPools.h` | every router hole, from the main process only: candidate lists, the walk, read-back after each write; `IUpnpGateway` is the test seam |
| `RouterHoles` | the record of what this install wrote in the router, so a later start removes only its own entries |
| `AllowedPorts` | `router_ports_allowed`: the owner's list every hole is drawn from when set |
| `PortIdentity`, `SocketTables` | whose ports a DEV identity walks; whether a port is in use, read from system tables, never by binding |
| `StunClient` | public IPv4 through STUN binding requests, with a fallback chain |
| `AddressRace` | which address of a name answers first (RFC 8305), used before opening the line |
| `LinkAddresses` | the addresses a guest link may carry; never a network that exists only inside the PC |
| `IceMuxPorts`, `SharedPortsCheck`, `SharedPortsReach` | which shared stream ports the router forwards and how far they reach; the mux itself (`IceMux*`) belongs to `webrtc` |
| `Tcp443Guard`, `Tcp443Demand`, `Tcp443Probe` | TCP 443 on the router, asked for only when a browser showed it needs it |
| `MdnsAdvertiser` | announces `_moonlightweb._tcp` through the OS responder |
| `RendezvousClient`, `common/RendezvousId` | the held line, its identity, reconnects; the identifier's alphabet and folding |
| `server/ControlTunnel`, `server/InternetAccessOff` | what arrives over the line (see `server-api`); closing everything when consent is withdrawn |
| `GeoIpService` | city and country of a session's address, off unless `session_location_enabled` |
| `UpdateChecker`, `SelfUpdater`, `UpdateApply`, `UpdateApplyRules`, `Authenticode`, `RelaunchScript.h` | update check, unattended update per platform, the elevated Windows half |
| `SessionMetrics` | aggregate session census |
| `deploy/powerdns/` | the public stack in Docker: PowerDNS, dnsdist, Caddy, and the Go services `mw-rendezvous` (introduction server), `mw-proxy` (restricted key, update relay), `mw-feedback` |

## Invariants

- Never bind mDNS port 5353 at boot or for the whole run: it steals mDNS answers from
  other clients on the same machine. Discovery opens it only for a short window on an explicit
  scan (`backend/src/backend/ComputerManager.cpp`, `MDNS_DISCOVERY_WINDOW_MS`), and
  `MdnsAdvertiser` uses the OS responder, never a socket of its own (comment at the top of
  `MdnsAdvertiser.h` and at its call in `main.cpp`).
- `RendezvousId::normalise()` (`backend/src/common/RendezvousId.cpp`) and `normaliseID()`
  (`deploy/powerdns/mw-rendezvous/store.go`) must agree character for character. The server
  keys ownership on the folded form; a mismatch loses an instance its identifier. Pinned by
  `backend/tests/test_rendezvous_id.cpp` and `deploy/powerdns/mw-rendezvous/main_test.go`.
  Change both, with both tests, or neither.
- The protocol revision lives in three places kept in step by hand: `kProto`
  (`RendezvousClient.cpp`), `protoCurrent` (`mw-rendezvous/hub.go`), `PROTO`
  (`bootstrap/v1/tunnel.js`). `frontend/test/tunnelProto.test.js` fails when they differ.
  Inside `/v1/` changes are additive only; the server is released before the application.
- Consent gates everything. Without `internet_access_enabled`, and its consent record under
  the current wording, no line is held and no stream port is mapped. Do not add an outbound
  call or a mapping that ignores it; `MW_LAN_ONLY` instances refuse all of it.
- One allocator. Router holes are asked for by `RouterPortAllocator` in the main process,
  never by a stream worker. It never takes an entry another machine holds and reads back each
  write; two hosts on one LAN otherwise repoint each other's entries silently.
- Only what this install wrote is ever removed from a router (`RouterHoles`).
- `entryUrl()` stays empty until the claim is accepted. Do not show or hand out an
  identifier the server has not acknowledged.
- The updater runs code elevated. `UpdateChecker::isGitHubUrl` refuses a relayed payload
  whose download is not on a GitHub host; `UpdateApply` trusts nothing the user can write and
  runs the staged installer only when size, sha256 and, on a signed install, the signer
  match. Never loosen a step, add a download source or skip a check.
- Only signalling crosses the line: no media, no input, no credential.

## Known traps

- The identifier is a locator, not a secret; the token that proves ownership is. Neither
  belongs in a log, a test or documentation.
- Port 80 and the interface's own port are never mapped: the interface arrives through the
  tunnel. A "missing" mapping for them is correct.
- TCP 443 is allowed by default and asked for by nobody until a browser needs it; nothing of
  this host binds 443 (`Tcp443Guard.h`).
- A DEV identity keeps to ports of its own, so it cannot be tried on the ports a restrictive
  network lets out (`PortIdentity.h`).
- Some routers answer a lease renewal without making it; the read-back is what catches it.
  It looks redundant and is not (`docs/wiki/03-Backend.md`, section 3.4).
- `GET /api/internet/upnp-probe` blocks the main thread for about two seconds by design: an
  explicit operator action, never polled.
- `GeoIpService` is off by default (`session_location_enabled`). When on, it sends a
  visitor's address to a third party; the flag is read at each lookup.
- `AddressRace` hangs up on the winner on purpose: it was a question, not a connection.
- `docs/design/ice-tcp-passive.md` is written in French; the code it describes is in English.

## Before you change it

- Read the header of the class: each one states its rule and its test file.
- Suites in `backend/tests/`, built into `run_tests`: `test_router_port_core.cpp`,
  `test_router_holes.cpp`, `test_router_sweep.cpp`, `test_router_quit.cpp`,
  `test_router_switches.cpp`, `test_allowed_ports.cpp`, `test_port_identity.cpp`,
  `test_socket_tables.cpp`, `test_stun_client.cpp`, `test_address_race.cpp`,
  `test_link_addresses.cpp`, `test_ice_mux_ports.cpp`, `test_shared_ports_reach.cpp`,
  `test_tcp443_guard.cpp`, `test_tcp443_demand.cpp`, `test_tcp443_probe.cpp`,
  `test_mdns_advertiser.cpp`, `test_rendezvous_id.cpp`, `test_rendezvous_line.cpp`,
  `test_internet_access_off.cpp`, `test_update_checker.cpp`, `test_relaunch_script.cpp`,
  `test_session_metrics.cpp`. `test_update_apply.cpp` runs only in the security binary
  `mw-security-tests` (`backend/tests/security_main.cpp`). `test_upnpclient.cpp` is a legacy
  program of its own that needs a real gateway (`run_upnp_tests.bat`), outside both runners.
- Go services: the `*_test.go` files beside each (`store_test.go`, `hub_test.go`,
  `main_test.go`, `ws_test.go` for `mw-rendezvous`).
- `deploy/powerdns/` changes run on a public server: they get a security review. Never open
  `deploy/powerdns/certs/` or any `.env`; name a secret by its variable, never by its value.
- Not unit-tested, so report as "not tested" unless tried: a real router (UPnP behaviour
  differs by model), CGNAT, a second host on the same LAN, a restrictive corporate network,
  the elevated update on each platform, the production introduction server.

## Read more

`docs/wiki/03-Backend.md` (3.4), `06-Security.md` (6.1, 6.6, 6.7),
`07-Settings-Reference.md` (Internet Access, 7.3, 7.5), `10-Infrastructure-Stack.md`
(10.7 to 10.12), `09-Installers-and-Packaging.md` (9.4). Design: `docs/design/ice-mux.md`
(which ports, TCP 443 on the router), `docs/design/ice-tcp-passive.md`,
`docs/design/network-latency-findings.md`, `docs/design/pairing-signature.md`. Related
skills: `webrtc` (the mux and ICE), `server-api` (the tunnel and auth), `security-checklist`,
`packaging-installers` (the update task and installers), `multisession-sharing` (guest links).
