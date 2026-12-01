//go:build website

package main

import (
	"context"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"
)

func TestRuntimeVersionFormats(t *testing.T) {
	for output, want := range map[string]string{
		"Mozhi 3.12.0 (experimental native)\n": "3.12.0",
		"Mozhi 3.12.0":                         "3.12.0", "Mozhi v3.12.0\r\n": "3.12.0",
		"Mozhi version 3.12.0": "3.12.0", "Mozhi Native version v3.12.0": "3.12.0",
		"Mozhi 3.10.0": "3.10.0", "Other 3.12.0": "", "3.12.0": "",
		"warning\nMozhi 3.12.0": "", "Mozhi 3.12.0-malicious": "", "Mozhi 3.12.00": "3.12.00",
	} {
		if got := parseRuntimeVersion(output); got != want {
			t.Errorf("%q => %q, want %q", output, got, want)
		}
	}
}

// This deliberately tiny compiled CLI is a verifier TEST DOUBLE, never a
// runtime distribution. Real unchanged Mozhi archives are tested separately.
func versionTestBinary(t *testing.T) []byte {
	t.Helper()
	dir := t.TempDir()
	src := `package main
import("os";"bytes";"strings";"fmt";"time")
func main(){
 p,_:=os.Executable();b,_:=os.ReadFile(p);marker:=[]byte("\nMOZHI_TEST_MODE=");i:=bytes.LastIndex(b,marker);mode:="correct";if i>=0{mode=strings.TrimSpace(string(b[i+len(marker):]))}
 if len(os.Args)>1&&os.Args[1]=="--version"{
 switch mode{case "wait":time.Sleep(time.Minute);return;case "wrong":fmt.Println("Mozhi 9.9.9");case "stderr":fmt.Fprintln(os.Stderr,"Mozhi version v3.12.0");case "nonzero":fmt.Println("Mozhi 3.12.0");os.Exit(7);case "empty":return;default:fmt.Println("Mozhi 3.12.0 (experimental native)")};return
 }
 fmt.Print("Mozhi installer verification\n42\n")
}`
	must(t, os.WriteFile(filepath.Join(dir, "main.go"), []byte(src), 0600))
	cmd := exec.Command("go", "build", "-o", filepath.Join(dir, "cli"), filepath.Join(dir, "main.go"))
	cmd.Env = append(os.Environ(), "CGO_ENABLED=0")
	if out, e := cmd.CombinedOutput(); e != nil {
		t.Fatalf("build verifier test double: %v: %s", e, out)
	}
	b, e := os.ReadFile(filepath.Join(dir, "cli"))
	must(t, e)
	return b
}
func TestActualVerifierPipelineAndFailures(t *testing.T) {
	binary := versionTestBinary(t)
	target, e := platform(runtime.GOOS, runtime.GOARCH)
	must(t, e)
	for _, mode := range []string{"correct", "stderr", "wrong", "nonzero", "empty", "invalid", "arch", "sha"} {
		t.Run(mode, func(t *testing.T) {
			b := append(append([]byte{}, binary...), []byte("\nMOZHI_TEST_MODE="+mode+"\n")...)
			if mode == "invalid" {
				b = fakeELF(target)
			}
			if mode == "arch" {
				other := "linux-aarch64"
				if target == other {
					other = "linux-x86_64"
				}
				b = fakeELF(other)
			}
			c, body := fixtureConfig(t, target, testArchive(t, target, b, nil))
			c.Verify = nil
			if mode == "sha" {
				(*body)[len(*body)-1] ^= 1
			}
			temp := t.TempDir()
			t.Setenv("TMPDIR", temp)
			e := c.install("")
			if mode == "correct" || mode == "stderr" {
				must(t, e)
				must(t, c.doctor())
				must(t, c.uninstall())
			} else {
				if e == nil {
					t.Fatal("accepted invalid version/binary/archive")
				}
				if mode == "wrong" && (!strings.Contains(e.Error(), "expected Mozhi 3.12.0") || !strings.Contains(e.Error(), "9.9.9")) {
					t.Fatal("missing expected/actual diagnostic", e)
				}
				if _, err := os.Lstat(c.Root); !os.IsNotExist(err) {
					t.Fatal("preflight failure created managed metadata", err)
				}
				if _, err := os.Lstat(c.bin()); !os.IsNotExist(err) {
					t.Fatal("preflight changed bin link", err)
				}
			}
			pending, err := filepath.Glob(filepath.Join(filepath.Dir(c.Root), ".mozhi-preflight-*"))
			must(t, err)
			if len(pending) != 0 {
				t.Fatal("temporary executable stage retained", pending)
			}
			files, err := os.ReadDir(temp)
			must(t, err)
			if len(files) != 0 {
				t.Fatal("temporary verification files retained")
			}
		})
	}
}
func TestChecksPrecedeActiveLinksAndCleanupFailureMetadata(t *testing.T) {
	for _, legacy := range []bool{false, true} {
		for _, failAt := range []int{1, 2} {
			t.Run(fmt.Sprintf("legacy=%v/check=%d", legacy, failAt), func(t *testing.T) {
				target := "linux-x86_64"
				c, _ := fixtureConfig(t, target, testArchive(t, target, fakeELF(target), nil))
				var oldLink string
				if legacy {
					l := legacyFixture(t, &c, true)
					oldLink = l.Link
				}
				calls := 0
				c.Verify = func(p string) error {
					calls++
					if calls == 1 {
						if _, e := os.Lstat(c.Root); !os.IsNotExist(e) {
							t.Fatal("managed store created before preflight")
						}
					}
					if legacy {
						raw, e := os.Readlink(c.bin())
						must(t, e)
						if raw != oldLink {
							t.Fatal("legacy link switched before checks")
						}
					} else if _, e := os.Lstat(c.bin()); !os.IsNotExist(e) {
						t.Fatal("bin created before checks")
					}
					if cur, e := c.current(); e != nil || cur != "" {
						t.Fatal("current switched before checks", cur, e)
					}
					if calls == failAt {
						return fmt.Errorf("injected check %d failure", calls)
					}
					return nil
				}
				if e := c.install(""); e == nil {
					t.Fatal("ignored verification failure")
				}
				for _, name := range []string{".owner", "current", ".transaction.json", "releases"} {
					if _, e := os.Lstat(filepath.Join(c.Root, name)); !os.IsNotExist(e) {
						t.Fatal("misleading failed-install metadata retained", name, e)
					}
				}
				if legacy {
					raw, e := os.Readlink(c.bin())
					must(t, e)
					if raw != oldLink {
						t.Fatal("legacy link modified")
					}
				}
				if failAt == 2 {
					lock, e := c.lock()
					must(t, e)
					must(t, lock.Close())
					c.cleanupEmptyStore()
				}
			})
		}
	}
}
func TestInterruptedCandidateRecoveryBeforeActivation(t *testing.T) {
	for _, legacy := range []bool{false, true} {
		t.Run(fmt.Sprint(legacy), func(t *testing.T) {
			target := "linux-x86_64"
			c, _ := fixtureConfig(t, target, testArchive(t, target, fakeELF(target), nil))
			if legacy {
				legacyFixture(t, &c, false)
			} else {
				must(t, c.install(""))
			}
			oldLink, e := os.Readlink(c.bin())
			must(t, e)
			oldCurrent, e := c.current()
			must(t, e)
			calls := 0
			c.Verify = func(string) error {
				calls++
				if calls == 2 {
					panic("simulated process interruption while checking installed candidate")
				}
				return nil
			}
			func() {
				defer func() {
					if recover() == nil {
						t.Fatal("interruption not reached")
					}
				}()
				_ = c.install("")
			}()
			raw, e := os.Readlink(c.bin())
			must(t, e)
			if raw != oldLink {
				t.Fatal("interruption changed bin link")
			}
			cur, e := c.current()
			must(t, e)
			if cur != oldCurrent {
				t.Fatal("interruption changed current")
			}
			journal, e := os.ReadFile(filepath.Join(c.Root, ".transaction.json"))
			must(t, e)
			var tx transaction
			must(t, decodeJSON(journal, &tx))
			if !tx.CleanNew {
				t.Fatal("missing cleanup journal")
			}
			c.Verify = func(string) error { return nil }
			must(t, c.install(""))
			must(t, c.doctor())
			if _, e = os.Lstat(filepath.Join(c.Root, tx.New)); !os.IsNotExist(e) {
				t.Fatal("aborted candidate not removed", e)
			}
			if legacy {
				must(t, c.validateLegacy(tx.Legacy))
			}
		})
	}
}

