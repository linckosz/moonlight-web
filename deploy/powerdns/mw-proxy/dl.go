// MoonlightWeb — the website's Download buttons: /dl/{file} answers with a
// redirect to that file of the latest release, and /dl/latest.json says which
// release that is.
//
// Why this lives here
// -------------------
// The site's Content-Security-Policy lets a page connect to its own origin and
// to the statistics host only, so the buttons ask the site's own server. The
// release comes from the update relay's cache (update.go): one GitHub fetch per
// cache window feeds the census, the instances and the website alike.
//
// During a canary the website offers the newest release: the hold in update.go
// is for the instances' automatic updates only, and /dl/ is public from the
// first day.
//
// Nothing about the visitor is read, counted or written: no address, no
// header, no log line per request.
package main

import (
	"encoding/json"
	"net/http"
	"regexp"
	"strings"
)

// Only a file of this project's releases may become a redirect: anything else
// in the cached answer sends the visitor to the release page instead.
const dlOurs = "https://github.com/linckosz/moonlight-web/releases/download/"

// Where a visitor goes when the file cannot be named: the latest release page,
// which lists every file.
const dlFallback = "https://github.com/linckosz/moonlight-web/releases/latest"

// The file keys the website uses (download.js), and the asset names
// .github/workflows/release.yml produces, matched by their suffix since the
// names carry the version:
//
//	MoonlightWeb-installer-<ver>-win-{x64,arm64}.exe
//	moonlightweb-<ver>-linux-x64.{deb,rpm}, moonlightweb-<ver>-x86_64.AppImage
//	moonlightweb-<ver>-macos-arm64.pkg
var dlAssets = map[string]*regexp.Regexp{
	"win-x64":        regexp.MustCompile(`(?i)win-x64\.exe$`),
	"win-arm64":      regexp.MustCompile(`(?i)win-arm64\.exe$`),
	"mac":            regexp.MustCompile(`(?i)\.pkg$`),
	"linux-deb":      regexp.MustCompile(`(?i)\.deb$`),
	"linux-rpm":      regexp.MustCompile(`(?i)\.rpm$`),
	"linux-appimage": regexp.MustCompile(`(?i)\.appimage$`),
}

type dlAsset struct {
	Name string `json:"name"`
	Size int64  `json:"size"`
	URL  string `json:"-"`
}

type dlRelease struct {
	Tag    string              `json:"tag"`
	Assets map[string]*dlAsset `json:"assets"`
}

// parseDlRelease keeps, from a GitHub release body, the tag and one asset per
// key: the first whose name matches and whose URL is one of this project's.
func parseDlRelease(body []byte) (*dlRelease, bool) {
	var r struct {
		Tag    string `json:"tag_name"`
		Assets []struct {
			Name string `json:"name"`
			Size int64  `json:"size"`
			URL  string `json:"browser_download_url"`
		} `json:"assets"`
	}
	if json.Unmarshal(body, &r) != nil || cleanVersion(r.Tag) == "unknown" {
		return nil, false
	}
	out := &dlRelease{Tag: "v" + cleanVersion(r.Tag), Assets: map[string]*dlAsset{}}
	for key, re := range dlAssets {
		for _, a := range r.Assets {
			if re.MatchString(a.Name) && strings.HasPrefix(a.URL, dlOurs) &&
				!strings.ContainsAny(a.URL[len(dlOurs):], "?#\\%") &&
				!strings.Contains(a.URL[len(dlOurs):], "..") && a.Size > 0 {
				out.Assets[key] = &dlAsset{Name: a.Name, Size: a.Size, URL: a.URL}
				break
			}
		}
	}
	return out, true
}

type downloads struct {
	release *docCache // the update relay's cache of the latest release
}

func newDownloads(release *docCache) *downloads { return &downloads{release: release} }

func (d *downloads) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet && r.Method != http.MethodHead {
		writeErr(w, http.StatusMethodNotAllowed, "only GET is allowed")
		return
	}
	key := strings.TrimPrefix(r.URL.Path, "/dl/")
	if key != "latest.json" && dlAssets[key] == nil {
		http.NotFound(w, r)
		return
	}

	var rel *dlRelease
	if body, err := d.release.get(r.Context()); err == nil {
		rel, _ = parseDlRelease(body)
	}

	// Never indexed, and kept by a browser or a shared cache for five minutes
	// only: the next release must reach the buttons the day it is out.
	w.Header().Set("X-Robots-Tag", "noindex")
	w.Header().Set("Cache-Control", "public, max-age=300")

	if key == "latest.json" {
		if rel == nil {
			writeErr(w, http.StatusBadGateway, "release information unavailable")
			return
		}
		w.Header().Set("Content-Type", "application/json")
		_ = json.NewEncoder(w).Encode(rel)
		return
	}
	target := dlFallback
	if rel != nil && rel.Assets[key] != nil {
		target = rel.Assets[key].URL
	}
	http.Redirect(w, r, target, http.StatusFound)
}
