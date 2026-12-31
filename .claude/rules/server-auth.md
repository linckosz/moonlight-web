---
paths:
  - "backend/src/server/**"
---

# Server and auth rules

- No nested `QEventLoop` in HTTP dispatch. A handler that must wait takes a
  `ResponseCallback` and answers later; a nested loop crashed the server.
- One pipeline: every arrival (socket, tunnel, local channel, listed TV) goes through
  `HttpServer::serveRequest()`. Never build a second path to the router.
- A request off the tunnel never gets the local-address exemption. `isLocal`,
  `isHostMachine`, `viaTunnel`, `lanHttp` and `localChannel` are set by `HttpServer` only,
  never from a header, a cookie or a body.
- A new route is closed by default. Do not add it to `SessionGate::openWithoutSession()`,
  `LanHttp::route()` or `RequestGuard::localChannelRoute()` without a stated reason.
- A route that acts or hands out a credential is a POST, so it passes the cross-site gate.
  Admin writes require the admin key; do not answer `/api/admin/token` from the router.
- Compare secrets in constant time, store digests only, and never log a PIN, a password,
  a token, a cookie or a key. Rate-limit every new place a secret can be tried.
- Never give an ephemeral session's cookie a `Max-Age` (`SessionCookie.h`).
- Build entry points from `HttpServer::activeHttpsPort()`, not the configured port.
- Keep policy in pure, clock-injected units (`RequestGuard`, `ConnectionGuard`, `LanHttp`)
  and change their test with them. A security suite is called from
  `backend/tests/security_main.cpp`.
- A new route gets its row in `docs/wiki/08-REST-API.md`; a new setting in
  `docs/wiki/07-Settings-Reference.md`.

For depth, load the `server-api` skill. Before proposing a change here, load the
`security-checklist` skill.
