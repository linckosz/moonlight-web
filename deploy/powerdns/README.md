# Self-hosted DNS stack for MoonlightWeb (Docker)

> ⚠️ **Retirement.** The per-instance-subdomain mechanism this stack served is
> retired for new MoonlightWeb installs; only instances that registered a
> subdomain before the retirement still write here, and the author's shared
> instance shuts that role down in **January 2027**: sub-domains registered by
> v0.2.x are not cut off before then. After that, each one keeps working until
> its current certificate expires. The box keeps its other
> roles (marketing site, stats, update relay) beyond that date, and the stack
> remains usable by a fork that wants to run the mechanism for its own users.

Three dedicated containers (one process each — the idiomatic Docker layout):

```
Internet ─:53──────> [dnsdist] ──> pdns:5300         anti-amplification + DNS rate-limit
Internet ─:80/:443─> [caddy] ┬─ api.{domain} ──────> 410 Gone         closed, forwards nothing
                             ├─ dnsapi.{domain} ───> mw-proxy:8080 ─> pdns:8081   restricted API (0.2.0+)
                             ├─ updates.{domain} ──> mw-proxy:8080 ─> GitHub      release relay + version census (0.3.0+)
                             ├─ metrics.{domain} ──> mw-proxy:8080 ─> umami   session census (0.3.0+)
                             ├─ packages.{domain} ─> /root/mw-packages   APT/DNF repo (0.3.0+, see deploy-packages.sh)
                             └─ stats.{domain} ────> umami:3000      analytics dashboard
                     [pdns]     (internal, non-root)  PowerDNS authoritative + REST API
                     [mw-proxy] (internal)            least-privilege filtering gateway
                     [umami+db] (internal)            privacy-friendly web analytics
```

- **dnsdist** — official `powerdns/dnsdist-19` image. The public DNS entry point;
  per-client rate limiting and ANY→TCP to neutralise reflection/amplification.
- **pdns** — official `powerdns/pdns-auth-49` image, **unmodified**. DNS on the
  internal port `5300`, REST API on `8081`. Never published to the host.
