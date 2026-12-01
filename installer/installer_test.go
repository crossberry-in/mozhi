//go:build !website

package main

import (
	"archive/tar"
	"bytes"
	"compress/gzip"
	"encoding/binary"
	"encoding/json"
	"errors"
	"net/http"
	"net/http/httptest"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
)

func elf(arch string) []byte {
	b := make([]byte, 64)
	copy(b, []byte{127, 'E', 'L', 'F', 2, 1, 1})
	binary.LittleEndian.PutUint16(b[16:], 3)
	m := uint16(62)
	if arch == "linux-aarch64" {
		m = 183
	}
	binary.LittleEndian.PutUint16(b[18:], m)
	return b
}
func archive(t *testing.T, contents map[string][]byte, mutate func(*payloadManifest)) []byte {
	t.Helper()
	m := payloadManifest{Schema: 1, Package: "admin/mozhi", Version: languageVersion}
	for p, b := range contents {
		m.Files = append(m.Files, payloadFile{Path: p, Size: int64(len(b)), SHA256: sum(b)})
	}
	if mutate != nil {
		mutate(&m)
	}
	metadata, _ := json.Marshal(m)
	all := map[string][]byte{"manifest.json": metadata}
	for p, b := range contents {
		all[p] = b
	}
	var buf bytes.Buffer
	gz := gzip.NewWriter(&buf)
	tw := tar.NewWriter(gz)
	for p, b := range all {
		if e := tw.WriteHeader(&tar.Header{Name: "mozhi/" + p, Mode: 0755, Typeflag: tar.TypeReg, Size: int64(len(b))}); e != nil {
			t.Fatal(e)
		}
		if _, e := tw.Write(b); e != nil {
			t.Fatal(e)
		}
	}
	tw.Close()
	gz.Close()
	return buf.Bytes()
}

type fixture struct {
	c        config
	data     []byte
	digest   string
	truncate bool
	redirect string
	requests int
	tweak    func(*registryDetail)
}

