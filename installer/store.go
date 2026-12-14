package main

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io/fs"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strings"
	"syscall"
	"time"
)

type config struct {
	Context              context.Context // website operation cancellation; nil preserves historical behavior
	Registry             string
	Client               *http.Client
	Root, BinDir, Target string
	Verify               func(string) error // injected only by tests; not exposed by CLI/env
	Launcher             []byte             // website build only: exact running installer for the compiled mz dispatcher
	Progress             func(string)        // optional user-facing installer progress, never used for decisions
}
type receipt struct {
	Installer     string            `json:"installer"`
	Version       string            `json:"version"`
	ArchiveSHA256 string            `json:"archive_sha256"`
	Files         map[string]string `json:"files"`
}
type transaction struct {
	Old        string       `json:"old"`
	New        string       `json:"new"`
	CreatedBin bool         `json:"created_bin"`
	Legacy     *legacyState `json:"legacy,omitempty"`
	CleanNew   bool         `json:"clean_new,omitempty"`
}

type legacyState struct {
	Link    string `json:"link"`
	Current string `json:"current"`
	LockID  string `json:"lock_id"`
}

var generationPattern = regexp.MustCompile(`^` + regexp.QuoteMeta(languageVersion) + `-[a-f0-9]{16}-[A-Za-z0-9]+$`)

