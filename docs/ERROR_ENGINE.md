# Universal Error Intelligence Engine (Mozhi)

One centralized error and diagnostic system shared by **every**
subsystem: lexer, parser, semantic checks, interpreter, the native
build pipeline, the module/import system, the standard library and
the CLI. This document describes the engine, its registry, the smart
formatter, the JSON interface, the error history, the analyzer and
the safe auto-fix framework.

Nothing here replaces the previous behavior: existing codes, exit
codes and output formats are preserved. Everything is **additive**.

---

## 1. Architecture

```
 subsystems          central engine            intelligence layer
-----------+-----------------------------------+----------------------
 lexer      \                                     mz_errors.cpp
 parser      \   mz_diag.cpp  (engine +          - unified registry
 interpreter  >  code registry)                  - knowledge base
 modules     /   mz_diag_render.cpp              - Error IDs
 stdlib     /      (text + JSON v1)              - smart formatter
 CLI        /   mz_diag_ai.cpp (AI Diagnosis)    - analyzer
             |                                   mz_history.cpp
             |                                    - JSONL history store
             |                                   mz_fix.cpp
             |                                    - safe auto-fix framework
```

- `interpreter/include/mz_diag.h` + `src/mz_diag.cpp` — the central
  engine and the **single source of truth for codes**.
- `interpreter/src/mz_errors.cpp` — unified registry, knowledge base,
  Error IDs, smart formatter, local analyzer.
- `interpreter/src/mz_history.cpp` — configurable JSONL error history.
- `interpreter/src/mz_fix.cpp` — deterministic, safe fixes.
- CLI wiring lives in `src/main.cpp` (commands `errors`, `explain`,
  `check`, `doctor`, `fix`).

## 2. Error code registry

The registry is the append-only table in `mz_diag.cpp`. Severity,
category and title are stable public API: **a code is never renamed
and a title never changes meaning**. New codes are appended, so
future expansion never breaks compatibility.

### Unified families (added 3.14.0 cycle)

| Code   | Title                    | Category    |
| ------ | ------------------------ | ----------- |
| SRC001 | syntax error             | parser      |
| SRC002 | unknown token            | lexer       |
| TYP001 | type mismatch            | type        |
| IMP001 | import error             | import      |
| BLD001 | build error              | compiler    |
| RT001  | runtime error            | runtime     |
| RT002  | execution fuel exhausted | runtime     |
| MEM001 | memory error             | runtime     |
| ABI001 | ABI compatibility error  | compiler    |
| IO001  | file I/O error           | cli         |
| USG001 | command usage error      | cli         |

Every specific code emitted by a subsystem (`LEX001`, `PARSE002`,
`RUNTIME003`, ...) maps to exactly one unified family; the mapping
lives in `mz_errors.cpp` and is mirrored by `mozhi-doc`
(`lib/error-codes.mjs`). `mz doctor` verifies that every registered
code maps to a family — the check passes 41/41.

### Registry gaps closed

`MZFR001`, `PYFR003` and `IMPORT004` were emitted before this engine
but missing from the registry (generic fallback). They are now
registered with stable titles.

## 3. Diagnostic structure

Every diagnostic supports: unique **Error ID** (`#000124`),
error **code**, **severity** (`error`, `warning`, `info`, `hint`,
`debug`, `trace`), **message**, **root cause** (specific reason +
family cause), **file path**, **line**, **column** (1-based, code
points), **source snippet** with **highlighted caret span**,
**suggested solution**, **related diagnostics** (cascade grouping)
and a **documentation reference** (live URL).

Severities `debug` and `trace` extend the enum append-only; existing
numeric values are unchanged.

## 4. Smart formatter

`mz_errors_render_smart()` prints the professional layout:

```
[ERROR] RT002: Execution fuel exhausted

File: benchmark.mz
Line: 24
Column: 8

  24 | while (true) { work(n) }
     |         ^

Cause:
Execution exceeded the configured fuel limit.

Suggestion:
Increase the fuel limit.

Fix:
mz run benchmark.mz --fuel 1000000000

Error ID: #000124
```

