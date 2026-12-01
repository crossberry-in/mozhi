//go:build website

package main

import (
	"crypto/rand"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"runtime"
	"syscall"
)

const legacyOwner = "mozhi-website-installer-v1"
const legacyLicense = "8015faa96f4668fcaeb70be04f853fab71999b804f6c7edb0ae5d859b03d7216"

var legacyGeneration = regexp.MustCompile(`^releases/3\.10\.0\.[A-Za-z0-9]{8}$`)

// These are the actual official 3.10 interpreter hashes used by the old website.
var legacyDigests = map[string]string{
	"linux-x86_64":  "caf0da617fb956f761457bb847a120197f648253e51c51e735d3191dc256b6ca",
	"linux-aarch64": "8ea049fb90cf8d7f02e8a17427830c1639262e4c7a7607aa27cb6a4c1505945b",
}

func (c *config) legacyRoot() string { return filepath.Join(filepath.Dir(c.Root), "mozhi-website") }
func (c *config) legacyLink() string { return filepath.Join(c.legacyRoot(), "current", "mz") }

// Inspection never creates directories, follows redirected ancestors or executes
// the candidate. The legacy lock uses the exact mkdir protocol of installer v1.
func inspectDirs(p string) error {
	for cur := p; cur != "/"; cur = filepath.Dir(cur) {
		info, e := os.Lstat(cur)
		if e != nil {
			return e
		}
		st, ok := info.Sys().(*syscall.Stat_t)
		if !ok || !info.IsDir() || info.Mode()&os.ModeSymlink != 0 || int(st.Uid) != os.Geteuid() && st.Uid != 0 || info.Mode().Perm()&0022 != 0 && info.Mode()&os.ModeSticky == 0 {
			return errors.New("unprotected or redirected installation directory")
		}
	}
	return nil
}
func checkedFile(p string, limit int64) ([]byte, error) {
	info, e := os.Lstat(p)
	if e != nil {
		return nil, e
	}
	st, ok := info.Sys().(*syscall.Stat_t)
	if !ok || !info.Mode().IsRegular() || st.Nlink != 1 || int(st.Uid) != os.Geteuid() || info.Mode().Perm()&0022 != 0 || info.Size() > limit {
		return nil, errors.New("unsafe installation file ownership, permissions, size or hardlink")
	}
	f, e := os.Open(p)
	if e != nil {
		return nil, e
	}
	defer f.Close()
	b, e := io.ReadAll(io.LimitReader(f, limit+1))
	if e != nil || int64(len(b)) > limit {
		return nil, errors.New("installation file read/size failure")
	}
	return b, nil
}
func (c *config) validateLegacy(l *legacyState) error {
	root := c.legacyRoot()
	link := l.Link
	if !filepath.IsAbs(link) {
		link = filepath.Join(c.BinDir, link)
	}
	if filepath.Clean(link) != c.legacyLink() {
		return errors.New("invalid legacy journal link target")
	}
	if e := inspectDirs(root); e != nil {
		return e
	}
	if e := inspectDirs(c.BinDir); e != nil {
		return e
	}
	owner, e := checkedFile(filepath.Join(root, ".owner"), 128)
	if e != nil || string(owner) != legacyOwner+"\n" {
		return errors.New("legacy ownership is not mozhi-website-installer-v1")
	}
	current, e := os.Readlink(filepath.Join(root, "current"))
	if e != nil || !legacyGeneration.MatchString(current) || current != l.Current {
		return errors.New("legacy current link missing, unsafe or changed")
	}
	dir := filepath.Join(root, current)
	if e = inspectDirs(dir); e != nil {
		return e
	}
	arch := "x86_64"
	if c.Target == "linux-aarch64" {
		arch = "arm64"
	}
	digest := legacyDigests[c.Target]
	if digest == "" {
		return errors.New("unsupported legacy architecture")
	}
	receipt, e := checkedFile(filepath.Join(dir, "receipt"), 512)
	want := legacyOwner + "\n3.10.0\n" + arch + "\n" + digest + "\n"
	if e != nil || string(receipt) != want {
		return errors.New("legacy receipt version/architecture/SHA256 mismatch")
	}
	binary, e := checkedFile(filepath.Join(dir, "mz"), 16<<20)
	if e != nil || sum(binary) != digest {
		return errors.New("legacy binary SHA256 integrity verification failed; nothing executed or changed")
	}
	if e = machine(binary, c.Target); e != nil {
		return e
	}
	terms, e := checkedFile(filepath.Join(dir, "LICENSE"), 4096)
	if e != nil || sum(terms) != legacyLicense {
		return errors.New("legacy release terms integrity mismatch")
	}
	entries, e := os.ReadDir(dir)
	if e != nil || len(entries) != 3 {
		return errors.New("unknown legacy release content; refusing migration")
	}
	return nil
}
func (c *config) priorBin() (bool, *legacyState, error) {
	raw, e := os.Readlink(c.bin())
	if os.IsNotExist(e) {
		return false, nil, nil
	}
	if e != nil {
		return false, nil, errors.New("refusing unrelated mz file; expected a verified managed symlink")
	}
	if raw == c.linkTarget() {
		return true, nil, nil
	}
	// A relative symlink is accepted only if its lexical target is the exact
	// managed legacy path; no EvalSymlinks-based adoption of arbitrary binaries.
	resolved := raw
	if !filepath.IsAbs(resolved) {
		resolved = filepath.Join(c.BinDir, resolved)
	}
	info, err := os.Lstat(c.bin())
	if err != nil {
		return false, nil, err
	}
	st, ok := info.Sys().(*syscall.Stat_t)
	if !ok || int(st.Uid) != os.Geteuid() {
		return false, nil, errors.New("legacy mz symlink owner mismatch")
	}
	if filepath.Clean(resolved) != c.legacyLink() {
		return false, nil, errors.New("refusing to overwrite unrelated mz symlink")
	}
	current, e := os.Readlink(filepath.Join(c.legacyRoot(), "current"))
	if e != nil {
		return false, nil, e
	}
	l := &legacyState{Link: raw, Current: current}
	if e = c.validateLegacy(l); e != nil {
		return false, nil, e
	}
	return false, l, nil
}
func (c *config) holdLegacy(l *legacyState) (func(), error) {
	if l == nil {
		return func() {}, nil
	}
	lock := filepath.Join(c.legacyRoot(), ".lock")
	if e := os.Mkdir(lock, 0700); e != nil {
		return nil, errors.New("legacy installer is locked; no files changed (inspect stale locks manually)")
	}
	var token [16]byte
	if _, e := rand.Read(token[:]); e != nil {
		os.Remove(lock)
		return nil, e
	}
	l.LockID = hex.EncodeToString(token[:])
	marker := filepath.Join(lock, "binary-migration")
	if e := os.WriteFile(marker, []byte(l.LockID), 0600); e != nil {
		os.Remove(lock)
		return nil, e
	}
	done := func() {
		// A failed rollback must retain the lock token needed by the journal on retry.
		if _, e := os.Lstat(filepath.Join(c.Root, ".transaction.json")); !os.IsNotExist(e) {
			return
		}
		if e := c.finishLegacy(l); e != nil {
			fmt.Fprintln(os.Stderr, "Warning: legacy lock retained:", e)
		}
	}
	if e := c.validateLegacy(l); e != nil {
		done()
		return nil, e
	}
	return done, nil
}
func (c *config) finishLegacy(l *legacyState) error {
	if l == nil {
		return nil
	}
	if len(l.LockID) != 32 {
		return errors.New("invalid migration lock identity")
	}
	lock := filepath.Join(c.legacyRoot(), ".lock")
	if _, e := os.Lstat(lock); os.IsNotExist(e) {
		return nil
	}
	if e := inspectDirs(lock); e != nil {
		return e
	}
	marker := filepath.Join(lock, "binary-migration")
	b, e := checkedFile(marker, 128)
	if e != nil || string(b) != l.LockID {
		return errors.New("legacy migration lock ownership changed")
	}
	if e = os.Remove(marker); e != nil {
		return e
	}
	return os.Remove(lock)
}
func (c *config) replaceBin(from, to string) error {
	if e := inspectDirs(c.BinDir); e != nil {
		return e
	}
	raw, e := os.Readlink(c.bin())
	if e != nil || raw != from {
		return errors.New("mz changed during migration; unrelated destination preserved")
	}
	f, e := os.CreateTemp(c.BinDir, ".mz-switch-*")
	if e != nil {
		return e
	}
	tmp := f.Name()
	f.Close()
	os.Remove(tmp)
	defer os.Remove(tmp)
	if e = os.Symlink(to, tmp); e != nil {
		return e
	}
	raw, e = os.Readlink(c.bin())
	if e != nil || raw != from {
		return errors.New("mz changed before atomic switch; nothing overwritten")
	}
	if e = os.Rename(tmp, c.bin()); e != nil {
		return e
	}
	return syncDir(c.BinDir)
}
func (c *config) checkLegacyLock(l *legacyState) error {
	if len(l.LockID) != 32 {
		return errors.New("invalid legacy migration lock identity")
	}
	lock := filepath.Join(c.legacyRoot(), ".lock")
	if e := inspectDirs(lock); e != nil {
		return e
	}
	b, e := checkedFile(filepath.Join(lock, "binary-migration"), 128)
	if e != nil || string(b) != l.LockID {
		return errors.New("migration lock is not owned by this transaction")
	}
	return nil
}
func (c *config) activateLegacy(l *legacyState) error {
	if e := c.checkLegacyLock(l); e != nil {
		return e
	}
	if e := c.validateLegacy(l); e != nil {
		return e
	}
	return c.replaceBin(l.Link, c.linkTarget())
}
func (c *config) restoreLegacy(l *legacyState) error {
	if e := c.checkLegacyLock(l); e != nil {
		return e
	}
	if e := c.validateLegacy(l); e != nil {
		return e
	}
	raw, e := os.Readlink(c.bin())
	if e != nil {
		return errors.New("cannot safely restore migration symlink")
	}
	if raw == l.Link {
		return nil
	}
	if raw != c.linkTarget() {
		return errors.New("refusing rollback over an unrelated mz symlink")
	}
	return c.replaceBin(c.linkTarget(), l.Link)
}
func (c *config) statusFields(state, kind, version, binary, owner, integrity, runtimeStatus, update string) {
	fmt.Printf("Installation state: %s\nInstallation type: %s\nRelease version: %s\nVersion: %s\nArchitecture: %s\nBinary location: %s\nBinary path: %s\nOwnership: %s\nIntegrity status: %s\nIntegrity verification: %s\nRuntime verification status: %s\nUpdate availability: %s\n", state, kind, version, version, c.Target, binary, binary, owner, integrity, integrity, runtimeStatus, update)
}
func (c *config) reportStatus() error {
	owned, legacy, e := c.priorBin()
	if e != nil {
		c.statusFields("Damaged or unrelated", "Unrecognized or damaged", "Unknown", c.bin(), "Not verified", "FAILED", "Not run (integrity/ownership not verified)", "Blocked")
		return e
	}
	if _, e = os.Lstat(filepath.Join(c.Root, ".transaction.json")); !os.IsNotExist(e) {
		c.statusFields("Interrupted transaction", "Recovery required", languageVersion, c.bin(), "Not confirmed", "Not confirmed", "Not run (pending transaction)", "Retry install to recover without deleting user data")
		return errors.New("interrupted transaction; retry install to recover")
	}
	if legacy != nil {
		c.statusFields("Legacy active; native not installed", "Legacy website installer v1", "3.10.0", filepath.Join(c.legacyRoot(), legacy.Current, "mz"), legacyOwner+" (verified)", "SHA256 verified", "Not executed (legacy status is integrity-only)", languageVersion+" experimental native via migration (different language profile)")
		return nil
	}
	if !owned {
		state := "Not installed"
		kind := "None active"
		var err error
		if _, e = os.Lstat(c.Root); !os.IsNotExist(e) {
			state = "Incomplete; no active native installation"
			kind = "Inactive store metadata"
			err = errors.New("no active native installation; retry install (legacy files are preserved)")
		}
		c.statusFields(state, kind, "Not installed", c.bin(), "No active release", "Not applicable", "Not run (no active binary)", languageVersion+" available for installation")
		return err
	}
	fail := func(integrity string, err error) error {
		c.statusFields("Verification failed", "Native binary installer", languageVersion, c.bin(), "Not fully verified", integrity, "Not run (integrity/ownership not verified)", "Blocked")
		return err
	}
	if e = inspectDirs(c.Root); e != nil {
		return fail("FAILED", e)
	}
	marker, e := checkedFile(filepath.Join(c.Root, ".owner"), 128)
	if e != nil || string(marker) != "admin/mz-installer schema 1\n" {
		return fail("FAILED", errors.New("native ownership marker verification failed"))
	}
	g, e := c.current()
	if e != nil || g == "" {
		return fail("FAILED", errors.New("no valid current release"))
	}
	r, e := c.receipt(g)
	if e != nil {
		return fail("FAILED", e)
	}
	layout := "original layout"
	availability := "Installer layout upgrade to " + installerVersion + " available; runtime remains " + languageVersion
	if r.Files["bin/mz-runtime"] != "" {
		layout = "compiled dispatcher"
		availability = "Installer " + installerVersion + " available; runtime remains " + languageVersion
		if len(c.Launcher) > 0 && r.Files["bin/mz"] == sum(c.Launcher) {
			availability = "None newer approved; already-current updates are idempotent"
		}
	}
	runtimeStatus := "Passed (version and program)"
	e = c.verify(c.bin(), languageVersion)
	state := "Installed and verified"
	if e != nil {
		state = "Runtime verification failed"
		runtimeStatus = "FAILED: " + e.Error()
	}
	c.statusFields(state, "Native binary installer ("+layout+")", r.Version, c.bin(), "admin/mz-installer schema 1 (verified)", "SHA256 verified", runtimeStatus, availability)
	return e
}
func readSelf() ([]byte, error) {
	f, e := os.Open("/proc/self/exe")
	if e != nil {
		return nil, e
	}
	defer f.Close()
	b, e := io.ReadAll(io.LimitReader(f, 16<<20+1))
	if e != nil || len(b) > 16<<20 {
		return nil, errors.New("cannot read bounded running installer")
	}
	return b, nil
}
func (c *config) prepareLauncher(stage string, files map[string]string) error {
	if len(c.Launcher) == 0 {
		return nil
	} // older NXC format / unit fixture, not CLI override
	if e := machine(c.Launcher, c.Target); e != nil {
		return e
	}
	bin := filepath.Join(stage, "bin")
	if e := os.Rename(filepath.Join(bin, "mz"), filepath.Join(bin, "mz-runtime")); e != nil {
		return e
	}
	files["bin/mz-runtime"] = files["bin/mz"]
	files["bin/mz"] = sum(c.Launcher)
	f, e := os.OpenFile(filepath.Join(bin, "mz"), os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0755)
	if e != nil {
		return e
	}
	_, e = f.Write(c.Launcher)
	if e == nil {
		e = f.Sync()
	}
	ce := f.Close()
	if e != nil {
		return e
	}
	return ce
}