- **mw-proxy** — a small dependency-free Go gateway (built from `mw-proxy/`). It
  holds the real PowerDNS key and lets a MoonlightWeb 0.2.0+ instance manage
  **only its own** A record (+ `_owner` / `_acme-challenge` TXT), authenticating
  with a **restricted** key. Never published; Caddy fronts it as
  `https://dnsapi.{MW_DOMAIN}`. See [Least-privilege API key](#least-privilege-api-key-mw-proxy).
  The same container also serves the **update relay** at
  `https://updates.{MW_DOMAIN}` — see
  [Update relay](#update-relay--installed-version-census) — and it carries the
  code for the **session census**, which is *not* deployed: see
  [Session census](#session-census).
- **caddy** — official Caddy + the `caddy-ratelimit` plugin (built via xcaddy).
  Exposes the APIs (`api.{MW_DOMAIN}` compatibility, `dnsapi.{MW_DOMAIN}` restricted)
  with automatic TLS and request rate limiting, **and serves the static
  presentation website** at `https://{MW_DOMAIN}` / `https://www.{MW_DOMAIN}`
  (repo-root `website/`, bind-mounted into the container).

The MoonlightWeb server itself is **not** in this stack. A legacy instance talks
to this DNS box over the REST API (`MW_PDNS_URL` + `MW_PDNS_TOKEN`) to keep its
pre-retirement subdomain `{uniqueId}.{MW_DOMAIN}` alive; a fresh install never
calls it. This stack only bootstraps the parent zone, the nameserver glue, the
service hosts (`stream.`, `dnsapi.`, `updates.`, ...) and the `www` record for the
presentation site.

## Presentation website

Caddy also serves a static marketing/landing page for the project at the apex
domain and `www`:

- `https://{MW_DOMAIN}` — the canonical landing page (`website/index.html` at the
  repo root).
- `https://www.{MW_DOMAIN}` — permanently redirected to the apex.
- `https://stream.{MW_DOMAIN}` — **where people stream** (0.3.0+): serves the
  bootstrap entry page at `/{id}` and the rendezvous API under `/v1/`. It was a
  vanity alias redirected to the apex until 0.3.0; nothing redirects now.
  Deliberately its own host rather than a path on the apex, so signalling can be
  repointed at another machine later without moving the marketing site.

Both get their own automatic Let's Encrypt certificate (independent of any
api-only cert you may supply via `MW_TLS_CERT`). The site is plain HTML/CSS with
the project screenshots under `website/assets/`. It is **bind-mounted** into the
Caddy container (`../../website → /srv/site`), so a change on disk is served on
the next request — no restart, no rebuild. The bootstrap is mounted the same
way (`../../bootstrap → /srv/bootstrap`), which is exactly why the production
checkout follows tags rather than `main` (see *Production and staging on one
box*). The zone bootstrap adds the `www`, `stream` and `stream.dev` A records
automatically; the apex `@` A record already existed.

**Cache-busting.** The shared assets (`assets/chrome.js`, `chrome.css`,
`pages.css`, `i18n.js`) are referenced with a `?v=…` query stamped from each
file's modified time:

```
<script src="/assets/chrome.js?v={{(fileStat `/assets/chrome.js`).ModTime.Unix}}"></script>
```

Caddy's `templates` directive (scoped to `text/html`) evaluates this on every
HTML request, so when a shared asset changes on disk its version changes and
browsers fetch the fresh copy — no manual bump. Because of this, `{{ … }}` is
now **significant inside the HTML pages**: if you add inline JS that needs literal
double braces, wrap it so Caddy doesn't try to evaluate it (see the Caddy
`templates` docs). Plain-text files (`robots.txt`, `llms.txt`, the verification
token) are not templated.

The bootstrap on `stream.{MW_DOMAIN}` uses no query stamp — it cannot, since it
is also published byte-identical to GitHub Pages and every path there must serve
the same page. It is sent with `Cache-Control: no-cache` instead, so a browser
revalidates the handful of files before reusing them. Without it, a browser is
free to guess a freshness lifetime from `Last-Modified` and will happily hold a
redeployed entry page for days, which no ordinary reload clears. Note this means
a redeploy that *adds* the header does not fix the copies cached before it: those
were stored without one, and still need a hard reload once.

## Website analytics (Umami)

The stack ships a self-hosted **Umami** instance — privacy-friendly, cookieless
(no consent banner needed), lightweight — that measures the presentation site:
visits, visitor **countries/regions**, referrers, devices, and **clicks** on the
key links (`Download`, `GitHub`, `Buy me a coffee`).

- Dashboard + tracker are served at `https://stats.{MW_DOMAIN}` (Caddy reverse-
  proxies the internal `umami:3000`; a `stats` A record is added to the zone).
- Umami stores data in its own internal Postgres (`umami-db`, never published).
- The site (`website/index.html`) already carries the tracker `<script>` and the
  `data-umami-event` attributes on the tracked links — nothing to add there.

**One-time setup after the first `docker compose up`:**

1. Open `https://stats.{MW_DOMAIN}` and log in with **`admin` / `umami`**.
2. **Change the admin password** immediately (Settings → Profile).
3. Settings → Websites → **Add website**: name `MoonlightWeb`, domain
   `{MW_DOMAIN}`. Umami generates a **Website ID** (a UUID).
4. Paste that UUID into the `data-website-id` attribute in
   `website/index.html` (it ships as all-zeros), then `docker compose restart caddy`.

Until step 4 the tracker loads but records nothing (the placeholder ID is
ignored) — completely harmless. The two Umami secrets (`MW_UMAMI_DB_PASSWORD`,
`MW_UMAMI_SECRET`) are generated automatically by `install.sh`; set them yourself
in `.env` for a manual install.

## Update relay & installed-version census

Planning a migration ("can 0.2.x be dropped?") needs to know what is actually
running out there. GitHub download counts cannot answer that — they are
cumulative, count downloads rather than installs, and say nothing about who
upgraded since.

So the stack serves an **update relay** at `https://updates.{MW_DOMAIN}`
(`mw-proxy/update.go`, same container as the DNS gateway, path `/v1/update`).
MoonlightWeb **0.3.0+** points its periodic update check there instead of at
`api.github.com`:

- the relay returns the **same GitHub release JSON**, from a cache shared by the
  whole fleet (default 10 min, `MW_UPDATE_CACHE_SECONDS`) — so thousands of
  instances cost a handful of upstream requests per hour instead of hammering
  GitHub's 60/h unauthenticated budget;
- it records **version, OS, architecture** as an Umami event — and nothing else.
  No identifier, no account, no per-machine history. Values are matched against
  allowlists first, so a forged client cannot inject arbitrary strings into the
  dashboard;
- clients present the restricted `MW_PDNS_PROXY_KEY`, the same key as the DNS
  path.

**Nobody is counted without being asked.** At first launch the app puts the
question to the person running the machine — a bar at the bottom of the page,
listing what is and is not sent — and reports nothing at all until they answer.
Refusing, or never answering, sends the update check straight to GitHub; the
answer is withdrawable from the app's Settings → Privacy section at any time,
effective immediately.

**The relay is never load-bearing.** Any failure — unreachable, 502, unusable
body — makes the client retry against `api.github.com` immediately, and the
relay itself serves a stale cached release rather than an error whenever GitHub
is down. Users can opt out (`update_relay_enabled: false` or `MW_NO_TELEMETRY`),
and self-built binaries never use it: they carry no `MW_PDNS_TOKEN`.

**The relay cannot ship you a binary.** The client only accepts a relayed
payload whose `download_url` is on GitHub's own hosts, and falls back to
`api.github.com` otherwise (`UpdateChecker::isGitHubUrl`). This matters because
the self-updater *runs* what that URL names, and the payload also carries the
digest it is verified against — so without the host pin, whoever controls this
VM would control what every instance installs. With it, a compromised relay can
at most lie about which GitHub release exists.

**Turning the census on** (the relay works without it, counting nothing):

1. In Umami, add a **second website**: name `MoonlightWeb clients`, domain
   `updates.{MW_DOMAIN}`. Keeping it separate stops fleet data from polluting
   the marketing site's stats.
2. Put its ID in `.env` → `MW_UMAMI_TELEMETRY_WEBSITE_ID=<id>`, then
   `docker compose up -d --force-recreate mw-proxy`. On a `.env` created before
   this feature the key is simply absent, so **append** it rather than editing
   in place (`install.sh` backfills it too). `mw-proxy` says which way it went
   at startup: `version census → http://umami:3000 (website 76ce66ce…)`, or
   `version census DISABLED (MW_UMAMI_WEBSITE_ID is empty)` — check with
   `docker compose logs mw-proxy | tail -2`.

**Reading it.** Each check is recorded as a **pageview** at
`/uc/{version}?os={os}&arch={arch}`, so the dashboard's ordinary **Pages** panel
*is* the census, with its date filter and no configuration:

- tab **Path** → one row per version (`/uc/0.2.4`, `/uc/0.3.0`, …) — the version
  histogram;
- tab **URL** → the same split by platform, when you need the OS/arch detail.

Set the range to the last 30 days and read unique visitors per version: that is
your fleet. (It has to be a pageview: a payload carrying a `name` is filed by
Umami as a *custom event*, which shows up under **Events** and leaves
Visitors/Views/Pages at zero.) Two caveats worth knowing:

- Umami identifies a visitor by a hash that includes a **daily-rotating salt**,
  so "unique visitors over 30 days" is an approximation of machine count, not a
  census of distinct machines. Good enough to decide whether a version still has
  users; not a basis for cohort or retention analysis.
- A machine that upgrades starts counting under its new version the same day
  (the version is part of the hash input), which is exactly what you want when
  watching a migration progress.

## STUN (coturn)

`stream.{MW_DOMAIN}:3478` answers one question — *what address did this packet
come from?* — and nothing else. It is what lets a host and a browser learn their
own public addresses so WebRTC can find a direct path between them.

It runs `--stun-only`: there is no relay, so no stream ever passes through this
machine, and it cannot be conscripted as a TURN server by anyone else. There is
no DNS record to add — `stream.` already points here for the introduction server,
which is the whole reason that name was chosen over a new one on a signed zone.

**Why it is here at all.** Both ends used to ask Google's public STUN servers. A
STUN binding hands the server the public address of whoever asked, so that put
every host's home address, and every invited player's, in front of a third party
the consent text never named. Running our own makes the operator the one the user
already agreed to when they enabled the Internet link. The clients keep the public
servers behind it as a fallback (`StunClient::defaultServers`), because a peer
that cannot discover its own address cannot connect at all.

**Host networking, deliberately.** Docker's default UDP publishing goes through
the userland proxy, which rewrites the source address — a STUN server behind it
would answer every client with the bridge gateway's address, confidently and
wrongly. `network_mode: host` is what lets it see the real one.

Check it from another machine:

```bash
turnutils_stunclient -p 3478 stream.example.com   # coturn's own client
# or, without coturn installed:
docker run --rm coturn/coturn:4.6-alpine turnutils_stunclient -p 3478 stream.example.com
```

A working answer prints your own public address.

## Session census

The relay above says which builds are alive. It says nothing about how they are
used, so "is 720p still worth supporting?", "did AV1 take off?", "how long does
a session actually last?" have no data behind them.

`https://metrics.{MW_DOMAIN}` (`mw-proxy/session.go`, same container again, path
`/v1/session`) is where that is collected. The stack serves the host (`pdns/init.sh`
adds the A record, `caddy/Caddyfile.tmpl` the site); it counts nothing until a
Umami website is named for it (steps 3-4 below).

MoonlightWeb **0.3.0+** POSTs a small JSON body —
with the same restricted key — when a stream first carries a picture, again when
it ends, and once more if a launch never got there.

**What it records**: resolution, frame rate, negotiated codec, HDR and 4:4:4
flags, a bitrate *band*, backend family, the transport that won, LAN or
internet, a coarse device class (desktop / mobile / tablet / TV), owner or
invited player, and a duration *bucket* at the end.

**What it never records**: host name or UUID, account, session token, pairing
identity, **the application launched**, or any raw address. Every value is
matched against an allowlist or collapsed into a bucket before it goes anywhere
— there is no free-text field at all — so a forged client can neither inject
strings into the dashboard nor invent a million distinct rows.

**Who reports.** 0.3.0 reports only once its owner has said yes to the
first-launch question. 0.3.1+ reports by default and says so in **Settings →
Privacy**, where one switch stops both censuses on the spot.

**It is never load-bearing.** The endpoint answers `204` whether or not it
counts anything, a failed report is dropped without a retry, and no part of a
stream depends on the answer. Users opt out with `session_metrics_enabled:
false` or `MW_NO_TELEMETRY`; self-built binaries never reach it (no
`MW_PDNS_TOKEN`). On this side, deleting the `metrics` A record switches the
census off fleet-wide without touching the update path — which is exactly why it
is its own host rather than another path on `updates.`.

**Turning it on** — four steps, and the **order matters**: publish the name
before Caddy is asked to certify it, or it will order a certificate for a name
that does not resolve, fail, and retry forever. A fresh install does steps 1-2
by itself; a zone created before them needs both by hand.

1. The A record: `pdnsutil add-record {MW_DOMAIN} metrics A {MW_PUBLIC_IP}`
   then `pdnsutil rectify-zone {MW_DOMAIN}` (a DNSSEC zone serves nothing until
   it is rectified) — or `docker compose restart pdns`, whose `ensure_a`
   backfills it at the cost of a one-second DNS blip. Check it resolves from
   outside before continuing.
2. The site block `metrics.@MW_DOMAIN@` in `caddy/Caddyfile.tmpl`, next to
   `updates.`. Deploying a tag that carries it rebuilds Caddy
   (`deploy-prod.sh`); by hand it is `docker compose up -d --no-deps --build
   caddy` — the template lives *in* the image, so a restart alone changes
   nothing.
3. In Umami, add a **third website**: name `MoonlightWeb sessions`, domain
   `metrics.{MW_DOMAIN}`. Its own website on purpose — there, "views" means
   "sessions started" and nothing else is mixed in.
4. Put its ID in `.env` → `MW_UMAMI_SESSIONS_WEBSITE_ID=<id>` (**append** it;
   a `.env` created before this feature has no such line for `sed` to match),
   then `docker compose up -d --force-recreate mw-proxy`. Startup says which way
   it went: `session census on /v1/session → http://umami:3000 (website …)` or
   `session census on /v1/session — DISABLED (MW_UMAMI_SESSIONS_WEBSITE_ID is
   empty)`.

**Reading it.** A session start is a pageview at `/s/{height}p{fps}`, the rest
of the shape rides in the query string, and the end is a named event:

| Panel | Reads as |
|---|---|
| Overview → **Views** | sessions started per day |
| Overview → **Visitors** | distinct instances that streamed (daily hash) |
| Pages → **Path** (`/s/1080p60`) | the resolution / frame-rate histogram |
| Pages → **URL** | the same, split by codec / bitrate / backend / transport / network / device / owner-or-player |
| Events → **dur-…** | how long sessions lasted |
| Events → **launch-failed** | attempts that never reached a picture |

Three things the count is not. A *standby* leg — the second stream the quality
ladder opens to switch resolution seamlessly — is deliberately not counted, so
sessions are not double-counted when quality moves; the flip side is that a
duration measures the first leg, not the whole evening. `launch-failed` counts
attempts, not people: a transport fallback that fails before the picture arrives
lands there too. And a transport that *did* reach the host but then failed to
establish the browser connection counts as its own very short session, so a
spike in `dur-0-1m` reads as "the first transport is not working here", not as
"people leave immediately".

## The MWSR page's measure log

The page at `/mwsr/` times the upscalers on the visitor's GPU when they press its
button, and posts that result once to `/v1/mwsr` on the site's own host
(`mw-proxy/mwsrlog.go`). It carries technical data and measured metrics only: no
address, cookie, identifier, User-Agent string, language, referrer or picture.

- **Kept** in the `mwproxy_data` volume, one file per month:
  `/data/mwsr-measures/YYYY-MM.jsonl`, each line's time stopping at the hour. The
  production backup already copies that volume.
- **Counted** in an Umami website of its own, with one fixed address and
  User-Agent, so Visitors means nothing there. **Views** is the number of measures,
  **Pages** splits them by path and GPU vendor, and **Events** `failed-*` by step.
- **Bounded:** 3 posts per subscriber per 5 minutes (Caddy, in memory), then 2000 a
  day and 2 GiB in all, past which a post is dropped without saying so.

- **No address kept:** the handler never reads one, the site block has no access
  log, and Caddy's global log filter removes the request and the address from every
  log line. After deploying a change to that filter, go past the limit from a known
  address, stop `mw-proxy` for one post, and check `docker compose logs caddy` does
  not contain that address.

To turn the count on, add a website `MoonlightWeb MWSR measures` in Umami, append
`MW_UMAMI_MWSR_WEBSITE_ID=<id>` to `.env`, then
`docker compose up -d --force-recreate mw-proxy`. The startup log names the website.

## Feedback relay

"Send feedback", in an instance's server settings, lets its owner write to the
moderators. The instance (never the browser, never a guest) asks
`/v1/feedback/challenge` on `stream.{MW_DOMAIN}`, waits at least 5 s, solves a
small proof of work, and posts the message, an optional e-mail and, if the box is
ticked, its version, edition and OS family to `/v1/feedback`. `mw-feedback`
(`mw-feedback/main.go`) posts that to a private Discord channel.

- **The webhook** is `MW_FEEDBACK_WEBHOOK` in `.env`, given to `mw-feedback` alone.
  It is never in the app, this repository or a log. Empty = feedback off (503).
  If it leaks: regenerate it in Discord, replace it in `.env`, then
  `docker compose up -d --no-deps mw-feedback`.
- **Kept:** nothing here. No volume, read-only root; the log says "sent", "cap
  reached" or Discord's status code, never a message, an e-mail or an address.
  The message stays in Discord until a moderator deletes it. Deleting what has
  been handled, and anything older than the period the app announces, is done
  by hand.
- **Bounded:** 3 messages and 10 challenges per subscriber per hour (Caddy, in
  memory, no access log), then `MW_FEEDBACK_MAX_PER_HOUR` / `_PER_DAY` for
  everybody (30 / 100). When Discord answers 429 the instance is told
  "unavailable": no queue, no retry.
- **Isolated:** its own network (`mwfeedback`), shared with Caddy only.
- **Staging:** the dev project runs its own copy (`mw-dev-feedback`), reached as
  `stream.dev.{MW_DOMAIN}/v1/feedback`. Its `.env` holds no webhook (503) or a
  test webhook of a test channel, never production's.

First deployment: add `MW_FEEDBACK_WEBHOOK=…` to `.env` before moving to the
tag that brings the relay. `deploy-prod.sh` then rebuilds Caddy (the routes are in
`stream.caddy`, copied into its image; the rendezvous is held around the restart
as usual) and `mw-feedback`, each `--no-deps`; recreating Caddy also joins it to
the new `mwfeedback` network. `docker compose logs mw-feedback` says
"feedback ON" or "feedback OFF".

## Linux package repository (APT + DNF)

`release.yml`'s `linux-repo` job builds the signed APT and DNF repository tree
on every tagged release and attaches it to the GitHub Release as
`moonlightweb-repo-{version}.tar.gz`. Getting it from there onto
`https://packages.{MW_DOMAIN}` is a separate, deliberate step —
`deploy-packages.sh`, run by hand like `deploy-prod.sh`:

```sh
cd ~/moonlight-web/deploy/powerdns
./deploy-packages.sh v0.3.1          # dry run — downloads and reports, writes nothing
./deploy-packages.sh v0.3.1 --apply  # downloads and rsyncs into /root/mw-packages
```

**Why not GitHub Pages.** That was the first attempt, and it broke production:
Pages is one site per repository, and `pages.yml` already owns it for the
bootstrap (the reference copy `bootstrap-watch.yml` checks the live entry page
against). Deploying the package repo there too raced it on every tag push —
and usually won, since building three package formats takes longer than
publishing a few KB of bootstrap, so it finished, and deployed, **later**,
overwriting the entry page with the package-repo homepage. `packages.{MW_DOMAIN}`
is a real host on this box instead: `/root/mw-packages`, bind-mounted
read-only into Caddy, filled by the script above. It is a fixed path outside
the git checkout on purpose — `deploy-prod.sh` moving to the next tag must
never touch it.

**Why not automatic from CI.** Nothing in this stack pushes to production by
itself — see `deploy-prod.sh`'s own reasoning. A release goes live when a
human ships it, not the moment a workflow happens to finish; that principle is
exactly what the GitHub Pages mistake violated.

**One-time setup** (already done for `packages.{MW_DOMAIN}`, kept here for the
next host that needs the same three steps): add the A record
(`pdnsutil add-record {MW_DOMAIN} packages A {MW_PUBLIC_IP}` +
`pdnsutil rectify-zone {MW_DOMAIN}`), add the `packages.@MW_DOMAIN@` block to
`caddy/Caddyfile.tmpl`, add the `/root/mw-packages:/srv/packages:ro` mount to
`docker-compose.yml`, then `docker compose up -d --build caddy`.

## Extra sites on the same Caddy (optional)

A `*.caddy` file in `/root/mw-extra-sites` (`mkdir -m 0755`, before the deploy
that mounts it) is served next to the stack's own sites: `caddy/entrypoint.sh`
adds it at start, when `caddy validate` accepts the whole. A file Caddy refuses
is left out with a `WARNING` in `docker logs moonlight-caddy`, and the stack
starts without it. With no file there, nothing changes. Publish the A record of
a name before its file, and keep each file self-contained. A change in the
folder is read at the next start of Caddy: same order as in "Production and
staging on one box", the rendezvous stopped before and started after.

## Production and staging on one box

Since 0.3.0 every connection — LAN included — goes through `stream.{MW_DOMAIN}`,
so this box is production the moment the first instance is installed, and it is
the only box. Two rules follow, and the layout below is what makes them hold:

- **Production follows a release tag, never `main`.** `~/moonlight-web` is
  checked out on a tag (detached HEAD) and moves only with `deploy-prod.sh`.
  Never `git pull` there: the bootstrap is bind-mounted, so a pull alone is a
  deploy — every browser gets the new entry page on its next request — and
  `main` would land in front of every installed instance. A server-only fix
  between two releases is tagged `srv-<date>` (does not trigger `release.yml`,
  does trigger the Pages publish).
- **`main` runs on `stream.dev.{MW_DOMAIN}`**, a staging rendezvous on this same
  box: a second clone and a second compose project (`docker-compose.dev.yml`,
  project `mw-dev`) with two containers — its own `mw-rendezvous` (own claim
  store, own secret) and its own Caddy rendering the shared `caddy/stream.caddy`
  from that checkout, plain HTTP, no published port. Production's Caddy fronts
  it with one fixed `reverse_proxy` block over the `mw-edge` network and lends
  it the certificate. STUN needs nothing: `stream.dev.` resolves to the same
  address and coturn listens on the host.

Only the presentation website (apex + `www.`) is meant to be found. Every other
host — `stream.`, `stream.dev.`, `api.`, `dnsapi.`, `updates.`, `stats.`, `packages.` — is
sent with `X-Robots-Tag: noindex…` and answers a `robots.txt` that shuts every
crawler out, naming the AI ones (`(no_index)` in `Caddyfile.tmpl`); the entry
page carries the same in a `<meta>`. The names are in DNS and in the CT logs
regardless: unlisted, not hidden.

A change to the rendezvous, the bootstrap or the Caddy site body is tested by
rebuilding the **dev** project alone: nothing in production restarts, no held
line drops, the production entry page does not change.

### One-time setup

```bash
# 0. the domain and address, read once and trimmed: compose ignores a stray
#    space after a value in .env, pdnsutil does not ("Zone 'example.top\032'
#    does not exist" — seen on the real box). Check the brackets hug the values.
D=$(grep ^MW_DOMAIN= ~/moonlight-web/deploy/powerdns/.env | cut -d= -f2 | tr -d '[:space:]')
IP=$(grep ^MW_PUBLIC_IP= ~/moonlight-web/deploy/powerdns/.env | cut -d= -f2 | tr -d '[:space:]')
echo "domain=[$D] ip=[$IP]"

# 1. the dev clone, with a .env that pins compose to the DEV project
git clone https://github.com/linckosz/moonlight-web ~/moonlight-web-dev
cd ~/moonlight-web-dev/deploy/powerdns
printf 'COMPOSE_FILE=docker-compose.dev.yml\nCOMPOSE_PROJECT_NAME=mw-dev\nMW_DOMAIN=%s\nMW_RDV_OWNER_SECRET=%s\n' \
  "$D" "$(openssl rand -hex 32)" > .env
cd ~

# 2. the DNS name (in the running pdns, no restart; the zone is DNSSEC-signed → rectify).
#    -T and </dev/null: without them `exec` reads the terminal and swallows the
#    lines pasted after it (seen in the rehearsal — the rectify never ran).
cd ~/moonlight-web/deploy/powerdns
docker compose exec -T pdns pdnsutil --config-dir=/etc/powerdns add-record "$D" stream.dev A "$IP" </dev/null
docker compose exec -T pdns pdnsutil --config-dir=/etc/powerdns rectify-zone "$D" </dev/null
cd ~

# 3a. production onto the first tag that carries this layout (v0.3.0 here, or a
#     srv-<date> tag — pushed first). The running checkout predates
#     deploy-prod.sh, so the script comes from the tag itself, this once. Read:
cd ~/moonlight-web
git fetch --tags
git show v0.3.0:deploy/powerdns/deploy-prod.sh > /tmp/deploy-prod.sh
bash /tmp/deploy-prod.sh v0.3.0
cd ~

# 3b. apply: checks the tag out and rebuilds caddy (the stream.dev block, the
#     mw-edge network — the LAST caddy rebuild a dev change will ever need) and
#     mw-rendezvous (protocol versioning), each --no-deps. The rendezvous
#     restarts this one time; hosts reconnect on their own within seconds.
bash /tmp/deploy-prod.sh v0.3.0 --apply
cd ~/moonlight-web/deploy/powerdns
docker compose logs caddy | grep 'automatic TLS'      # must list stream.dev.
cd ~

# 4. the dev project
cd ~/moonlight-web-dev/deploy/powerdns
docker compose up -d --build
docker compose ps
cd ~
```

The first two lines of the dev `.env` are what make the reflex
`docker compose up -d --build` safe in that directory: without them compose
would pick up the production compose file that sits beside the dev one and —
same container names — replace production with whatever `main` holds.

### DEV — follow `main` on `stream.dev.{MW_DOMAIN}`

```bash
cd ~/moonlight-web-dev
git pull --ff-only
cd deploy/powerdns
docker compose up -d --build
docker compose ps
cd ~
```

### PROD — move to a release (example: `v0.3.1`)

Read first (writes nothing):

```bash
cd ~/moonlight-web/deploy/powerdns
./deploy-prod.sh v0.3.1
cd ~
```

Then apply — checks the tag out and rebuilds, `--no-deps`, only the services
whose directory changed:

```bash
cd ~/moonlight-web/deploy/powerdns
./deploy-prod.sh v0.3.1 --apply
cd ~
```

Rolling back is the same two blocks with the previous tag. A target that does
not contain the latest release (the nearest `v*` tag on `origin/main`) is
refused: a `srv-` tag cut from a branch without it would take the bootstrap,
and its list of official interfaces, back to before that release, and
production would then refuse every machine on it. A deliberate rollback past
the latest release adds `--force` to both runs. The script refuses
a dirty tree, refuses to run outside `~/moonlight-web`, and asks nothing
interactively — a prompt in the middle of a paste would eat the next line. It
reads nothing from its stdin either, so a script fed to `ssh box bash -s` can
call it. Then check both families: see the end of "IPv6 on the Docker
networks".

**When Caddy restarts**, the order is: backup, checkout, build the images
(everything still serving), stop `mw-rendezvous` (and staging's
`mw-dev-rendezvous` if it runs), recreate Caddy, start the rendezvous again.
Caddy closes the `stream.` WebSockets one by one; a browser's closing before
its host's line would make a running rendezvous tell that host "the browser
left", and the host would take down a tunnel a stream may still be using —
on its own LAN too. Stopped first, the rendezvous says nothing. Both runs print
the host lines online and the browsers connected (`/healthz` "online" and
"sessions"; a rendezvous older than "sessions" leaves the browsers to Caddy's
admin API); the apply counts again 20 s after, once hosts have reconnected.

The rendezvous also holds back its "the browser left" to a host by
`MW_RDV_CLOSE_DELAY_MS` (3 s by default), and drops it if the host's line goes
in the meantime: an unplanned restart of Caddy — a Docker daemon restart, a
reboot without the steps below — then cuts no tunnel either.
Browser pages loaded before `srv-2026-10-14-b1` still lose their tunnel when
the line drops, so pick a quiet moment.

### Rebooting the VM

Docker stops the containers in no useful order, so the same race applies. Stop
the rendezvous by hand first — `unless-stopped` then keeps it down across the
reboot, so start it again after:

```bash
cd ~/moonlight-web/deploy/powerdns
docker compose stop mw-rendezvous
docker stop mw-dev-rendezvous 2>/dev/null
reboot
# after the reboot:
cd ~/moonlight-web/deploy/powerdns
docker compose start mw-rendezvous
docker start mw-dev-rendezvous 2>/dev/null
docker compose ps
```

The same applies to restarting the Docker daemon by hand.

### IPv6 on the Docker networks

`mwnet` and `mw-edge` carry IPv6 (unique-local prefixes, MTU 1400 — the
comment above `networks:` in `docker-compose.yml` says why). Without it, Docker
still answers on `[::]:53/80/443`, but through its userland proxy, which
reconnects to the container over IPv4: every IPv6 client would reach Caddy,
the rendezvous and dnsdist as the bridge gateway, all of IPv6 in one
rate-limit bucket. Requires Docker 27 or later; check with
`docker network inspect mw-edge --format '{{.EnableIPv6}}'`.

Docker cannot change a network's IPv6 or MTU in place, and `deploy-prod.sh`
leaves networks alone, so the first tag that carries these settings is
followed by one recreation of both networks. DNS and HTTPS stop for the
half-minute it takes, and every held line drops and reconnects: pick a quiet
moment.

```bash
# 1. the tag, read then applied as usual (it only checks the compose file out)
cd ~/moonlight-web/deploy/powerdns
./deploy-prod.sh srv-<date>
./deploy-prod.sh srv-<date> --apply

# 2. images first, while everything still serves
docker compose pull dnsdist

# 3. the rendezvous before anything else (same reason as a Caddy restart),
#    then staging's Caddy: its endpoint on mw-edge would keep that network
#    from being removed
docker compose stop mw-rendezvous
docker stop mw-dev-rendezvous 2>/dev/null
docker stop mw-dev-caddy 2>/dev/null

# 4. production down and up: containers and networks recreated from the
#    images already there; volumes are kept (no -v)
docker compose down
docker compose up -d
docker compose ps

# 5. staging onto the new mw-edge: its Caddy must be RECREATED, a plain start
#    looks for the network that no longer exists
cd ~/moonlight-web-dev/deploy/powerdns
docker compose up -d --no-deps --force-recreate caddy
docker compose start mw-rendezvous
docker compose ps
cd ~

# 6. check
docker network inspect mw-edge powerdns_mwnet \
  --format '{{.Name}} ipv6={{.EnableIPv6}} {{range .IPAM.Config}}{{.Subnet}} {{end}}'
ip6tables -t nat -S DOCKER          # a DNAT each for 53/tcp, 53/udp, 80, 443
ip -6 route show default            # still there (see below)
```

Creating an IPv6 network turns on `net.ipv6.conf.all.forwarding`, and a
forwarding Linux stops listening to router advertisements. That is harmless
here — the VM's IPv6 address and default route are static (netplan,
`accept_ra` 0) — but on a box that learns its IPv6 route from RAs, set
`net.ipv6.conf.<if>.accept_ra=2` first or the route expires an hour later.