- colored **and** non-colored (`--no-color`, `NO_COLOR`, TERM=dumb)
- terminal-width aware (snippet windows and caret spans are clipped)
- configurable verbosity (`--verbose` shows grouped cascades)
- used by `mz errors --last` / `mz errors` / `mz check` analysis

## 5. CLI commands

| Command | Description |
| --- | --- |
| `mz errors` | most recent recorded error, smart layout + store summary |
| `mz errors --last` | exactly the last record |
| `mz errors --history` | all records, one line each |
| `mz errors --code SRC001` | filter by specific **or** unified code |
| `mz errors --json` | JSON array export of the whole store |
| `mz errors --clear` | delete the history store |
| `mz explain RT002` | cause, suggestion, fix, docs URL for any code |
| `mz explain LEX001` | legacy code: shows its unified family |
| `mz check a.mz b.mz` | static verification (no execution), exit 1 on errors |
| `mz doctor` | environment health check (9 checks, `--json` supported) |
| `mz fix app.mz` | preview safe fixes as a diff (default, never writes) |
| `mz fix app.mz --preview` | same, explicit |
| `mz fix app.mz --apply` | write the fixes + `.bak` backup, then re-check |

Commands were chosen to fit the existing dispatcher (`run`, `lint`,
`build`, ...) — no existing command changed.

## 6. JSON diagnostics

Schema stays `mozhi.diagnostics.v1` (compatibility); two additive,
documented fields were added:

```json
{
  "schema": "mozhi.diagnostics.v1",
  "diagnostics": [
    {
      "errorId": "#000124",
      "code": "RT002",
      "unifiedCode": "RT002",
      "severity": "error",
      "message": "execution fuel exhausted",
      "reason": "execution exceeded the configured fuel limit of 100 steps",
      "help": "increase the fuel limit: ...",
      "file": "benchmark.mz", "line": 24, "column": 8,
      "endLine": 24, "endColumn": 12,
      "documentation": "https://crossberry-in.github.io/mozhi-doc/errors/RT002",
      "suppressed": false,
      "related": []
    }
  ],
  "summary": {"errors": 1, "warnings": 0, "info": 0, "hints": 0, "suppressed": 0}
}
```

Machine consumers: IDEs, `mz errors --json`, `mz doctor --json`,
`mz fix --json`, `mz explain --json`.

## 7. Smart analyzer

`mz_errors_analyze()` computes, from a finalized engine + history:

- **root cause selection** — first unsuppressed `error` (lexer
  problems win over same-line parser cascades, per `finalize`)
- **similar error detection** — Levenshtein similarity against past
  history records (`similar:` line when similarity >= 0.72)
- **multiple error grouping** — distinct unified codes (`groups:`)
- **error dependency tracking** — suppression chain view (`chain:`)
- **context-aware suggestions** — knowledge base + concrete command
  (`advice:` / `try:`)

Shown by `mz check` and available to embedders via the public API.

## 8. Error history

- Path: `$MOZHI_ERROR_LOG` → `$XDG_CACHE_HOME/mozhi/errors.jsonl`
  → `~/.cache/mozhi/errors.jsonl`.
- Disable: `MOZHI_NO_ERROR_HISTORY=1` or `MOZHI_ERROR_LOG=off`.
- One JSON object per record; fields: `id`, `ts`, `cmd`, `code`,
  `unifiedCode`, `severity`, `file`, `line`, `column`, `message`,
  `reason`, `help`, `exitCode`.
- Pruned to the newest 500 records on every append; **nothing is
  written for successful runs**, so no unnecessary permanent files.
- All writes are best effort: history problems can never break a
  command's exit code.

## 9. Safe auto-fix framework

Fixes are deterministic rewrites tied to registered diagnostics:

| Code | Fix | Trigger |
| --- | --- | --- |
| `LEX001` / `SRC002` | `^` → `**` | lone caret outside strings/comments |
| `LEX003` / `SRC001` | `\q` → `\\q` | unknown escape sequence |

Scanning is string/comment aware. **Nothing is ever modified
without the explicit `--apply` flag**; `mz fix` and `mz fix
--preview` only print a diff. `--apply` writes a `.bak` backup and
re-runs `mz check` on the rewritten file.

## 10. Fuel (RT002)

Execution fuel bounds runaway programs: one unit per evaluated
statement/expression. Unlimited by default (zero behavior change).

