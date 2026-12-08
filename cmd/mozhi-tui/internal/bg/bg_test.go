package bg

import (
	"strings"
	"testing"
)

// The pixel map must stay rectangular: every row exactly 42 chars,
// 12 rows, matching mz_bg.cpp (BG_W/BG_H).
func TestRowDimensions(t *testing.T) {
	if len(Rows()) != 12 {
		t.Fatalf("height = %d, want 12", len(Rows()))
	}
	for y, r := range Rows() {
		if len(r) != 42 {
			t.Fatalf("row %d length = %d, want 42", y, len(r))
		}
	}
	if Width() != 42 || Height() != 12 {
		t.Fatalf("Width/Height = %d/%d, want 42/12", Width(), Height())
	}
}

// The MZ letters must be visible in plain mode and plain mode must
// never contain escape sequences (CI/log safety).
func TestPlainRenderNoAnsi(t *testing.T) {
	plain := Render(false)
	if strings.ContainsRune(plain, '\x1b') {
		t.Fatal("plain render contains ANSI escape sequences")
	}
	if !strings.Contains(plain, "@") {
		t.Fatal("plain render misses the MZ letter pixels (@)")
	}
	if !strings.Contains(plain, "#") {
		t.Fatal("plain render misses the frame pixels (#)")
	}
}

// Color mode paints truecolor background escapes and closes them.
func TestColorRenderAnsi(t *testing.T) {
	col := Render(true)
	if !strings.Contains(col, "\x1b[48;2;44;232;245m") {
		t.Fatal("color render misses the cyan frame escape")
	}
	if !strings.Contains(col, "\x1b[48;2;244;244;244m") {
		t.Fatal("color render misses the white letter escape")
	}
	if !strings.HasSuffix(col, "\x1b[0m\n") {
		t.Fatal("color render does not reset at the last row end")
	}
}

// The two implementations must agree on solid pixel positions.
func TestSolidAtBounds(t *testing.T) {
	if SolidAt(0, 0) {
		t.Fatal("corner (0,0) must be transparent")
	}
	if SolidAt(-1, 0) || SolidAt(0, 99) {
		t.Fatal("out-of-range pixels must be transparent")
	}
	if !SolidAt(2, 3) {
		t.Fatal("pixel inside the M letter must be solid")
	}
}

// Descriptor JSON stays machine-readable and versioned.
func TestDescriptorJSON(t *testing.T) {
	d := DescriptorJSON()
	for _, want := range []string{
		"\"type\": \"mz-bg\"",
		"\"schema\": \"mozhi.pixel-art.v1\"",
		"\"width\": 42",
		"\"height\": 12",
	} {
		if !strings.Contains(d, want) {
			t.Fatalf("descriptor JSON missing %s", want)
		}
	}
}
