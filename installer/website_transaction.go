//go:build website

package main

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
)

const websiteTransaction = true

// No managed store or ownership marker is touched until the original runtime
// has passed archive/member SHA256, ELF architecture and version/program checks.
func (c *config) preflight(data []byte, v versionRecord) (func(), error) {
	// Refuse damaged/foreign destinations before executing even a trusted new runtime.
	if _, legacy, e := c.priorBin(); e != nil {
		return nil, e
	} else if legacy != nil {
		if _, e = os.Lstat(filepath.Join(c.legacyRoot(), ".lock")); !os.IsNotExist(e) {
			// A journal-owned lock is deliberately retained for crash recovery.
			b, err := checkedFile(filepath.Join(c.Root, ".transaction.json"), maxMetadata)
			var tx transaction
			if err != nil || decodeJSON(b, &tx) != nil || tx.Legacy == nil || tx.Legacy.Link != legacy.Link || tx.Legacy.Current != legacy.Current || !validGeneration(tx.New) {
				return nil, errors.New("legacy installer is locked; no files changed")
			}
			if err = c.checkLegacyLock(tx.Legacy); err != nil {
				return nil, err
			}
		}
	}
	// Use the destination filesystem, not /tmp (which is commonly mounted
	// noexec). Creating generic parent directories does not claim a native store.
	parent := filepath.Dir(c.Root)
	if e := secureDir(parent); e != nil {
		return nil, e
	}
	temp, e := os.MkdirTemp(parent, ".mozhi-preflight-*")
	if e != nil {
		return nil, e
	}
	cleanup := func() { os.RemoveAll(temp) }
	fail := func(e error) (func(), error) { cleanup(); return nil, e }
	if int64(len(data)) != v.Size || sum(data) != v.SHA256 {
		return fail(errors.New("preflight archive SHA256/size mismatch"))
	}
	stage := filepath.Join(temp, "payload")
	if e = os.Mkdir(stage, 0700); e != nil {
		return fail(e)
	}
	if _, e = unpack(data, c.Target, stage); e != nil {
		return fail(e)
	}
	// Verify the raw runtime here, not a launcher that depends on store metadata.
	if e = c.verify(filepath.Join(stage, "bin", "mz"), v.Version); e != nil {
		return fail(fmt.Errorf("pre-install checks (active installation unchanged): %w", e))
	}
	return cleanup, nil
}

// Never unlink a flock inode: another waiting process might already hold it.
// Empty coordination directories/lock files are not an installed release.
func (c *config) cleanupEmptyStore() {
	if _, e := os.Lstat(filepath.Join(c.Root, "current")); !os.IsNotExist(e) {
		return
	}
	if _, e := os.Lstat(filepath.Join(c.Root, ".transaction.json")); !os.IsNotExist(e) {
		return
	}
	releases := filepath.Join(c.Root, "releases")
	if entries, e := os.ReadDir(releases); e == nil {
		if len(entries) != 0 {
			return
		}
		if e = os.Remove(releases); e != nil {
			return
		}
	} else if !os.IsNotExist(e) {
		return
	}
	entries, e := os.ReadDir(c.Root)
	if e != nil {
		return
	}
	for _, entry := range entries {
		if entry.Name() != ".owner" && entry.Name() != ".lock" {
			return
		}
	}
	marker, e := checkedFile(filepath.Join(c.Root, ".owner"), 128)
	if e == nil && string(marker) == "admin/mz-installer schema 1\n" {
		os.Remove(filepath.Join(c.Root, ".owner"))
		syncDir(c.Root)
	}
}
