---
paths:
  - "backend/src/network/**"
  - "backend/src/common/RendezvousId.*"
  - "deploy/powerdns/mw-rendezvous/**"
---

# Network and reachability rules

- Never bind mDNS port 5353 at boot or for the whole run. Discovery opens it for a short
  window on an explicit scan; announcing goes through the OS responder (`MdnsAdvertiser`).
- `RendezvousId::normalise()` (C++) and `normaliseID()` in
  `deploy/powerdns/mw-rendezvous/store.go` are one contract: change both, with
  `backend/tests/test_rendezvous_id.cpp` and the Go test, or neither.
- `kProto` (`RendezvousClient.cpp`), `protoCurrent` (`mw-rendezvous/hub.go`) and `PROTO`
  (`bootstrap/v1/tunnel.js`) move together. Inside `/v1/`, changes are additive only.
- Nothing is opened or sent without the Internet Access consent (`internet_access_enabled`);
  a LAN-only instance (`MW_LAN_ONLY`) opens nothing at all.
- Router holes are asked for by `RouterPortAllocator` in the main process only. Never take
  an entry another machine holds, keep the read-back after each write, and remove only what
  `RouterHoles` recorded.
- Find out whether a port is in use by reading (`SocketTables`), never by binding it.
- Do not weaken the updater: the download stays on a GitHub host
  (`UpdateChecker::isGitHubUrl`) and `UpdateApply` keeps every check before it runs anything.
- Only signalling crosses the rendezvous line. Never log the rendezvous token or identifier.
- Do not open `deploy/powerdns/certs/` or any `.env`; name a secret by its variable only.
- The Go services use the standard library only: no new dependency.

For depth, load the `network-reachability` skill. Shared stream ports and ICE (`IceMux*`)
are covered by the `webrtc` skill.