**Publishing the AAAA records** comes after, one name at a time, with a short
TTL, by hand in the running pdns (`MW_PUBLIC_IP6` stays empty meanwhile):

```bash
cd ~/moonlight-web/deploy/powerdns
D=$(grep ^MW_DOMAIN= .env | cut -d= -f2 | tr -d '[:space:]')
docker compose exec -T pdns pdnsutil --config-dir=/etc/powerdns \
  replace-rrset "$D" stream.dev AAAA 300 2001:db8::1 </dev/null      # your address
docker compose exec -T pdns pdnsutil --config-dir=/etc/powerdns rectify-zone "$D" </dev/null
```

Once every name has one, setting `MW_PUBLIC_IP6` in `.env` makes `init.sh`
keep them (it adds only the AAAA a name lacks). `ns1`/`ns2` also need an IPv6
glue at the registrar: without it, a resolver that cannot reach the IPv4 glue
cannot reach the zone at all, AAAA or not.

Two cautions before a name gets its AAAA:

- **`stream.` waits for hosts that race the families.** A host before v0.4.1
  opens its line through Qt, which tries the addresses one after the other: on
  a network whose IPv6 is configured but silently dropped, every
  (re)connection would first lose 21 s (Windows) to 30 s (Linux). Browsers,
  curl and Go race the families and are not affected. `stream.dev` has carried
  an AAAA since 2026-10-20.
