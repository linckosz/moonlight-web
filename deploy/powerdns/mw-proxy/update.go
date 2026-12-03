// MoonlightWeb — update relay: a cached mirror of the project's latest GitHub
// release, doubling as the source of the installed-version census.
//
// Why this lives here
// -------------------
// Every instance already asks GitHub "is there a newer MoonlightWeb?" every few
// hours (backend/src/network/UpdateChecker.cpp). That request tells GitHub which
// versions are alive and tells us nothing, so version-migration planning has no
// data behind it. Pointing the same check at updates.{zone} changes only its
// destination: the instance sends the version/OS/arch it already knows, we hand
// back the very same GitHub JSON it would have fetched itself (so the client
// parser is untouched), and we count the answer.
//
// Three properties this must keep:
//
//  1. Stay up when GitHub is not. This relay serves a stale cached release
//     rather than an error whenever GitHub is unreachable. Builds from 0.5.1 on
//     no longer fall back to api.github.com when the relay fails (a
//     fallback would walk around the canary below); they keep their last
//     answer and ask again at the next check.
//  2. Never fan out to GitHub. One fetch per cacheTTL window feeds the whole
//     fleet (two during a canary), well inside the 60 req/h unauthenticated
//     budget.
//  3. Never store what a client sends. Version/OS/arch are matched against
//     allowlists and collapsed to "unknown"/"other" before going anywhere;
//     nothing is written to disk here — the counting happens in Umami, which
//     buckets by a daily-rotating hash and keeps no raw address.
package main

import (
	"context"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/binary"
	"encoding/json"
	"errors"
	"io"
	"log"
	"net/http"
	"regexp"
	"strconv"
	"strings"
	"sync"
	"time"
)

// ── Configuration ───────────────────────────────────────────────────────────

type updateConfig struct {
	releaseURL   string        // MW_GITHUB_RELEASE_URL   (default: this project's latest release)
	cacheTTL     time.Duration // MW_UPDATE_CACHE_SECONDS (default 600)
	umamiURL     string        // MW_UMAMI_URL            (default http://umami:3000; "" disables)
	umamiWebsite string        // MW_UMAMI_WEBSITE_ID     ("" disables reporting entirely)
	hostname     string        // "updates.{domain}" — the hostname Umami records
	hold         string        // MW_UPDATE_HOLD          ("<version>:<percent>", "" = no canary)
}

const defaultReleaseURL = "https://api.github.com/repos/linckosz/moonlight-web/releases/latest"

// ── Client-supplied field validation ────────────────────────────────────────
//
// Anything below reaches an analytics dashboard, so it is matched, not escaped:
// a value that does not match becomes a constant. That bounds cardinality (a
// forged client cannot invent a million distinct "versions" and drown the real
// ones) and guarantees the dashboard only ever shows strings we chose.

var versionRe = regexp.MustCompile(`^[0-9]{1,4}(\.[0-9]{1,4}){0,3}(-[0-9A-Za-z.]{1,24})?$`)

// Canonical platform tokens the app sends. UpdateChecker builds them from Q_OS_*
// macros and QSysInfo, so they are compile-time constants rather than strings
// scraped off the running system.
var knownOS = map[string]bool{"windows": true, "macos": true, "linux": true}
var knownArch = map[string]bool{"x64": true, "arm64": true}

func cleanVersion(v string) string {
	v = strings.TrimPrefix(strings.TrimSpace(v), "v")
	if versionRe.MatchString(v) {
		return v
	}
	return "unknown"
}

func cleanToken(v string, known map[string]bool) string {
	v = strings.ToLower(strings.TrimSpace(v))
	if known[v] {
		return v
	}
	return "other"
}

// ── Cached GitHub documents ─────────────────────────────────────────────────

var errUpstream = errors.New("upstream release fetch failed")

// docCache keeps one GitHub document fresh: the latest release, and during a
// canary the release before it. A warm cache never blocks: a stale body is
// served immediately while the refresh runs (stale-while-revalidate). Only a
// cold cache waits for GitHub.
type docCache struct {
	url    string
	ttl    time.Duration
	client *http.Client
	// pick turns the fetched payload into the body to serve; nil serves it as is.
	pick func([]byte) ([]byte, error)

	mu        sync.Mutex
	body      []byte        // last good body (nil until the first success)
	fetchedAt time.Time     // when body was refreshed
	inflight  chan struct{} // non-nil while a fetch runs; closed when it finishes
}

func (c *docCache) get(ctx context.Context) ([]byte, error) {
	c.mu.Lock()
	body := c.body
	if body != nil && time.Since(c.fetchedAt) <= c.ttl {
		c.mu.Unlock()
		return body, nil
	}
	if c.inflight == nil {
		c.inflight = make(chan struct{})
		go c.fetch()
	}
	done := c.inflight
	c.mu.Unlock()

	if body != nil {
		return body, nil // stale, but a real answer beats an error
	}

	select {
	case <-done:
		c.mu.Lock()
		body = c.body
		c.mu.Unlock()
		if body == nil {
			return nil, errUpstream
		}
		return body, nil
	case <-ctx.Done():
		return nil, ctx.Err()
	}
}