func newFixture(t *testing.T, target string) *fixture {
	t.Helper()
	f := &fixture{}
	f.data = archive(t, map[string][]byte{target + "/bin/mz": elf(target), "common/LICENSE": []byte("MIT\n")}, nil)
	server := httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		f.requests++
		if r.Header.Get("Authorization") != "" {
			t.Error("unexpected credential transmission")
		}
		switch r.URL.Path {
		case "/api/registry/package/admin/mozhi":
			digest := f.digest
			if digest == "" {
				digest = sum(f.data)
			}
			d := registryDetail{Success: true, Package: packageRecord{Owner: "admin", Name: "mozhi", Type: "package", Visibility: "public"}, Versions: []versionRecord{{Version: languageVersion, Visibility: "public", Size: int64(len(f.data)), SHA256: digest, DownloadURL: "/api/registry/download/admin/mozhi/3.11.0"}}}
			if f.tweak != nil {
				f.tweak(&d)
			}
			json.NewEncoder(w).Encode(d)
		case "/api/registry/download/admin/mozhi/3.11.0":
			if f.redirect != "" {
				http.Redirect(w, r, f.redirect, http.StatusFound)
				return
			}
			if f.truncate {
				w.Header().Set("Content-Length", "999999")
				w.Write(f.data[:len(f.data)/2])
				return
			}
			w.Write(f.data)
		case "/file-proxy":
			w.Write(f.data)
		default:
			http.NotFound(w, r)
		}
	}))
	t.Cleanup(server.Close)
	base := t.TempDir()
	f.c = config{Registry: server.URL, Client: server.Client(), Root: filepath.Join(base, "share", "mozhi"), BinDir: filepath.Join(base, "bin"), Target: target, Verify: func(string) error { return nil }}
	return f
}
func mustInstall(t *testing.T, f *fixture) {
	t.Helper()
	if e := f.c.install(languageVersion); e != nil {
		t.Fatal(e)
	}
}
func TestPlatformDetection(t *testing.T) {
	for _, a := range []struct{ os, arch, want string }{{"linux", "amd64", "linux-x86_64"}, {"linux", "arm64", "linux-aarch64"}} {
		s, e := platform(a.os, a.arch)
		if e != nil || s != a.want {
			t.Fatal(s, e)
		}
	}
	for _, a := range [][2]string{{"darwin", "arm64"}, {"linux", "386"}} {
		if _, e := platform(a[0], a[1]); e == nil {
			t.Fatal("unsupported platform accepted")
		}
	}
}
func TestInstallReinstallDoctorUninstallBothArchitectures(t *testing.T) {
	for _, target := range []string{"linux-x86_64", "linux-aarch64"} {
		t.Run(target, func(t *testing.T) {
			f := newFixture(t, target)
			mustInstall(t, f)
			first, _ := f.c.current()
			if e := f.c.doctor(); e != nil {
				t.Fatal(e)
			}
			mustInstall(t, f)
			second, _ := f.c.current()
			if first == second {
				t.Fatal("reinstallation did not stage independent generation")
			}
			if e := f.c.uninstall(); e != nil {
				t.Fatal(e)
			}
			if _, e := os.Lstat(f.c.bin()); !os.IsNotExist(e) {
				t.Fatal("managed link remains")
			}
			if e := f.c.uninstall(); e != nil {
				t.Fatal("idempotent uninstall", e)
			}
		})
	}
}
func TestChecksumAndInterruptedDownloadLeaveNoInstall(t *testing.T) {
	for _, which := range []string{"checksum", "interrupted"} {
		t.Run(which, func(t *testing.T) {
			f := newFixture(t, "linux-x86_64")
			if which == "checksum" {
				f.digest = strings.Repeat("0", 64)
			} else {
				f.truncate = true
			}
			if e := f.c.install(""); e == nil {
				t.Fatal("unsafe download accepted")
			}
			if _, e := os.Lstat(f.c.Root); !os.IsNotExist(e) {
				t.Fatal("failed download mutated destination")
			}
		})
	}
}
func TestMetadataValidation(t *testing.T) {
	cases := []func(*registryDetail){
		func(d *registryDetail) { d.Package.Owner = "imposter" }, func(d *registryDetail) { d.Package.Name = "other" }, func(d *registryDetail) { d.Success = false },
		func(d *registryDetail) { d.Versions[0].Visibility = "private" }, func(d *registryDetail) { d.Versions[0].Version = "3.12.0" },
		func(d *registryDetail) { d.Versions[0].DownloadURL = "http://example.com/runtime" },
		func(d *registryDetail) { d.Versions[0].DownloadURL = "https://example.com/runtime" },
		func(d *registryDetail) { d.Versions = append(d.Versions, d.Versions[0]) },
	}
	for i, fn := range cases {
		t.Run(string(rune('a'+i)), func(t *testing.T) {
			f := newFixture(t, "linux-x86_64")
			f.tweak = fn
			if _, e := f.c.resolve(""); e == nil {
				t.Fatal("invalid metadata accepted")
			}
		})
	}
	f := newFixture(t, "linux-x86_64")
	if _, e := f.c.resolve("3.12.0"); e == nil || f.requests != 0 {
		t.Fatal("version migration attempted")
	}
}
func TestJSONLimitsAndDuplicates(t *testing.T) {
	for _, s := range []string{`{"success":true,"success":false}`, `{} {}`, strings.Repeat("[", 80) + "0" + strings.Repeat("]", 80)} {
		var v any
		if e := decodeJSON([]byte(s), &v); e == nil {
			t.Fatal("ambiguous metadata accepted")
		}
	}
}
func TestUnsafeArchiveAndWrongELF(t *testing.T) {
	for _, which := range []string{"traversal", "member-checksum", "wrong-arch", "missing-target", "reserved"} {
		t.Run(which, func(t *testing.T) {
			f := newFixture(t, "linux-x86_64")
			contents := map[string][]byte{"linux-x86_64/bin/mz": elf("linux-x86_64")}
			var mutate func(*payloadManifest)
			switch which {
			case "traversal":
				contents["../escape"] = []byte("x")
			case "member-checksum":
				mutate = func(m *payloadManifest) { m.Files[0].SHA256 = strings.Repeat("0", 64) }
			case "wrong-arch":
				contents["linux-x86_64/bin/mz"] = elf("linux-aarch64")
			case "missing-target":
				delete(contents, "linux-x86_64/bin/mz")
				contents["linux-aarch64/bin/mz"] = elf("linux-aarch64")
			case "reserved":
				contents["common/bin/mz"] = elf("linux-x86_64")
			}
			f.data = archive(t, contents, mutate)
			calls := 0
			f.c.Verify = func(string) error { calls++; return nil }
			if e := f.c.install(""); e == nil {
				t.Fatal("unsafe archive accepted")
			}
			if calls != 0 {
				t.Fatal("unsafe bytes executed")
			}
			if _, e := os.Lstat(f.c.bin()); !os.IsNotExist(e) {
				t.Fatal("unsafe installation activated")
			}
		})
	}
}
func TestArchiveLinksRejected(t *testing.T) {
	for _, kind := range []byte{tar.TypeSymlink, tar.TypeLink, tar.TypeFifo} {
		var buf bytes.Buffer
		gz := gzip.NewWriter(&buf)
		tw := tar.NewWriter(gz)
		tw.WriteHeader(&tar.Header{Name: "mozhi/linux-x86_64/bin/mz", Linkname: "/etc/passwd", Typeflag: kind, Mode: 0755})
		tw.Close()
		gz.Close()
		if _, e := unpack(buf.Bytes(), "linux-x86_64", t.TempDir()); e == nil {
			t.Fatal("archive link/special file accepted")
		}
	}
}
func TestRollbackPreservesPreviousInstall(t *testing.T) {
	f := newFixture(t, "linux-x86_64")
	mustInstall(t, f)
	old, _ := f.c.current()
	oldBinary, _ := os.ReadFile(f.c.bin())
	f.c.Verify = func(p string) error {
		if p == f.c.bin() {
			return errors.New("injected post-activation failure")
		}
		return nil
	}
	if e := f.c.install(""); e == nil {
		t.Fatal("injected failure ignored")
	}
	now, _ := f.c.current()
	if now != old {
		t.Fatal("old release not restored")
	}
	actual, _ := os.ReadFile(f.c.bin())
	if !bytes.Equal(actual, oldBinary) {
		t.Fatal("old binary changed")
	}
}
func TestFreshInstallFailureAndInterruptedJournalRecovery(t *testing.T) {
	f := newFixture(t, "linux-x86_64")
	f.c.Verify = func(p string) error {
		if p == f.c.bin() {
			return errors.New("fail")
		}
		return nil
	}
	if e := f.c.install(""); e == nil {
		t.Fatal("verification failure ignored")
	}
	if _, e := os.Lstat(f.c.bin()); !os.IsNotExist(e) {
		t.Fatal("failed first install left link")
	}
	f.c.Verify = func(string) error { return nil }
	mustInstall(t, f)
	old, _ := f.c.current()
	mustInstall(t, f)
	next, _ := f.c.current()
	if e := atomicJSON(filepath.Join(f.c.Root, ".transaction.json"), transaction{Old: old, New: next}); e != nil {
		t.Fatal(e)
	}
	if e := f.c.doctor(); e == nil {
		t.Fatal("doctor missed interrupted operation")
	}
	if e := f.c.recover(); e != nil {
		t.Fatal(e)
	}
	cur, _ := f.c.current()
	if cur != old {
		t.Fatal("interrupted transaction not rolled back")
	}
}
func TestNeverOverwriteOrUninstallUnrelatedFiles(t *testing.T) {
	f := newFixture(t, "linux-x86_64")
	os.MkdirAll(f.c.BinDir, 0700)
	unrelated := []byte("unrelated mz")
	os.WriteFile(f.c.bin(), unrelated, 0755)
	if e := f.c.install(""); e == nil {
		t.Fatal("unrelated mz overwritten")
	}
	if e := f.c.uninstall(); e == nil {
		t.Fatal("unrelated mz removed")
	}
	b, _ := os.ReadFile(f.c.bin())
	if !bytes.Equal(b, unrelated) {
		t.Fatal("unrelated file changed")
	}
	os.Remove(f.c.bin())
	mustInstall(t, f)
	g, _ := f.c.current()
	unknown := filepath.Join(f.c.Root, g, "user-data")
	os.WriteFile(unknown, []byte("keep"), 0600)
	if e := f.c.uninstall(); e == nil {
		t.Fatal("unowned release content removed")
	}
	if _, e := os.Stat(unknown); e != nil {
		t.Fatal("unowned data lost")
	}
	if _, e := os.Lstat(f.c.bin()); e != nil {
		t.Fatal("failed validation removed active link")
	}
}
func TestTamperSymlinkAndLockSafety(t *testing.T) {
	f := newFixture(t, "linux-x86_64")
	mustInstall(t, f)
	g, _ := f.c.current()
	binaryPath := filepath.Join(f.c.Root, g, "bin/mz")
	os.WriteFile(binaryPath, []byte("modified"), 0755)
	if e := f.c.doctor(); e == nil {
		t.Fatal("tampering not detected")
	}
	if e := f.c.uninstall(); e == nil {
		t.Fatal("modified file removed")
	}
	other := newFixture(t, "linux-x86_64")
	lock, e := other.c.lock()
	if e != nil {
		t.Fatal(e)
	}
	if _, e := other.c.lock(); e == nil {
		t.Fatal("lock not exclusive")
	}
	lock.Close()
	outside := t.TempDir()
	linked := newFixture(t, "linux-x86_64")
	os.MkdirAll(filepath.Dir(linked.c.Root), 0700)
	os.Symlink(outside, linked.c.Root)
	if e := linked.c.install(""); e == nil {
		t.Fatal("symlink root accepted")
	}
}
func TestNativeRuntimeAndPATH(t *testing.T) {
	if runtime.GOOS != "linux" {
		t.Skip("Linux runtime test")
	}
	native, e := platform(runtime.GOOS, runtime.GOARCH)
	if e != nil {
		t.Skip(e)
	}
	p := os.Getenv("MOZHI_INSTALLER_TEST_MZ")
	if p == "" {
		p = "../target/release/mz"
	}
	b, e := os.ReadFile(p)
	if e != nil {
		t.Skip("build Mozhi release or set MOZHI_INSTALLER_TEST_MZ")
	}
	f := newFixture(t, native)
	f.data = archive(t, map[string][]byte{native + "/bin/mz": b, "common/LICENSE": []byte("MIT\n")}, nil)
	f.c.Verify = verifyRuntime
	mustInstall(t, f)
	if e := f.c.doctor(); e != nil {
		t.Fatal(e)
	}
	// Resolve through a child shell's PATH without invoking any downloaded shell.
	cmd := exec.Command("/usr/bin/env", "PATH="+f.c.BinDir, "mz", "--version")
	out, e := cmd.Output()
	if e != nil || !strings.Contains(string(out), "Mozhi 3.11.0") {
		t.Fatal("PATH execution", string(out), e)
	}
	if e := f.c.uninstall(); e != nil {
		t.Fatal(e)
	}
}

