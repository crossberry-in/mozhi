// Package bg renders the pixel-art error UI background (the "MZ"
// crest) for the Mozhi TUI.
//
// The logical pixel map is byte-identical to the interpreter's
// interpreter/src/mz_bg.cpp so the CLI and the TUI draw the same
// crest.  Rendering rules also match: color mode paints ANSI 24-bit
// background cells (two terminal cells per logical pixel), plain
// mode draws ASCII density characters with no escape sequences.
//
// Environment:
//
//	MOZHI_BG=0   the crest is disabled everywhere
//	MOZHI_BG=1   opt-in crest (used by error views)
package bg

import (
	"fmt"
	"os"
	"strings"
)

// Palette characters: '.' transparent, 'b' deep night, 'c' cyan
// frame, gradient rows r/o/y/g/c/u, 'w' white MZ letters, wave g/c.
var rows = []string{
	"..cccccccccccccccccccccccccccccccccccccc..",
	"..crrrrrrooooooyyyyyyggggggccccccuuuuuuc..",
	"..cbbww.......wwbbbbbbbwwwwwwwwwwwbbbbbc..",
	"..cbbwww.....wwwbbbbbbb.......www.bbbbbc..",
	"..cbbwwww...wwwwbbbbbbb......www..bbbbbc..",
	"..cbbww.wwwww.wwbbbbbbb.....www...bbbbbc..",
	"..cbbww..www..wwbbbbbbb....www....bbbbbc..",
	"..cbbww...w...wwbbbbbbb...www.....bbbbbc..",
	"..cbbww.......wwbbbbbbb..www......bbbbbc..",
	"..cbbww.......wwbbbbbbbwwwwwwwwwwwbbbbbc..",
	"..cgcgcgcgcgcgcgcgcgcgcgcgcgcgcgcgcgcgcc..",
	"..cccccccccccccccccccccccccccccccccccccc..",
}

type color struct {
	r, g, b int
	plain   byte
	hex     string
}

// Sweetie-16 inspired palette (mirrors scripts/make_error_ui_pixelart.py
// and mz_bg.cpp).
var palette = map[byte]color{
	'b': {26, 28, 44, '.', "#1a1c2c"},
	'c': {44, 232, 245, '#', "#2ce8f5"},
	'r': {228, 59, 68, '#', "#e43b44"},
	'o': {247, 118, 34, '#', "#f77622"},
	'y': {244, 191, 117, '#', "#f4bf75"},
	'g': {99, 199, 77, '#', "#63c74d"},
	'u': {91, 110, 225, '#', "#5b6ee1"},
	'w': {244, 244, 244, '@', "#f4f4f4"},
	'm': {196, 112, 230, '#', "#c470e6"},
}

// Width returns the logical pixel width of the crest.
func Width() int { return len(rows[0]) }

// Height returns the logical pixel height of the crest.
func Height() int { return len(rows) }

// Rows returns a copy of the logical pixel map (for tests/tools).
func Rows() []string {
	out := make([]string, len(rows))
	copy(out, rows)
	return out
}

// SolidAt reports whether the logical pixel (x, y) is visible.
func SolidAt(x, y int) bool {
	if y < 0 || y >= len(rows) || x < 0 || x >= len(rows[y]) {
		return false
	}
	_, ok := palette[rows[y][x]]
	return ok
}

// Disabled reports whether MOZHI_BG=0 turns the crest off.
func Disabled() bool { return os.Getenv("MOZHI_BG") == "0" }

// Render draws the crest: color=true paints ANSI 24-bit background
// cells, color=false draws plain ASCII art without any escapes.
func Render(col bool) string {
	var sb strings.Builder
	for _, row := range rows {
		for x := 0; x < len(row); x++ {
			c, ok := palette[row[x]]
			switch {
			case !ok:
				sb.WriteByte(' ')
			case col:
				run := 1
				for x+run < len(row) && row[x+run] == row[x] {
					run++
				}
				fmt.Fprintf(&sb, "\x1b[48;2;%d;%d;%dm", c.r, c.g, c.b)
				sb.WriteString(strings.Repeat("  ", run))
				x += run - 1
			default:
				sb.WriteByte(c.plain)
			}
		}
		if col {
			sb.WriteString("\x1b[0m")
		}
		sb.WriteByte('\n')
	}
	return sb.String()
}

// DescriptorJSON returns the machine-readable crest descriptor
// (schema mozhi.pixel-art.v1), identical in shape to `mz bg --json`.
func DescriptorJSON() string {
	var sb strings.Builder
	fmt.Fprintf(&sb, "{\n  \"type\": \"mz-bg\",\n  \"schema\": \"mozhi.pixel-art.v1\",\n")
	fmt.Fprintf(&sb, "  \"width\": %d,\n  \"height\": %d,\n  \"palette\": {\n", Width(), Height())
	first := true
	for _, ch := range []byte{'b', 'c', 'r', 'o', 'y', 'g', 'u', 'w', 'm'} {
		if !first {
			sb.WriteString(",\n")
		}
		first = false
		fmt.Fprintf(&sb, "    \"%c\": \"%s\"", ch, palette[ch].hex)
	}
	sb.WriteString("\n  },\n")
	sb.WriteString("  \"partOf\": \"Mozhi Universal Error Intelligence Engine UI\"\n}\n")
	return sb.String()
}