// The compiled dispatcher adds mz update without changing one runtime byte.
// Every ordinary argument goes directly to the original native runtime, not a
// shell or replacement engine. Both executables must pass receipt SHA256 first.
func dispatchRuntime() error {
	exe, e := os.Executable()
	if e != nil {
		return e
	}
	base := filepath.Dir(filepath.Dir(exe))
	root := filepath.Dir(filepath.Dir(base))
	g := "releases/" + filepath.Base(base)
	target, e := platform("linux", runtime.GOARCH)
	if e != nil {
		return e
	}
	if e = inspectDirs(base); e != nil {
		return e
	}
	marker, e := checkedFile(filepath.Join(root, ".owner"), 128)
	if e != nil || string(marker) != "admin/mz-installer schema 1\n" {
		return errors.New("dispatcher store ownership not verified")
	}
	c := config{Root: root, Target: target}
	r, e := c.receipt(g)
	if e != nil {
		return e
	}
	for _, name := range []string{"bin/mz", "bin/mz-runtime"} {
		if _, ok := r.Files[name]; !ok {
			return errors.New("dispatcher receipt is incomplete")
		}
	}
	args := append([]string{"mz"}, os.Args[1:]...)
	path := filepath.Join(base, "bin", "mz-runtime")
	if len(os.Args) > 1 && os.Args[1] == "update" {
		if len(os.Args) != 2 {
			return errors.New("usage: mz update")
		}
		expected, e := userConfig(target)
		if e != nil {
			return e
		}
		if expected.Root != root {
			return errors.New("updater must use its user-managed installation")
		}
		path = exe
		args = []string{"mz-installer", "update"}
	}
	return syscall.Exec(path, args, os.Environ())
}