func TestUnownedStoreNotAdopted(t *testing.T) {
	f := newFixture(t, "linux-x86_64")
	os.MkdirAll(f.c.Root, 0700)
	p := filepath.Join(f.c.Root, "unrelated")
	os.WriteFile(p, []byte("private"), 0600)
	if e := f.c.install(""); e == nil {
		t.Fatal("unowned store adopted")
	}
	b, _ := os.ReadFile(p)
	if string(b) != "private" {
		t.Fatal("unrelated content changed")
	}
	i, _ := os.Stat(f.c.Root)
	if i.Mode().Perm() != 0700 {
		t.Fatal("unowned store permissions changed")
	}
}
func TestStagedRuntimeArtifact(t *testing.T) {
	p := os.Getenv("MOZHI_INSTALLER_TEST_ARCHIVE")
	if p == "" {
		t.Skip("set MOZHI_INSTALLER_TEST_ARCHIVE for production-layout artifact test")
	}
	target, e := platform(runtime.GOOS, runtime.GOARCH)
	if e != nil {
		t.Skip(e)
	}
	b, e := os.ReadFile(p)
	if e != nil {
		t.Fatal(e)
	}
	f := newFixture(t, target)
	f.data = b
	f.c.Verify = verifyRuntime
	mustInstall(t, f)
	if e = f.c.doctor(); e != nil {
		t.Fatal(e)
	}
	if e = f.c.uninstall(); e != nil {
		t.Fatal(e)
	}
}

