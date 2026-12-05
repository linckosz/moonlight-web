package main

import (
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"testing"
	"time"
)

const testDlRelease = `{"tag_name":"v0.5.1","assets":[
 {"name":"MoonlightWeb-installer-0.5.1-win-x64.exe","size":52428800,
  "browser_download_url":"https://github.com/linckosz/moonlight-web/releases/download/v0.5.1/MoonlightWeb-installer-0.5.1-win-x64.exe"},
 {"name":"MoonlightWeb-installer-0.5.1-win-arm64.exe","size":1,
  "browser_download_url":"https://evil.example/MoonlightWeb-installer-0.5.1-win-arm64.exe"},
 {"name":"moonlightweb-0.5.1-linux-x64.deb","size":3,
  "browser_download_url":"https://github.com/linckosz/moonlight-web/releases/download/v0.5.1/moonlightweb-0.5.1-linux-x64.deb"},
 {"name":"moonlightweb-0.5.1-x86_64.AppImage","size":5,
  "browser_download_url":"https://github.com/linckosz/moonlight-web/releases/download/../../../evil/x.AppImage"},
 {"name":"moonlightweb-0.5.1-linux-x64.rpm","size":6,
  "browser_download_url":"https://github.com/linckosz/moonlight-web/releases/download/%2e%2e/%2E%2E/evil/x.rpm"},
 {"name":"moonlightweb-0.5.1-macos-arm64.pkg","size":4,
  "browser_download_url":"https://github.com/linckosz/moonlight-web/releases/download/v0.5.1/x.pkg?u=https://evil.example"}
]}`

func testDownloads(t *testing.T, body string, status int) *downloads {
	t.Helper()
	upstream := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		w.WriteHeader(status)
		_, _ = w.Write([]byte(body))
	}))
	t.Cleanup(upstream.Close)
	relay := newUpdateRelay(updateConfig{releaseURL: upstream.URL, cacheTTL: time.Minute}, "k")
	return newDownloads(relay.latest)
}

func dlGet(d *downloads, path string) *httptest.ResponseRecorder {
	w := httptest.NewRecorder()
	d.ServeHTTP(w, httptest.NewRequest(http.MethodGet, path, nil))
	return w
}

func TestDownloadsRedirectToTheProjectsFile(t *testing.T) {
	d := testDownloads(t, testDlRelease, http.StatusOK)
	w := dlGet(d, "/dl/win-x64")
	if w.Code != http.StatusFound {
		t.Fatalf("status %d, want 302", w.Code)
	}
	want := "https://github.com/linckosz/moonlight-web/releases/download/v0.5.1/MoonlightWeb-installer-0.5.1-win-x64.exe"
	if got := w.Header().Get("Location"); got != want {
		t.Errorf("Location = %q, want %q", got, want)
	}
	if w.Header().Get("X-Robots-Tag") != "noindex" {
		t.Error("a /dl/ answer must not be indexed")
	}
}

func TestDownloadsNeverRedirectElsewhere(t *testing.T) {
	d := testDownloads(t, testDlRelease, http.StatusOK)
	// win-arm64 points off the project, mac carries a query string, appimage
	// climbs out of the releases with "..", rpm with "%2e%2e": each goes to
	// the release page instead.
	for _, key := range []string{"win-arm64", "mac", "linux-rpm", "linux-appimage"} {
		w := dlGet(d, "/dl/"+key)
		if w.Code != http.StatusFound || w.Header().Get("Location") != dlFallback {
			t.Errorf("%s: %d %q, want 302 to the release page", key, w.Code, w.Header().Get("Location"))
		}
	}
}

func TestDownloadsUnknownKey(t *testing.T) {
	d := testDownloads(t, testDlRelease, http.StatusOK)
	for _, p := range []string{"/dl/", "/dl/win-x64/x", "/dl/../v1/update", "/dl/WIN-X64"} {
		if w := dlGet(d, p); w.Code != http.StatusNotFound {
			t.Errorf("%s: status %d, want 404", p, w.Code)
		}
	}
	w := httptest.NewRecorder()
	d.ServeHTTP(w, httptest.NewRequest(http.MethodPost, "/dl/win-x64", nil))
	if w.Code != http.StatusMethodNotAllowed {
		t.Errorf("POST: status %d, want 405", w.Code)
	}
}

func TestDownloadsLatestJSON(t *testing.T) {
	d := testDownloads(t, testDlRelease, http.StatusOK)
	w := dlGet(d, "/dl/latest.json")
	if w.Code != http.StatusOK {
		t.Fatalf("status %d", w.Code)
	}
	var got map[string]any
	if err := json.Unmarshal(w.Body.Bytes(), &got); err != nil {
		t.Fatal(err)
	}
	if got["tag"] != "v0.5.1" {
		t.Errorf("tag = %v", got["tag"])
	}
	assets := got["assets"].(map[string]any)
	if len(assets) != 2 || assets["win-x64"] == nil || assets["linux-deb"] == nil {
		t.Errorf("assets = %v, want win-x64 and linux-deb only", assets)
	}
	// Names and sizes only: the redirect is the one way to a file.
	if a := assets["win-x64"].(map[string]any); a["url"] != nil || a["size"].(float64) != 52428800 {
		t.Errorf("win-x64 = %v", a)
	}
}

func TestDownloadsUpstreamDown(t *testing.T) {
	d := testDownloads(t, "", http.StatusServiceUnavailable)
	if w := dlGet(d, "/dl/linux-deb"); w.Code != http.StatusFound || w.Header().Get("Location") != dlFallback {
		t.Errorf("deb: %d %q, want 302 to the release page", w.Code, w.Header().Get("Location"))
	}
	if w := dlGet(d, "/dl/latest.json"); w.Code != http.StatusBadGateway {
		t.Errorf("latest.json: status %d, want 502", w.Code)
	}
}