// fetch refreshes the cache once. It always closes (and clears) the inflight
// channel, success or not, so a failed fetch releases every waiter and the next
// request is free to try again.
func (c *docCache) fetch() {
	var body []byte
	defer func() {
		c.mu.Lock()
		if body != nil {
			c.body = body
			c.fetchedAt = time.Now()
		}
		close(c.inflight)
		c.inflight = nil
		c.mu.Unlock()
	}()

	ctx, cancel := context.WithTimeout(context.Background(), 12*time.Second)
	defer cancel()
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, c.url, nil)
	if err != nil {
		log.Printf("[mw-proxy] update: bad release URL %q: %v", c.url, err)
		return
	}
	// GitHub rejects requests without a User-Agent; Accept pins the v3 media type.
	req.Header.Set("User-Agent", "MoonlightWeb-UpdateRelay")
	req.Header.Set("Accept", "application/vnd.github+json")

	resp, err := c.client.Do(req)
	if err != nil {
		log.Printf("[mw-proxy] update: release fetch failed: %v", err)
		return
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		log.Printf("[mw-proxy] update: release fetch returned %d", resp.StatusCode)
		return
	}
	// 1 MiB is far above a release payload (~30 KiB; ten of them for the list)
	// and far below anything that could pressure memory if the upstream ever
	// misbehaves.
	data, err := io.ReadAll(io.LimitReader(resp.Body, 1<<20))
	if err != nil || !json.Valid(data) {
		log.Printf("[mw-proxy] update: release payload unusable (err=%v)", err)
		return
	}
	if c.pick != nil {
		if data, err = c.pick(data); err != nil {
			log.Printf("[mw-proxy] update: %v", err)
			return
		}
	}
	body = data
}

// ── Canary (MW_UPDATE_HOLD) ─────────────────────────────────────────────────
//
// MW_UPDATE_HOLD=0.5.1:10 offers release 0.5.1 to 10 % of the checks and the
// release before it to everyone else. Removing the variable opens it to all.
// The hold only bites while the latest release IS that version, so setting it
// before the tag, or forgetting it after a newer release, changes nothing.
//
// Who is in the 10 %: HMAC(salt, address|version|os) mod 100. The salt is
// random, made when the process starts and never written anywhere, so nothing
// a client sends is stored and a restart reshuffles the buckets. Within one
// run the same host keeps its bucket, so an Update button does not come and go.
//
// The relay is the only gate: the release, its notes, the repositories and
// /dl/ are public from the first day. Builds that have a relay never fall back
// to GitHub (UpdateChecker.cpp), so an error here holds the release back too;
// older builds do fall back, so a held answer that cannot be built is an
// error, never the latest release.

type updateHold struct {
	tag     string // "v0.5.1"
	percent int    // 0..100
}

// parseHold reads "<version>:<percent>". Anything else means no hold, loudly.
func parseHold(v string) *updateHold {
	v = strings.TrimSpace(v)
	if v == "" {
		return nil
	}
	ver, pct, ok := strings.Cut(v, ":")
	n, err := strconv.Atoi(strings.TrimSpace(pct))
	ver = cleanVersion(ver)
	if !ok || err != nil || n < 0 || n > 100 || ver == "unknown" {
		log.Printf("[mw-proxy] update: MW_UPDATE_HOLD=%q ignored (want <version>:<0-100>)", v)
		return nil
	}
	return &updateHold{tag: "v" + ver, percent: n}
}

// releasesListURL turns ".../releases/latest" into the list the previous
// release is picked from.
func releasesListURL(latestURL string) string {
	return strings.TrimSuffix(latestURL, "/latest") + "?per_page=10"
}

// pickPrevious returns, verbatim, the newest published release that is not
// the held one. GitHub lists releases newest first.
func pickPrevious(heldTag string) func([]byte) ([]byte, error) {
	return func(data []byte) ([]byte, error) {
		var list []json.RawMessage
		if err := json.Unmarshal(data, &list); err != nil {
			return nil, errors.New("release list unusable")
		}
		for _, raw := range list {
			var r struct {
				Tag        string `json:"tag_name"`
				Draft      bool   `json:"draft"`
				Prerelease bool   `json:"prerelease"`
			}
			if json.Unmarshal(raw, &r) != nil || r.Draft || r.Prerelease || r.Tag == "" {
				continue
			}
			if strings.EqualFold(r.Tag, heldTag) {
				continue
			}
			return raw, nil
		}
		return nil, errors.New("no release before the held one")
	}
}

// latestTag reads tag_name out of a release body ("" when it has none).
func latestTag(body []byte) string {
	var r struct {
		Tag string `json:"tag_name"`
	}
	_ = json.Unmarshal(body, &r)
	return r.Tag
}

func (u *updateRelay) bucket(ip, version, platform string) int {
	m := hmac.New(sha256.New, u.salt)
	m.Write([]byte(ip + "|" + version + "|" + platform))
	return int(binary.BigEndian.Uint32(m.Sum(nil)[:4]) % 100)
}

