package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"regexp"
	"strings"
	"time"
)

const installerVersion = "0.1.0"
const languageVersion = "3.11.0"
const officialRegistry = "https://nxmirror.netlify.app"
const maxArchive = 4 << 20 // documented NxMirror cloud artifact limit
const maxExpanded = 32 << 20
const maxMetadata = 1 << 20

var digestPattern = regexp.MustCompile(`^[a-f0-9]{64}$`)

type versionRecord struct {
	Version     string `json:"version"`
	Visibility  string `json:"visibility"`
	Size        int64  `json:"size"`
	SHA256      string `json:"sha256"`
	DownloadURL string `json:"downloadUrl"`
}
type packageRecord struct {
	Owner      string `json:"owner"`
	Name       string `json:"name"`
	Type       string `json:"type"`
	Visibility string `json:"visibility"`
}
type registryDetail struct {
	Success  bool            `json:"success"`
	Package  packageRecord   `json:"package"`
	Versions []versionRecord `json:"versions"`
}

// Reject duplicate JSON keys: last-key-wins is unsuitable for security metadata.
func decodeJSON(data []byte, out any) error {
	if len(data) > maxMetadata {
		return errors.New("metadata too large")
	}
	d := json.NewDecoder(bytes.NewReader(data))
	var value func(int) error
	value = func(depth int) error {
		if depth > 64 {
			return errors.New("metadata nesting limit")
		}
		t, e := d.Token()
		if e != nil {
			return e
		}
		if delim, ok := t.(json.Delim); ok {
			switch delim {
			case '{':
				keys := map[string]bool{}
				for d.More() {
					k, e := d.Token()
					if e != nil {
						return e
					}
					s, ok := k.(string)
					if !ok || keys[s] {
						return errors.New("duplicate or invalid JSON key")
					}
					keys[s] = true
					if e = value(depth + 1); e != nil {
						return e
					}
				}
			case '[':
				for d.More() {
					if e := value(depth + 1); e != nil {
						return e
					}
				}
			default:
				return errors.New("invalid JSON delimiter")
			}
			_, e = d.Token()
			return e
		}
		return nil
	}
	if e := value(0); e != nil {
		return errors.New("invalid JSON metadata")
	}
	if _, e := d.Token(); e != io.EOF {
		return errors.New("trailing JSON metadata")
	}
	if e := json.Unmarshal(data, out); e != nil {
		return errors.New("invalid metadata fields")
	}
	return nil
}

func sum(data []byte) string { d := sha256.Sum256(data); return hex.EncodeToString(d[:]) }

func originURL(base, raw string) (string, error) {
	b, e := url.Parse(base)
	if e != nil || b.Scheme != "https" || b.Host == "" || b.User != nil {
		return "", errors.New("registry must use HTTPS")
	}
	u, e := url.Parse(raw)
	if e != nil {
		return "", errors.New("invalid download URL")
	}
	u = b.ResolveReference(u)
	// Only the verified registry's HTTPS origin (including its file proxy).
	if u.Scheme != "https" || u.Host != b.Host || u.User != nil || u.Fragment != "" {
		return "", errors.New("download/redirect must stay on registry HTTPS origin")
	}
	return u.String(), nil
}

func (c *config) fetch(raw string, limit int64) ([]byte, error) {
	u, e := originURL(c.Registry, raw)
	if e != nil {
		return nil, e
	}
	client := *c.Client
	client.Timeout = 60 * time.Second
	client.CheckRedirect = func(r *http.Request, via []*http.Request) error {
		if len(via) >= 5 {
			return errors.New("too many redirects")
		}
		_, e := originURL(c.Registry, r.URL.String())
		return e
	}
	req, e := http.NewRequest(http.MethodGet, u, nil)
	if e != nil {
		return nil, errors.New("invalid registry request")
	}
	// Never read NXC_TOKEN, send authorization, log server bodies or URL queries.
	req.Header.Set("User-Agent", "mz-installer/"+installerVersion)
	req.Header.Set("Accept-Encoding", "identity")
	resp, e := client.Do(req)
	if e != nil {
		return nil, errors.New("HTTPS download failed (network, TLS, redirect or timeout)")
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("registry returned HTTP %d", resp.StatusCode)
	}
	if resp.ContentLength > limit {
		return nil, errors.New("download exceeds size limit")
	}
	data, e := io.ReadAll(io.LimitReader(resp.Body, limit+1))
	if e != nil {
		return nil, errors.New("incomplete download")
	}
	if int64(len(data)) > limit {
		return nil, errors.New("download exceeds size limit")
	}
	if resp.ContentLength >= 0 && int64(len(data)) != resp.ContentLength {
		return nil, errors.New("incomplete download")
	}
	return data, nil
}

func (c *config) resolve(requested string) (versionRecord, error) {
	// Explicit compatibility allowlist: this implementation never migrates Mozhi.
	if requested != "" && requested != languageVersion {
		return versionRecord{}, errors.New("this installer supports Mozhi 3.11.0 only")
	}
	data, e := c.fetch("/api/registry/package/admin/mozhi", maxMetadata)
	if e != nil {
		return versionRecord{}, e
	}
	var detail registryDetail
	if e = decodeJSON(data, &detail); e != nil {
		return versionRecord{}, e
	}
	if !detail.Success || detail.Package.Owner != "admin" || detail.Package.Name != "mozhi" || detail.Package.Type != "package" || detail.Package.Visibility != "public" {
		return versionRecord{}, errors.New("unexpected official package identity")
	}
	if len(detail.Versions) > 10000 {
		return versionRecord{}, errors.New("too many registry versions")
	}
	var found *versionRecord
	for _, v := range detail.Versions {
		if v.Version != languageVersion {
			continue
		}
		if found != nil {
			return versionRecord{}, errors.New("duplicate version metadata")
		}
		if v.Visibility != "public" || v.Size <= 0 || v.Size > maxArchive || !digestPattern.MatchString(v.SHA256) {
			return versionRecord{}, errors.New("invalid release metadata")
		}
		if _, e = originURL(c.Registry, v.DownloadURL); e != nil {
			return versionRecord{}, e
		}
		copy := v
		found = &copy
	}
	if found == nil {
		return versionRecord{}, errors.New("no public stable compatible Mozhi 3.11.0 release")
	}
	return *found, nil
}

func (c *config) download(v versionRecord) ([]byte, error) {
	data, e := c.fetch(v.DownloadURL, maxArchive)
	if e != nil {
		return nil, e
	}
	if int64(len(data)) != v.Size || !strings.EqualFold(sum(data), v.SHA256) {
		return nil, errors.New("release SHA256/size mismatch; nothing installed")
	}
	return data, nil
}