func statusOutput(t *testing.T, c *config) (string, error) {
	t.Helper()
	f, e := os.CreateTemp(t.TempDir(), "status")
	must(t, e)
	old := os.Stdout
	os.Stdout = f
	defer func() { os.Stdout = old; f.Close() }()
	err := c.reportStatus()
	must(t, f.Sync())
	b, e := os.ReadFile(f.Name())
	must(t, e)
	return string(b), err
}
func TestStatusReportsIncompleteAndInterruptedInsteadOfInstalled(t *testing.T) {
	target := "linux-x86_64"
	c, _ := fixtureConfig(t, target, testArchive(t, target, fakeELF(target), nil))
	lock, e := c.lock()
	must(t, e)
	must(t, lock.Close())
	must(t, os.Mkdir(filepath.Join(c.Root, "releases"), 0700))
	out, e := statusOutput(t, &c)
	if e == nil || !strings.Contains(out, "Incomplete; no active native installation") {
		t.Fatal(out, e)
	}
	for _, field := range []string{"Installation state:", "Release version:", "Architecture:", "Binary location:", "Integrity status:", "Runtime verification status: Not run"} {
		if !strings.Contains(out, field) {
			t.Fatal("missing status field", field, out)
		}
	}
	must(t, os.WriteFile(filepath.Join(c.Root, ".transaction.json"), []byte("{}"), 0600))
	out, e = statusOutput(t, &c)
	if e == nil || !strings.Contains(out, "Interrupted transaction") || strings.Contains(out, "Installed and verified") {
		t.Fatal(out, e)
	}
}