// ── Relay ───────────────────────────────────────────────────────────────────

type updateRelay struct {
	cfg    updateConfig
	apiKey string // clients present the restricted MW_PDNS_PROXY_KEY, as on the DNS path

	latest   *docCache
	previous *docCache   // nil without a hold
	hold     *updateHold // nil without a hold
	salt     []byte      // the canary's bucket salt, in memory only

	rep *umamiReporter // the census; nil-safe and silent when unconfigured
}

func newUpdateRelay(cfg updateConfig, apiKey string) *updateRelay {
	if cfg.releaseURL == "" {
		cfg.releaseURL = defaultReleaseURL
	}
	if cfg.cacheTTL <= 0 {
		cfg.cacheTTL = 10 * time.Minute
	}
	client := &http.Client{Timeout: 15 * time.Second}
	rep := newUmamiReporter(umamiConfig{
		url:      cfg.umamiURL,
		website:  cfg.umamiWebsite,
		hostname: cfg.hostname,
	}, "update", client)
	u := &updateRelay{
		cfg:    cfg,
		apiKey: apiKey,
		latest: &docCache{url: cfg.releaseURL, ttl: cfg.cacheTTL, client: client},
		rep:    rep,
	}
	if h := parseHold(cfg.hold); h != nil {
		u.hold = h
		u.previous = &docCache{url: releasesListURL(cfg.releaseURL), ttl: cfg.cacheTTL,
			client: client, pick: pickPrevious(h.tag)}
		u.salt = make([]byte, 32)
		if _, err := rand.Read(u.salt); err != nil {
			log.Fatalf("[mw-proxy] update: no randomness for the canary salt: %v", err)
		}
		log.Printf("[mw-proxy] update: canary — %s offered to %d%% of the checks", h.tag, h.percent)
	}
	return u
}

// ── HTTP handler ────────────────────────────────────────────────────────────

// ServeHTTP answers GET /v1/update?v=&os=&arch= with a release JSON from
// GitHub, verbatim, so the client's existing parser needs no change.
func (u *updateRelay) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		writeErr(w, http.StatusMethodNotAllowed, "only GET is allowed")
		return
	}
	// Same restricted key as the DNS path. It is embedded in the official
	// builds, so this is a gate against stray scanners, not a secret: a
	// self-built instance simply has no key and checks GitHub directly.
	presented := r.Header.Get("X-API-Key")
	if subtle.ConstantTimeCompare([]byte(presented), []byte(u.apiKey)) != 1 {
		writeErr(w, http.StatusUnauthorized, "invalid API key")
		return
	}

	body, err := u.latest.get(r.Context())
	if err != nil {
		writeErr(w, http.StatusBadGateway, "release information unavailable")
		return
	}

	q := r.URL.Query()
	version := cleanVersion(q.Get("v"))
	platform := cleanToken(q.Get("os"), knownOS)
	arch := cleanToken(q.Get("arch"), knownArch)
	ip := clientIP(r)

	held := false
	if u.hold != nil && strings.EqualFold(latestTag(body), u.hold.tag) &&
		u.bucket(ip, version, platform) >= u.hold.percent {
		prev, err := u.previous.get(r.Context())
		if err != nil {
			// Never the latest release in its place: that would open the
			// canary to everyone this check reaches.
			writeErr(w, http.StatusBadGateway, "release information unavailable")
			return
		}
		body, held = prev, true
	}

	u.report(version, platform, arch, ip, held)

	w.Header().Set("Content-Type", "application/json")
	// A held answer depends on who asks: no shared cache may keep it.
	if u.hold != nil {
		w.Header().Set("Cache-Control", "private, max-age=300")
	} else {
		w.Header().Set("Cache-Control", "public, max-age=300")
	}
	w.WriteHeader(http.StatusOK)
	_, _ = w.Write(body)
}

// ── Version census (Umami) ──────────────────────────────────────────────────

// eventURL is the URL recorded for one check: the version as the *path*, the
// platform as the *query string*. That split is what makes both built-in
// reports useful without any dashboard configuration — Umami's Pages panel has
// a "Path" tab, which collapses every platform into one row per version (the
// version histogram), and a "URL" tab, which keeps them apart when you want the
// OS/arch breakdown. Values are allowlisted upstream, so no escaping is needed.
func eventURL(version, platform, arch string) string {
	return "/uc/" + version + "?os=" + platform + "&arch=" + arch
}

// report records one check as a PAGEVIEW — no event name, which is what keeps
// it in the Visitors/Views/Pages counters instead of the Events panel.
func (u *updateRelay) report(version, platform, arch, ip string, held bool) {
	// An honest User-Agent carrying the version: Umami derives the visitor hash
	// from UA + address, so a machine that upgrades stops being counted under
	// its old version.
	ua := "MoonlightWeb/" + version + " (" + platform + "; " + arch + ")"
	u.rep.send("", eventURL(version, platform, arch), ua, ip,
		map[string]string{"version": version, "os": platform, "arch": arch, "held": strconv.FormatBool(held)})
}
