//go:build website

package main

import (
 _ "embed"
 "errors"
 "fmt"
 "io"
 "net/http"
 "net/url"
 "path"
 "strings"
 "time"
)

const installerVersion = "0.2.0"
const languageVersion = "3.12.0"
const officialRegistry = "https://github.com/crossberry-in/mozhi-doc/releases/download/v3.12.0/"
const maxArchive = 8 << 20
const maxExpanded = 32 << 20
const maxMetadata = 1 << 20

// These pins are generated from the actual tested native release artifacts.
// An unprepared build refuses installation; there are no placeholder downloads.
//go:embed website-release.json
var releasePins []byte

type versionRecord struct {
 Version string `json:"version"`
 Size int64 `json:"size"`
 SHA256 string `json:"sha256"`
 DownloadURL string `json:"url"`
}
type websiteRelease struct {
 Version string `json:"version"`
 Targets map[string]versionRecord `json:"targets"`
}

func (c *config) resolve(requested string) (versionRecord, error) {
 if requested != "" && requested != languageVersion { return versionRecord{}, errors.New("this installer supports native Mozhi 3.12.0 only") }
 var r websiteRelease
 if e := decodeJSON(releasePins, &r); e != nil { return versionRecord{}, e }
 v, ok := r.Targets[c.Target]
 expected := officialRegistry + "mozhi-3.12.0-" + c.Target + ".tar.gz"
 if !ok || r.Version != languageVersion || v.Version != languageVersion || v.DownloadURL != expected || v.Size <= 0 || v.Size > maxArchive || !digestPattern.MatchString(v.SHA256) {
  return versionRecord{}, errors.New("compiled release pins are missing or invalid; obtain the official installer from https://cbmz.netlify.app/install")
 }
 return v, nil
}

func allowedReleaseURL(raw string, first bool) bool {
 u, e := url.Parse(raw)
 if e != nil || u.Scheme != "https" || u.User != nil || u.Fragment != "" || u.Port() != "" || path.Clean(u.Path) != u.Path || u.RawPath != "" { return false }
 if u.Host == "github.com" && strings.HasPrefix(u.Path, "/crossberry-in/mozhi-doc/releases/download/v3.12.0/") && u.RawQuery == "" { return true }
 // GitHub's actual release delivery redirects to signed release-asset URLs.
 // These hosts are transport only; the complete bytes must still match pins.
 return !first && u.Host == "release-assets.githubusercontent.com" && strings.HasPrefix(u.Path, "/github-production-release-asset/")
}
func (c *config) download(v versionRecord) ([]byte, error) {
 if !allowedReleaseURL(v.DownloadURL, true) { return nil, errors.New("unapproved official artifact URL") }
 client := *c.Client
 client.Timeout = 120*time.Second
 client.CheckRedirect = func(r *http.Request, via []*http.Request) error {
  if len(via) >= 5 || !allowedReleaseURL(r.URL.String(), false) { return errors.New("unapproved release redirect") }
  return nil
 }
 req, e := http.NewRequest(http.MethodGet, v.DownloadURL, nil)
 if e != nil { return nil, errors.New("invalid artifact request") }
 req.Header.Set("User-Agent", "mz-installer/"+installerVersion)
 req.Header.Set("Accept-Encoding", "identity")
 resp, e := client.Do(req)
 if e != nil { return nil, errors.New("official HTTPS download failed (TLS, network, redirect or timeout)") }
 defer resp.Body.Close()
 if resp.StatusCode != http.StatusOK { return nil, fmt.Errorf("official artifact returned HTTP %d",resp.StatusCode) }
 if resp.ContentLength > maxArchive { return nil, errors.New("artifact exceeds size limit") }
 b, e := io.ReadAll(io.LimitReader(resp.Body, maxArchive+1))
 if e != nil || int64(len(b)) != v.Size || sum(b) != v.SHA256 { return nil, errors.New("artifact SHA256/size mismatch; nothing installed or executed") }
 return b, nil
}
