//go:build website

package main

import (
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func legacyFixture(t *testing.T, c *config, relative bool) *legacyState {
	t.Helper()
	dir := filepath.Join(c.legacyRoot(), "releases", "3.10.0.Abc12345")
	must(t, os.MkdirAll(dir, 0700))
	must(t, os.MkdirAll(c.BinDir, 0700))
	old := legacyDigests[c.Target]
	binary := fakeELF(c.Target)
	legacyDigests[c.Target] = sum(binary)
	t.Cleanup(func() { legacyDigests[c.Target] = old })
	arch := "x86_64"
	if c.Target == "linux-aarch64" {
		arch = "arm64"
	}
	terms, e := os.ReadFile("../LICENSE")
	must(t, e)
	for name, data := range map[string][]byte{"mz": binary, "LICENSE": terms, "receipt": []byte(legacyOwner + "\n3.10.0\n" + arch + "\n" + sum(binary) + "\n")} {
		must(t, os.WriteFile(filepath.Join(dir, name), data, 0600))
	}
	must(t, os.WriteFile(filepath.Join(c.legacyRoot(), ".owner"), []byte(legacyOwner+"\n"), 0600))
	must(t, os.Symlink("releases/3.10.0.Abc12345", filepath.Join(c.legacyRoot(), "current")))
	link := c.legacyLink()
	if relative {
		link, e = filepath.Rel(c.BinDir, link)
		must(t, e)
	}
	must(t, os.Symlink(link, c.bin()))
	return &legacyState{Link: link, Current: "releases/3.10.0.Abc12345"}
}
func TestLegacyMigrationBothFormatsAndTargets(t *testing.T) {
	for _, target := range []string{"linux-x86_64", "linux-aarch64"} {
		for _, relative := range []bool{false, true} {
			t.Run(target+map[bool]string{false: "/absolute", true: "/relative"}[relative], func(t *testing.T) {
				c, _ := fixtureConfig(t, target, testArchive(t, target, fakeELF(target), nil))
				l := legacyFixture(t, &c, relative)
				owned, legacy, e := c.priorBin()
				must(t, e)
				if owned || legacy == nil {
					t.Fatal("not detected as legacy")
				}
				must(t, c.reportStatus())
				must(t, c.install(""))
				must(t, c.doctor())
				raw, e := os.Readlink(c.bin())
				must(t, e)
				if raw != c.linkTarget() {
					t.Fatal("not migrated")
				}
				must(t, c.validateLegacy(l))
				must(t, c.install(""))
				must(t, c.validateLegacy(l))
				if _, e = os.Lstat(filepath.Join(c.legacyRoot(), ".lock")); !os.IsNotExist(e) {
					t.Fatal("legacy lock retained after success")
				}
				must(t, c.uninstall())
				must(t, c.validateLegacy(l))
			})
		}
	}
}
func TestLegacyRejectsTamperedReceiptsBinariesLinksAndDirectories(t *testing.T) {
	for _, mode := range []string{"receipt", "binary", "owner", "current", "terms", "unrelated", "hardlink", "permissions", "lock", "redirected"} {
		t.Run(mode, func(t *testing.T) {
			target := "linux-x86_64"
			c, _ := fixtureConfig(t, target, testArchive(t, target, fakeELF(target), nil))
			l := legacyFixture(t, &c, false)
			dir := filepath.Join(c.legacyRoot(), l.Current)
			switch mode {
			case "receipt":
				must(t, os.WriteFile(filepath.Join(dir, "receipt"), []byte("wrong\n"), 0600))
			case "binary":
				must(t, os.WriteFile(filepath.Join(dir, "mz"), []byte("not executable"), 0600))
			case "owner":
				must(t, os.WriteFile(filepath.Join(c.legacyRoot(), ".owner"), []byte("other\n"), 0600))
			case "current":
				must(t, os.Remove(filepath.Join(c.legacyRoot(), "current")))
				must(t, os.Symlink("../../outside", filepath.Join(c.legacyRoot(), "current")))
			case "terms":
				must(t, os.WriteFile(filepath.Join(dir, "LICENSE"), []byte("edited"), 0600))
			case "unrelated":
				must(t, os.Remove(c.bin()))
				must(t, os.Symlink("/unrelated", c.bin()))
			case "hardlink":
				must(t, os.Link(filepath.Join(dir, "mz"), filepath.Join(t.TempDir(), "linked")))
			case "permissions":
				must(t, os.Chmod(dir, 0777))
			case "lock":
				must(t, os.Mkdir(filepath.Join(c.legacyRoot(), ".lock"), 0700))
			case "redirected":
				path := filepath.Join(c.legacyRoot(), "releases")
				moved := path + "-real"
				must(t, os.Rename(path, moved))
				must(t, os.Symlink(moved, path))
			}
			before, e := os.Readlink(c.bin())
			must(t, e)
			calls := 0
			c.Verify = func(string) error { calls++; return nil }
			if e = c.install(""); e == nil {
				t.Fatal("unsafe legacy installation adopted")
			}
			after, e := os.Readlink(c.bin())
			must(t, e)
			if before != after || calls != 0 {
				t.Fatal("changed link or executed unverified data")
			}
		})
	}
}
func TestLegacyRollbackBeforeAndAfterActivation(t *testing.T) {
	for _, after := range []bool{false, true} {
		t.Run(map[bool]string{false: "stage", true: "activated"}[after], func(t *testing.T) {
			target := "linux-x86_64"
			c, _ := fixtureConfig(t, target, testArchive(t, target, fakeELF(target), nil))
			l := legacyFixture(t, &c, true)
			calls := 0
			c.Verify = func(string) error {
				calls++
				if !after || calls == 2 {
					return errors.New("injected verification failure")
				}
				return nil
			}
			if e := c.install(""); e == nil {
				t.Fatal("verification failure ignored")
			}
			raw, e := os.Readlink(c.bin())
			must(t, e)
			if raw != l.Link {
				t.Fatal("exact legacy symlink not restored")
			}
			must(t, c.validateLegacy(l))
			if g, e := c.current(); e != nil || g != "" {
				t.Fatal("unverified native release left active", g, e)
			}
		})
	}
}
func TestLegacyJournalRecoveryAndForeignDestinationPreservation(t *testing.T) {
	for _, foreign := range []bool{false, true} {
		t.Run(map[bool]string{false: "recover", true: "foreign"}[foreign], func(t *testing.T) {
			target := "linux-x86_64"
			c, _ := fixtureConfig(t, target, testArchive(t, target, fakeELF(target), nil))
			l := legacyFixture(t, &c, false)
			lock, e := c.lock()
			must(t, e)
			defer lock.Close()
			_, e = c.holdLegacy(l)
			must(t, e)
			g := "releases/3.12.0-" + strings.Repeat("a", 16) + "-abc123"
			must(t, c.swapCurrent(g))
			must(t, c.replaceBin(l.Link, c.linkTarget()))
			must(t, atomicJSON(filepath.Join(c.Root, ".transaction.json"), transaction{New: g, Legacy: l}))
			if foreign {
				must(t, os.Remove(c.bin()))
				must(t, os.Symlink("/unrelated", c.bin()))
				if e = c.recover(); e == nil {
					t.Fatal("foreign destination overwritten")
				}
				raw, e := os.Readlink(c.bin())
				must(t, e)
				if raw != "/unrelated" {
					t.Fatal(raw)
				}
				return
			}
			must(t, c.recover())
			raw, e := os.Readlink(c.bin())
			must(t, e)
			if raw != l.Link {
				t.Fatal("rollback failed")
			}
			must(t, c.validateLegacy(l))
		})
	}
}

func TestFailedRollbackRetainsLegacyLockForRetry(t *testing.T) {
	target := "linux-x86_64"
	c, _ := fixtureConfig(t, target, testArchive(t, target, fakeELF(target), nil))
	l := legacyFixture(t, &c, false)
	calls := 0
	c.Verify = func(string) error {
		calls++
		if calls == 2 {
			if e := os.Remove(c.bin()); e != nil {
				return e
			}
			if e := os.Symlink("/unrelated", c.bin()); e != nil {
				return e
			}
			return errors.New("injected foreign link during activation")
		}
		return nil
	}
	if e := c.install(""); e == nil {
		t.Fatal("failure ignored")
	}
	journal, e := os.ReadFile(filepath.Join(c.Root, ".transaction.json"))
	must(t, e)
	var tx transaction
	must(t, decodeJSON(journal, &tx))
	must(t, c.checkLegacyLock(tx.Legacy))
	raw, e := os.Readlink(c.bin())
	must(t, e)
	if raw != "/unrelated" {
		t.Fatal("foreign link changed")
	}
	must(t, os.Remove(c.bin()))
	must(t, os.Symlink(c.linkTarget(), c.bin()))
	lock, e := c.lock()
	must(t, e)
	defer lock.Close()
	must(t, c.recover())
	raw, e = os.Readlink(c.bin())
	must(t, e)
	if raw != l.Link {
		t.Fatal("original link not restored")
	}
}
