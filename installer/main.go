//go:build !website

// mz-installer is a native HTTPS client and transactional Mozhi installer.
// No Node/Python dependency, downloaded scripts, shell execution or credentials.
package main

import (
	"errors"
	"fmt"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
)

const usage = `mz-installer 0.1.0 — Mozhi 3.11.0 installer
Usage: mz-installer install [3.11.0] [--user | --prefix /absolute/path]
       mz-installer update [--user | --prefix /absolute/path]
       mz-installer uninstall [--user | --prefix /absolute/path]
       mz-installer doctor [--user | --prefix /absolute/path]
       mz-installer version

Downloads only admin/mozhi from the official HTTPS NxMirror registry.
Latest stable COMPATIBLE currently means 3.11.0; no language-version migration.
Default: /bin/mz when safely writable, otherwise ~/.local/bin/mz.
No automatic privilege elevation or shell-profile editing. Existing unrelated mz
files are never overwritten. Use doctor to check the selected managed install.
`

func writable(dir string) bool {
	f, e := os.CreateTemp(dir, ".mz-installer-probe-*")
	if e != nil {
		return false
	}
	p := f.Name()
	f.Close()
	return os.Remove(p) == nil
}
func prefixConfig(prefix, target string) (config, error) {
	if !filepath.IsAbs(prefix) || filepath.Clean(prefix) != prefix || strings.ContainsAny(prefix, "\x00\r\n") {
		return config{}, errors.New("prefix must be a clean absolute path")
	}
	return config{Registry: officialRegistry, Client: http.DefaultClient, Target: target, Root: filepath.Join(prefix, "share", "mozhi"), BinDir: filepath.Join(prefix, "bin"), Verify: verifyRuntime}, nil
}
func chooseConfig(target, command, prefix string, user bool) (config, error) {
	if prefix != "" {
		return prefixConfig(prefix, target)
	}
	sysBin, e := filepath.EvalSymlinks("/bin")
	if e != nil {
		return config{}, errors.New("cannot resolve system bin directory")
	}
	system := config{Registry: officialRegistry, Client: http.DefaultClient, Target: target, Root: "/opt/mozhi", BinDir: sysBin, Verify: verifyRuntime}
	if !user {
		owned, ownershipError := system.ownedBin()
		if (command == "doctor" || command == "uninstall") && owned {
			return system, nil
		}
		if (command == "install" || command == "update") && ownershipError == nil && writable(sysBin) {
			// Use system destination only if its store is also safely writable.
			if e = secureDir(system.Root); e == nil && writable(system.Root) {
				return system, nil
			}
		}
	}
	home, e := os.UserHomeDir()
	if e != nil || !filepath.IsAbs(home) {
		return config{}, errors.New("cannot determine user home; use --prefix")
	}
	return prefixConfig(filepath.Join(home, ".local"), target)
}
func execute(args []string) error {
	if len(args) == 0 || args[0] == "--help" || args[0] == "help" {
		fmt.Print(usage)
		return nil
	}
	if args[0] == "version" || args[0] == "--version" {
		if len(args) != 1 {
			return errors.New("unexpected version arguments")
		}
		fmt.Printf("mz-installer %s (Mozhi compatibility: %s)\n", installerVersion, languageVersion)
		return nil
	}
	command := args[0]
	if command != "install" && command != "update" && command != "doctor" && command != "uninstall" {
		return errors.New("unknown command; use mz-installer help")
	}
	target, e := platform(runtime.GOOS, runtime.GOARCH)
	if e != nil {
		return e
	}
	var prefix, version string
	user := false
	for i := 1; i < len(args); i++ {
		switch args[i] {
		case "--user":
			if user || prefix != "" {
				return errors.New("conflicting destination options")
			}
			user = true
		case "--prefix":
			if user || prefix != "" || i+1 >= len(args) {
				return errors.New("invalid prefix option")
			}
			i++
			prefix = args[i]
		default:
			if command != "install" || version != "" || args[i] != languageVersion {
				return errors.New("unsupported version/argument; use help")
			}
			version = args[i]
		}
	}
	c, e := chooseConfig(target, command, prefix, user)
	if e != nil {
		return e
	}
	switch command {
	case "install", "update":
		fmt.Printf("Detected %s; resolving official admin/mozhi\n", target)
		if e = c.install(version); e != nil {
			return e
		}
		if resolved, e := exec.LookPath("mz"); e != nil || resolved != c.bin() {
			fmt.Printf("PATH may need updating or another mz may shadow this install. Add %s to PATH and run hash -r.\n", c.BinDir)
		}
		return nil
	case "doctor":
		if e := c.doctor(); e != nil {
			return e
		}
		if p, e := exec.LookPath("mz"); e != nil {
			fmt.Println("Warning: mz is not in PATH; add the managed bin directory.")
		} else {
			actual, _ := filepath.EvalSymlinks(p)
			wanted, _ := filepath.EvalSymlinks(c.bin())
			if actual != wanted {
				fmt.Println("Warning: another mz shadows the managed installation in PATH.")
			}
		}
		return nil
	case "uninstall":
		return c.uninstall()
	}
	return nil
}
func main() {
	if e := execute(os.Args[1:]); e != nil {
		fmt.Fprintln(os.Stderr, "mz-installer:", e)
		os.Exit(1)
	}
}