func TestCanceledRuntimeCheckRemovesTemporaryFiles(t *testing.T) {
	binary := versionTestBinary(t)
	binary = append(binary, []byte("\nMOZHI_TEST_MODE=wait\n")...)
	target, e := platform(runtime.GOOS, runtime.GOARCH)
	must(t, e)
	c, _ := fixtureConfig(t, target, testArchive(t, target, binary, nil))
	c.Verify = nil
	temp := t.TempDir()
	t.Setenv("TMPDIR", temp)
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	c.Context = ctx
	timer := time.AfterFunc(200*time.Millisecond, cancel)
	defer timer.Stop()
	if e = c.install(""); e == nil {
		t.Fatal("canceled check succeeded")
	}
	if _, e = os.Lstat(c.Root); !os.IsNotExist(e) {
		t.Fatal("canceled preflight created metadata")
	}
	pending, e := filepath.Glob(filepath.Join(filepath.Dir(c.Root), ".mozhi-preflight-*"))
	must(t, e)
	if len(pending) != 0 {
		t.Fatal("cancellation retained executable stage", pending)
	}
	entries, e := os.ReadDir(temp)
	must(t, e)
	if len(entries) != 0 {
		t.Fatal("canceled operation leaked temporary files")
	}
}

func TestRealRuntimeAndCompiledDispatcherBeforeActivation(t *testing.T) {
	archivePath := os.Getenv("MOZHI_WEBSITE_TEST_ARCHIVE")
	installerPath := os.Getenv("MOZHI_WEBSITE_TEST_INSTALLER")
	if archivePath == "" || installerPath == "" {
		t.Skip("set native archive and compiled installer to exercise the exact dispatcher")
	}
	data, e := os.ReadFile(archivePath)
	must(t, e)
	launcher, e := os.ReadFile(installerPath)
	must(t, e)
	target, e := platform(runtime.GOOS, runtime.GOARCH)
	must(t, e)
	must(t, machine(launcher, target))
	c, _ := fixtureConfig(t, target, data)
	c.Verify = nil
	c.Launcher = launcher
	must(t, c.install(""))
	must(t, c.doctor())
	out, e := statusOutput(t, &c)
	must(t, e)
	if !strings.Contains(out, "Installed and verified") || !strings.Contains(out, "Runtime verification status: Passed") {
		t.Fatal(out)
	}
	must(t, c.uninstall())
}

func TestMalformedCleanupJournalCannotDeleteActiveRelease(t *testing.T) {
	target := "linux-x86_64"
	c, _ := fixtureConfig(t, target, testArchive(t, target, fakeELF(target), nil))
	must(t, c.install(""))
	g, e := c.current()
	must(t, e)
	lock, e := c.lock()
	must(t, e)
	defer lock.Close()
	must(t, atomicJSON(filepath.Join(c.Root, ".transaction.json"), transaction{Old: g, New: g, CleanNew: true}))
	if e = c.recover(); e == nil {
		t.Fatal("invalid transaction accepted")
	}
	if _, e = c.receipt(g); e != nil {
		t.Fatal("active release deleted", e)
	}
}
