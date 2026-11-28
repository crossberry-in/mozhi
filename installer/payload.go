package main

import (
	"archive/tar"
	"bytes"
	"compress/gzip"
	"encoding/binary"
	"errors"
	"io"
	"os"
	"path"
	"path/filepath"
	"strings"
)

type payloadFile struct {
	Path   string `json:"path"`
	SHA256 string `json:"sha256"`
	Size   int64  `json:"size"`
}
type payloadManifest struct {
	Schema  int           `json:"schema"`
	Package string        `json:"package"`
	Version string        `json:"version"`
	Files   []payloadFile `json:"files"`
}

func validPath(p string) bool {
	if p == "" || len(p) > 200 || strings.ContainsAny(p, "\\\x00\r\n") || path.IsAbs(p) || path.Clean(p) != p {
		return false
	}
	for _, part := range strings.Split(p, "/") {
		if part == "." || part == ".." || part == "" {
			return false
		}
	}
	return true
}
func platform(goos, arch string) (string, error) {
	if goos != "linux" {
		return "", errors.New("only Linux is supported")
	}
	switch arch {
	case "amd64":
		return "linux-x86_64", nil
	case "arm64":
		return "linux-aarch64", nil
	}
	return "", errors.New("only Linux x86_64 and ARM64 are supported")
}
func machine(data []byte, target string) error {
	want := uint16(62)
	if target == "linux-aarch64" {
		want = 183
	}
	if len(data) < 64 || !bytes.Equal(data[:7], []byte{127, 'E', 'L', 'F', 2, 1, 1}) || binary.LittleEndian.Uint16(data[18:20]) != want {
		return errors.New("runtime ELF architecture mismatch")
	}
	typ := binary.LittleEndian.Uint16(data[16:18])
	if typ != 2 && typ != 3 {
		return errors.New("runtime ELF is not executable/PIE")
	}
	return nil
}

// This is Mozhi's payload schema, NOT an invented NXC envelope/API field.
// Caller must verify the WHOLE compressed artifact against NXC SHA256 first.
func unpack(data []byte, target, dest string) (map[string]string, error) {
	source := bytes.NewReader(data)
	gz, e := gzip.NewReader(source)
	if e != nil {
		return nil, errors.New("invalid gzip archive")
	}
	gz.Multistream(false)
	expanded, e := io.ReadAll(io.LimitReader(gz, maxExpanded+1))
	gz.Close()
	if e != nil || len(expanded) > maxExpanded || source.Len() != 0 {
		return nil, errors.New("invalid, oversized or concatenated gzip archive")
	}
	tr := tar.NewReader(bytes.NewReader(expanded))
	files := map[string][]byte{}
	seen := map[string]bool{}
	for {
		h, e := tr.Next()
		if e == io.EOF {
			break
		}
		if e != nil {
			return nil, errors.New("invalid tar archive")
		}
		name := strings.TrimSuffix(h.Name, "/")
		if !validPath(name) || !strings.HasPrefix(name, "mozhi/") || seen[name] || len(seen) >= 256 || len(h.PAXRecords) != 0 {
			return nil, errors.New("unsafe/duplicate archive path or metadata")
		}
		seen[name] = true
		if h.Typeflag == tar.TypeDir {
			continue
		}
		if h.Typeflag != tar.TypeReg || h.Linkname != "" || h.Size < 0 || h.Size > maxExpanded {
			return nil, errors.New("archive links/special files are forbidden")
		}
		b, e := io.ReadAll(tr)
		if e != nil || int64(len(b)) != h.Size {
			return nil, errors.New("truncated archive member")
		}
		files[strings.TrimPrefix(name, "mozhi/")] = b
	}
	manifestData, ok := files["manifest.json"]
	if !ok {
		return nil, errors.New("Mozhi release manifest missing")
	}
	delete(files, "manifest.json")
	var m payloadManifest
	if e := decodeJSON(manifestData, &m); e != nil {
		return nil, e
	}
	if m.Schema != 1 || m.Package != "admin/mozhi" || m.Version != languageVersion || len(m.Files) == 0 || len(m.Files) > 128 || len(m.Files) != len(files) {
		return nil, errors.New("invalid Mozhi release manifest")
	}
	selected := map[string][]byte{}
	receipts := map[string]string{}
	listed := map[string]bool{}
	for _, f := range m.Files {
		if !validPath(f.Path) || listed[f.Path] || !digestPattern.MatchString(f.SHA256) {
			return nil, errors.New("invalid manifest file")
		}
		listed[f.Path] = true
		b, ok := files[f.Path]
		if !ok || f.Size != int64(len(b)) || sum(b) != f.SHA256 {
			return nil, errors.New("payload member SHA256/size mismatch")
		}
		name := ""
		switch {
		case strings.HasPrefix(f.Path, "common/"):
			name = strings.TrimPrefix(f.Path, "common/")
			if name == "bin" || strings.HasPrefix(name, "bin/") || strings.HasPrefix(name, ".") {
				return nil, errors.New("reserved common payload path")
			}
		case f.Path == "linux-x86_64/bin/mz" || f.Path == "linux-aarch64/bin/mz":
			if e := machine(b, strings.Split(f.Path, "/")[0]); e != nil {
				return nil, e
			}
			if strings.HasPrefix(f.Path, target+"/") {
				name = "bin/mz"
			}
		default:
			return nil, errors.New("unsupported payload member")
		}
		if name != "" {
			if _, exists := selected[name]; exists {
				return nil, errors.New("duplicate installed file")
			}
			selected[name] = b
			receipts[name] = f.SHA256
		}
	}
	if _, ok := selected["bin/mz"]; !ok {
		return nil, errors.New("release has no matching Linux binary")
	}
	for name, b := range selected {
		dst := filepath.Join(dest, filepath.FromSlash(name))
		if e := os.MkdirAll(filepath.Dir(dst), 0700); e != nil {
			return nil, errors.New("cannot create staging directories")
		}
		mode := os.FileMode(0644)
		if name == "bin/mz" {
			mode = 0755
		}
		f, e := os.OpenFile(dst, os.O_WRONLY|os.O_CREATE|os.O_EXCL, mode)
		if e != nil {
			return nil, errors.New("cannot create staged file")
		}
		_, e = f.Write(b)
		if e == nil {
			e = f.Sync()
		}
		ce := f.Close()
		if e != nil || ce != nil {
			return nil, errors.New("cannot persist staged file")
		}
	}
	return receipts, nil
}