- **A new AAAA can take an hour to be seen.** The zone's SOA minimum is
  3600 s: a resolver that asked before the record existed keeps its "no such
  record" answer that long.

**After every deploy**, check both families, whether or not a name has its
AAAA yet (`--resolve` picks the address). Any HTTP code passes — the name is
served with its certificate; a curl error does not. From the box, then from a
machine outside if one is at hand:

```bash
cd ~/moonlight-web/deploy/powerdns
D=$(grep ^MW_DOMAIN= .env | cut -d= -f2 | tr -d '[:space:]')
V4=$(grep ^MW_PUBLIC_IP= .env | cut -d= -f2 | tr -d '[:space:]')
V6=2001:db8::1                                                    # your address
for a in "$V4" "[$V6]"; do
  for h in stream.$D stream.dev.$D; do
    printf '%s via %s: ' "$h" "$a"
    sh mw-rendezvous/smoke.sh "https://$h" --resolve "$h:443:$a" | tail -1
  done
  # api.$D answers 410: it is closed and forwards nothing.
  for h in $D www.$D api.$D dnsapi.$D updates.$D metrics.$D stats.$D packages.$D; do
    printf '%-28s %-24s ' "$h" "$a"
    curl -sS -o /dev/null -m 10 --resolve "$h:443:$a" -w '%{http_code}\n' "https://$h/"
  done
done
cd ~
```

