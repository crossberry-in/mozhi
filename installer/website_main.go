//go:build website

// Compiled website installer. No shell, source downloads, tokens or URL overrides.
package main

import (
	"context"
	"errors"
	"fmt"
	"net/http"
	"os"
	"os/exec"
	"os/signal"
	"path/filepath"
	"runtime"
	"strings"
	"syscall"
	"time"
)

const usage = `mz-installer 0.3.1 — Mozhi 3.12.0 experimental native installer
Usage: mz-installer install
       mz-installer update
       mz-installer migrate
       mz-installer status
       mz-installer uninstall
       mz-installer version

Official installation page: https://cbmz.netlify.app/install
Linux x86_64 / ARM64 only. Always installs to ~/.local/bin/mz.
Downloads the pinned official 3.12.0 native scalar/package-core release.
Not the npm interpreter/launcher or a complete universal multi-language system.
No sudo, shell-profile changes or replacement of unrelated mz commands.
Update reinstalls this installer's approved 3.12.0 release, not arbitrary latest.
`

var installerContext = context.Background()

var installSteps = []string{
	"Resolve pinned release",
	"Download official archive",
	"Verify checksum and payload",
	"Stage and test runtime",
	"Activate installation",
	"Complete",
}

func installerProgress(message string) {
	for i, step := range installSteps {
		if step == message {
			fmt.Printf("  %s  %d/%d  %s\n", []string{"○", "◔", "◑", "◕", "●", "✓"}[i], i+1, len(installSteps), step)
			return
		}
	}
	fmt.Printf("  ·  %s\n", message)
}

func (c *config) progress(message string) {
	if c.Progress != nil {
		c.Progress(message)
	}
}

func downloadWithSpinner(c *config, v versionRecord) ([]byte, error) {
	if info, err := os.Stdout.Stat(); err != nil || info.Mode()&os.ModeCharDevice == 0 {
		return c.download(v)
	}
	frames := []string{"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"}
	stop := make(chan struct{})
	done := make(chan struct{})
	var downloadErr error
	go func() {
		defer close(done)
		tick := time.NewTicker(90 * time.Millisecond)
		defer tick.Stop()
		for i := 0; ; i++ {
			select {
			case <-stop:
				if downloadErr != nil {
					fmt.Printf("\r  ×  Download failed.                             \n")
				} else {
					fmt.Printf("\r  ✓  Download complete.                           \n")
				}
				return
			case <-tick.C:
				fmt.Printf("\r  %s  Downloading verified release…", frames[i%len(frames)])
			}
		}
	}()
	data, err := c.download(v)
	downloadErr = err
	close(stop)
	<-done
	return data, err
}

func userConfig(target string) (config, error) {
	home, e := os.UserHomeDir()
	if e != nil || !filepath.IsAbs(home) || filepath.Clean(home) != home || home == "/" || strings.ContainsAny(home, "\x00\r\n") {
		return config{}, errors.New("HOME must be an absolute user directory")
	}
	self, e := readSelf()
	if e != nil {
		return config{}, e
	}
	return config{Context: installerContext, Registry: officialRegistry, Client: http.DefaultClient, Target: target, Root: filepath.Join(home, ".local/share/mozhi-native"), BinDir: filepath.Join(home, ".local/bin"), Launcher: self, Progress: installerProgress}, nil
}
func execute(args []string) error {
	if len(args) == 0 || len(args) == 1 && (args[0] == "help" || args[0] == "--help") {
		fmt.Print(usage)
		return nil
	}
	if len(args) != 1 {
		return errors.New("expected one command; use help")
	}
	if args[0] == "version" || args[0] == "--version" {
		fmt.Printf("mz-installer %s (Mozhi %s experimental native; %s/%s)\n", installerVersion, languageVersion, runtime.GOOS, runtime.GOARCH)
		return nil
	}
	target, e := platform(runtime.GOOS, runtime.GOARCH)
	if e != nil {
		return e
	}
	if os.Getenv("ANDROID_ROOT") != "" || os.Getenv("ANDROID_DATA") != "" {
		return errors.New("native Android is unsupported; use a supported Debian/Ubuntu Linux environment")
	}
	c, e := userConfig(target)
	if e != nil {
		return e
	}
	switch args[0] {
	case "install", "update", "migrate":
		owned, legacy, err := c.priorBin()
		if err != nil {
			return err
		}
		if legacy != nil {
			fmt.Println("Detected legacy website 3.10.0; validating receipt and pinned SHA256 before migration. Old files and PATH settings will be retained. Warning: native 3.12 has a narrower language profile.")
		}
		if args[0] == "update" && legacy == nil {
			if !owned {
				return errors.New("no managed installation; use install")
			}
			if e = c.doctor(); e != nil {
				return e
			}
		}
		if args[0] == "migrate" && legacy == nil {
			if owned {
				return c.reportStatus()
			}
			return errors.New("no verified legacy installation to migrate")
		}
		fmt.Printf("\n  MOZHI INSTALLER  ·  %s / %s\n  Experimental native release %s\n\n", runtime.GOOS, runtime.GOARCH, languageVersion)
		if e = c.install(""); e != nil {
			return e
		}
		if p, e := exec.LookPath("mz"); e != nil || p != c.bin() {
			fmt.Println(`For this terminal: export PATH="$HOME/.local/bin:$PATH"; hash -r`)
		}
		return nil
	case "status", "doctor":
		return c.reportStatus()
	case "uninstall":
		if _, l, e := c.priorBin(); e != nil {
			return e
		} else if l != nil {
			return errors.New("legacy installation preserved; migrate first (no legacy files removed)")
		}
		return c.uninstall()
	default:
		return errors.New("unknown command; use help")
	}
}
func main() {
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	installerContext = ctx
	if filepath.Base(os.Args[0]) == "mz" {
		if e := dispatchRuntime(); e != nil {
			fmt.Fprintln(os.Stderr, "mz:", e)
			os.Exit(1)
		}
		return
	}
	if e := execute(os.Args[1:]); e != nil {
		fmt.Fprintln(os.Stderr, "mz-installer:", e)
		os.Exit(1)
	}
}
