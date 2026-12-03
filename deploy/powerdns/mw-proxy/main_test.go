package main

import (
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"
)

const testZone = "moonlightweb.top."

func testProxy(t *testing.T, maxNew int) *proxy {
	t.Helper()
	store, err := newOwnerStore(t.TempDir()+"/owners.json", []byte("test-secret"))
	if err != nil {
		t.Fatalf("store: %v", err)
	}
	cfg := config{zone: testZone, maxNewPerHr: maxNew, maxBodyBytes: 64 * 1024}
	p := newProxy(cfg, store)
	return p
}

func TestClassify(t *testing.T) {
	m := buildMatchers(testZone)
	cases := []struct {
		name string
		uid  string
		kind recordKind
		ok   bool
	}{
		{"ab12cd34.moonlightweb.top.", "ab12cd34", kindA, true},
		{"_owner.ab12cd34.moonlightweb.top.", "ab12cd34", kindOwner, true},
		{"_acme-challenge.ab12cd34.moonlightweb.top.", "ab12cd34", kindAcme, true},
		{"AB12CD34.moonlightweb.top.", "ab12cd34", kindA, true}, // case-insensitive
		{"www.moonlightweb.top.", "", 0, false},                 // reserved label
		{"api.moonlightweb.top.", "", 0, false},                 // reserved label
		{"ab12cd3.moonlightweb.top.", "", 0, false},             // 7 hex, too short
		{"ab12cd345.moonlightweb.top.", "", 0, false},           // 9 hex, too long
		{"zz12cd34.moonlightweb.top.", "", 0, false},            // non-hex
		{"ab12cd34.evil.top.", "", 0, false},                    // wrong zone
		{"ns.ab12cd34.moonlightweb.top.", "", 0, false},         // extra label
	}
	for _, c := range cases {
		uid, kind, ok := m.classify(c.name)
		if ok != c.ok || (ok && (uid != c.uid || kind != c.kind)) {
			t.Errorf("classify(%q) = (%q,%v,%v), want (%q,%v,%v)",
				c.name, uid, kind, ok, c.uid, c.kind, c.ok)
		}
	}
}

func TestTypeAllowed(t *testing.T) {
	if !typeAllowed(kindA, "A") || typeAllowed(kindA, "TXT") {
		t.Error("A record must only allow type A")
	}
	if !typeAllowed(kindOwner, "TXT") || typeAllowed(kindOwner, "A") {
		t.Error("_owner must only allow type TXT")
	}
	if typeAllowed(kindA, "NS") || typeAllowed(kindA, "SOA") {
		t.Error("NS/SOA must never be allowed")
	}
}

func doPatch(p *proxy, owner, ip, body string) (int, string) {
	r := httptest.NewRequest("PATCH", "/api/v1/servers/localhost/zones/"+testZone, strings.NewReader(body))
	if owner != "" {
		r.Header.Set("X-MW-Owner", owner)
	}
	r.Header.Set("X-Forwarded-For", ip)
	commit, code, msg := p.checkPatch(r, []byte(body))
	if code == 0 {
		commit() // simulate a successful upstream forward
	}
	return code, msg
}

func aReplace(uid string) string {
	return `{"rrsets":[{"name":"` + uid + `.` + testZone + `","type":"A","changetype":"REPLACE"}]}`
}
func aDelete(uid string) string {
	return `{"rrsets":[{"name":"` + uid + `.` + testZone + `","type":"A","changetype":"DELETE"}]}`
}

// own records @p uid as held by @p token, the way a claim made before owner
// writes were refused left it in the store.
func own(p *proxy, uid, token string) {
	p.store.owners[uid] = p.store.hash(token)
}

func acmeReplace(uid string) string {
	return `{"rrsets":[{"name":"_acme-challenge.` + uid + `.` + testZone +
		`","type":"TXT","changetype":"REPLACE"}]}`
}