### Cold backup and restore

`--apply` (here and in `deploy-packages.sh`) first runs `backup-prod.sh`, and
deploys nothing if it fails. It writes one dated ZIP to `/root/mw-backups/`,
`mw-prod-<UTC date>-<tag>.zip`, root only, and keeps the three newest. Inside:
the whole `~/moonlight-web` (`.git`, `.env`, `.env.bak-*`, `certs/`),
`/root/mw-packages`, the stack's docker volumes file by file (zone DB, Caddy's
certificates, rendezvous claims, ownership store), Umami as a `pg_dump`, every
DNS zone as text, ufw/fail2ban/sshd/docker settings and root's crontab, and a
`MANIFEST.txt` (tag, commit, containers, image ids). Images are not in it: a
rollback rebuilds them from the previous tag. Nothing is stopped while it runs.

By hand, at any time (`--list` shows what is kept):

```bash
cd ~/moonlight-web/deploy/powerdns
./backup-prod.sh
cd ~
```

The first deploy of a tag that ships the script runs from a checkout that does
not have it; `deploy-prod.sh` then takes it from the target tag. To take one
before that deploy anyway:

```bash
git -C ~/moonlight-web fetch --tags origin
git -C ~/moonlight-web show <tag>:deploy/powerdns/backup-prod.sh > /tmp/mw-backup-prod.sh
bash /tmp/mw-backup-prod.sh
```

**Restore** — first try the ordinary rollback above (previous tag); restore
from the ZIP only what that does not bring back. Unpack it next to production,
never over it, and read `MANIFEST.txt`:

```bash
mkdir -p /root/restore && cd /root/restore
python3 -m zipfile -e /root/mw-backups/mw-prod-<date>-<tag>.zip .
cat MANIFEST.txt
```

Then, piece by piece, with the stack's services stopped only for the piece
being restored (`docker compose stop <service>`, then `start`):

- `.env` and the other untracked files: copy them from
  `moonlight-web/deploy/powerdns/` into `~/moonlight-web/deploy/powerdns/`.
- `mw-packages/`: `rsync -a --delete mw-packages/ /root/mw-packages/`.
- A volume: `rsync -a --delete volumes/<name>/ "$(docker volume inspect -f '{{.Mountpoint}}' <name>)/"`.
  ZIP keeps file modes, not owners: give the files back to the owner the live
  volume had (`ls -ln` before overwriting it).
- Umami: `docker compose exec -T umami-db psql -U umami -d umami < dumps/umami.sql`
  into an emptied database (`dropdb`/`createdb` inside the container first).
