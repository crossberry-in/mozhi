//go:build website

package main

import (
	"archive/tar"
	"bytes"
	"compress/gzip"
	"encoding/binary"
	"encoding/json"
	"errors"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
)

type transportFunc func(*http.Request) (*http.Response, error)

func (f transportFunc) RoundTrip(r *http.Request) (*http.Response, error) { return f(r) }
func testArchive(t *testing.T, target string, binary []byte, mutate func(*payloadManifest)) []byte {
	t.Helper()
	files := map[string][]byte{target + "/bin/mz": binary, "common/LICENSE": []byte("original terms")}
	m := payloadManifest{Schema: 1, Package: "admin/mozhi", Version: languageVersion}
	for n, b := range files {
		m.Files = append(m.Files, payloadFile{Path: n, Size: int64(len(b)), SHA256: sum(b)})
	}
	if mutate != nil {
		mutate(&m)
	}
	meta, _ := json.Marshal(m)
	files["manifest.json"] = meta
	var out bytes.Buffer
	gz := gzip.NewWriter(&out)
	tw := tar.NewWriter(gz)
	for n, b := range files {
		h := tarHeader(n, len(b))
		if e := tw.WriteHeader(&h); e != nil {
			t.Fatal(e)
		}
		if _, e := tw.Write(b); e != nil {
			t.Fatal(e)
		}
	}
	tw.Close()
	gz.Close()
	return out.Bytes()
}
func tarHeader(n string, size int) tar.Header {
	return tar.Header{Name: "mozhi/" + n, Typeflag: tar.TypeReg, Mode: 0755, Size: int64(size)}
}
func fakeELF(target string) []byte {
	b := make([]byte, 64)
	copy(b, []byte{127, 'E', 'L', 'F', 2, 1, 1})
	binary.LittleEndian.PutUint16(b[16:], 3)
	m := uint16(62)
	if target == "linux-aarch64" {
		m = 183
	}
	binary.LittleEndian.PutUint16(b[18:], m)
	return b
}
func fixtureConfig(t *testing.T, target string, data []byte) (config, *[]byte) {
	t.Helper()
	original := releasePins
	t.Cleanup(func() { releasePins = original })
	record := versionRecord{Version: languageVersion, Size: int64(len(data)), SHA256: sum(data), DownloadURL: officialRegistry + "mozhi-3.12.0-" + target + ".tar.gz"}
	releasePins, _ = json.Marshal(websiteRelease{Version: languageVersion, Targets: map[string]versionRecord{target: record}})
	body := data
	base := t.TempDir()
	c := config{Registry: officialRegistry, Target: target, Root: filepath.Join(base, "share", "mozhi"), BinDir: filepath.Join(base, "bin"), Verify: func(string) error { return nil }}
	c.Client = &http.Client{Transport: transportFunc(func(r *http.Request) (*http.Response, error) {
		if r.URL.String() != record.DownloadURL || r.Header.Get("Authorization") != "" {
			t.Fatal("unexpected request")
		}
		return &http.Response{StatusCode: 200, Body: io.NopCloser(bytes.NewReader(body)), ContentLength: int64(len(body)), Header: make(http.Header), Request: r}, nil
	})}
	return c, &body
}
func must(t *testing.T, e error) {
	t.Helper()
	if e != nil {
		t.Fatal(e)
	}
}
func TestWebsiteTargetsAndOrigins(t *testing.T) {
	for _, a := range []struct{ os, arch, want string }{{"linux", "amd64", "linux-x86_64"}, {"linux", "arm64", "linux-aarch64"}} {
		got, e := platform(a.os, a.arch)
		if e != nil || got != a.want {
			t.Fatal(got, e)
		}
	}
	for _, a := range [][2]string{{"darwin", "arm64"}, {"linux", "386"}, {"windows", "amd64"}} {
		if _, e := platform(a[0], a[1]); e == nil {
			t.Fatal("unsupported target")
		}
	}
	for _, url := range []string{"http://github.com/a", "https://evil.test/a", officialRegistry + "../other", "https://github.com/other/repo/releases/download/v3.12.0/a", "https://github.com:443/a", "https://token@github.com/a"} {
		if allowedReleaseURL(url, true) {
			t.Fatal(url)
		}
	}
	if !allowedReleaseURL(officialRegistry+"runtime", true) {
		t.Fatal("official URL rejected")
	}
	if allowedReleaseURL("https://release-assets.githubusercontent.com/github-production-release-asset/123/asset?signature=x", false) {
		t.Fatal("foreign redirect accepted")
	}
	if allowedReleaseURL("https://release-assets.githubusercontent.com/github-production-release-asset/123/asset", true) {
		t.Fatal("asset cannot be initial source")
	}
}
func TestWebsiteTransactionsBothTargets(t *testing.T) {
	for _, target := range []string{"linux-x86_64", "linux-aarch64"} {
		t.Run(target, func(t *testing.T) {
			c, _ := fixtureConfig(t, target, testArchive(t, target, fakeELF(target), nil))
			must(t, c.install(""))
			first, e := c.current()
			must(t, e)
			must(t, c.doctor())
			must(t, c.install(""))
			second, e := c.current()
			must(t, e)
			if first == second {
				t.Fatal("not a separate generation")
			}
			must(t, c.uninstall())
			must(t, c.uninstall())
			if _, e = os.Lstat(c.bin()); !os.IsNotExist(e) {
				t.Fatal("link remains")
			}
		})
	}
}
func TestWebsitePinsAndCorruption(t *testing.T) {
	for _, mode := range []string{"truncated", "same-size", "empty-pins", "wrong-version", "wrong-url"} {
		t.Run(mode, func(t *testing.T) {
			target := "linux-x86_64"
			c, body := fixtureConfig(t, target, testArchive(t, target, fakeELF(target), nil))
			calls := 0
			c.Verify = func(string) error { calls++; return nil }
			switch mode {
			case "truncated":
				*body = (*body)[:8]
			case "same-size":
				(*body)[0] ^= 1
			case "empty-pins":
				releasePins = []byte(`{"version":"3.12.0","targets":{}}`)
			case "wrong-version":
				releasePins = bytes.ReplaceAll(releasePins, []byte("3.12.0"), []byte("3.11.0"))
			case "wrong-url":
				releasePins = bytes.ReplaceAll(releasePins, []byte("cbmz.netlify.app"), []byte("evil.test"))
			}
			if e := c.install(""); e == nil {
				t.Fatal("unsafe data accepted")
			}
			if calls != 0 {
				t.Fatal("unverified execution")
			}
			if _, e := os.Lstat(c.Root); !os.IsNotExist(e) {
				t.Fatal("mutated destination before integrity verification")
			}
		})
	}
}
func TestWebsiteUnsafeArchives(t *testing.T) {
	for _, mode := range []string{"traversal", "hash", "arch"} {
		t.Run(mode, func(t *testing.T) {
			target := "linux-x86_64"
			binary := fakeELF(target)
			if mode == "arch" {
				binary = fakeELF("linux-aarch64")
			}
			data := testArchive(t, target, binary, func(m *payloadManifest) {
				if mode == "traversal" {
					m.Files[0].Path = "../escape"
				}
				if mode == "hash" {
					m.Files[0].SHA256 = strings.Repeat("0", 64)
				}
			})
			c, _ := fixtureConfig(t, target, data)
			calls := 0
			c.Verify = func(string) error { calls++; return nil }
			if e := c.install(""); e == nil || calls != 0 {
				t.Fatal("unsafe extraction/verification")
			}
		})
	}
}
func TestWebsiteOwnershipAndRollback(t *testing.T) {
	target := "linux-x86_64"
	c, body := fixtureConfig(t, target, testArchive(t, target, fakeELF(target), nil))
	must(t, c.install(""))
	old, e := c.current()
	must(t, e)
	saved := append([]byte(nil), (*body)...)
	*body = []byte("bad")
	if e = c.install(""); e == nil {
		t.Fatal("download unexpectedly succeeded")
	}
	*body = saved
	cur, e := c.current()
	must(t, e)
	if cur != old {
		t.Fatal("failed download replaced installation")
	}
	calls := 0
	c.Verify = func(string) error {
		calls++
		if calls == 2 {
			return errors.New("postactivation failure")
		}
		return nil
	}
	if e = c.install(""); e == nil {
		t.Fatal("postactivation failure ignored")
	}
	cur, e = c.current()
	must(t, e)
	if cur != old {
		t.Fatal("rollback did not restore previous")
	}
	c.Verify = func(string) error { return nil }
	must(t, c.doctor())
	must(t, os.WriteFile(c.bin(), []byte("modified"), 0755))
	if e = c.uninstall(); e == nil {
		t.Fatal("removed modified install")
	}
}
func TestWebsiteUnrelatedPathsAndLock(t *testing.T) {
	for _, mode := range []string{"file", "symlink", "store", "lock"} {
		t.Run(mode, func(t *testing.T) {
			target := "linux-x86_64"
			c, _ := fixtureConfig(t, target, testArchive(t, target, fakeELF(target), nil))
			switch mode {
			case "file":
				must(t, os.MkdirAll(c.BinDir, 0700))
				must(t, os.WriteFile(c.bin(), []byte("mine"), 0755))
			case "symlink":
				must(t, os.MkdirAll(filepath.Dir(c.BinDir), 0700))
				must(t, os.Symlink(t.TempDir(), c.BinDir))
			case "store":
				must(t, os.MkdirAll(c.Root, 0700))
				must(t, os.WriteFile(filepath.Join(c.Root, "unrelated"), []byte("mine"), 0600))
			case "lock":
				lock, e := c.lock()
				must(t, e)
				defer lock.Close()
			}
			if e := c.install(""); e == nil {
				t.Fatal("unsafe path/lock accepted")
			}
		})
	}
}
func TestWebsiteNativeRuntimeLifecycle(t *testing.T) {
	archive := os.Getenv("MOZHI_WEBSITE_TEST_ARCHIVE")
	if archive == "" {
		t.Skip("needs actual native release archive")
	}
	target, e := platform(runtime.GOOS, runtime.GOARCH)
	must(t, e)
	data, e := os.ReadFile(archive)
	must(t, e)
	c, _ := fixtureConfig(t, target, data)
	c.Verify = verifyRuntime
	must(t, c.install(""))
	must(t, c.doctor())
	must(t, c.install(""))
	must(t, c.uninstall())
}
func TestWebsiteJSONAndCLI(t *testing.T) {
	for _, s := range []string{`{"x":1,"x":2}`, `{} {}`, strings.Repeat("[", 80) + "0" + strings.Repeat("]", 80)} {
		var v any
		if decodeJSON([]byte(s), &v) == nil {
			t.Fatal("ambiguous JSON")
		}
	}
	for _, args := range [][]string{{"install", "--prefix", "/tmp"}, {"update", "extra"}, {"bogus"}} {
		if execute(args) == nil {
			t.Fatal("unsafe command accepted")
		}
	}
	must(t, execute([]string{"version"}))
	must(t, execute([]string{"help"}))
	t.Setenv("HOME", t.TempDir())
	c, e := userConfig("linux-x86_64")
	must(t, e)
	if !strings.HasSuffix(c.bin(), "/.local/bin/mz") {
		t.Fatal(c.bin())
	}
}