// Was TestOwnershipTOFU, where the owner could update its record: now no one can.
func TestOwnerWritesAreRefused(t *testing.T) {
	p := testProxy(t, 0)
	own(p, "ab12cd34", "tokenA")

	code, msg := doPatch(p, "tokenA", "1.1.1.1", aReplace("ab12cd34"))
	if code != 403 || msg != ownerWritesRefusedMessage {
		t.Fatalf("an owner's A update should be refused, got %d %q", code, msg)
	}
	if code, _ := doPatch(p, "tokenA", "1.1.1.1", acmeReplace("ab12cd34")); code != 403 {
		t.Fatalf("an owner's _acme-challenge update should be refused, got %d", code)
	}
	if code, _ := doPatch(p, "tokenB", "2.2.2.2", aReplace("ab12cd34")); code != 403 {
		t.Fatalf("another token should be refused, got %d", code)
	}
	if code, _ := doPatch(p, "", "2.2.2.2", aReplace("ab12cd34")); code != 403 {
		t.Fatalf("no token should be refused, got %d", code)
	}
	if p.store.owners["ab12cd34"] != p.store.hash("tokenA") || len(p.store.owners) != 1 {
		t.Fatalf("a refused write must leave the store as it was, store = %v", p.store.owners)
	}
}

func TestClaimRequiresToken(t *testing.T) {
	p := testProxy(t, 0)
	if code, _ := doPatch(p, "", "1.1.1.1", aReplace("ab12cd34")); code != 403 {
		t.Fatalf("claiming without a token should be 403, got %d", code)
	}
}

// Was TestOnePerOwner, which released a uid to claim another: the release stays,
// the claim after it is refused.
func TestDeleteByTheRecordedOwnerOnly(t *testing.T) {
	p := testProxy(t, 0)
	own(p, "ab12cd34", "tokenA")
	if code, _ := doPatch(p, "tokenB", "2.2.2.2", aDelete("ab12cd34")); code != 403 {
		t.Fatalf("a delete by another token should be 403, got %d", code)
	}
	if code, _ := doPatch(p, "", "2.2.2.2", aDelete("ab12cd34")); code != 403 {
		t.Fatalf("a delete with no token should be 403, got %d", code)
	}
	if code, msg := doPatch(p, "tokenA", "1.1.1.1", aDelete("ab12cd34")); code != 0 {
		t.Fatalf("the owner's delete rejected: %d %s", code, msg)
	}
	if _, held := p.store.owners["ab12cd34"]; held {
		t.Fatalf("deleting the A record must release the uid, store = %v", p.store.owners)
	}
	if code, _ := doPatch(p, "tokenA", "1.1.1.1", aReplace("ab12cd34")); code != 403 {
		t.Fatalf("a claim after the release should be 403, got %d", code)
	}
	if code, _ := doPatch(p, "tokenA", "1.1.1.1", aReplace("ffffffff")); code != 403 {
		t.Fatalf("a claim of another uid should be 403, got %d", code)
	}
}

// Was TestQuota and TestQuotaChargesAnIPv6SubscriberPerSlash64, where the first
// claims from an address or a /64 passed: now every claim is refused before the
// quota is asked, so none is counted either.
func TestNewClaimsAreRefusedAndNeverCounted(t *testing.T) {
	p := testProxy(t, 2)
	for i, c := range []struct{ token, ip, uid string }{
		{"t1", "9.9.9.9", "aaaaaaaa"},
		{"t2", "9.9.9.9", "bbbbbbbb"},
		{"t3", "2001:db8:1:2::1", "cccccccc"},
		{"t4", "2001:db8:1:3::1", "dddddddd"},
	} {
		if code, _ := doPatch(p, c.token, c.ip, aReplace(c.uid)); code != 403 {
			t.Fatalf("claim %d should be 403, got %d", i+1, code)
		}
	}
	if len(p.store.owners) != 0 {
		t.Fatalf("a refused claim must record nothing, store = %v", p.store.owners)
	}
	if len(p.quota.hits) != 0 {
		t.Fatalf("a refused claim must not be counted, quota = %v", p.quota.hits)
	}
}

func TestQuotaKey(t *testing.T) {
	for _, c := range []struct{ in, want string }{
		{"203.0.113.7", "203.0.113.7"},
		{" 203.0.113.7 ", "203.0.113.7"},
		{"203.0.113.7:51234", "203.0.113.7"},
		{"::ffff:203.0.113.7", "203.0.113.7"},
		{"[::ffff:203.0.113.7]:443", "203.0.113.7"},
		{"2001:db8:1:2:aaaa:bbbb:cccc:dddd", "2001:db8:1:2::/64"},
		{"[2001:db8:1:2::1]", "2001:db8:1:2::/64"},
		{"[2001:db8:1:2::1]:443", "2001:db8:1:2::/64"},
		{"fe80::1%eth0", "fe80::/64"},
		{"not an address", "not an address"},
	} {
		if got := quotaKey(c.in); got != c.want {
			t.Errorf("quotaKey(%q) = %q, want %q", c.in, got, c.want)
		}
	}
}