func validGeneration(g string) bool {
	return strings.HasPrefix(g, "releases/") && generationPattern.MatchString(strings.TrimPrefix(g, "releases/"))
}
func noLinkDir(p string) error {
	info, e := os.Lstat(p)
	if e != nil {
		return e
	}
	if !info.IsDir() || info.Mode()&os.ModeSymlink != 0 || info.Mode().Perm()&0022 != 0 {
		return errors.New("installation directory is not a protected real directory")
	}
	st, ok := info.Sys().(*syscall.Stat_t)
	if !ok || int(st.Uid) != os.Geteuid() && st.Uid != 0 {
		return errors.New("installation directory has a different owner")
	}
	return nil
}
func secureDir(p string) error {
	// Validate existing ancestors against symlink redirection. /bin is canonicalized
	// separately because Linux commonly makes /bin a symlink to /usr/bin.
	if !filepath.IsAbs(p) || filepath.Clean(p) != p {
		return errors.New("installation path must be absolute and clean")
	}
	for cur := p; cur != "/"; cur = filepath.Dir(cur) {
		i, e := os.Lstat(cur)
		if os.IsNotExist(e) {
			continue
		}
		if e != nil {
			return errors.New("cannot inspect installation path")
		}
		if !i.IsDir() || i.Mode()&os.ModeSymlink != 0 {
			return errors.New("installation ancestor is not a real directory")
		}
		st, ok := i.Sys().(*syscall.Stat_t)
		if !ok {
			return errors.New("cannot inspect installation owner")
		}
		if int(st.Uid) != 0 && int(st.Uid) != os.Geteuid() {
			return errors.New("untrusted installation ancestor")
		}
		if i.Mode().Perm()&0022 != 0 && i.Mode()&os.ModeSticky == 0 {
			return errors.New("writable installation ancestor")
		}
	}
	if e := os.MkdirAll(p, 0700); e != nil {
		return errors.New("cannot create installation directory")
	}
	return noLinkDir(p)
}
func syncDir(p string) error {
	f, e := os.Open(p)
	if e != nil {
		return e
	}
	defer f.Close()
	return f.Sync()
}
func atomicJSON(p string, v any) error {
	b, e := json.Marshal(v)
	if e != nil {
		return e
	}
	f, e := os.CreateTemp(filepath.Dir(p), ".metadata-*")
	if e != nil {
		return e
	}
	tmp := f.Name()
	defer os.Remove(tmp)
	if _, e = f.Write(b); e == nil {
		e = f.Sync()
	}
	ce := f.Close()
	if e == nil {
		e = ce
	}
	if e != nil {
		return e
	}
	if e = os.Rename(tmp, p); e != nil {
		return e
	}
	return syncDir(filepath.Dir(p))
}
func (c *config) bin() string        { return filepath.Join(c.BinDir, "mz") }
func (c *config) linkTarget() string { return filepath.Join(c.Root, "current", "bin", "mz") }
func (c *config) ownedBin() (bool, error) {
	i, e := os.Lstat(c.bin())
	if os.IsNotExist(e) {
		return false, nil
	}
	if e != nil {
		return false, errors.New("cannot inspect mz destination")
	}
	if i.Mode()&os.ModeSymlink == 0 {
		return false, errors.New("refusing to overwrite unrelated mz executable")
	}
	target, e := os.Readlink(c.bin())
	if e != nil || target != c.linkTarget() {
		return false, errors.New("refusing to overwrite unrelated mz symlink")
	}
	return true, nil
}
func (c *config) lock() (*os.File, error) {
	if e := secureDir(c.Root); e != nil {
		return nil, e
	}
	fd, e := syscall.Open(filepath.Join(c.Root, ".lock"), syscall.O_CREAT|syscall.O_RDWR|syscall.O_NOFOLLOW|syscall.O_CLOEXEC, 0600)
	if e != nil {
		return nil, errors.New("cannot open installation lock")
	}
	f := os.NewFile(uintptr(fd), ".lock")
	i, e := f.Stat()
	if e != nil || !i.Mode().IsRegular() {
		f.Close()
		return nil, errors.New("invalid installation lock")
	}
	if e = syscall.Flock(fd, syscall.LOCK_EX|syscall.LOCK_NB); e != nil {
		f.Close()
		return nil, errors.New("another installation operation is in progress")
	}

	owner := filepath.Join(c.Root, ".owner")
	if info, e := os.Lstat(owner); os.IsNotExist(e) {
		entries, err := os.ReadDir(c.Root)
		if err != nil {
			f.Close()
			return nil, err
		}
		for _, entry := range entries {
			if entry.Name() != ".lock" {
				f.Close()
				return nil, errors.New("refusing to adopt a nonempty unowned installation directory")
			}
		}
		marker, err := os.OpenFile(owner, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0644)
		if err != nil {
			f.Close()
			return nil, err
		}
		if err = marker.Chmod(0644); err != nil {
			marker.Close()
			f.Close()
			return nil, err
		}
		_, err = marker.WriteString("admin/mz-installer schema 1\n")
		if err == nil {
			err = marker.Sync()
		}
		ce := marker.Close()
		if err != nil || ce != nil {
			f.Close()
			return nil, errors.New("cannot persist ownership marker")
		}
		if err = syncDir(c.Root); err != nil {
			f.Close()
			return nil, err
		}
	} else {
		if e != nil || !info.Mode().IsRegular() || info.Size() != int64(len("admin/mz-installer schema 1\n")) {
			f.Close()
			return nil, errors.New("invalid installation ownership marker")
		}
		b, err := os.ReadFile(owner)
		if err != nil || string(b) != "admin/mz-installer schema 1\n" {
			f.Close()
			return nil, errors.New("invalid installation ownership marker")
		}
	}
	return f, nil
}
func (c *config) current() (string, error) {
	p := filepath.Join(c.Root, "current")
	g, e := os.Readlink(p)
	if os.IsNotExist(e) {
		return "", nil
	}
	if e != nil || !validGeneration(g) {
		return "", errors.New("invalid current installation link")
	}
	return g, nil
}
func (c *config) receipt(g string) (receipt, error) {
	var r receipt
	if !validGeneration(g) {
		return r, errors.New("invalid generation")
	}
	base := filepath.Join(c.Root, filepath.FromSlash(g))
	if e := noLinkDir(base); e != nil {
		return r, errors.New("unsafe release directory")
	}
	p := filepath.Join(base, ".mz-receipt.json")
	i, e := os.Lstat(p)
	if e != nil || !i.Mode().IsRegular() || i.Size() > maxMetadata {
		return r, errors.New("installation receipt missing/invalid")
	}
	b, e := os.ReadFile(p)
	if e != nil {
		return r, e
	}
	if e = decodeJSON(b, &r); e != nil {
		return r, e
	}
	if r.Installer != "admin/mz-installer" || r.Version != languageVersion || !digestPattern.MatchString(r.ArchiveSHA256) || len(r.Files) == 0 || len(r.Files) > 128 {
		return r, errors.New("invalid installation receipt")
	}
	expected := map[string]bool{".mz-receipt.json": true}
	for name, digest := range r.Files {
		if !validPath(name) || strings.HasPrefix(name, ".") || !digestPattern.MatchString(digest) {
			return r, errors.New("unsafe receipt path")
		}
		expected[name] = true
	}
	if !expected["bin/mz"] {
		return r, errors.New("receipt has no executable")
	}
	e = filepath.WalkDir(base, func(p string, d fs.DirEntry, e error) error {
		if e != nil {
			return e
		}
		if p == base {
			return nil
		}
		rel, _ := filepath.Rel(base, p)
		rel = filepath.ToSlash(rel)
		if d.Type()&os.ModeSymlink != 0 {
			return errors.New("unexpected symlink in release")
		}
		if d.IsDir() {
			for f := range expected {
				if strings.HasPrefix(f, rel+"/") {
					return nil
				}
			}
			return errors.New("unowned directory in release")
		}
		if !expected[rel] || !d.Type().IsRegular() {
			return errors.New("unowned file in release")
		}
		info, e := d.Info()
		if e != nil || info.Size() > maxExpanded {
			return errors.New("invalid installed file")
		}
		if rel != ".mz-receipt.json" {
			b, e := os.ReadFile(p)
			if e != nil || sum(b) != r.Files[rel] {
				return errors.New("installed file checksum mismatch; refusing destructive operation")
			}
		}
		delete(expected, rel)
		return nil
	})
	if e != nil || len(expected) != 0 {
		return r, errors.New("release ownership/content verification failed")
	}
	return r, nil
}
func (c *config) swapCurrent(g string) error {
	p := filepath.Join(c.Root, "current")
	if g == "" {
		e := os.Remove(p)
		if os.IsNotExist(e) {
			return nil
		}
		if e != nil {
			return e
		}
		return syncDir(c.Root)
	}
	if !validGeneration(g) {
		return errors.New("invalid release link")
	}
	f, e := os.CreateTemp(c.Root, ".link-*")
	if e != nil {
		return e
	}
	tmp := f.Name()
	f.Close()
	os.Remove(tmp)
	defer os.Remove(tmp)
	if e = os.Symlink(g, tmp); e != nil {
		return e
	}
	if e = os.Rename(tmp, p); e != nil {
		return e
	}
	return syncDir(c.Root)
}
func (c *config) recover() error {
	p := filepath.Join(c.Root, ".transaction.json")
	info, e := os.Lstat(p)
	if os.IsNotExist(e) {
		return nil
	}
	if e != nil || !info.Mode().IsRegular() || info.Size() > maxMetadata {
		return errors.New("invalid recovery journal")
	}
	b, e := os.ReadFile(p)
	if e != nil {
		return e
	}
	var t transaction
	if e = decodeJSON(b, &t); e != nil || !validGeneration(t.New) || (t.Old != "" && !validGeneration(t.Old)) || t.New == t.Old || (t.Legacy != nil && t.CreatedBin) {
		return errors.New("invalid recovery transaction")
	}
	cur, e := c.current()
	if e != nil {
		return e
	}
	if cur != t.New && cur != t.Old {
		return errors.New("current installation changed during transaction")
	}
	if t.Legacy != nil {
		if e = c.restoreLegacy(t.Legacy); e != nil {
			return e
		}
	}
	if t.CreatedBin {
		owned, e := c.ownedBin()
		if e != nil {
			return e
		}
		if owned {
			if e = os.Remove(c.bin()); e != nil {
				return e
			}
			if e = syncDir(c.BinDir); e != nil {
				return e
			}
		}
	}
	if e = c.swapCurrent(t.Old); e != nil {
		return e
	}
	if t.CleanNew {
		candidate := filepath.Join(c.Root, t.New)
		if _, err := os.Lstat(candidate); !os.IsNotExist(err) {
			if _, err = c.receipt(t.New); err != nil {
				return err
			}
			if err = os.RemoveAll(candidate); err != nil {
				return err
			}
			if err = syncDir(filepath.Dir(candidate)); err != nil {
				return err
			}
		}
	}
	if e = os.Remove(p); e != nil {
		return e
	}
	if e = syncDir(c.Root); e != nil {
		return e
	}
	return c.finishLegacy(t.Legacy)
}