- A DNS zone: compare `dumps/zone-<name>.txt` with `pdnsutil list-zone`, and
  put back only the records that differ (`pdnsutil` or the API).
- `system/`: compare before copying; ufw and fail2ban need a reload after.

Remove `/root/restore` afterwards: it holds `.env` and the database dump.

### Pointing a host at staging

`MW_DOMAIN=dev.{MW_DOMAIN}` moves everything a host derives from the domain at
once: the line it holds, the address it hands out, both STUN lookups. An
instance started with `--dev` does this by itself; set
`MW_DOMAIN={MW_DOMAIN}` explicitly in its environment to point it back at
production — that is how a build is checked against the deployed server before
it is released.

### Protocol versioning

Production serves every installed instance at once, so the rendezvous protocol
carries its own version, in two layers — neither is the app version:

- **`/v1/` is the shape**: the three endpoints and the scripts under
  `bootstrap/v1/`. A breaking change ships as `/v2/` *beside* it and both are
  served until the version census (`updates.`) says the old one is empty. The
  root script names (`/tunnel.js` …) are permanent aliases of the v1 files,
  because every installed application imports `/tunnel.js` by that name.
- **`?v=<revision>` is what a client understands inside `/v1/`**; absent means
  `1`. Each side is told the other's revision (`v` on the `open` and `ready`
  frames). A revision outside `[MW_RDV_MIN_PROTO, protoCurrent]` gets
  `unsupported_version` — shown on the host's admin page, "reload" on the page —
  instead of a failure that looks like the network. Raising `MW_RDV_MIN_PROTO`
  in `.env` is how old clients are retired; decide it on the census.

Release order: server first (`deploy-prod.sh` on the tag), application second.

### Official interfaces

Every machine shares the `stream.` origin, so the entry page opens only the
interface of a release, file for file (`bootstrap/v1/official.js`). Each
release's list is `bootstrap/v1/interfaces/<version>.json`, the digest of
every file an installed machine of that release serves, built from its tag by
`scripts/interface-list.mjs`. CI rebuilds every list from its tag, and one
whose release is not tagged yet from the commit itself, which is the one that
will be tagged. The bootstrap watchdog compares them like the scripts.

- **A release commit carries its own list**: on the commit that will be
  tagged, `node scripts/interface-list.mjs build X.Y.Z --ref HEAD`, then commit
  the file there. The tag's CI fails without it, before any package.
- **Production serves the list before a machine installs the release**: run
  `deploy-prod.sh vX.Y.Z --apply` right after pushing the tag, not after the
  release is published. Once production enforces the check, the tag's CI
  waits for `stream.` to serve the list (up to 45 minutes) and builds no
  package until then; a machine that installs the release earlier is refused.
- **Where it is enforced**: staging refuses a release whose files differ from
  its list, and lets a build between releases through. Production refuses
  from v0.4.1 (`PRODUCTION_ENFORCES`, in both `official.js` and `sw.js`); it
  only reported in the browser console before.
- **Builds between releases are refused by production**, except a build of
  CI's `staging` channel (`x.y.z.gSHA-stg`, `.stg` in the Linux packages) whose
  lists its owner published there: `deploy-stg-list.sh <full sha> --apply`,
  run here once that build exists. It builds the two lists of that commit of
  `main` with this checkout's `scripts/interface-list.mjs`, offline in a
  container pinned by digest (`NODE_IMAGE`, pulled once:
  `docker pull <NODE_IMAGE>`), and writes them to `/root/mw-stg-lists`
  (create it once, `mkdir -m 0755 /root/mw-stg-lists`, before the deploy that
  mounts it), which `stream.` serves under `/v1/interfaces/`. No tag carries
  them; `deploy-prod.sh` leaves them. `deploy-stg-list.sh --prune --apply`
  removes those cut from a release older than the latest, and all but the ten
  newest builds. Other builds between releases: point them at staging
  (`MW_DOMAIN=dev.{MW_DOMAIN}`, above).
- **The way back**, if a list turns genuine machines away: set
  `PRODUCTION_ENFORCES` to false in both files on a commit over the running
  tag, tag it `srv-<date>`, and deploy that tag. Only `bootstrap/` changes, so
  nothing is rebuilt; the bootstrap is served `no-cache`, so every browser
  reports instead of refusing on its next visit.

## Contents

```
deploy/powerdns/
├── install.sh               # one-shot installer (Docker, security, firewall, up)
├── deploy-prod.sh           # PRODUCTION: move to a tag, rebuild only what it changed
├── deploy-packages.sh       # PRODUCTION: put a release's APT/DNF tree in /root/mw-packages
├── deploy-stg-list.sh       # PRODUCTION: publish the lists of one CI staging build
├── backup-prod.sh           # PRODUCTION: dated cold-backup ZIP, three kept, before every deploy
├── errors.sh                # from your machine: fetch the error reports, delete them once read
├── renew-certs.sh           # re-issue TLS certs once DNS delegation has propagated
├── docker-compose.yml       # PRODUCTION: dnsdist + pdns + mw-proxy + mw-rendezvous
│                            #   + coturn + caddy + umami (+ umami-db)
├── docker-compose.dev.yml   # STAGING (stream.dev.): mw-rendezvous + caddy, own project
├── mw-proxy/
│   ├── main.go              # least-privilege filtering gateway (stdlib only)
│   ├── update.go            # release relay + installed-version census (0.3.0+)
│   ├── session.go           # session census: the shape of a stream (0.3.0+)
│   ├── errorlog.go          # error reports: scrubbed lines kept a day per file (0.5.0+)
│   ├── umami.go             # the one place that posts to Umami
│   ├── main_test.go         # filter + ownership unit tests
│   ├── update_test.go       # relay cache, fallback and event-sanitising tests
│   ├── session_test.go      # pageview/event split, sanitising, opt-out
│   └── Dockerfile           # static Go build on a minimal runtime
├── pdns/
│   ├── init.sh              # zone bootstrap, then the official pdns wrapper
│   └── zz-mw.conf           # hardening snippet merged via include-dir
├── dnsdist/dnsdist.conf     # DNS rate limiting / anti-amplification
├── caddy/
│   ├── Dockerfile           # Caddy + caddy-ratelimit (xcaddy)
│   ├── entrypoint.sh        # renders a Caddyfile from env, runs Caddy
│   ├── Caddyfile.tmpl       # PRODUCTION vhosts (api, dnsapi, updates, stats,
│   │                        #   stream, stream.dev → staging, apex/www)
│   ├── Caddyfile.dev.tmpl   # STAGING: the stream site body on :80, nothing else
│   └── stream.caddy         # the stream.* site body, shared by both
├── certs/                   # drop your own cert/key here (gitignored)
└── .env.sample              # copy to .env and fill in
```

The PowerDNS image already ships `pdns.conf`, the gsqlite3 schema (DB pre-created
at build) and the REST API config — generated from `PDNS_AUTH_API_KEY` by its own
startup wrapper. We only mount a hardening snippet (`pdns/zz-mw.conf`) and a zone
bootstrap script (`pdns/init.sh`). `MW_PDNS_API_KEY` from `.env` is mapped to
`PDNS_AUTH_API_KEY` in the compose file, so the API key reaches the official
mechanism unchanged.

## Quick start — automated installer (recommended)

On a fresh Linux VM (any distro: Debian/Ubuntu, RHEL/Fedora, Arch, openSUSE,
Alpine), clone the repo and run the installer. It does **everything**: installs
Docker + compose, host security tools (fail2ban, auto-updates), the host
firewall, frees port 53, adds swap on low-RAM hosts, asks for your settings,
then builds and starts the stack.

```bash
git clone <this-repo>
cd <repo>/deploy/powerdns
sudo ./install.sh
```

The installer prompts for:

- **Required** — `MW_DOMAIN` (the domain you own) and `MW_PUBLIC_IP` (this VM's
  public IPv4, auto-detected as a default). An API key is generated for you.
- **Optional** — a Let's Encrypt notification email, and your own TLS cert/key
  files. Leave the cert fields blank to let Caddy issue and renew a Let's
  Encrypt certificate automatically.