func TestRejectForbiddenTypes(t *testing.T) {
	p := testProxy(t, 0)
	// An NS rewrite disguised on a valid-looking name must be refused by type.
	body := `{"rrsets":[{"name":"ab12cd34.` + testZone + `","type":"NS","changetype":"REPLACE"}]}`
	if code, _ := doPatch(p, "tokenA", "1.1.1.1", body); code != 403 {
		t.Fatalf("NS rewrite should be 403, got %d", code)
	}
	// A TXT on the bare uid (should be A only) is refused.
	body = `{"rrsets":[{"name":"ab12cd34.` + testZone + `","type":"TXT","changetype":"REPLACE"}]}`
	if code, _ := doPatch(p, "tokenA", "1.1.1.1", body); code != 403 {
		t.Fatalf("TXT on A-name should be 403, got %d", code)
	}
}

// testProxyUpstream builds a proxy wired to a stub PowerDNS that always answers
// with the given status, so the full ServeHTTP path (including the forward) can
// be exercised.
func testProxyUpstream(t *testing.T, status int) (*proxy, *httptest.Server) {
	t.Helper()
	up := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		w.WriteHeader(status)
	}))
	t.Cleanup(up.Close)
	store, err := newOwnerStore(t.TempDir()+"/owners.json", []byte("test-secret"))
	if err != nil {
		t.Fatalf("store: %v", err)
	}
	cfg := config{
		zone:         testZone,
		upstream:     up.URL,
		realKey:      "real-pdns-key",
		proxyKey:     "restricted-key",
		maxBodyBytes: 64 * 1024,
	}
	return newProxy(cfg, store), up
}

func serveClaim(p *proxy, owner, uid string) *httptest.ResponseRecorder {
	body := aReplace(uid)
	r := httptest.NewRequest("PATCH", "/api/v1/servers/localhost/zones/"+testZone, strings.NewReader(body))
	r.Header.Set("X-API-Key", "restricted-key")
	r.Header.Set("X-MW-Owner", owner)
	r.Header.Set("X-Forwarded-For", "1.1.1.1")
	w := httptest.NewRecorder()
	p.ServeHTTP(w, r)
	return w
}

// servePatch sends @p body through the whole ServeHTTP path with the restricted
// key, and @p owner as X-MW-Owner unless it is empty.
func servePatch(p *proxy, owner, body string) *httptest.ResponseRecorder {
	r := httptest.NewRequest("PATCH", "/api/v1/servers/localhost/zones/"+testZone, strings.NewReader(body))
	r.Header.Set("X-API-Key", "restricted-key")
	if owner != "" {
		r.Header.Set("X-MW-Owner", owner)
	}
	r.Header.Set("X-Forwarded-For", "1.1.1.1")
	w := httptest.NewRecorder()
	p.ServeHTTP(w, r)
	return w
}

// Was TestOwnershipRecordedOnlyWhenPowerDNSAccepts, where an accepted claim was
// recorded: now a claim, or any write, is refused before PowerDNS is called.
func TestWritesNeverReachPowerDNS(t *testing.T) {
	calls := 0
	up := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		calls++
		w.WriteHeader(http.StatusNoContent)
	}))
	t.Cleanup(up.Close)
	p, _ := testProxyUpstream(t, http.StatusNoContent)
	p.cfg.upstream = up.URL
	own(p, "ab12cd34", "tokenA")

	if w := serveClaim(p, "tokenB", "ffffffff"); w.Code != http.StatusForbidden {
		t.Fatalf("a new claim should be 403, got %d", w.Code)
	}
	if w := serveClaim(p, "tokenA", "ab12cd34"); w.Code != http.StatusForbidden {
		t.Fatalf("an owner's update should be 403, got %d", w.Code)
	}
	if w := servePatch(p, "tokenA", acmeReplace("ab12cd34")); w.Code != http.StatusForbidden {
		t.Fatalf("an owner's _acme-challenge update should be 403, got %d", w.Code)
	}
	// The restricted key alone, with no owner: no write and no delete.
	if w := servePatch(p, "", aReplace("ab12cd34")); w.Code != http.StatusForbidden {
		t.Fatalf("the key alone should not write, got %d", w.Code)
	}
	if w := servePatch(p, "", aDelete("ab12cd34")); w.Code != http.StatusForbidden {
		t.Fatalf("the key alone should not delete, got %d", w.Code)
	}
	if calls != 0 {
		t.Fatalf("a refused request reached PowerDNS %d time(s)", calls)
	}
	if len(p.store.owners) != 1 || p.store.owners["ab12cd34"] != p.store.hash("tokenA") {
		t.Fatalf("the store must be as it was, store = %v", p.store.owners)
	}

	// The owner's delete is the one request still forwarded, and releases the uid.
	if w := servePatch(p, "tokenA", aDelete("ab12cd34")); w.Code != http.StatusNoContent {
		t.Fatalf("the owner's delete should be forwarded, got %d", w.Code)
	}
	if calls != 1 {
		t.Fatalf("the owner's delete should reach PowerDNS once, got %d", calls)
	}
	if _, held := p.store.owners["ab12cd34"]; held {
		t.Fatalf("an accepted delete must release the uid, store = %v", p.store.owners)
	}
}

