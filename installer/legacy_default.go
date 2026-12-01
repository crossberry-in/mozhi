//go:build !website

package main

import "errors"

func (c *config) priorBin() (bool, *legacyState, error) {
	owned, e := c.ownedBin()
	return owned, nil, e
}
func (c *config) holdLegacy(l *legacyState) (func(), error) { return func() {}, nil }
func (c *config) restoreLegacy(l *legacyState) error {
	return errors.New("website migration journal not supported by the NXC installer")
}
func (c *config) activateLegacy(l *legacyState) error {
	return errors.New("website migration not supported by the NXC installer")
}
func (c *config) finishLegacy(l *legacyState) error {
	if l != nil {
		return errors.New("website migration not supported")
	}
	return nil
}
func (c *config) prepareLauncher(stage string, files map[string]string) error { return nil }

const websiteTransaction = false

func (c *config) preflight(data []byte, v versionRecord) (func(), error) { return func() {}, nil }
func (c *config) cleanupEmptyStore()                                     {}