When it finishes, the VM is fully operational. The console (and a saved
`NEXT-STEPS.txt`) shows a **to-do list** for the parts only you can do: opening
the cloud firewall/NSG ports, registering `ns1`/`ns2` at your registrar, and
submitting the DNSSEC DS record. Re-run `sudo ./install.sh` any time — it is
idempotent and keeps an existing `.env`.

On the MoonlightWeb server (0.2.0+), set in its own `.env` the **restricted**
key (least privilege — see [below](#least-privilege-api-key-mw-proxy)):

```
MW_DOMAIN=example.top
MW_PDNS_URL=https://dnsapi.example.top/api/v1/servers/localhost
MW_PDNS_TOKEN=<the MW_PDNS_PROXY_KEY value from deploy/powerdns/.env>
```

### Manual install (without the script)

```bash
cd deploy/powerdns
cp .env.sample .env
# edit .env: MW_DOMAIN, MW_PUBLIC_IP, and the secrets (MW_PDNS_API_KEY,
# MW_PDNS_PROXY_KEY, MW_PDNS_OWNER_SECRET — each: openssl rand -hex 24)
docker compose up -d --build
docker compose logs -f pdns   # note the DS record printed on first boot
```

You then handle Docker, the firewall and port 53 yourself (see the Azure
section below for the individual commands).

## Deploy on Azure (Ubuntu 24.04)

Reference host, cheap and proven: **Standard B2ats v2** (2 vCPU, 1 GiB RAM) with
a **Standard SSD** OS disk running **Ubuntu Server 24.04 LTS**. Steps below are
end-to-end; they finish at the generic `docker compose up` from Quick start.

### 1. Create the VM

- Image: **Ubuntu Server 24.04 LTS**, Size: **Standard B2ats v2**.
- OS disk: **Standard SSD (LRS)** — Premium is unnecessary here.
- Authentication: **SSH public key**.

### 2. Make the public IP static

The IP becomes `MW_PUBLIC_IP` and is registered at your domain provider, so it
must not change. In the portal: **VM → Networking → the Public IP → Configuration
→ Assignment = Static → Save**. Or via CLI:

```bash
az network public-ip update -g <resource-group> -n <public-ip-name> --allocation-method Static
```

### 3. Disable the daily auto-shutdown

A DNS server must stay up 24/7: **VM → Operations → Auto-shutdown → Off → Save**.

### 4. Open the firewall (Network Security Group)

Add inbound rules for the public ports (see the table below) plus SSH. Restrict
SSH to your own IP — never `Any`.

```bash
RG=<resource-group>; NSG=<nsg-name>
az network nsg rule create -g $RG --nsg-name $NSG -n Allow-DNS-UDP --priority 100 \
  --access Allow --protocol Udp --direction Inbound --destination-port-ranges 53
az network nsg rule create -g $RG --nsg-name $NSG -n Allow-DNS-TCP --priority 110 \
  --access Allow --protocol Tcp --direction Inbound --destination-port-ranges 53
az network nsg rule create -g $RG --nsg-name $NSG -n Allow-Web --priority 120 \
  --access Allow --protocol Tcp --direction Inbound --destination-port-ranges 80 443
az network nsg rule create -g $RG --nsg-name $NSG -n Allow-STUN-UDP --priority 125 \
  --access Allow --protocol Udp --direction Inbound --destination-port-ranges 3478
az network nsg rule create -g $RG --nsg-name $NSG -n Allow-STUN-TCP --priority 126 \
  --access Allow --protocol Tcp --direction Inbound --destination-port-ranges 3478
# SSH restricted to your IP
az network nsg rule create -g $RG --nsg-name $NSG -n Allow-SSH --priority 130 \
  --access Allow --protocol Tcp --direction Inbound --destination-port-ranges 22 \
  --source-address-prefixes <your.public.ip>/32
```

### 5. Run the installer

SSH into the VM, then let the installer handle the rest — it frees port 53
(Ubuntu's `systemd-resolved` holds it), installs Docker, fail2ban and the host
firewall, adds swap (the xcaddy Go build can OOM on 1 GiB RAM), and starts the
stack:

```bash
git clone <this-repo> && cd <repo>/deploy/powerdns
sudo ./install.sh
```

Use the **static public IP** from step 2 as `MW_PUBLIC_IP` when prompted (it is
also auto-detected as the default). When the installer finishes it prints — and
saves to `NEXT-STEPS.txt` — the remaining manual steps, including the DNSSEC DS
record to give your registrar (see *Register the nameserver* below).

## TLS — automatic Let's Encrypt or your own files

Caddy manages the certificate of every host. **User-supplied files take
priority** over automatic issuance for `api.{MW_DOMAIN}`, the only host that uses
them; every other host always gets its own Let's Encrypt certificate.

### Default — automatic Let's Encrypt

Leave `MW_TLS_CERT` and `MW_TLS_KEY` empty. Caddy obtains and auto-renews a
Let's Encrypt certificate via the HTTP-01 challenge (port 80 must be public).
`MW_TLS_EMAIL` is optional (CA expiry notices):

```
MW_TLS_EMAIL=admin@example.top
MW_TLS_CERT=
MW_TLS_KEY=
```

> **Certificates fail on first boot? That's expected — retry after DNS is live.**
> Let's Encrypt validates by resolving your domain over the public Internet, so
> its very first attempt (during `install.sh`) **fails** until two things are
> true: the registrar delegation (`ns1`/`ns2` glue → `MW_PUBLIC_IP`) has
> propagated **and** port `53` (UDP **and** TCP) is open on your **cloud
> firewall / NSG** — not just the host `ufw`/`firewalld`. The Caddy log then
> shows `DNS problem: SERVFAIL … the domain's nameservers may be malfunctioning`
> or a query timeout, and browsers get `ERR_SSL_PROTOCOL_ERROR` / TLS alert 80.
>
> Once `dig +short stream.{MW_DOMAIN} @8.8.8.8` returns your VM's IP, reissue:
>
> ```bash
> cd deploy/powerdns
> ./renew-certs.sh          # verifies public DNS, then restarts Caddy & tails logs
> ```
>
> The helper refuses to run (and won't burn Let's Encrypt's ~5 failures/hour
> limit) until public resolution actually works. You can also just
> `docker compose restart caddy` and watch `docker compose logs -f caddy` for
> `certificate obtained successfully`.

### Bring your own certificate

Drop the cert and key into `deploy/powerdns/certs/` (bind-mounted read-only to
`/certs` in the Caddy container) and point the env vars at the **in-container**
paths. When **both** are set, Caddy serves them and skips Let's Encrypt entirely:

```bash
cp /path/to/fullchain.pem deploy/powerdns/certs/fullchain.pem
cp /path/to/privkey.pem   deploy/powerdns/certs/privkey.pem
```

```
MW_TLS_CERT=/certs/fullchain.pem
MW_TLS_KEY=/certs/privkey.pem
```

```bash
docker compose up -d   # entrypoint renders: tls /certs/fullchain.pem /certs/privkey.pem
```

> If only one of the two is set, it is ignored and Caddy falls back to automatic
> Let's Encrypt. The `certs/` directory is gitignored — never commit a key.

## Ports / protocols to open publicly

Open these on the host firewall **and** any cloud security group, forwarded to
this machine. DNS needs both UDP and TCP.

| Port | Protocol | Container | Why it must be public |
|------|----------|-----------|-----------------------|
| 53   | UDP      | dnsdist   | Resolvers query your zone — primary path |
| 53   | TCP      | dnsdist   | Fallback for truncated responses, DNSSEC |
| 80   | TCP      | caddy     | Let's Encrypt HTTP-01 challenge + HTTP→HTTPS redirect |
| 443  | TCP      | caddy     | presentation site (`{MW_DOMAIN}`/`www`), `stream.`, `dnsapi.`, `updates.`, `metrics.`, `packages.`, `stats.`; `api.` answers 410 |
| 3478 | UDP      | coturn    | STUN — hosts and browsers discover their public address (primary path) |
| 3478 | TCP      | coturn    | STUN for clients on a network that blocks UDP |

PowerDNS' own ports (`5300` DNS, `8081` API) stay on the internal compose
network — never published.

## Register the nameserver at your domain provider

To make your zone authoritative on the public Internet, configure this at your
**domain registrar** (where you bought `MW_DOMAIN`):

1. **Glue records / host records** — point your nameservers at this box's public
   IP (`MW_PUBLIC_IP`):
   - `ns1.{MW_DOMAIN}` → `MW_PUBLIC_IP`
   - `ns2.{MW_DOMAIN}` → `MW_PUBLIC_IP`
2. **Delegation (NS records)** — set the domain's nameservers to `ns1.{MW_DOMAIN}`
   and `ns2.{MW_DOMAIN}`.
3. **DNSSEC (recommended)** — submit the **DS record** printed on first boot
   (`docker compose logs pdns`, or
   `docker compose exec pdns pdnsutil --config-dir=/etc/powerdns export-zone-ds {MW_DOMAIN}`)
   to your registrar's DNSSEC / DS section.

> A single public IP for both `ns1` and `ns2` works but offers no redundancy.
> For resilience, run a second instance on a different IP and point `ns2` there.

## Least-privilege API key (mw-proxy)

MoonlightWeb instances get DNS access on a least-privilege basis and never hold
full PowerDNS credentials. `mw-proxy` is a tiny Go gateway that keeps the
**real** PowerDNS key server-side and exposes a **restricted** key to the app —
by design it cannot delete zones, rewrite NS/SOA, disable DNSSEC, dump records,
or reach any other zone:

- **Only this zone, only GET/PATCH.** Zone deletion, `/config`, `/cryptokeys`
  (DNSSEC), `/metadata` and every other zone are refused.
- **Only the records the app produces.** `{uid}.{zone}` A, `_owner.{uid}.{zone}`
  TXT, `_acme-challenge.{uid}.{zone}` TXT — where `uid` is 8 hex chars. This
  automatically excludes reserved labels (`www`, `api`, `dnsapi`, `stats`,
  `updates`, …).
  Any other name/type (e.g. an NS/SOA rewrite) → `403`.
- **No zone dumps.** `GET` must carry a valid `rrset_name` filter, so nobody can
  list the zone and harvest every subdomain.
- **Server-side ownership.** The first writer of a subdomain claims it
  (Trust-On-First-Use) by presenting a per-instance token in `X-MW-Owner`;
  `mw-proxy` stores `HMAC(token)` keyed by `uid` and requires the matching
  token on every later write. The token is **never** published in DNS, so it
  cannot be read and replayed. **One subdomain per owner** is enforced.
- **Bulk-creation limit.** New subdomains are rate-limited per client IP
  (`MW_PROXY_MAX_NEW_PER_HOUR`, default 20) on top of Caddy's 60 req/min.

Relevant `.env` values (generated by `install.sh`):

| Variable | Where | Meaning |
|---|---|---|
| `MW_PDNS_API_KEY` | DNS box only | The **full** PowerDNS key. Never distributed; used by pdns and injected by mw-proxy toward pdns. |
| `MW_PDNS_PROXY_KEY` | DNS box + app | The **restricted** key. Set it as `MW_PDNS_TOKEN` on the MoonlightWeb 0.2.0+ server. |
| `MW_PDNS_OWNER_SECRET` | DNS box only | HMAC key for the ownership store. Secret; keep stable (rotating it forgets ownership). |
| `MW_PROXY_MAX_NEW_PER_HOUR` | DNS box only | New-subdomain rate limit per IP (0 = unlimited). |
| `MW_SUBDOMAIN_REGISTRATION` | DNS box only | `off` refuses NEW sub-domains; existing ones keep working. See below. |

The ownership store persists in the `mwproxy_data` volume
(`/data/owners.json`). It holds only `uid → HMAC(token)` pairs — a leak reveals
no usable credential. Rebuilding the stack keeps it.

> **Endpoints.** MoonlightWeb registers through the restricted `dnsapi.`
> gateway, the only route to the PowerDNS API. `api.` answers 410 Gone and
> forwards nothing.

## Retiring the sub-domains

Per-machine sub-domains are being wound down. The wind-down has two dates and
they are not the same one:

| When | What happens | What does not |
|---|---|---|
| **The day 0.3.0 is published** | No NEW sub-domain can be created | Every existing one keeps resolving, updating and renewing |
| **January 2027** | The service stops | Each sub-domain keeps working until its current certificate expires |

The first date is this switch, in `.env`:

```
MW_SUBDOMAIN_REGISTRATION=off
docker compose up -d --force-recreate mw-proxy
```

Startup says which way it went — `sub-domain registration CLOSED` or
`sub-domain registration open`.

**Throw it only once 0.3.0 is actually published.** 0.2.4 stays downloadable
until the shutdown and people will keep installing it; refusing them a
sub-domain before there is a release that reaches machines another way would
leave them with no internet path at all. A refused instance is told so on its
own admin page, in words: this way is retired, 0.3.0 reaches machines through
the introduction service, update to use internet access, and streaming over the
local network is unaffected.

**What "existing" means here.** Not "has an owner recorded" — it is "has an A
record in the zone". Ownership is recorded on first write, so it is absent for
every name registered before that mechanism existed; reading a missing owner as
"this is new" would refuse exactly the installs the retirement promises to keep
serving. If PowerDNS cannot be asked, the request is **allowed**: a refusal is a
dead end for someone who cannot do anything about it, and an outage must not
become one.

## Attack-surface hardening (built into this stack)

- **DNS amplification / flood** — dnsdist drops clients over ~50 qps
  (`MaxQPSIPRule`, tunable in `dnsdist/dnsdist.conf`) and forces `ANY` to TCP.
  PowerDNS keeps `disable-axfr`, `version-string=anonymous` and the VM hardening.
- **API rate limit** — Caddy throttles `dnsapi.{MW_DOMAIN}` to 60 req/min per
  subscriber (an IPv4 address or an IPv6 /64; `caddy-ratelimit`, tunable in
  `caddy/Caddyfile.tmpl`) on top of the restricted key.
- **Least privilege** — `pdns` runs as a **non-root** user with `cap_drop: ALL`
  (its ports are non-privileged); `dnsdist`/`caddy` keep only `NET_BIND_SERVICE`.
  All three set `no-new-privileges` and `pids_limit` / `mem_limit` to contain
  resource-exhaustion attacks. The API port is never published.

### What this stack can NOT do

- **Volumetric DDoS** (hundreds of Gbps) cannot be absorbed by a single host —
  that needs upstream protection (provider DDoS scrubbing, anycast, or a managed
  secondary DNS). The `ns2` redundancy note above is the cheapest first step.
- **IP banning (fail2ban)** belongs on the Docker **host**, not inside a
  container (it needs to manage the host firewall). If you want it, run fail2ban
  on the host watching Caddy's access log and ban at the host nftables/iptables.
  The in-container mitigation here is Caddy's rate limiting (HTTP 429).

## Verify

```bash
# From another machine, once delegation has propagated:
dig +short NS example.top
dig +short stream.example.top
curl -s -o /dev/null -w '%{http_code}\n' https://api.example.top/   # 410: closed
```

## Notes

- **Persistence** — the zone DB lives in `pdns_data`, Caddy's certs in
  `caddy_data`; rebuilding keeps both. Remove the volumes to start fresh.
- **Idempotent init** — `pdns/init.sh` only creates the zone if absent, so
  restarts are safe. Per-instance subdomains are managed by MoonlightWeb.
- **API keys** — keep `MW_PDNS_API_KEY` (full, server-side only) and
  `MW_PDNS_PROXY_KEY` (restricted, used as the server's `MW_PDNS_TOKEN`) secret.
  Generate each with `openssl rand -hex 24`. See
  [Least-privilege API key](#least-privilege-api-key-mw-proxy).