```bash
mz run benchmark.mz --fuel 1000000000
MOZHI_FUEL=1000000 mz run benchmark.mz
```

On exhaustion the interpreter stops with a positioned `RT002`
diagnostic naming the exact limit and the fix.

## 11. Compatibility

- Existing syntax, commands, exit codes: unchanged (regression tests
  assert stdout stays clean on success).
- Existing error handling: preserved; the engine wraps and extends
  it (`diag_report`, `classify_message`, cascade grouping untouched).
- ARM64 + x86_64: pure C/C++ with no new dependencies; cross-built
  for aarch64 as part of release CI.
- Portable MZX / module pipeline: unchanged; build failures now emit
  `BLD001`/`IMP001`/`IO001` with history records.
- Registry: append-only; unknown codes always fall back gracefully.

## 12. Tests

`tests/error_engine_test.sh` — 64 end-to-end checks: every registry
code explainable, legacy→unified mapping, did-you-mean, RT002 layout,
`MOZHI_FUEL`, unlimited-fuel regression, JSON `errorId`/`unifiedCode`,
history (`--history`, `--code`, `--json`, `--clear`, disable modes),
check exit codes + analysis, Unicode positions, fix safety (preview
never modifies), doctor (text + JSON), build failure codes, no-color
vs color, stdout purity. All pre-existing suites
(`diagnostics_test.sh`, `lang_features_test.sh`, `ai_test.sh`,
`app_test.sh`, `hardening_test.sh`, `hash_test.sh`, `mz_alias_test.sh`,
`import_mzx_test.sh`, `mozhi test tests/`) keep passing.

## 13. Pixel-art error UI

`docs/assets/error-ui/` carries the pixel-art renders of the engine
(generated by `scripts/make_error_ui_pixelart.py`):

| File | Content |
| --- | --- |
| `mz-error-hero.png` | terminal window with the RT002 smart view |
| `mz-error-codes.png` | unified registry badge grid |
| `mz-error-severity.png` | the five severity levels |
| `mz-doctor.png` | `mz doctor` health-check mockup |
| `mz-background.png` | the MZ crest wallpaper (`mz bg`) |

### 13.1 Pixel-art background (MZ crest, C++ + Go)

The error UI draws a shared pixel-art background: a 42x12 "MZ" crest
(Sweetie-16 inspired palette) rendered by one implementation per
language, from one identical logical pixel map:

- C++: `interpreter/include/mz_bg.h` + `interpreter/src/mz_bg.cpp`
  (compiled into every interpreter target; the Makefile picks the
  source up automatically)
- Go: `cmd/mozhi-tui/internal/bg` (TUI package with unit tests)

Rendering rules (identical in both languages):

- color mode: one ANSI 24-bit background escape per run of
  same-colored pixels, two terminal cells per logical pixel
- plain mode (`--no-color`): ASCII density art (`@` letters, `#`
  frame, `.` panel, spaces for transparent), **zero** escape
  sequences — safe for logs, CI and redirects
- JSON mode (`--json`): machine descriptor
  `{"type": "mz-bg", "schema": "mozhi.pixel-art.v1", ...}`

Where it appears:

| Surface | Default | Behavior |
| --- | --- | --- |
| `mz bg` | on | full crest preview (the dedicated command) |
| `mz doctor` | on (text mode only) | crest above the health checks |
| `mz errors` / `mz explain` | off | opt-in with `MOZHI_BG=1` |
| `mozhi-tui bg` | on | TUI mirror of `mz bg` (`--json` supported) |
| `mozhi-tui help` / interpreter-not-found box | on | crest above the panel |

Environment: `MOZHI_BG=0` disables the crest everywhere;
`MOZHI_BG=1` opts the error views in. JSON output is never decorated.
Compatibility: no existing command output changes unless the crest
hook fires, and every hook is env-gated.

## 14. Documentation

- Public site: `https://crossberry-in.github.io/mozhi-doc/errors/`
  (per-code pages generated from the mirrored registry) and
  `/docs/errors/` for the guide.
- CLI reference: `docs/CLI.md` (commands + JSON fields).
- Roadmap: `docs/FUTURES_313.md` §5.