// Was TestUnreachableUpstreamClaimsNothing, which expected a 502: the claim is
// now refused before the upstream is tried.
func TestUnreachableUpstreamClaimsNothing(t *testing.T) {
	p, up := testProxyUpstream(t, http.StatusNoContent)
	up.Close() // the request would never reach PowerDNS

	if w := serveClaim(p, "tokenA", "ab12cd34"); w.Code != http.StatusForbidden {
		t.Fatalf("a claim should be 403 before any upstream call, got %d", w.Code)
	}
	if len(p.store.owners) != 0 {
		t.Fatalf("nothing may be claimed, store = %v", p.store.owners)
	}
}

// ── Sub-domain retirement ───────────────────────────────────────────────────
//
// Owner writes are refused whatever the registration setting: the tests below
// were written for the closed registration, which kept existing names writable,
// and now expect every write refused, and a name nobody owns locked.

// A PowerDNS stand-in that knows which uids exist, so the existence check has
// something truthful to ask. It answers PATCHes with 204.
func testProxyZone(t *testing.T, closed bool, existing ...string) *proxy {
	t.Helper()
	has := map[string]bool{}
	for _, uid := range existing {
		has[uid] = true
	}
	up := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Method != http.MethodGet {
			w.WriteHeader(http.StatusNoContent)
			return
		}
		name := r.URL.Query().Get("rrset_name")
		uid := strings.TrimSuffix(name, "."+testZone)
		w.Header().Set("Content-Type", "application/json")
		if has[uid] {
			_, _ = w.Write([]byte(`{"rrsets":[{"records":[{"content":"1.2.3.4"}]}]}`))
		} else {
			_, _ = w.Write([]byte(`{"rrsets":[]}`))
		}
	}))
	t.Cleanup(up.Close)
	store, err := newOwnerStore(t.TempDir()+"/owners.json", []byte("test-secret"))
	if err != nil {
		t.Fatalf("store: %v", err)
	}
	cfg := config{
		zone:               testZone,
		upstream:           up.URL,
		realKey:            "real-pdns-key",
		proxyKey:           "restricted-key",
		maxBodyBytes:       64 * 1024,
		registrationClosed: closed,
	}
	return newProxy(cfg, store)
}

func TestClosedRegistrationRefusesNewNames(t *testing.T) {
	p := testProxyZone(t, true)
	code, msg := doPatch(p, "tokenA", "1.1.1.1", aReplace("ab12cd34"))
	if code != http.StatusForbidden {
		t.Fatalf("a name that does not exist should be refused, got %d", code)
	}
	// An 0.2.x instance shows this text to someone who cannot read a log. It
	// is now the refusal of every write, which no longer promises a date.
	for _, want := range []string{"0.3.0", "local network", "only deleted"} {
		if !strings.Contains(msg, want) {
			t.Errorf("refusal should mention %q, got %q", want, msg)
		}
	}
	if len(p.store.owners) != 0 {
		t.Fatalf("a refused claim must record nothing, store = %v", p.store.owners)
	}
}

// Was TestClosedRegistrationKeepsExistingNamesWorking. The zone has this
// sub-domain but the store has no owner for it, the state of every name
// registered before ownership was recorded: it is now locked, for every token.
func TestUnownedLegacyNameIsLocked(t *testing.T) {
	p := testProxyZone(t, true, "ab12cd34")
	for _, token := range []string{"tokenA", "tokenB", ""} {
		if code, _ := doPatch(p, token, "1.1.1.1", aReplace("ab12cd34")); code != 403 {
			t.Fatalf("an unowned name's update (token %q) should be 403, got %d", token, code)
		}
		if code, _ := doPatch(p, token, "1.1.1.1", acmeReplace("ab12cd34")); code != 403 {
			t.Fatalf("an unowned name's _acme-challenge (token %q) should be 403, got %d", token, code)
		}
		if code, _ := doPatch(p, token, "1.1.1.1", aDelete("ab12cd34")); code != 403 {
			t.Fatalf("an unowned name's delete (token %q) should be 403, got %d", token, code)
		}
	}
	if len(p.store.owners) != 0 {
		t.Fatalf("nothing may be recorded, store = %v", p.store.owners)
	}
}