func TestTLSAndRedirectPolicy(t *testing.T) {
	f := newFixture(t, "linux-x86_64")
	f.redirect = "/file-proxy"
	mustInstall(t, f)
	for _, u := range []string{"http://example.com/file", "https://example.com/file"} {
		f := newFixture(t, "linux-x86_64")
		f.redirect = u
		if e := f.c.install(""); e == nil {
			t.Fatal("unsafe redirect accepted")
		}
	}
	f = newFixture(t, "linux-x86_64")
	f.c.Client = http.DefaultClient
	if _, e := f.c.resolve(""); e == nil {
		t.Fatal("untrusted TLS certificate accepted")
	}
}
func TestExplicitDestinationsAndUserFallback(t *testing.T) {
	home := t.TempDir()
	t.Setenv("HOME", home)
	c, e := chooseConfig("linux-x86_64", "install", "", true)
	if e != nil || c.BinDir != filepath.Join(home, ".local/bin") {
		t.Fatal("user fallback", c, e)
	}
	p := filepath.Join(home, "custom")
	c, e = chooseConfig("linux-x86_64", "install", p, false)
	if e != nil || c.BinDir != filepath.Join(p, "bin") {
		t.Fatal("prefix destination", c, e)
	}
	if _, e = prefixConfig("../relative", "linux-x86_64"); e == nil {
		t.Fatal("relative prefix accepted")
	}
	f := newFixture(t, "linux-x86_64")
	os.MkdirAll(f.c.BinDir, 0700)
	os.Symlink("/unrelated-target", f.c.bin())
	if e = f.c.install(""); e == nil {
		t.Fatal("unrelated symlink replaced")
	}
	if target, e := os.Readlink(f.c.bin()); e != nil || target != "/unrelated-target" {
		t.Fatal("unrelated symlink modified")
	}
}

func TestActivatedSystemReadableModes(t *testing.T) {
	f := newFixture(t, "linux-x86_64")
	mustInstall(t, f)
	g, _ := f.c.current()
	for _, p := range []string{f.c.Root, filepath.Join(f.c.Root, "releases"), filepath.Join(f.c.Root, g), filepath.Join(f.c.Root, g, "bin")} {
		i, e := os.Stat(p)
		if e != nil || i.Mode().Perm() != 0755 {
			t.Fatal("activated directory not traversable", p, e)
		}
	}
	for _, p := range []string{filepath.Join(f.c.Root, ".owner"), filepath.Join(f.c.Root, g, ".mz-receipt.json")} {
		i, e := os.Stat(p)
		if e != nil || i.Mode().Perm() != 0644 {
			t.Fatal("public receipt/owner unreadable", p, e)
		}
	}
}