type boundedOutput struct{ bytes.Buffer }

func (b *boundedOutput) Write(p []byte) (int, error) {
	if b.Len()+len(p) > 65536 {
		return 0, errors.New("verification output too large")
	}
	return b.Buffer.Write(p)
}

// Accept documented product version forms, not arbitrary substrings or banners.
var runtimeVersionLine = regexp.MustCompile(`(?i)^mozhi(?: native)?(?: version)?[ \t]+v?([0-9]+\.[0-9]+\.[0-9]+)(?:[ \t]+\([^()\r\n]*\))?$`)

func parseRuntimeVersion(output string) string {
	m := runtimeVersionLine.FindStringSubmatch(strings.TrimSpace(output))
	if len(m) != 2 {
		return ""
	}
	return m[1]
}
func (c *config) operationContext() context.Context {
	if c.Context != nil {
		return c.Context
	}
	return context.Background()
}
func (c *config) verify(p, expected string) error {
	if c.Verify != nil {
		return c.Verify(p)
	} // test injection / historical installer
	return verifyRuntimeContext(c.operationContext(), p, expected)
}
func verifyRuntime(p string) error { return verifyRuntimeVersion(p, languageVersion) }
func verifyRuntimeVersion(p, expected string) error {
	return verifyRuntimeContext(context.Background(), p, expected)
}
func verifyRuntimeContext(parent context.Context, p, expected string) error {
	run := func(args ...string) ([]byte, []byte, error) {
		ctx, cancel := context.WithTimeout(parent, 10*time.Second)
		defer cancel()
		cmd := exec.CommandContext(ctx, p, args...)
		cmd.Env = []string{"PATH=/usr/bin:/bin", "LANG=C.UTF-8"}
		var out, stderr boundedOutput
		cmd.Stdout = &out
		cmd.Stderr = &stderr
		e := cmd.Run()
		if ctx.Err() != nil {
			e = ctx.Err()
		}
		return out.Bytes(), stderr.Bytes(), e
	}
	b, stderr, e := run("--version")
	actual := parseRuntimeVersion(string(b))
	// Some command-line runtimes legitimately write --version to stderr only.
	if strings.TrimSpace(string(b)) == "" {
		actual = parseRuntimeVersion(string(stderr))
	}
	if e != nil || actual != expected {
		return fmt.Errorf("runtime version verification failed: expected Mozhi %s; actual version %q; stdout=%q; stderr=%q; execution error=%v", expected, actual, b, stderr, e)
	}
	f, e := os.CreateTemp("", "mozhi-installer-verify-*.mz")
	if e != nil {
		return errors.New("cannot create runtime verification input")
	}
	defer os.Remove(f.Name())
	_, e = f.WriteString("echo(\"Mozhi installer verification\") echo(6*7)")
	ce := f.Close()
	if e != nil || ce != nil {
		return errors.New("cannot write verification input")
	}
	b, stderr, e = run("run", f.Name())
	if e != nil || string(b) != "Mozhi installer verification\n42\n" {
		return fmt.Errorf("runtime program verification failed: stdout=%q; stderr=%q; execution error=%v", b, stderr, e)
	}
	return nil
}
func (c *config) install(version string) error {
	// Nothing executable is unpacked or run until the NXC artifact SHA256 matches.
	c.progress("Resolve pinned release")
	v, e := c.resolve(version)
	if e != nil {
		return e
	}
	if e = c.operationContext().Err(); e != nil {
		return e
	}
	c.progress("Download official archive")
	data, e := downloadWithSpinner(c, v)
	if e != nil {
		return e
	}
	c.progress("Verify checksum and payload")
	cleanup, e := c.preflight(data, v)
	if e != nil {
		return e
	}
	defer cleanup()
	if e = c.operationContext().Err(); e != nil {
		return e
	}
	_, ownerBefore := os.Lstat(filepath.Join(c.Root, ".owner"))
	lock, e := c.lock()
	if e != nil {
		return e
	}
	defer lock.Close()
	// Under the lock, remove only our empty metadata after an ordinary failure.
	if websiteTransaction && os.IsNotExist(ownerBefore) {
		defer c.cleanupEmptyStore()
	}
	if e = c.recover(); e != nil {
		return e
	}
	if e = secureDir(c.BinDir); e != nil {
		return e
	}
	owned, legacy, e := c.priorBin()
	if e != nil {
		return e
	}
	releaseLegacy, e := c.holdLegacy(legacy)
	if e != nil {
		return e
	}
	defer releaseLegacy()
	old, e := c.current()
	if e != nil {
		return e
	}
	if old != "" {
		prior, err := c.receipt(old)
		if err != nil {
			return err
		}
		if owned && len(c.Launcher) > 0 && prior.Files["bin/mz"] == sum(c.Launcher) && prior.Files["bin/mz-runtime"] != "" && prior.ArchiveSHA256 == v.SHA256 {
			if e = c.verify(c.bin(), languageVersion); e != nil {
				return e
			}
			fmt.Println("Already up to date; verified installation retained without replacing links or creating a release")
			return nil
		}
	} else if owned {
		return errors.New("orphaned mz link; doctor required")
	}
	releases := filepath.Join(c.Root, "releases")
	c.progress("Stage and test runtime")
	if e = secureDir(releases); e != nil {
		return e
	}
	stage, e := os.MkdirTemp(releases, languageVersion+"-"+v.SHA256[:16]+"-")
	if e != nil {
		return e
	}
	// Newly created, never activated stage is ours even if unpack/verification fails.
	keep := false
	defer func() {
		if !keep {
			os.RemoveAll(stage)
		}
	}()
	files, e := unpack(data, c.Target, stage)
	if e != nil {
		return e
	}
	if e = c.prepareLauncher(stage, files); e != nil {
		return e
	}
	r := receipt{Installer: "admin/mz-installer", Version: languageVersion, ArchiveSHA256: v.SHA256, Files: files}
	if e = atomicJSON(filepath.Join(stage, ".mz-receipt.json"), r); e != nil {
		return e
	}
	// Receipts contain hashes, not credentials; ordinary users can run doctor
	// for a root-owned system installation. Journals and locks stay private.
	rp := filepath.Join(stage, ".mz-receipt.json")
	if e = os.Chmod(rp, 0644); e != nil {
		return e
	}
	rf, e := os.Open(rp)
	if e != nil {
		return e
	}
	e = rf.Sync()
	rf.Close()
	if e != nil {
		return e
	}
	if !websiteTransaction {
		if e = c.verify(filepath.Join(stage, "bin", "mz"), v.Version); e != nil {
			return e
		}
	}
	g := "releases/" + filepath.Base(stage)
	if _, e = c.receipt(g); e != nil {
		return e
	}
	// Activated files must be traversable by ordinary users after a system install.
	if e = filepath.WalkDir(stage, func(p string, d fs.DirEntry, e error) error {
		if e != nil {
			return e
		}
		if d.IsDir() {
			if e := os.Chmod(p, 0755); e != nil {
				return e
			}
			return syncDir(p)
		}
		return nil
	}); e != nil {
		return e
	}
	if e = os.Chmod(releases, 0755); e != nil {
		return e
	}
	if e = os.Chmod(c.Root, 0755); e != nil {
		return e
	}
	if e = syncDir(releases); e != nil {
		return e
	}
	t := transaction{Old: old, New: g, CreatedBin: !owned && legacy == nil, Legacy: legacy, CleanNew: websiteTransaction}
	if e = atomicJSON(filepath.Join(c.Root, ".transaction.json"), t); e != nil {
		return e
	}
	keep = true // recovery may need this generation after a process/power interruption
	rollback := func(cause error) error {
		if e := c.recover(); e != nil {
			return fmt.Errorf("installation failed: %v; rollback incomplete: %w; retry the verified installer after inspection", cause, e)
		}
		return cause
	}
	if websiteTransaction {
		// The fully installed candidate has its receipt and recovery journal, but no
		// active link points to it. Verify it BEFORE committing either active link.
		if e = c.verify(filepath.Join(stage, "bin", "mz"), v.Version); e != nil {
			return rollback(fmt.Errorf("installed candidate verification failed (active installation unchanged): %w", e))
		}
		if _, e = c.receipt(g); e != nil {
			return rollback(e)
		}
	}
	if e = c.operationContext().Err(); e != nil {
		return rollback(e)
	}
	c.progress("Activate installation")
	if e = c.swapCurrent(g); e != nil {
		return rollback(e)
	}
	if !owned && legacy == nil {
		if e = os.Symlink(c.linkTarget(), c.bin()); e != nil {
			return rollback(errors.New("cannot create mz link"))
		}
		if e = syncDir(c.BinDir); e != nil {
			return rollback(e)
		}
	}
	if legacy != nil {
		if e = c.activateLegacy(legacy); e != nil {
			return rollback(e)
		}
	}
	if !websiteTransaction {
		if e = c.verify(c.bin(), languageVersion); e != nil {
			return rollback(fmt.Errorf("installed executable verification failed; previous installation restored: %w", e))
		}
	}
	if e = os.Remove(filepath.Join(c.Root, ".transaction.json")); e != nil {
		return rollback(e)
	}
	if e = syncDir(c.Root); e != nil {
		return e
	}
	c.progress("Complete")
	fmt.Printf("\n  ┌──────────────────────────────────────┐\n  │  ✨  Mozhi %s is ready!          │\n  └──────────────────────────────────────┘\n  Run your first program:  mz run hello.mz\n  Installed at: %s\n", languageVersion, c.bin())
	return nil
}
func (c *config) doctor() error {
	if e := noLinkDir(c.Root); e != nil {
		return errors.New("no protected managed installation found")
	}
	owner := filepath.Join(c.Root, ".owner")
	info, e := os.Lstat(owner)
	if e != nil || !info.Mode().IsRegular() || info.Size() != int64(len("admin/mz-installer schema 1\n")) {
		return errors.New("invalid installation ownership marker")
	}
	marker, e := os.ReadFile(owner)
	if e != nil || string(marker) != "admin/mz-installer schema 1\n" {
		return errors.New("invalid installation ownership marker")
	}
	if _, e := os.Lstat(filepath.Join(c.Root, ".transaction.json")); !os.IsNotExist(e) {
		return errors.New("interrupted transaction; retry install/uninstall to recover")
	}
	owned, e := c.ownedBin()
	if e != nil || !owned {
		return errors.New("mz link missing or not managed by this installer")
	}
	g, e := c.current()
	if e != nil || g == "" {
		return errors.New("no active managed release")
	}
	if _, e = c.receipt(g); e != nil {
		return e
	}
	if e = c.verify(c.bin(), languageVersion); e != nil {
		return e
	}
	fmt.Printf("OK: managed Mozhi %s at %s\n", languageVersion, c.bin())
	return nil
}
func (c *config) uninstall() error {
	if _, e := os.Lstat(c.Root); os.IsNotExist(e) {
		return nil
	}
	lock, e := c.lock()
	if e != nil {
		return e
	}
	defer lock.Close()
	if e = c.recover(); e != nil {
		return e
	}
	owned, e := c.ownedBin()
	if e != nil {
		return e
	}
	cur, e := c.current()
	if e != nil {
		return e
	}
	entries, e := os.ReadDir(filepath.Join(c.Root, "releases"))
	if os.IsNotExist(e) && cur == "" && !owned {
		return nil
	}
	if e != nil {
		return e
	}
	// Validate every deletion BEFORE removing the first link/file. Unknown or
	// modified data blocks uninstall; never recursively delete an arbitrary prefix.
	for _, entry := range entries {
		if !entry.IsDir() || !generationPattern.MatchString(entry.Name()) {
			return errors.New("unowned release content; refusing uninstall")
		}
		if _, e = c.receipt("releases/" + entry.Name()); e != nil {
			return e
		}
	}
	if owned {
		if e = os.Remove(c.bin()); e != nil {
			return e
		}
		if e = syncDir(c.BinDir); e != nil {
			return e
		}
	}
	if e = c.swapCurrent(""); e != nil {
		return e
	}
	for _, entry := range entries {
		if e = os.RemoveAll(filepath.Join(c.Root, "releases", entry.Name())); e != nil {
			return e
		}
	}
	// Retain root/.lock: unlinking an active flock inode would break serialization.
	if e = syncDir(c.Root); e != nil {
		return e
	}
	fmt.Println("Removed managed Mozhi files; unrelated files preserved")
	return nil
}