// A name that is neither in the zone nor in the store: its _acme-challenge is
// refused like any other write, whether registration is open or closed, and
// claims nothing.
func TestAcmeOnUnknownNameIsRefused(t *testing.T) {
	for _, closed := range []bool{false, true} {
		p := testProxyZone(t, closed)
		for _, token := range []string{"tokenA", ""} {
			code, msg := doPatch(p, token, "1.1.1.1", acmeReplace("ab12cd34"))
			if code != 403 || msg != ownerWritesRefusedMessage {
				t.Fatalf("closed=%v token %q: an unknown name's _acme-challenge should be refused, got %d %q",
					closed, token, code, msg)
			}
		}
		if len(p.store.owners) != 0 {
			t.Fatalf("closed=%v: nothing may be recorded, store = %v", closed, p.store.owners)
		}
	}
}

// Was TestOpenRegistrationIsTheDefault, where an open registration let a claim
// through: the setting no longer opens anything.
func TestOpenRegistrationNoLongerWrites(t *testing.T) {
	p := testProxyZone(t, false)
	if code, _ := doPatch(p, "tokenA", "1.1.1.1", aReplace("ab12cd34")); code != 403 {
		t.Fatalf("a claim should be 403 with registration open too, got %d", code)
	}
}

// Was TestClosedRegistrationAllowsWhenTheZoneCannotBeAsked, which let a claim
// through during an outage: refused before the zone is asked.
func TestClaimRefusedWhenTheZoneCannotBeAsked(t *testing.T) {
	p := testProxyZone(t, true)
	p.cfg.upstream = "http://127.0.0.1:1" // nothing listens
	if code, _ := doPatch(p, "tokenA", "1.1.1.1", aReplace("ab12cd34")); code != 403 {
		t.Fatalf("a claim should be 403 without asking the zone, got %d", code)
	}
}

func TestQuotaSweepsIdleAddresses(t *testing.T) {
	q := newQuota(2)

	// Attempts that have aged out of the window, from addresses that never came
	// back. Pruning only happens on that same address's next call, so without a
	// sweep these stay in the map for the life of the process.
	stale := time.Now().Add(-2 * time.Hour)
	for _, ip := range []string{"1.0.0.1", "1.0.0.2", "1.0.0.3"} {
		q.hits[ip] = []time.Time{stale}
	}
	q.hits["2.0.0.1"] = []time.Time{time.Now()} // still inside the window
	q.lastSweep = time.Now().Add(-quotaSweepEvery - time.Minute)

	if !q.allow("3.0.0.1") {
		t.Fatal("a first claim from a new address must be allowed")
	}
	if _, ok := q.hits["1.0.0.1"]; ok {
		t.Errorf("aged-out address still in the map: %v", q.hits)
	}
	if len(q.hits) != 2 { // the live address + the caller
		t.Errorf("map should hold only live addresses, got %v", q.hits)
	}
	// Sweeping must not cost a live address its recorded attempts.
	if !q.allow("2.0.0.1") {
		t.Error("live address still under budget must be allowed")
	}
	if q.allow("2.0.0.1") {
		t.Error("live address over budget must be refused")
	}
}

func TestCheckGetRequiresFilter(t *testing.T) {
	p := testProxy(t, 0)
	// No rrset_name → refused (prevents full-zone dumps).
	r := httptest.NewRequest("GET", "/api/v1/servers/localhost/zones/"+testZone, nil)
	if code, _ := p.checkGet(r); code != 403 {
		t.Fatalf("GET without rrset_name should be 403, got %d", code)
	}
	// Valid filter → allowed.
	r = httptest.NewRequest("GET", "/api/v1/servers/localhost/zones/"+testZone+"?rrset_name=ab12cd34."+testZone+"&rrset_type=A", nil)
	if code, _ := p.checkGet(r); code != 0 {
		t.Fatalf("valid GET should pass, got %d", code)
	}
}
