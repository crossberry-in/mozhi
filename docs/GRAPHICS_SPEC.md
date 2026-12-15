# Mozhi Graphics Engine — Capability Audit, Compatibility Report and Implementation Plan

| | |
| --- | --- |
| Document status | **SPEC / PLAN — nothing described in Parts B–K is implemented.** This document does not claim any graphics capability for any published or unpublished Mozhi release. |
| Target profile | **Mozhi 3.13.0 baseline — the 3.12.0 experimental native toolchain carried forward** (Rust workspace: `compiler/*`, `runtime/engine`, `compiler/main`). The C++17 interpreter (npm 3.10/3.11 profile) and `mozhi-fast` are out of scope for this specification; see C.11 for the later porting note. |
| Release vehicle | **3.13.0** ships this specification as documentation plus the public distribution pipeline (cross-repo release to `crossberry-in/mozhi-doc`, auto-detect `install.sh`, interpreter version unified at 3.13.0). The graphics engine itself lands per the version gates in Part E: first graphics code in **3.14.0-alpha.1**. The `mz` native compiler banner stays `3.12.0 (experimental native)` until its own line cuts 3.13.x. |
| Audited revision | `main` @ `cef00c8` ("mzpm-api: classify backend outages/quota exhaustion as 503 backend_unavailable"), pushed 2026-12-05, workspace version 3.12.0 (`Cargo.toml:44`). |
| Date | 2026-12-06 |
| Inputs | Source-level audit of the compiler frontend, MIR, MZX, backend, engine and CLI; audit of terminal/TTY behavior; audit of tests, docs conventions, CI and benchmarks. All claims cite `file:line` in the audited tree. |
| Addresses | The 23-section "Mozhi Graphics Engine — Complete Future Development Specification" request. Section map: Part A→deliverable 1, Part B→deliverable 2, Part C→deliverable 3, Part D→deliverable 4, Part E→deliverable 5, Part F→deliverable 6; Parts G–K cover specification sections 11–23 point by point. |

---

## 0. How to read this document

Status vocabulary, aligned with the honesty norms already used in this repository
(`docs/UNIVERSAL_IMPORT.md:8-10`: *"Everything described here as implemented is covered by the test suites… Everything described as planned is **not implemented** and must not be presented as working anywhere."*):

| Label | Meaning |
| --- | --- |
| **IMPLEMENTED / TESTED** | Exists in the audited tree and is covered by a test that runs in CI. Used in Part A only. |
| **PLANNED** | Committed work item in this specification, assigned to a phase (Part E). Not written yet. |
| **PROPOSED** | Design direction under discussion; needs a decision before it can be scheduled. |
| **NOT SUPPORTED (as written)** | The requested construct cannot work in the 3.13.0 baseline (3.12.0 toolchain) without grammar/runtime extension; a concrete adaptation is given. |
| **EXPLICIT NON-CLAIM** | Something this specification refuses to claim, per development rules 22.8–22.10 and repository norms. |

Everything in Parts B–K is **PLANNED** unless explicitly marked otherwise. Nothing here
replaces the existing compiler or runtime (rule 22.6): every proposal extends crates that
already exist, or adds new sibling crates.

---

# Part A — Existing capability audit (deliverable 1)

## A.1 What actually exists in the 3.12.0 toolchain

The workspace advertises ~40 crates. Source-level inspection shows that the 3.12.0
native profile is carried by **eight real crates**; everything else is a 13-line
placeholder (`// TODO: Implement …`).

**Real, load-bearing crates:**

| Crate | Contents (evidence) |
| --- | --- |
| `compiler/frontend` | Single ~999-line file: lexer, Pratt parser, lowering to MIR. Token set, grammar, builtins all defined here (`compiler/frontend/src/lib.rs:136-150`, `:307-378`, `:689-701`). |
| `compiler/mir` | Typed bounded MIR (`Type::{Number,Bool,String}`, `compiler/mir/src/lib.rs:13-17`), verifier with budgets and must-initialize dataflow (`:132-342`). |
| `compiler/optimizer` | Deterministic unreachable-block removal; never removes potentially-failing arithmetic (`compiler/optimizer/src/lib.rs`). |
| `compiler/mzx` | Legacy MZX 1.0 container (CRC32) + Package 2.0 envelope (SHA256), deterministic writer/decoder (`compiler/mzx/src/lib.rs`, `package.rs`, `sha256.rs`). |
| `compiler/backend/native` | Real machine-code emitter for x86-64 and AArch64 (`compiler/backend/native/src/lib.rs:17-37`), incl. ARM64 overflow guards (`:360-429`). |
| `runtime/engine` | Lazy per-function JIT: RW→RX mmap pages (`runtime/engine/src/memory.rs:27-60`), tagged 16-byte `Value` (`lib.rs:13-31`), import-table intrinsics (`lib.rs:464-486`), C host ABI (`ffi.rs:26-140`). |
| `compiler/main` | The `mz` binary: run/build/check/verify/inspect, stdin mode, standalone ELF packaging, project manifests, offline help (`compiler/main/src/main.rs`, `stdin_source.rs`, `standalone.rs`, `project.rs`, `help.rs`). |
| `compiler/diagnostics` (import) | Not a separate pass — diagnostics are strings produced by frontend/main; the `compiler/diagnostics` crate itself is a stub. |

**Stubs (13 lines each, not referenced by `compiler/main/Cargo.toml:12-18`):**
`compiler/{lexer,parser,ast,semantic,codegen,diagnostics}`, `compiler/backend/{llvm,wasm,c}`,
`cli`, `package`, `formatter`, `linter`, `language-server`, `debugger`, `repl`, `tools`, and
`runtime/{memory,gc,threads,async,io,fs,net,time,process}`. The `inkwell` workspace
dependency (`Cargo.toml:80`) is unused by any member. The repo itself states this:
*"The `compiler/` crates other than `main`/`mzx`/`mir` are unrelated stubs"*
(`docs/UNIVERSAL_IMPORT.md:214-216`).

**Consequence for this specification:** the graphics engine attaches to a very small,
very strict core. There is no existing lexer/parser crate to "extend" in place — grammar
changes land in `compiler/frontend`, and runtime capabilities land in `runtime/engine` +
`compiler/main`. This is good for modularity (rule 22.11) but strictly bounds what a
graphics program can express (Part B).

## A.2 Language capability matrix (3.12.0 native profile, source-verified)

The banner of the CLI states the contract: *"EXPERIMENTAL native scalar toolchain / Not a
full-language replacement for 3.10.0"* (`compiler/main/src/main.rs:97-98`), and the manual
confirms: unsupported syntax *fails rather than invoking a legacy interpreter*
(`docs/native311/language.md:55-59`).

| Capability | Status | Evidence |
| --- | --- | --- |
| `fn` declarations, top-level only; recursion | Supported | `frontend:491-515`; pre-collected function table `:910-919`; recursion test `:962-963` |
| Default parameter values | Not supported | frontend's own tests assert `fn f(x=1){}` fails (`frontend:970`) |
| `let` / `const` / assignment / `+= -= *= /= %=` | Supported | `frontend:308-317`, `:450`, `:464-477`; const-reassign error `:604-606` |
| `if` / `else` / `else if` (no `elif` keyword) | Supported | `frontend:324-336` |
| `while` | Supported | `frontend:362-365` |
| C-style `for init; cond; inc { }` | Supported | `frontend:342-360`; condition must be Bool (`:792-794`) |
| `for x in …` (for-in) | Not supported | `in` is a reserved identifier (`:269`); no grammar path; failure asserted in tests (`native311_test.py:112-117`) |
| Range expressions (`1..100`, `1..=10`) | Not supported | No `..`/Range/DotDot token exists; `.` is not in the symbol set (`frontend:146-148`); `rg 'DotDot|Range|\.\.' compiler/` → 0 hits |
| `break` / `continue` / `return` | Supported | `frontend:366-371`, `:318-320` |
| String literals with `\n \r \t \\ \" \'` escapes | Supported | `frontend:97`, `:112-120` |
| Arbitrary Unicode inside string literals (`░▒▓█`, Tamil) | Supported (byte-preserved) | `frontend:123-126`; UTF-8 test `:991-993`; golden fixture prints `தமிழ்` (`tests/fixtures/native311/scalar.mz`) |
| `\uXXXX`, `\xNN`, `\e` escapes (ESC byte in source) | Not supported | escape whitelist is closed (`frontend:112-120`) |
| String concatenation, comparison, methods, indexing | Not supported | `+` is numeric-only (`engine:250-253`, `mir:219`); documented (`docs/native311/language.md:57-59`) |
| Arrays / maps / objects / closures / try-catch / ternary | Not supported | hard reject `frontend:375-378`; `x=[1]` asserted failing (`frontend:971`); MIR has no aggregate type (`mir:13-17`) |
| `import` (any form) in 3.12 native | Not supported | *"unsupported construct in experimental native frontend"* (`frontend:375-378`); the IMPORT003/MZFR001/PYFR codes live in the C++ interpreter, not here |
| User function args/returns | Numbers only | `mir:176-181`, `:236-238`, `:251-253`; explicit Number return on all paths (`frontend:947-952`) |
| String-typed `let` variables | Partially — a `String` slot exists (`mir:44`), usable for `echo` and truthiness only; useless for computation | `engine:352-366` (truthiness), `mir:219` (all operators numeric) |
| Keyword/named call arguments | Not supported | `:` is not a token (`frontend:146-148`); args strictly positional (`:424-443`) |
| Module-object calls (`canvas.create(40, 20)`) | Not supported | `.` is not a token; call resolution is a flat function map (`frontend:698-701`); `import` rejected |
| Builtins | **Exactly `echo` and `print`** (aliases), one argument, reserved names | `frontend:690-697`; reservation `:912-918` |
| `sleep`, clock, input, math, str functions | Not supported anywhere in the Rust path | only compile-time `Instant` (`engine:12,160`); `runtime/time` is a stub |
| Comments | `#` and `//` line comments | `frontend:43-47` |
| Number model | i64 with checked arithmetic, overflow promotes to f64; float remainder unsupported | `engine:286-309`, `:299-301` |
| Output | `echo`/`print` append to an in-memory buffer, flushed **once, after the whole run** | `engine:402-428` (quota `RT002`, denial `RT004`), `main.rs:77-83` |

## A.3 Runtime and terminal capability

1. **Execution model.** Verified MIR → lazy JIT. Every basic-block entry charges one unit
   of fuel (`backend/native` x64 `:199`, ARM64 `:467` → `engine:429-437`). Execution is
   allocation-free (Copy values, raw stack slots; *"no GC or mutable heap"*). There is no
   bytecode VM and **no interpreter fallback** in this profile — unsupported things fail
   at `mz check`/parse time (rule 22.18 "do not silently use a VM fallback" is already
   the status quo, and must be preserved).
2. **Output is batch, not stream.** All program output accumulates in
   `Context.output: Vec<u8>` and is written to real stdout exactly once, after
   `Engine::run` returns (`compiler/main/src/main.rs:77-83`). Today no program can
   animate, interleave output with waiting, or clear a line mid-run.
3. **No TTY awareness.** `isatty`, `termios`, `TIOCGWINSZ`, raw mode: zero hits in all
   Rust sources. No `env::var` reads in `compiler/**` or `runtime/**` — the language and
   runtime cannot see `TERM`, `COLORTERM`, `NO_COLOR`, `CI`, `COLUMNS` (by design; the
   sandbox posture also means stdin mode grants no capabilities,
   `docs/native311/stdin.md:93-96`).
4. **No time, no signals.** No sleep/clock in the 3.12 path (`runtime/time` stub). No
   SIGINT/SIGTERM handling anywhere in `compiler/`/`runtime/`/`cli/`; panics are caught
   with `catch_unwind` at JIT boundaries and converted to error strings
   (`engine:161-189, 314-322`); errors exit 1 (`main.rs:383-414`). A Ctrl+C during a run
   kills the process with default handling — **there is no restoration hook today**.
5. **Limits that bound any render loop** (all hard-enforced):

   | Limit | Value | Evidence |
   | --- | --- | --- |
   | Source size / stdin | 1 MiB | `frontend:5`, `stdin_source.rs:7` |
   | Tokens / nesting depth | 8192 / 64 | `frontend:6-7` |
   | Functions / slots / params | 256 / 256 / 32 | `mir:3-5` |
   | Blocks / instructions | 4096 / 100 000 | `mir:6-7` |
   | Strings / per-string / total | 1024 / 64 KiB / 1 MiB | `mir:8-10` |
   | MZX file | 1 GiB (3.16.1; was 16 MiB) | `mzx lib.rs:16` |
   | Fuel default / max | 10 000 000 blocks / 1 000 000 000 | `engine:56`, `:219-224` |
   | Call depth | 128 (hard) | `engine:57`, `:219-221` |
   | Output quota default / max | 1 MiB / 16 MiB (hard error, no truncation) | `engine:58`, `:221`, `:421-423` |
   | Code memory quota | 32 MiB default / 256 MiB hard | `engine:113-119` |

## A.4 CLI surface, diagnostics, packaging

- **Subcommands (whitelist):** `run`, `build`, `check`, `verify`, `inspect` plus `help`
  (30+ offline topics, `help.rs:2-112`), `--version`, `--help`, global `--json`
  (`main.rs:154-158`, `:404-411`). Shorthand: `mz file.mzx` and `mz -` route to `run`
  (`main.rs:124-131`). Flags: `--fuel N`, `--deny-output`, `--stats`, `-O0/-O1`, `-o`,
  `--standalone`, `--format mzx|bin`, `--mode portable|native`, `--target` (accepted,
  always errors). There is **no** `test`, `pkg`, `install`, `universal`, `import`, REPL
  or LSP command in 3.12 (`CLI003: unknown command`, `main.rs:158`).
- **Stdin mode:** `mz -` reads UTF-8 source (never MZX) up to 1 MiB and is the only path
  with real `line:column` error positions (`stdin_source.rs:34-59`); file-mode errors
  report byte offsets only (`SRC001 at byte N`, `frontend:22-24`).
- **Project manifests:** `mz.toml`/`mozhi.toml` (both together = error) with a strict
  scalar schema; `[build] mode = "native"/"interpreter"` is rejected in this profile
  (`project.rs:112-128`, `:133-150`).
- **Diagnostics:** single-line codes `SRC001/SRC002`, `MIR001`, `MZX001`, `PKG001`,
  `CLI001-CLI004`, `RT001/RT002/RT004`, `RUNTIME002`, `JIT001-003`, `CFG001`, `ABI001`.
- **MZX containers:** legacy MZX 1.0 (magic `MZX\0`, 72-byte header, CRC32 at bytes
  `40..44`, *checksum is not a signature*, `mzx lib.rs:16-29, 150-167, 251-253`) and
  Package 2.0 (96-byte header, bounded manifest with
  `entry="mozhi/entry.mzx"`, `profile="mozhi-native-scalar"`,
  `minimum_runtime="3.12.0"`, 64-byte index, SHA256 of payload at index `24..56`,
  package SHA256 at header `64..96`; decode always re-runs MIR verification,
  `package.rs:42-69, 79-115`). Decoding is fail-closed: every truncation and every
  single-byte mutation is rejected (10 crate tests in `compiler/mzx`), and the same
  discipline is asserted end-to-end against a committed golden fixture
  (`tests/fixtures/native311/scalar.mzx`, `native311_test.py:79-85`).
- **Standalone builds:** the current `mz` image gains a `.mozhi.mzx` ELF section and a
  `MZLAUNCH` mode marker; execution uses the embedded lazy JIT — *"Standalone means
  embedded lazy JIT, NOT AOT"*, and `--native`/AOT is explicitly refused
  (`standalone.rs:8-31, 221-263`; `main.rs:110`, `:225-229`).

## A.5 Graphics-adjacent prior art already in the repository

The Rust 3.12 toolchain contains **zero** graphics, color, ANSI, canvas or cursor code
(verified by exhaustive pattern search: `\x1b`, `033[`, `38;2`, `48;2`, `truecolor`,
block characters, `canvas`, `framebuffer`, `sprite`, `spinner`, `progress`, `TIOCGWINSZ`,
`termios`, `crossterm|termion|ratatui` → 0 hits in `compiler/**`, `runtime/**`, `cli/**`).
The following prior art exists **outside** the 3.12 path and is reusable as reference or
ported code:

| Location | What it provides | Reuse |
| --- | --- | --- |
| `interpreter/src/mz_diag.cpp:160-173` | Capability detection: `NO_COLOR`, `MOZHI_NO_COLOR`, `TERM=dumb`, `isatty(stderr)`, `MOZHI_DIAG_WIDTH` + `ioctl(2, TIOCGWINSZ)` (cols ≥ 40) | Port to Rust for the terminal backend (C.5) |
| `interpreter/src/mz_diag_render.cpp:130-132` | SGR palette (bold/dim/uline/8 colors + reset), display-width table, caret-row snippet renderer | Reference for SGR emission and width handling |
| `interpreter/src/main.cpp:74-75` | `--color` / `--no-color` flags | Naming precedent for CLI flags |
| `cmd/mozhi-tui/internal/spinner/spinner.go:9-49` | Braille spinner frames `⠋⠙⠹⠸⠼⠴⠦⠧⠇⠏`, `\r\033[36m…\033[0m` frame overwrite, `█`/`░` progress bar | Frame vocabulary for CLI animation (Part I); frame pacing by host `time.Sleep` |
| `cmd/mozhi-tui/internal/theme/theme.go` | lipgloss hex theme, rounded boxes, banner | Visual reference only (Go, not linked to `mz`) |
| `npm/lib/appman.js:544-578` | ANSI 256-color palette math, banner cells, ANSI-strip regex | 256-color mapping reference |
| `site/public/install.sh:26-28, 67-105` | `[ -t 2 ]` gating, `NO_COLOR`, `\r\033[2K` line-erase spinner and download progress | Non-TTY fallback idiom |
| `docs/FUTURES_312.md:94-127` | **PROPOSED** "virtual animation profile": frame as pure function of time; *"Mozhi computes the pose… a host adapter receives the per-frame values and owns pixels, input and timing"*; proposed `show(x, y)` frame event, `lerp`, trig builtins; determinism for testability | **Direct architectural precedent.** Part C.2 adopts and extends this model; cited explicitly |
| `docs/FUTURES_312.md:3-5` | *"Nothing in this file is implemented"* | Boundary: our spec must keep the same separation |

## A.6 Infrastructure available for reuse (tests, CI, docs, benchmarks)

- **Black-box driver pattern:** Python `unittest` + `invoke()` helper with hard
  timeouts, binary resolution via `MOZHI_311_BIN` / `MOZHI_312_BIN` env vars, and nearly
  every execution under `env={'PATH': ''}` to prove no shell/node/python fallback
  (`tests/native311_test.py:20-40`, `tests/universal312_test.py:15-37`,
  `docs/TESTING.md:8-9`). Missing binary = hard failure, never a skip.
- **Version gate:** `MOZHI_EXPECT_VERSION` assertion of the exact banner
  (`native311_test.py:48-52`; `universal312_test.py:57` pins `3.12.0`).
- **Golden-byte discipline:** committed MZX fixture, byte-identical builds, *"changing
  canonical bytes requires a version review"* (`tests/fixtures/native311/scalar.mz:1`).
- **Mutation/corruption fuzzing:** re-checksummed single-byte attacks and truncations
  must fail closed (`native311_test.py:279-292`, `universal312_test.py:154-182`).
- **Docs-as-tests:** `docs/native311/*.md` are byte-identical mirrors of `mz help`
  topics (`native311_docs_test.py:20-33`), and every ``` ```mozhi ``` fence with an
  "Expected output:" block is executed at `-O0` and `-O1` (`:36-55`). New docs in this
  convention are automatically executable tests.
- **Rust unit tests:** ≈53 `#[test]` functions across `mir` (verifier), `mzx`
  (golden/corruption), `frontend` (unsupported-construct rejection), `backend/native`
  (x64+ARM64 emitters), `optimizer`, `main` (stdin/standalone/project), `engine`
  (limits/FFI/format), plus a differential oracle suite
  (`runtime/engine/tests/mir_differential.rs`).
- **CI:** `native-311.yml` and `universal-312.yml` run on **real ARM64 hardware**
  (`ubuntu-24.04-arm`), Rust pinned to 1.85.0, offline `--locked` builds, nightly
  sanitizer pass (`-Zbuild-std` ASan/TSan) over the five real crates
  (`.github/workflows/native-311.yml:120-122`). Explicit policy: *"ARM64 support is
  conditional on this job passing on actual ARM64 hardware; cross compilation alone is
  insufficient"* (`native-311.yml:101-102`).
- **Benchmark discipline:** `benchmarks/compare.py` verifies output on *every* warmup
  and timed sample against independent Rust/Python oracles, medians with warmups,
  randomized seeded order, JSON+Markdown evidence with SHA256 provenance, refuses to
  overwrite existing reports (`compare.py:74, 182-183`);
  `benchmarks/native311.py` shows the in-process warm/cold sampling pattern.
- **Failure-surfacing:** `scripts/native311_ci.py` — *"never turn a failed test into an
  artifact-only success."*

---

# Part B — Syntax compatibility report (deliverable 2)

Every code sample in the graphics specification was checked, construct by construct,
against the real lexer/parser (`compiler/frontend/src/lib.rs`) and the MIR verifier
(`compiler/mir/src/lib.rs`). Verdicts are mechanical, not stylistic: if a token does not
exist in the lexer, the sample cannot tokenize, let alone compile.

## B.1 Construct-by-construct verdicts

| # | Construct (from the specification's examples) | Verdict | Why (source evidence) |
| --- | --- | --- | --- |
| 1 | `canvas.create(40, 20)` — module-object method call | **NOT SUPPORTED (as written)** | `.` is not a token: the single-char symbol set is `( ) { } , ; + - * / % < > = !` (`frontend:146-148`). Call resolution is a flat per-module function map (`frontend:698-701`). |
| 2 | `art.pixel(1, 1, "█", "#FF0000")` — builtin call with string args | **PARTIAL** | Builtin-style calls with string-literal arguments already exist (`echo("text")`, `frontend:690-697`), and UTF-8 literals are byte-preserved (`:123-126`). But there is no mechanism to *register* new builtins in the language surface today — the set is exactly `{echo, print}` — and string-typed values cannot flow through user functions (`mir:236-238`). |
| 3 | `art.color("#FF0000")` / `art.background("#000000")` — string state setters | **NOT SUPPORTED (as written)** | Same as #1/#2; also there is no global mutable state a language function could set (no variables visible to builtins; slots are per-function locals). Adaptation: pass colors per call, or use host-side palette indices (B.3). |
| 4 | `art.pixel(2, 1, "▓", "#00FF00")` — per-pixel colors | **PARTIAL** | Feasible via new builtins with string-literal color args; see B.3 API. |
| 5 | `art.gradient(0, 0, 20, 5, "#FF0000", "#0000FF")` | **PARTIAL** | Same mechanism; interpolation math must live host-side or as scalar arithmetic in-language (floats are supported, `frontend:60-89`). |
| 6 | `art.render()` — zero-arg method call | **NOT SUPPORTED (as written)** | `.` impossible; a plain `render()` would also fail: *"only named functions can be called"* and `render` is not user-defined (`frontend:439-441, 698-701`). |
| 7 | `pixel.create(16, 16)` / `pixel.draw` / `pixel.fill` / `pixel.preview` | **NOT SUPPORTED (as written)** | Same as #1; `preview` also implies TTY interaction that today's batch output cannot do (A.3.2). |
| 8 | `art.text(2, 2, "MOZHI", "cyan")` — named color strings | **PARTIAL** | String literal args fine; `"cyan"` must be resolved host-side to a palette entry (new builtin logic). |
| 9 | `art.box(1, 1, 30, 8, "blue")` | **PARTIAL** | Same as #8. |
| 10 | `icon.create("star", 16, 16)` / `icon.save("star.png")` | **NOT SUPPORTED (as written)** | #1, plus `save` implies filesystem write capability that does not exist in the runtime (the 3.12 profile has no fs capability at all; `runtime/fs` is a stub). File output must be a **CLI-side** command, not a language builtin. |
| 11 | `sprite.create("player", 16, 16)` / `sprite.frame("player", "walk1")` / `sprite.position(...)` | **NOT SUPPORTED (as written)** | #1, plus string-keyed registries ("player", "walk1") need host-side naming; the language can only pass scalars/bools/string-literals per call. |
| 12 | `animation.play("loading", fps: 12, loop: true)` — keyword arguments | **NOT SUPPORTED (as written)** | `:` is not a token (`frontend:146-148`); arguments are strictly positional (`frontend:424-443`). The keyword-argument diagnostic PYFR001 exists only in the C++ interpreter's Python frontend (`interpreter/src/py_frontend.c:1264-1270`). Adaptation: positional form `animation_play("loading", 12, 1)` (fps, loop-as-Bool). |
| 13 | `spinner.start("Loading Mozhi")` / `spinner.stop("Completed!")` | **PARTIAL** | Buildable only as host-side runtime components (Go spinner prior art, A.5); the language cannot sleep or wall-clock (`runtime/time` is a stub). |
| 14 | `sleep(1000)` | **NOT SUPPORTED (as written)** | No sleep/clock anywhere in the Rust path (A.2 last-but-two rows; searched `sleep|clock|SystemTime` in `compiler/`+`runtime/engine` → only compile-time `Instant`). Proposal in C.6. |
| 15 | `progress.start("Building", 100)` / `progress.update(i)` / `progress.finish(...)` | **PARTIAL** | Same class as #13; deterministic re-render per update is feasible through the frame channel (C.4). |
| 16 | `for (i in 1..100)` — for-in over range | **NOT SUPPORTED (as written)** | No `in`-loop grammar (only C-style `for`, `frontend:342-360`); no `..` token. Rewrite as `for i=1; i<=100; i+=1 { … }` — this is the documented idiom in every test (`native311_test.py:101`). |
| 17 | `fn greet(name = "world")` — string default args | **NOT SUPPORTED (as written)** | Defaults are rejected (`frontend:970`); parameters are Numbers only (`mir:176-181`). This example in the spec is npm-3.10 syntax and must not be presented as 3.12 syntax (repo precedent: `examples/native-cli/README.md` carries exactly this warning). |
| 18 | `"Hello, " + name + "!"` — string concatenation | **NOT SUPPORTED (as written)** | `+` lowers to numeric Add; runtime rejects string operands `RT001` (`engine:250-253`); documented (`docs/native311/language.md:57-59`). |
| 19 | `{ message: "Hello from Mozhi" }` / `req.json()` — web platform | **NOT SUPPORTED (as written)** | npm-3.10 syntax; in 3.12 there are no objects, no `import`, no web APIs (`frontend:375-378`). Out of scope by profile choice. |
| 20 | `import web` / `import math` | **NOT SUPPORTED (as written)** | `import` is a hard parse error in 3.12 (`frontend:375-378`); test asserts failure (`frontend:968`). |
| 21 | String/char literals `░ ▒ ▓ █ ▀ ▄ ▌ ▐ ▖ ▗ ▚ ▞ ▛ ▜ ▟ ▙` as data | **SUPPORTED (as literals)** | UTF-8 preserved byte-for-byte in string literals (`frontend:123-126`); printable via `echo` (`:690-697`). They cannot be computed on, split, or indexed — the engine must treat them as opaque render payloads. |
| 22 | Numeric loops drawing frames (`while frame < frames { … }`) | **SUPPORTED** | C-style loops + scalar arithmetic are the profile's core strength; this is exactly the shape `docs/FUTURES_312.md:111-124` already sketches. |
| 23 | Float math for easing/interpolation (`lerp`, gradients) | **SUPPORTED** (arithmetic) | f64 literals and arithmetic (`frontend:60-89`); **no `sin`/`cos`/`sqrt` builtins exist** — trig must be added as new builtins or approximated in-language (fixpoint/polynomial), which the spec must state honestly. |

**Summary:** 4 constructs are fully supported today, 8 are partially feasible behind new
builtins, 11 are impossible as written. None of the eleven "impossible" ones require
abandoning the graphics goal — they require the adaptation in B.2/B.3.

## B.2 Adaptation strategy (options considered)

| Option | Description | Rule compliance | Assessment |
| --- | --- | --- | --- |
| **A. Flat prefixed builtins (recommended, phases 1–4)** | Register a new family of host builtins — `canvas_create(w, h)`, `art_pixel(canvas, x, y, ch, fg, bg)`, … — in the lowering pass next to `echo`/`print`, backed by a new graphics runtime crate. No grammar change: `.`/`:`/`..` stay out of the language; strings flow only as literals into builtins; all canvases are host-side objects addressed by numeric handles. | 22.3, 22.5, 22.6, 22.11, 22.15 all satisfied; mirrors how `echo` is already implemented (`frontend:690-697`) | Smallest possible diff to the compiler; independently testable per builtin; zero risk to existing programs (new names cannot collide: only `echo`/`print` are reserved, `frontend:912-918`). |
| **B. Grammar extension: `.` namespaces (later, opt-in)** | Add a `.` token to `frontend`, a module table for `canvas`/`art`/`pixel`/`icon`/`sprite`/`animation`, and rewrite `canvas.create(40, 20)` → the same builtin calls. Requires version bump of the frontend + MIR compat review (golden bytes unchanged), docs updates in the help-mirror, and failure tests for every other use of `.` (`a.b` must still fail for unknown namespaces). | 22.3 satisfiable; 22.5 satisfiable but needs care (MZX golden bytes must not move) | Better ergonomics, matches the specification's prose API literally. Schedule as a separate, versioned phase (E, Phase 5+) **after** Option A has shipped and stabilized — never in the same change as the graphics runtime itself. |
| **C. Full-language profile path (interpreter/npm)** | Implement the graphics API in the C++17 interpreter where modules, strings and collections already exist. | Conflicts with the chosen scope (3.12 only) | Deferred; see C.10. The scalar-native API in Option A is designed so a later 3.10-profile port can share the same wire formats (MZ*) and the same terminal encoder. |

**Decision recorded:** proceed with **Option A**; keep the exact spelling of the
specification's API as the *target vocabulary* (so Option B later becomes a pure syntax
remap), and define the mapping now:

| Specification API (target) | 3.12-native form (this plan) |
| --- | --- |
| `canvas.create(40, 20)` | `canvas_create(40, 20)` → returns canvas id (Number) |
| `canvas.clear()` | `canvas_clear(id)` |
| `canvas.resize(80, 30)` | `canvas_resize(id, 80, 30)` |
| `canvas.render()` / `art.render()` | `canvas_render(id)` |
| `art.pixel(1, 1, "█", "#FF0000")` | `art_pixel(id, 1, 1, "█", 16711680, 0)` — colors as `0xRRGGBB` Numbers, or palette indices (B.3) |
| `art.text(0, 0, "MOZHI", "cyan")` | `art_text(id, 0, 0, "MOZHI", 4)` — `"cyan"` → palette slot 4 defined by `palette_set(4, 0, 255, 255)` |
| `art.gradient(0,0,20,5,"#FF0000","#0000FF")` | `art_gradient(id, 0, 0, 20, 5, 16711680, 255)` |
| `pixel.create(16, 16)` | `pixel_create(16, 16)` |
| `animation.play("loading", fps: 12, loop: true)` | `animation_play(id, 12, true)` |
| `icon.save("star.png")` | **CLI command** `mz icon export star.mzicon --format png` (no fs capability in-language) |
| `sleep(1000)` | Host-paced frames (C.6); deterministic `frame_wait(n)` for in-language sequencing |

## B.3 Revised API surface v0.1 (complete builtin list per module)

Naming rules: module-prefixed `snake_case` builtins; every builtin is total (errors are
returned, never panics); every integer argument is bounds-checked host-side; colors are
`0xRRGGBB` Numbers or palette indices 0–255; all handle arguments are Numbers returned
by earlier calls; unknown handle → `GX001`; out-of-range coordinate/color → `GX002`;
invalid UTF-8 or overlong payload → `GX003`; capability missing → `GX004` (codes listed
in C.8; error style matches `SRC001`/`PKG001` conventions).

**Terminal Canvas (Phase 1):** `canvas_create(w, h)`, `canvas_clear(id)`,
`canvas_resize(id, w, h)`, `canvas_render(id)`, `canvas_set_bg(id, color)`,
`canvas_clip(id, x, y, w, h)`, `canvas_layer_new(id)`, `canvas_layer_order(id, layer, z)`,
`canvas_refresh(id)` (diff-based partial redraw, C.4), `canvas_free(id)`.
Multiple instances supported (host-side store, bounded count — C.2).

**Unicode Block Art / ASCII Art / ANSI Art (Phase 1):** `art_text(id, x, y, text, color)`,
`art_pixel(id, x, y, ch, fg, bg)`, `art_box(id, x, y, w, h, fg, bg, style)` (style: 0=single-line, 1=double, 2=ASCII, 3=heavy), `art_line(id, x1, y1, x2, y2, ch, color)`,
`art_rect(id, x, y, w, h, ch, color)`, `art_circle(id, cx, cy, r, ch, color)`,
`art_fill(id, x, y, fg, bg)` (flood fill), `art_erase(id, x, y)`,
`art_gradient(id, x, y, w, h, color_a, color_b)`, `art_gradient_h(id, …)` (vertical/horizontal variants),
`art_from_ascii(id, x, y, text)` (raw paste, colorless).

**Color Engine (Phase 1 basic / Phase 2 full):** `palette_set(index, r, g, b)` (0–255),
`palette_get(index)` → packed RGB, `color_mix(a, b, t)` → packed RGB (pure math, in-language usable),
`color_fg(id, color)`, `color_bg(id, color)`, `color_reset(id)`.
Truecolor/256/16/mono resolution and `COLORTERM`/`NO_COLOR` detection are host-side (C.5) —
the language API never changes with terminal capability.

**Pixel Art Engine (Phase 3):** `pixel_create(w, h)` (8×8 … 128×128, bounded),
`pixel_draw(p, x, y, color)`, `pixel_erase(p, x, y)`, `pixel_fill(p, x, y, color)` (scanline flood),
`pixel_line/rect/circle(p, …)`, `pixel_pick(p, x, y)` → packed RGB,
`pixel_flip_h/v(p)`, `pixel_rotate(p, quarters)`, `pixel_copy(dst, src, x, y, w, h)`,
`pixel_undo(p)` / `pixel_redo(p)` (bounded history, host-side),
`pixel_grid(p, on)` (rendering aid), `pixel_scale(p, factor)`, `pixel_preview(p)`
(= half-block render to canvas 0), `pixel_to_canvas(p, canvas, x, y)`.

**Icon Creator (Phase 3):** `icon_create(name_id, w, h, transparent)` — names live in the
string pool (host-side registry, bounded), `icon_pixel(i, x, y, color)` (alpha via
transparent flag), `icon_preview(i)`, `icon_duplicate(i)`, `icon_resize(i, w, h)`.
Saving/collections are CLI-side (`mz icon export`, Part I), never language-side.

**Sprite Engine (Phase 4):** `sprite_create(w, h)`, `sprite_frame_add(s)`,
`sprite_frame_select(s, index)`, `sprite_draw(s, canvas, x, y, layer)`,
`sprite_move(s, dx, dy)`, `sprite_scale(s, factor)`, `sprite_flip(s, axis)`,
`sprite_rotate(s, quarters)`, `sprite_visible(s, on)`,
`sprite_hit(a, ax, ay, b, bx, by)` → AABB collision Bool,
`sprite_sheet_load(s, columns, rows)` (from an in-package MZSPR payload — C.9).

**Animation Engine (Phase 4):** `anim_create()`, `anim_frame_add(a, sprite_or_canvas_id, duration_ticks)`,
`anim_play(a, fps, loop)` — fps is a *target* consumed by the host pacer (C.6),
`anim_stop(a)`, `anim_pause(a)`, `anim_resume(a)`, `anim_reverse(a, on)`,
`anim_frame_count(a)`, `anim_step(a)` (manual, deterministic single-frame advance —
the testable core), plus text/progress primitives: `text_type(canvas, x, y, text, cps)`,
`text_reveal(canvas, x, y, text, col)`.

**CLI animation components (Phase 5, host-side; exposed to language as thin builtins):**
`spinner_start(style)` / `spinner_stop(message)` / `spinner_tick()` (deterministic tick,
host paces wall time), `progress_start(total)` / `progress_update(value)` /
`progress_finish(message)`, `counter_show(value)`, `notify(message, style)`,
`table_begin(cols)` / `table_row(...)` / `table_flush()`, `menu_begin(title)` /
`menu_option(text)` / `menu_show()` → selected index (input only in interactive mode, C.6).

**Editor, exporters, converters (Phases 5–6):** no language builtins; these are CLI
commands and host components (Parts I, H.3, C.7). This is deliberate: an interactive
editor needs raw-mode keyboard input, which must never leak into non-interactive runs
(rule 22.4; sandbox posture in A.3.3).

**Language-side helpers (Phase 2, pure scalar builtins usable in expressions):**
`math_sin(x)`, `math_cos(x)`, `math_sqrt(x)`, `math_abs(x)`, `math_floor(x)`,
`math_lerp(a, b, t)` — required by gradients, easing, motion; each implemented in the
engine's import table with documented precision, tested against fixed vectors (the
differential-oracle pattern from `runtime/engine/tests/mir_differential.rs`).

Every builtin above is registered in exactly one place (the lowering pass, next to
`echo`) and one place in the engine (import table, `engine:464-486` pattern), so each can
land as an independently reviewed, independently tested unit (rule 22.11).

---

# Part C — Runtime architecture proposal (deliverable 3)

## C.1 Design principles

| # | Principle | Source |
| --- | --- | --- |
| 1 | Extend, never replace: all work lands in `compiler/frontend` (builtin registration), `runtime/engine` (import table + frame sink), `compiler/main` (CLI), and **new sibling crates**. No existing crate is rewritten. | rule 22.6; A.1 |
| 2 | Mozhi computes, host renders — the same division `docs/FUTURES_312.md:102-104` already commits to: *"Mozhi computes the pose. It stays free of windows, canvases and GPUs."* Language programs stay pure and deterministic; wall-clock, terminal and filesystem effects live in the CLI host. | rule 22.14; FUTURES precedent |
| 3 | Zero new external dependencies. SHA256 already exists in-tree (`compiler/mzx/src/sha256.rs`); CRC32/adler32/deflate-stored/LZW are hand-written (~600 lines total); termios/ioctl via hand-rolled `extern "C"` bindings. The `libc` crate is listed as PROPOSED-only and needs an explicit decision. | rule 22.7; §18 |
| 4 | Deterministic core, timed shell: render output is a pure function of canvas state; FPS enters only in the host pacer. Programs are testable with the existing expected-output discipline. | `FUTURES_312.md:125-127` |
| 5 | Bounded everything: canvases, layers, frames, history, memory, bytes-per-frame — every budget a compile-time constant, every overflow a diagnostic, never a truncation. | §19; mirrors `RT002` no-truncation policy (`engine:421-423`) |
| 6 | Fail explicitly, never silently degrade: unsupported capability → `GX004`; corrupt file → `GX007`; no VM/interpreter fallback for graphics (none exists anyway, A.3.1). | rules 22.4, 22.18 |
| 7 | Small independently testable modules: one builtin family = one lowering branch = one engine import = one test file. | rule 22.11 |
| 8 | Honest status labels in every doc and every release note. | rule 22.8–22.10; repo norms (A.6) |

## C.2 Execution model: host-side graphics state, numeric handles

The 3.12 language has no arrays, structs or modules (A.2), so **no framebuffer can live in
Mozhi variables**. All graphics state therefore lives in a host-side store inside the
graphics runtime, addressed by **numeric handles** returned from constructors:

```mozhi
# moon.mz — target shape after Phase 1 (PLANNED; does not run today)
let sky = canvas_create(40, 12)        # handle: Number
canvas_set_bg(sky, 101010)             # 0x101010 as a Number literal
art_box(sky, 0, 0, 39, 11, 46242, 0, 2)   # ASCII border style=2
art_text(sky, 2, 1, "MOZHI", 220)      # color via palette index
canvas_render(sky)                     # encode + emit through frame channel
```

This keeps every language-visible value a `Number`/`Bool`/string-literal — i.e. exactly
the MIR type model (`mir:13-17`) — and means **zero grammar changes** for Phases 1–4.
Handles are opaque: arithmetic on them is meaningless and unchecked by the language, but
every builtin validates them (`GX001`).

Engine integration follows the existing import-table pattern: today the JIT code calls
exactly seven host imports (`binary, truthy, not, neg, print, call, tick`,
`engine:464-486`); graphics builtins become additional table entries registered once, and
the emitter's import stubs are extended symmetrically in `compiler/backend/native`
(versioned; golden MZX bytes do not move because MIR instruction *tags* are unchanged —
new behavior binds to new `Call` targets, and a legacy MZX still runs unchanged).

## C.3 Graphics data model

- **Cell** = `{ grapheme: [u8; 4] (UTF-8, validated), fg: RGB24, bg: RGB24, attr: u8 (bold/dim/reverse/underline) }` — 12 bytes, fixed size.
- **Canvas** = `Vec<Cell>` of `w * h`, `w ≤ 512`, `h ≤ 256`, area ≤ 65 536 cells per canvas, ≤ 8 live canvases. Bounds are compile-time constants; `canvas_create` beyond them → `GX002`.
- **Layer** = a canvas-sized overlay with `z` order; ≤ 8 layers per canvas; compositing is painter's-order with per-layer transparency flag (spec's "transparency simulation": a cell is transparent iff `attr.transparent == 1`, letting lower layers show through — there is no alpha blending, stated honestly).
- **Pixel grid** = logical `w × h` RGB buffer stored host-side; rendered through **half-block packing**: one terminal row displays two logical pixel rows (top pixel → cell fg with `▀`, bottom pixel → cell bg with `▀`), so a 16×16 pixel icon renders as 16 columns × 8 terminal rows; 1:1 mode renders one pixel per cell. Quadrant/sextant chars are a PROPOSED refinement (limited color fidelity per cell) and are never claimed by default.
- **Color model** = RGB24 everywhere internally; palettes map index 0–255 → RGB24; gradients interpolate in RGB space with `t` as float in-language (`color_mix`) or host-side per-cell.
- **Sprite / animation** = ordered frame lists referencing pixel grids + durations in ticks + fps metadata; AABB collision on logical coordinates.

## C.4 Rendering pipeline and the frame channel

```
language draws ──▶ gxcore canvas store ──▶ compositor (layers, clip) ──▶ diff engine
      ▲                                                            │
      │                                                     unchanged rows elided
      │                                                            ▼
frame counter ───────────────────────────────────────▶ gxterm encoder (capability ladder)
                                                                   │
                                              Engine frame sink (new, optional) callback
                                                                   ▼
                                              CLI --live: stdout + pacer + restore
                                              CLI batch: capture; non-TTY → last frame
```

1. **Frame sink (the one engine change).** `runtime/engine` gains an optional frame-sink
   callback alongside the existing output buffer; `canvas_render` / animation commits
   hand encoded frames to it. Programs that never touch graphics behave byte-identically
   to today (their tests are the regression gate). Frames are bounded: default 256 KiB
   per frame, 16 MiB total per run (same envelope as the output quota, A.3.5).
2. **Partial refresh.** gxcore keeps a per-row hash of the previous composited frame;
   the encoder emits `CUP` + changed rows only; if a diff touches > 60% of rows it
   degrades to a full repaint (cheaper than diffing). `canvas_refresh` forces a diff
   pass; `canvas_render` emits the full frame (used for first frame and non-TTY capture).
3. **Batch parity.** In non-TTY or capture mode (`mz run program.mz` without `--live`),
   frames accumulate; on completion the CLI emits the **final frame only** as static
   output (the spec's §17 fallback "animation → static output in non-TTY mode"). `mz run
   --frames` (new flag, PROPOSED) dumps all frames separated by an ASCII delimiter for
   golden tests.
4. **Fuel interaction.** Drawing loops are ordinary MIR loops; the default 10M-block fuel
   covers ~hundreds of frames of typical scalar drawing (each cell write is a handful of
   blocks). A `--fuel` bump is available and hard-bounded (A.3.5). The renderer itself is
   host-side and does not consume program fuel.

## C.5 Terminal backend: capability detection and the fallback ladder

Ported from the C++ diagnostic layer's proven logic (A.5), implemented once in
`runtime/gxterm`:

| Detection | Method | Evidence of precedent |
| --- | --- | --- |
| Color: none/16/256/truecolor | `NO_COLOR`, `MOZHI_NO_COLOR`, `TERM=dumb`, `COLORTERM` (`truecolor`\|`24bit`), `TERM` containing `256color`/`direct`\|`truecolor`; CLI overrides `--color`/`--no-color`/`--color-mode` | `mz_diag.cpp:160-164`, `main.cpp:74-75` |
| Size | `ioctl(TIOCGWINSZ)` on stdout, floor 40 cols like the diagnostic renderer; `COLUMNS` override | `mz_diag.cpp:168-173` |
| TTY | `isatty(stdout)`; interactive features additionally require `isatty(stdin)` | `install.sh:26-28` idiom |
| Unicode | locale/`TERM` family table + opt-out flag `--ascii` | new (no precedent needed) |
| CI / non-interactive | `CI` env set → static mode regardless of TTY | new |

**Fallback ladder (spec §17, all automatic, all explicit in `mz help capabilities`):**
truecolor → 256 (6×6×6 cube + grayscale ramp mapping, `appman.js:544` math as reference)
→ 16 (nearest of the 16 ANSI colors) → mono (luminance → shading char `░▒▓` or `.:|#`);
Unicode blocks → ASCII equivalence (`█→#`, `▓→+`, `▒→:`, `░→.`, `▀→"^"`, `▄→"_"`, box
styles → `+---+`); animation → static last frame in non-TTY (C.4.3); interactive
components → `GX004` when stdin is not a TTY. Degrading is a property of the encoder,
never of the program: the language API is identical on every terminal.

## C.6 Time, pacing, input, signals

- **No in-language sleep.** Wall-clock pacing lives in the CLI pacer (`std::thread::sleep`
  between frame commits at the requested fps, capped ≤ 120). In-language sequencing is
  deterministic: frame counters and `anim_step`. This is the same split
  `FUTURES_312.md:102-104` mandates, and it is what makes animation testable at all.
- **Progress/spinner semantics.** `spinner_tick()`/`progress_update(n)` advance state
  deterministically; the pacer decides wall time between engine resumption points. In
  batch mode the components emit their final state only.
- **Input (Phase 5).** `menu_show()` and the editor require raw-mode keyboard input:
  hand-rolled termios bindings (zero-dep) with a strict contract — raw mode is entered
  only when `isatty(stdin)`, and any builtin called without it returns `GX004` instead of
  blocking. Input events reach the engine through a bounded pre-read buffer.
- **Ctrl+C and cleanup.** The CLI installs SIGINT/SIGTERM handlers (hand-rolled
  `sigaction` via `extern "C"`, zero-dep) that restore: SGR reset, cursor visible,
  alt-screen exit, cooked mode — then exit 130. A `Drop` guard and a panic hook provide
  the same restoration on panic/error paths (today there is no hook at all, A.3.4). A
  corrupted-frame write never leaves the terminal in an unknown state: every frame is
  written as a single `write_all` to the locked stdout.

## C.7 Security and reliability design (spec §19)

| Requirement | Design |
| --- | --- |
| Safe terminal escape handling | Language strings structurally cannot contain ESC (`\x1b` is not a writable escape, `frontend:112-120`); the encoder additionally whitelists graphemes (printable UTF-8 + known block/box chars) and emits all control sequences itself — user bytes are never interpolated into sequences. |
| Terminal state restoration | Normal exit, error exit, panic, SIGINT/SIGTERM all converge on one restore routine (C.6); tests assert restore bytes are emitted on every path (Part F). |
| Bounded canvas dimensions / frame counts | C.3 constants; per-run frame budget; fuel bounds unchanged (A.3.5). |
| Input validation | Every builtin checks handle, coordinates (clip-aware), color range (`GX002`/`GX006`); palette index 0–255; fps 1–120. |
| File format validation / corrupted-file detection | MZ* parsers mirror the MZX discipline: magic + version, bounded length-prefixed fields, structural whitelist, CRC32 + SHA256, every truncation and every single-byte mutation rejected, parse errors cite `file:byte` (`GX007`) exactly like `PKG001` (`package.rs:79-115` precedent). |
| Never execute code from project files | MZ* formats are data-only: no instruction sections, no foreign modules — enforced by the parser whitelist (an artifact like `mozhi/entry.mzx` is rejected in a graphics container). |
| Memory limits | Graphics arena budget (default 8 MiB, hard 64 MiB) checked per allocation → `GX005`; reuses the quota pattern of `engine:113-119`. |
| Invalid color/coordinate rejection | `GX006`/`GX002` — never clamped, never ignored (fail-explicit rule 6). |

## C.8 Diagnostics

New codes, in the existing single-line style (`SRC001 at byte N`, `PKG001`):

| Code | Meaning |
| --- | --- |
| `GX001` | Unknown/closed canvas, pixel, sprite, or animation handle |
| `GX002` | Coordinate/size out of bounds (message names the canvas and its dims) |
| `GX003` | Invalid string payload (overlong, non-grapheme, ESC byte) |
| `GX004` | Capability unavailable (interactive request on non-TTY; unicode on `--ascii`) |
| `GX005` | Graphics memory/byte budget exceeded |
| `GX006` | Invalid color (RGB out of range, palette index > 255) |
| `GX007` | Project file parse error (file, byte offset, section) |
| `GX008` | Project file version unsupported (names the reader's supported major) |

`mz check` learns the graphics builtins' arity/type rules so invalid graphics calls fail
at check time, matching the *"unsupported features must fail at check"* test pattern
(`native311_test.py:250-254`). Stdin mode gains `line:column` positions for `SRC001`
through the existing `stdin_source.rs:34-59` mechanism; file mode keeps byte offsets
until the CLI grows file-position mapping (PROPOSED, rule 22.15).

## C.9 Project formats and MZX integration policy

**New native formats (PLANNED, Phase 3+):** `MZPIX`, `MZART`, `MZICON`, `MZSPR`, `MZANIM`
— one shared envelope, defined once, versioned like MZX 2.0
(`docs/UNIVERSAL_312_FORMAT.md:26-43` byte-table style):

```
offset  field
0..4    magic  b"MZ"+<P|A|I|S|N>+0x00
4..6    format major (u16 LE, starts at 1)
6..8    format minor (u16 LE)
8..12   header size (u32)
12..16  flags (must be 0 in v1)
16..48  manifest (≤ 4 length-prefixed fields: name, created-by-tool, dims, fps — each ≤ 64 bytes)
48..N   section table (≤ 64 entries; each: section id, offset, len)
N..     sections (palette, grid, layers, frames, timings — each length-bounded)
last    SHA256 over everything before it (reuses compiler/mzx/src/sha256.rs)
```

Reader rules mirror MZX: unknown *minor* sections skipped with a notice; unknown
*major* → `GX008`; every truncation/mutation → `GX007`; **no executable content
possible** (no instruction sections exist in the grammar of the format).

**MZX policy:** Phases 1–4 do not modify MZX at all — existing golden fixtures,
`verify`/`inspect` and 3.11 readers stay untouched (rule 22.13). Phase 6+ PROPOSED: a new
MZX index kind (kind=2, "MZPIX asset") so a package can embed graphics assets; this
requires the repo's version-review process (*"changing canonical bytes requires a
version review"*, `tests/fixtures/native311/scalar.mz:1`) and is explicitly optional.

## C.10 Zero-dependency export encoders (spec §15)

All encoders live in `runtime/gxexport`, each behind a feature-flagged CLI verb, each
with golden-byte tests before any "supported" claim (rule 22.8):

| Format | Design | Honest notes |
| --- | --- | --- |
| **TXT** | Canvas composited to plain text (ANSI stripped) | trivial; Phase 1 |
| **ANS** | The exact frame stream captured in batch mode (SGR sequences as emitted) | Phase 1 |
| **BMP** | 14-byte BITMAPFILEHEADER + 40-byte BITMAPINFOHEADER, 32-bit BGRA rows bottom-up | trivial; Phase 3 |
| **PNG** | IHDR (8-bit RGBA) + IDAT = zlib wrapper (`0x78 0x01`) over **stored deflate blocks** (LEN ≤ 65535, filter byte 0 per row) + IEND; CRC32 (table) per chunk, adler32 final. Fixed-Huffman deflate as an upgrade (~200 lines) for smaller files | valid PNG with zero deps; larger files (≈ 4 bytes/pixel); Phase 3 |
| **SVG** | Horizontal same-color runs merged into `<rect>`; per-cell `<text>` mode for char-accurate output | Phase 5 |
| **GIF** | GIF89a, global color table ≤ 256 (median-cut from used colors), per-frame GCE (delay = round(100/fps) cs, disposal 2), hand-rolled LZW (variable code width, clear 256, EOI 257), NETSCAPE2.0 loop extension | ~350 lines; Phase 4 |
| **MZ*** | C.9 envelope writers | Phase 3–4 |
| Image → ASCII / pixel (conversion, spec §14) | Requires **decoders**: BMP decode trivial; PNG decode = hand-written inflate (fixed+dynamic Huffman, LZ77 window, ~400 lines) PLANNED Phase 6; **JPEG decode is PROPOSED/deferred** (DCT+Huffman+YCbCr ≈ 1.5k lines) — the spec's "image to ASCII" feature is claimed only for PNG/BMP inputs | Phase 6 |

Conversion pipelines (pixel→ASCII, pixel→blocks, ASCII→ANS, icon→sprite sheet, sprite
sheet→animation, text→banner) are pure host-side transforms over the data model, each
with quality knobs: character density ramp, output dimensions, color depth (truecolor/
256/16/mono), dithering (Floyd–Steinberg, optional). Each is one function in `gxexport`
+ one CLI flag set + one test file.

## C.11 Out-of-scope note: the full-language profile

Per the agreed scope this plan targets 3.12.0 only. The porting path to the npm 3.10
interpreter profile is kept open cheaply by design: MZ* formats and the terminal encoder
are language-agnostic, so a later C++ `graphics` module can share them verbatim. Nothing
in this document claims or schedules that port. `mozhi-fast` and `mozhi-tui` are unrelated
to the 3.12 CLI (A.5) and are not modified.

---

# Part D — Module dependency diagram (deliverable 4)

```mermaid
flowchart TB
    subgraph LANG["Mozhi program (scalar profile)"]
        P[".mz source: scalar math, C-style loops, graphics builtins"]
    end

    subgraph COMPILER["Existing compiler crates (extended in place)"]
        FE["compiler/frontend - lexer, parser, lowering - registers graphics builtins"]
        MIR["compiler/mir - verified scalar MIR"]
        OPT["compiler/optimizer"]
        BE["compiler/backend/native - x64 + ARM64 emitter, extended import stubs"]
        MZX["compiler/mzx - MZX 1.0/2.0 + sha256"]
    end

    subgraph RUNTIME["Existing runtime (one addition)"]
        ENG["runtime/engine - lazy JIT, import table, NEW optional frame sink"]
    end

    subgraph GRAPHICS["New graphics crates (this specification)"]
        GXCORE["runtime/gxcore - canvas store, cells, layers, clip, compositor, diff"]
        GXCOLOR["runtime/gxcolor - palettes, RGB/HEX, gradients, fallback ladder"]
        GXSPR["runtime/gxsprite - sprites, frames, animation, AABB collision"]
        GXTERM["runtime/gxterm - capability detection, SGR encoder, cursor, restore"]
        GXFMT["runtime/gxfmt - MZPIX/MZART/MZICON/MZSPR/MZANIM read/write"]
        GXEXP["runtime/gxexport - PNG/BMP/GIF/SVG/TXT/ANS encoders + converters"]
    end

    subgraph CLIHOST["CLI host (compiler/main, extended)"]
        CORE["mz run / build / check / verify / inspect - unchanged contract"]
        LIVE["mz run --live - frame pacer, SIGINT restore, static fallback"]
        TOOLS["mz pixel / art / icon / sprite / anim - new subcommands"]
    end

    P --> FE
    FE --> MIR
    MIR --> OPT
    OPT --> BE
    BE --> ENG
    MZX -.->|"sha256 reused by gxfmt"| GXFMT

    FE -->|"builtin arity/type checks"| GXCORE
    ENG -->|"frame sink callback (wired by CLI)"| GXCORE
    GXCORE --> GXCOLOR
    GXCORE --> GXSPR
    GXSPR --> GXCORE
    GXCORE -->|"composited frames"| GXTERM
    GXCORE -->|"snapshot"| GXFMT
    GXCORE -->|"snapshot"| GXEXP
    GXCOLOR --> GXTERM

    CORE --> LIVE
    LIVE --> GXTERM
    LIVE --> ENG
    TOOLS --> GXFMT
    TOOLS --> GXEXP
    TOOLS --> GXCORE
```

**Dependency rules (enforced by review, layering is acyclic):**

1. Graphics crates never depend on the compiler crates except `sha256` reuse from
   `compiler/mzx` (dotted edge); no cycle touches `compiler/frontend`.
2. `runtime/engine` gains only an optional sink callback — when unused, behavior and
   tests are byte-identical to today (regression-gated).
3. `compiler/main` is the only composition point (wiring engine ↔ graphics, pacing,
   signals). Library crates stay pure and testable without a TTY.
4. `gxterm` is the only crate allowed to emit terminal control sequences; `gxexport` is
   the only crate allowed to emit file bytes; both are golden-test-gated.
5. No new external dependencies; the two hand-rolled syscall surfaces (termios, sigaction)
   are isolated in `gxterm` behind traits so they can be swapped if the `libc` crate is
   later approved (PROPOSED).

---

# Part E — Phased implementation roadmap (deliverable 5)

Phases follow the specification's §23, re-scoped against what the audit proved, with a
Phase 0 inserted. **Each phase is shippable and independently revertible**; no phase
begins before the previous phase's validation gate is green (rule 22.11; the repo's
"audit before editing" protocol, `docs/NATIVE_311_WORK.md`).

**Release gates.** Every phase carries a release milestone: a named Mozhi release that
must contain that phase's work, cut with the distribution pipeline of E.0. Milestones
are targets, not promises; a milestone slips only with a written note in the next
release notes (repo honesty norms).

| Phase | Release milestone (target) |
| --- | --- |
| Phase 0 | 3.14.0-alpha.1 |
| Phase 1 | 3.14.0-alpha.2 |
| Phase 2 | 3.14.0-beta.1 |
| Phase 3 | 3.14.0 |
| Phase 4 | 3.15.0-alpha.1 |
| Phase 5 | 3.15.0 |
| Phase 6 | 3.16.0-alpha.1 |
| Phase 7 | 3.16.0 |

Legend: each work item is tagged **[compiler]** (frontend/backend), **[engine]**,
**[host]** (compiler/main), **[crate]** (new graphics crate), **[cli]**, **[docs]**,
**[tests]**.

## E.0 — Release engineering already shipped in 3.13.0 (IMPLEMENTED when merged)

The 3.13.0 release carries no graphics code. It ships the infrastructure this roadmap
depends on, all verified in-repo:

- **Version unification.** `interpreter/include/mz_version.h` becomes the single
  `MOZHI_VERSION "3.13.0"`; the distributed `mozhi` CLI (the `mozhi-interpreter-*`
  release assets, npm `@crossberryweb/mozhi` 3.13.0) reports 3.13.0. The `mz`
  experimental native compiler intentionally stays `3.12.0 (experimental native)` —
  `universal-312.yml:30` and `website-binaries.yml` pin that banner, and the
  Go `mz-installer` registry pins the 3.12.0 website tarballs
  (`installer/website_registry.go:20`).
- **Public cross-repo release.** `.github/workflows/release.yml` builds the
  interpreter (7 targets via Zig, embedded native compiler for Linux/Alpine) and the
  Go TUI (5 targets), then publishes a release on the **public** `crossberry-in/mozhi-doc`
  repository using a PAT stored as the environment secret `MOZHI_DOCS_TOKEN`
  (environment `release` on the private `crossberry-in/mozhi` repo). The default
  `GITHUB_TOKEN` cannot write to another repository — that is why the dedicated
  secret exists.
- **Auto-detect installer.** `install.sh` at the root of `crossberry-in/mozhi-doc`
  (served from the repo and from the site build) detects OS, libc and CPU
  architecture, downloads the matching release asset from
  `releases/latest/download/…` (HTTP redirect resolution — no GitHub API, no rate
  limit), verifies SHA-256 against the release's `checksums-sha256.txt`, installs
  into `~/.local/bin` (or a chosen prefix) and smoke-tests `mozhi --version`.
- **Futures documentation.** `docs/FUTURES_313.md` (repo mirror of the futures page)
  and this specification as `docs/GRAPHICS_SPEC.md`; `docs/FUTURES_312.md` gains a
  pointer to the new cycle.

## Phase 0 — Contract and scaffolding (small, ~1 week equivalent)

- **[docs]** Adopt this document as `docs/GRAPHICS_SPEC.md`; add `docs/graphics/index.md`
  stub listing every planned module with `Status: PLANNED` (repo honesty norms, A.6).
- **[tests]** `tests/graphics_test.py` skeleton using the house driver pattern:
  `MOZHI_GX_BIN` resolution, empty-`PATH` invocations, exact-banner version gate,
  hard timeouts (`native311_test.py:20-52` clone).
- **[engine]** Frame-sink callback interface + no-op default (zero behavior change),
  with a regression test asserting existing golden outputs are unchanged.
- **Gate:** full `cargo test --workspace --all-targets` + existing Python suites green;
  sanitizer pass green; CI unchanged.

## Phase 1 — Terminal canvas, ASCII/Unicode block rendering, basic colors (spec §23.1)

- **[crate]** `runtime/gxcore`: canvas store, Cell model, compositor, clip, row-hash diff
  (C.3, C.4). **[crate]** `runtime/gxcolor`: RGB24/palette + 8/16-color mapping.
  **[crate]** `runtime/gxterm`: capability detection (port of `mz_diag.cpp:160-173`
  logic), SGR encoder, cursor helpers, restore routine.
- **[compiler]** Register Phase-1 builtins: `canvas_*` (C.2 list), `art_text`,
  `art_pixel`, `art_box`, `art_line`, `art_rect`, `art_fill`, `art_erase`, `color_fg`,
  `color_bg`, `color_reset`; extend `mz check` with their arity/type rules.
- **[engine]** Import-table entries for the above; fuel behavior unchanged.
- **[host]** `mz run --live` minimal: per-frame write, fps pacer, SIGINT restore; batch
  mode emits final frame (C.4.3).
- **[tests]** Canvas create/resize/clear/render; UTF-8 block rendering golden frames;
  8/16-color SGR output; boundary rejection (`GX002`); non-TTY static fallback; restore
  on SIGINT (pty-based); differential ANSI oracle (F.4).
- **[docs]** `docs/graphics/canvas.md`, `unicode-block-art.md`, `ascii-art.md`,
  `color-system.md` (basic) + `mz help` topics (help-mirror convention).
- **Gate:** Phase-0 gate + ≥ 60 new tests green on x64 and real ARM64; docs fences
  execute at `-O0`/`-O1`.

## Phase 2 — Truecolor/HEX, gradients, drawing primitives, math helpers (spec §23.2)

- **[crate]** `gxcolor`: 256-color cube/ramp mapping, truecolor SGR, HEX parse, gradient
  interpolation, Floyd–Steinberg (optional flag). **[crate]** `gxcore`: `art_gradient`,
  clip-aware primitives (`art_circle`, flood fill).
- **[compiler]** Phase-2 builtins (`palette_*`, `color_mix`, `art_gradient*`,
  `art_circle`) + `math_sin/cos/sqrt/abs/floor/lerp` engine builtins with fixed-vector
  precision tests (F.2 differential).
- **[tests]** RGB/HEX↔SGR golden vectors per capability level; fallback ladder matrix
  (truecolor/256/16/mono × unicode/ascii); gradient determinism; `math_*` oracle tests.
- **[docs]** `color-system.md` completed; `terminal-rendering.md`; `api-reference.md`
  started; `error-reference.md` (GX001–GX008).
- **Gate:** same + capability-matrix tests green across emulated TERM values.

## Phase 3 — Pixel Art Engine, Icon Creator, MZ* formats, PNG/BMP export (spec §23.3)

- **[crate]** `runtime/gxsprite` core (pixel grids, undo/redo, transforms) and
  `runtime/gxfmt` (MZPIX/MZART/MZICON envelope, C.9) with fail-closed parsers.
- **[crate]** `runtime/gxexport`: BMP + PNG (stored-deflate) encoders, half-block preview.
- **[cli]** `mz pixel create/preview/edit-stub/export`, `mz art create/preview/export`,
  `mz icon create/preview/export` — new verbs only; existing whitelist untouched
  (Part I); `edit` ships as `--print` (non-interactive) until Phase 5.
- **[tests]** Pixel tool unit tests; MZ* golden bytes + full corruption/mutation suites
  (clone of `native311_test.py:279-292` discipline); PNG/BMP golden bytes verified by an
  **independent decoder** (Python `zlib`/`struct` as the oracle — the encoder claim is
  only as good as an outside reader).
- **[docs]** `pixel-art-guide.md`, `icon-creation.md`, `export-formats.md`,
  `cli-commands.md`; every documented API with example + status line (rule 22.12).
- **Gate:** same + format fuzz suite green; independent-decoder round-trips green.

## Phase 4 — Sprite Engine + Animation Engine, GIF export (spec §23.4)

- **[crate]** `gxsprite`: sprites, frame management, transforms, AABB hit;
  `runtime/gxanim` folded into `gxsprite` initially (one crate, two modules — split only
  if it exceeds ~1.5k lines).
- **[compiler]** Sprite/animation builtins (B.3 lists) incl. `anim_step` (deterministic
  core) and `anim_play` (host-paced).
- **[crate]** `gxexport`: GIF89a + LZW writer.
- **[tests]** Frame ordering, loop/reverse/pause semantics, fps bounds, collision edges,
  GIF verified by independent decoder round-trip; animation in batch mode = static final
  frame; `--frames` capture golden tests.
- **[docs]** `sprite-creation.md`, `animation-system.md`; updated `api-reference.md`.
- **Gate:** same + timing-semantics tests green in both live and batch modes.

## Phase 5 — CLI animation components, interactive editor, SVG (spec §23.5)

- **[host]** Spinner/progress/typing/reveal/counter/notify/live-table components as
  host modules with deterministic tick APIs (braille/block frame vocabulary ported from
  `mozhi-tui/internal/spinner`, A.5) + thin language builtins.
- **[host]** Raw-mode input path + `menu_*` builtins (strict `GX004` on non-TTY, C.6);
  hand-rolled termios behind the `gxterm` trait.
- **[cli]** `mz pixel edit` / `mz art edit` interactive TUI: canvas viewport, brush,
  palette panel, undo/redo, save — scoped to the bounded feature set of spec §13;
  resize-adaptive layout; keyboard shortcut table in docs.
- **[crate]** `gxexport`: SVG writer.
- **[tests]** PTY-driven editor smoke tests (scripted keystrokes, deterministic
  snapshots); input-path `GX004` tests; restore-on-Ctrl+C mid-edit; SVG round-trip parse.
- **[docs]** `graphics-editor.md`, `cli-animation.md`; editor shortcut reference.
- **Gate:** same + PTY suite green; explicit note that the editor is EXPERIMENTAL.

## Phase 6 — Conversion pipelines + remaining exports (spec §23.6)

- **[crate]** `gxexport`: PNG inflate decoder (for image→art conversion), text→banner
  (FIGlet-style font data as embedded MZTEXT section, bounded), all §14 conversions with
  quality knobs (C.10).
- **[cli]** `mz art convert`, `mz pixel convert`, `--from/--to/--density/--depth/--size`
  flags.
- **[tests]** Conversion golden matrices; PNG decoder tested against the PNG test-suite
  subset (corruption cases fail closed); **JPEG explicitly NOT CLAIMED** (C.10).
- **Gate:** same; format-support table in docs updated with tested statuses only.

## Phase 7 — Performance, ARM64, security hardening, docs completion (spec §23.7)

- **[perf]** Allocation audit of the render path (reuse buffers; zero-alloc per frame in
  steady state), partial-refresh tuning, frame-ms benchmarks wired into
  `benchmarks/compare.py` discipline (verify every frame, medians, no report overwrite).
- **[arm64]** Real-hardware `ubuntu-24.04-arm` CI job for the full graphics suite —
  cross-compilation alone is insufficient by repo policy (`native-311.yml:101-102`).
- **[security]** Escape-injection fuzzing (invalid graphemes, oversized payloads),
  project-file fuzzing at scale, terminal-restore fuzzing (kill at random frame
  boundaries), memory-budget stress.
- **[docs]** Complete the 20-topic documentation set (Part H) with per-API status lines;
  `performance-guide.md`, `arm64-compatibility.md` with measured numbers only.
- **Gate:** status graduation review: features move EXPERIMENTAL → TESTED only with the
  evidence listed in Part F.

**Spec §23 phase mapping check:** 23.1→Phase 1; 23.2→Phase 2; 23.3→Phase 3; 23.4→Phase 4;
23.5→Phase 5; 23.6→Phase 6 (with PNG/BMP pulled forward to Phase 3 as a minimal,
independently-verifiable win); 23.7→Phase 7. No specification feature is dropped; the
only scope adjustments (JPEG deferred, `edit` staged) are recorded with reasons above
and in Part K.

---

# Part F — Test strategy (deliverable 6)

## F.1 Harness principles (reuse the house pattern)

1. **One driver style.** All black-box suites are Python `unittest` with an `invoke()`
   helper (exact exit codes, `timeout=`), binary resolution via `MOZHI_GX_BIN`
   (default `target/release/mz`), the `MOZHI_EXPECT_VERSION=3.12.0` banner gate, and
   `env={'PATH': ''}` on every execution that must prove host-independence
   (`native311_test.py:20-52` pattern). Missing binary = hard failure, never skip.
2. **Offline and side-effect-free.** No network, no temp files outside `tmp/`, no shell
   execution (rule 22.7; mirrors `docs/TESTING.md`).
3. **Unsupported means fails.** Every construct listed NOT SUPPORTED in Part B keeps a
   standing negative test (`mz check` must fail), mirroring `native311_test.py:250-254`.
4. **Docs are tests.** Every `docs/graphics/*.md` example lives in a ``` ```mozhi ```
   fence with an "Expected output:" block and is executed at `-O0` and `-O1` by an
   extended `graphics_docs_test.py` (`native311_docs_test.py:36-55` pattern).

## F.2 Rust unit tests (in-crate, mirroring existing suites)

| Crate | Tests |
| --- | --- |
| `gxcore` | Cell encode/decode; compositor layering; clip edges; row-diff correctness; bounds; arena budget exhaustion |
| `gxcolor` | RGB↔packed↔HEX vectors; 256-cube and 16-color nearest mappings vs brute-force reference; gradient determinism |
| `gxterm` | SGR emission golden strings per capability; fallback ladder matrix; restore sequence bytes; no ESC ever in user payloads |
| `gxsprite` | Frame add/select; transforms flip/rotate/scale; AABB edges; animation step/loop/reverse |
| `gxfmt` | Golden MZ* bytes; every truncation and every single-byte mutation (incl. re-checksummed) rejected; unknown minor skipped / major rejected; oversized fields fail closed |
| `gxexport` | PNG/BMP/GIF/SVG golden bytes; round-trip through independent decoders; malformed-input rejection |
| `engine` | New import-table entries: arity/type enforcement; fuel unchanged; frame-sink no-op default leaves legacy outputs byte-identical |
| `frontend` | Each new builtin's check-time arity/type errors; negative tests for all NOT-SUPPORTED constructs |

## F.3 Black-box Python suites

| Suite | Covers (spec §21 mapping) |
| --- | --- |
| `tests/graphics_canvas_test.py` | create/resize/clear/render/multi-instance/clip/bounds (§21: canvas rows) |
| `tests/graphics_render_test.py` | ASCII + Unicode block golden frames, per-character colors, box/line/rect/circle primitives (§21) |
| `tests/graphics_color_test.py` | RGB/HEX conversion vectors, SGR output per capability, gradients, palettes, invalid color `GX006` (§21) |
| `tests/graphics_pixel_test.py` | pixel draw/erase/fill/tools/undo-redo/flips/rotation, 8..128 grids, `GX002` edges (§21) |
| `tests/graphics_icon_test.py` | icon create/preview/duplicate/resize/transparent bg (§21) |
| `tests/graphics_sprite_test.py` | frames, movement, scaling, collision, visibility, sheets (§21) |
| `tests/graphics_anim_test.py` | frame timing, fps bounds, loop/reverse/pause, `anim_step` determinism, static fallback in batch mode (§21) |
| `tests/graphics_export_test.py` | TXT/ANS/BMP/PNG/SVG/GIF/MZ* exports + re-import; independent-decoder round-trips (§21: file export/import) |
| `tests/graphics_formats_test.py` | MZ* corruption/mutation/truncation fuzz, version rejection `GX008`, no-executable-content guarantee (§19/§21) |
| `tests/graphics_tty_test.py` | PTY-based: `--live` frame stream, SIGINT mid-animation → restore bytes + exit 130, terminal size handling, TERM/NO_COLOR/COLORTERM matrix (§17/§21) |
| `tests/graphics_nontty_test.py` | pipe/capture mode: static final frame, ANSI stripped under `--ascii`, `GX004` for interactive builtins, `CI` env (§21: non-TTY output) |
| `tests/graphics_limits_test.py` | canvas maxima, memory budget `GX005`, fuel interaction, frame-byte quotas (§21: large canvas limits) |
| `tests/graphics_cli_test.py` | new subcommands; `--version` unchanged; run/build/check/verify/inspect regression set (§16/rule 22.5) |
| `tests/graphics_docs_test.py` | help-mirror byte equality + fenced-example execution at O0/O1 (§20) |

## F.4 Differential rendering oracle

For every rendering feature, an **independent Python reference renderer** (plain `struct`
+ `zlib`, no shared code with Rust) computes the expected ANSI/PNG/GIF bytes from a
scenario description. The Rust output must match byte-for-byte on every sample — the
same verify-every-sample discipline as `benchmarks/compare.py:74`. This catches encoder
drift, capability-ladder mistakes, and makes golden maintenance mechanical.

## F.5 TTY simulation

PTY tests use Python's `pty`/`os.openpty` to run `mz run --live` as a session leader:
assert frame pacing bounds (not wall-clock exactness), spinner overwrite sequences
(`\r\033[2K` idiom from `install.sh:67-105`), Ctrl+C restoration, and resize handling.
Non-TTY assertions use plain pipes. `TERM=dumb`, `NO_COLOR=1`, `COLORTERM=truecolor`,
`TERM=xterm-256color`, `CI=1` form the capability matrix; every cell of the matrix is a
named test case.

## F.6 Performance benchmarking (§18, §21)

Extend `benchmarks/compare.py` with a `render` workload family: frames-per-second of
`--live` at 80×24 / 256×64 / 512×256, canvas-draw throughput, diff-vs-full-repaint
ratio; in-process sampling per `benchmarks/native311.py`'s warm/cold pattern; every
timed sample's output verified against the oracle; medians over repetitions; JSON+MD
evidence with SHA256 provenance; **no invented numbers in docs** — only measured ones
with platform metadata (`compare.py` report format).

## F.7 CI wiring

Mirror `universal-312.yml`: PR-triggered by `compiler/**`, `runtime/**`, `tests/**`
paths; ubuntu-24.04 + **ubuntu-24.04-arm** (real hardware); Rust 1.85.0 pinned;
`cargo test --locked --offline --workspace --all-targets`; graphics Python suites with
`MOZHI_EXPECT_VERSION=3.12.0`; sanitizer nightly pass extended to the new crates; log
wrapper `scripts/native311_ci.py` reused so failures surface as annotations. ARM64
graduation claims only from the real-hardware job (A.6 policy).

## F.8 Definition of status transitions

- **EXPERIMENTAL:** implemented + unit tests green locally.
- **TESTED:** unit + black-box + oracle + CI (x64 **and** ARM64) + docs-fence tests
  green, and the docs status line updated in the same commit. Nothing is labeled TESTED
  before its Phase gate completes (rule 22.8–22.10 enforcement).

---

# Part G — Feature coverage / traceability matrix

Every feature requested in the 23-section specification is mapped below. Status is
PLANNED (with owning phase) unless marked PROPOSED (needs a decision) or ADAPTED
(API shape changed for the real grammar — see Part B). Nothing is omitted.

**§1 Core architecture — the 12 modules:**

| Requested module | Lands as | Phase |
| --- | --- | --- |
| Mz Graphics Core | `runtime/gxcore` | 1 |
| Mz Terminal Canvas | `gxcore::canvas` + builtins | 1 |
| Mz Color Engine | `runtime/gxcolor` | 1–2 |
| Mz ASCII Art Engine | `gxcore::art` (ASCII styles) | 1 |
| Mz Unicode Block Art Engine | `gxcore::art` (block glyph set) | 1 |
| Mz ANSI Art Engine | `runtime/gxterm` (encoder) + `gxcore::art` | 1–2 |
| Mz Pixel Art Engine | `gxsprite::pixel` | 3 |
| Mz Icon Creator | `gxsprite::icon` + CLI | 3 |
| Mz Sprite Engine | `runtime/gxsprite` | 4 |
| Mz Animation Engine | `gxsprite::anim` | 4 |
| Mz Graphics Editor | `compiler/main` TUI (Phase 5) | 5 |
| Mz Graphics Exporter | `runtime/gxexport` | 3–6 |

**§2 Terminal canvas:** create 1; resize 1; clear 1; render 1; update/refresh (diff) 1;
multiple instances 1; coordinate drawing 1; layers 1; clipping 1; background 1;
transparency simulation (flag-based, no alpha blending — stated) 1.

**§3 Unicode block art:** shading ░▒▓, full/half blocks, quadrants, pixel-style
drawings, colored block art, block logos/icons/animations — all Phase 1 (quadrant
fidelity limits noted C.3; quadrant-char smart packing PROPOSED).

**§4 Color engine:** 8-color 1; bright 16 1; 256 2; truecolor 2; HEX 2; fg 1; bg 1;
per-character 1; per-pixel 3; per-block 1; custom palettes 2; gradients 2;
color transitions (interpolated cross-fade) 4; color animation 4. Terminal detection +
graceful fallback 1 (C.5).

**§5 Pixel art engine:** 8/16/32/64/128 grids 3; custom sizes (bounded) 3; draw/erase 3;
fill 3; line/rect/circle tools 3; color picker 3; palette management 2–3; zoom 5
(editor); grid overlay 3; layers 3 (per-grid overlay layers); undo/redo 3; copy/paste 3;
flip h/v 3; rotate 3; sprite sheets 4.

**§6 ASCII art engine:** drawing, banners, logos, shapes, borders, typography 1;
ASCII image conversion 6; ASCII animations 4; custom character sets (density ramps) 3–6.

**§7 ANSI art engine:** escape emission 1; colored artwork 1; bg/fg 1; cursor
positioning 1; ANSI file export (captured frame stream) 1; ANSI animations 4;
compatibility detection 1; reset/cleanup 1; safe-escape guarantee C.7.

**§8 Icon creator:** app/folder/file/terminal/game/emoji-style/custom/pixel/Unicode
icons 3 (each = palette + shape recipe in docs + examples); animated icons 4;
transparent backgrounds 3; custom palettes 2–3; layers 3; editing 5; duplication 3;
resizing 3; collections 3 (MZICON set sections); `icon.save(png)` → CLI export (ADAPTED,
B.3).

**§9 Sprite engine:** creation, dimensions, multiple frames, positioning, movement,
scaling, rotation, flipping, visibility, layers 4; collision detection (AABB) 4;
sprite sheets 4.

**§10 Animation engine:** frame-based animation, FPS control (host-paced), loops,
start/stop, pause/resume, reverse, frame transitions (crossfade/tick), sprite/icon/
ASCII/block/color/text animation 4; progress animation 5. `animation.play(fps:, loop:)`
keyword form → positional ADAPTED (B.1 #12).

**§11 CLI animation:** spinner 5; progress bars 5; loading indicators 5; typing effects
5; text reveal 5; live counters 5; animated banners/logos 5; terminal notifications 5;
live tables 5; interactive menus 5 (input-gated); terminal dashboards 5 (composite of
live tables + canvas); `sleep(1000)` in examples → host-paced, ADAPTED (C.6).

**§12 Drawing tools:** `art.pixel/line/rectangle/circle/box/text/fill/erase` — all
Phase 1–2 with exact bounds checking (C.3); keyword/`art.` spelling ADAPTED (B.3).

**§13 Graphics editor:** pixel/ASCII/block/icon/sprite editors, timeline, palette
panel, toolbar, layer panel, undo/redo, shortcuts, live preview, save/load — Phase 5,
EXPERIMENTAL by declaration; `animation timeline` and `sprite editor` scoped to frame
list + per-frame canvas preview first (full timeline UI PROPOSED post-Phase 5).

**§14 Conversion:** pixel→ASCII 6; pixel→blocks 6; image→ASCII (PNG/BMP in) 6;
image→pixel (PNG/BMP in) 6; ASCII→ANSI 6; block art→PNG 3; icon→sprite sheet 6;
sprite sheet→animation 4–6; text→ASCII banner 6 (embedded font sections); quality/
density/depth/dimension knobs 6. **JPEG input explicitly deferred** (C.10).

**§15 Export formats:** TXT 1; ANSI 1; PNG 3; BMP 3; SVG 5; GIF 4; MZPIX/MZART/MZICON 3;
MZSPR 4; MZANIM 4. All zero-dependency encoders (C.10); all claims gated on
independent-decoder round-trips (F.3).

**§16 CLI commands:** full table in Part I; no existing command is renamed, re-flagged,
or removed; `mz check`/`verify`/`inspect` extended only additively.

**§17 Terminal compatibility:** Linux x86_64 + ARM64 (real-hardware CI), Ubuntu
24.04 tested, Android/Termux "runs where termios works — no claim until tested"
(PROPOSED validation task, Phase 7); SSH sessions = ordinary TTY case; TTY vs non-TTY
modes C.4/C.5; detection of color/unicode/truecolor/dimensions/cursor/interactivity C.5;
fallback ladder C.5; animation→static in non-TTY C.4.3.

**§18 Performance/runtime:** native implementation (JIT + host Rust, no VM fallback —
none exists to fall back to); allocation discipline (steady-state zero-alloc render
path) 7; efficient framebuffer (fixed 12-byte cells, row-hash diff) 1; partial refresh
1; configurable FPS 4; low memory (arena budgets C.7); ARM64 optimization/testing 7
(real hardware policy); safe memory (no unsafe except mmap/termios surfaces, mirroring
existing engine memory.rs review posture); no external runtime deps; no shell execution
for graphics (tests prove with empty PATH); no external compiler dependency at run time;
no silent VM fallback (rule + architecture both).

**§19 Security/reliability:** full mapping table in C.7; every bullet of §19 is
assigned: escape handling → encoder whitelist; state restoration → C.6; Ctrl+C → C.6;
bounded dimensions/frames → C.3 constants; input validation → builtins; file format
validation + safe parsing + corrupted-file detection → `gxfmt` (MZX discipline);
memory limits → arena; invalid color/coordinate → GX002/GX006; "never execute code
from untrusted project files" → data-only format grammar.

**§20 Documentation:** Part H (all 20 topics, house conventions).

**§21 Testing:** Part F (every §21 bullet appears in F.2/F.3 suites).

**§22 Development rules — compliance:**

| Rule | Compliance |
| --- | --- |
| 22.1 inspect repo + 3.12.0 first | Part A is that audit (source-level, cited) |
| 22.2 never assume APIs exist | Part B verdicts; API surface rebuilt on audited primitives only |
| 22.3 verify constructs against parser | A.2/B.1 with file:line evidence |
| 22.4 experimental separate from stable | new crates + `--live`/new verbs; defaults unchanged |
| 22.5 do not break existing programs | engine sink is no-op default; golden MZX fixtures must stay byte-identical (Phase gates) |
| 22.6 do not replace compiler/runtime | C.1 principle 1 |
| 22.7 no unnecessary external deps | C.1 principle 3 |
| 22.8 no PNG/GIF/SVG claims until implemented+tested | F.8 status transitions; C.10 gating |
| 22.9 no AOT claims | unchanged: standalone stays embedded lazy JIT (`main.rs:110`) |
| 22.10 no full-language claims | scalar-profile API only; Part B removes 3.10-only constructs from examples |
| 22.11 small testable modules | per-builtin/per-crate structure (C.1 principle 7) |
| 22.12 docs+tests alongside | docs-fence execution (F.1.4) |
| 22.13 preserve MZX compatibility | C.9 policy (no MZX change in Phases 1–4) |
| 22.14 versioned forward-compatible formats | C.9 envelope rules |
| 22.15 clear errors with location | GX codes; byte offsets; stdin line:col mechanism; PROPOSED file line:col mapping |

**§23 Phases:** Part E (mapping check at end of Part E).

---

# Part H — Documentation plan (spec §20)

All 20 requested topics become files under `docs/graphics/`, each mirrored byte-for-byte
into `mz help <topic>` (help-mirror convention, A.6) and each carrying a `Status:` line
in the first paragraph. Every documented API has (a) a working example in an executable
fence, (b) an accurate implementation-status line, (c) its diagnostic codes referenced.

| Requested topic | File | Phase |
| --- | --- | --- |
| Graphics overview | `docs/graphics/index.md` | 0 |
| Installation and availability | `docs/graphics/installation.md` | 1 |
| Terminal rendering | `docs/graphics/terminal-rendering.md` | 1 |
| Color system | `docs/graphics/color-system.md` | 1–2 |
| Pixel art guide | `docs/graphics/pixel-art-guide.md` | 3 |
| ASCII art guide | `docs/graphics/ascii-art-guide.md` | 1 |
| Unicode block art guide | `docs/graphics/unicode-block-art-guide.md` | 1 |
| ANSI art guide | `docs/graphics/ansi-art-guide.md` | 2 |
| Icon creation | `docs/graphics/icon-creation.md` | 3 |
| Sprite creation | `docs/graphics/sprite-creation.md` | 4 |
| Animation system | `docs/graphics/animation-system.md` | 4 |
| Graphics editor | `docs/graphics/graphics-editor.md` | 5 |
| Export formats | `docs/graphics/export-formats.md` | 3–6 |
| CLI commands | `docs/graphics/cli-commands.md` | 3–5 |
| API reference | `docs/graphics/api-reference.md` | grows each phase |
| Error reference | `docs/graphics/error-reference.md` | 2 |
| Performance guide | `docs/graphics/performance-guide.md` | 7 (measured numbers only) |
| ARM64 compatibility | `docs/graphics/arm64-compatibility.md` | 7 (real-hardware evidence) |
| Complete examples | `docs/graphics/examples.md` + `examples/graphics/` | each phase |

House style requirements (from `docs/native311/index.md:3-9`,
`docs/UNIVERSAL_IMPORT.md:8-10`, `docs/native311/stdlib.md:29-40`): status-first
headers; "not implemented yet" tables as first-class citizens; a "Tested platforms"
section limiting claims; diagnostic tables; the sentence *"Everything described as
planned is not implemented and must not be presented as working"* quoted in the index.

---

# Part I — CLI command design (spec §16)

New verbs are added to the `compiler/main` dispatch alongside the existing whitelist;
`run`, `build`, `check`, `verify`, `inspect`, `help`, `--version` keep their exact
current behavior, flags, and output (regression suite F.3 `graphics_cli_test.py`).
`mz pixel` etc. operate on project files (MZ*) and are **data tools** — they parse and
render, never execute program code (C.7).

| Command (spec §16) | Design notes |
| --- | --- |
| `mz pixel create star --size 16x16` | writes `star.mzpix` (validated name, bounded size) |
| `mz pixel edit star.mzpix` | Phase 5 interactive TUI; Phase 3 ships `--print` non-interactive preview instead (staged honestly) |
| `mz pixel preview star.mzpix` | renders to terminal (or `--out file.ans/txt` in non-TTY) |
| `mz pixel export star.mzpix --format png` | zero-dep encoder; `--depth`, `--scale` flags |
| `mz art create logo --size 40x15` / `edit` / `preview` / `export --format ansi` | same pattern on MZART |
| `mz icon create home --size 32x32` / `preview` | MZICON; `--set name` for collections |
| `mz sprite create player --size 16x16` / `preview` | MZSPR; `--frame n` |
| `mz anim create loading` / `preview` / `export --format gif` | MZANIM; `--fps`, `--loop` |
| (new) `mz art convert in.png --to ascii --width 80` | §14 conversions, Phase 6 |
| (new) `mz help pixel|art|icon|sprite|anim|capabilities` | offline help mirror topics |

Non-breakage strategy: new verbs are added to the subcommand match in
`compiler/main/src/main.rs:154-158`; unknown-command errors (`CLI003`) keep their text;
`mz.toml` schema gains only an optional `[graphics]` table — the current parser is
strict (`project.rs:112-128`), so the extension lands together with a versioned schema
check that accepts-but-preserves old manifests bit-for-bit (existing manifests must keep
producing identical `check`/`build` results — tested).

---

# Part J — Terminal and platform compatibility matrix (spec §17)

| Platform / mode | Status in this plan |
| --- | --- |
| Linux x86_64 | Tested gate (CI ubuntu-24.04) |
| Linux ARM64 (aarch64) | Tested gate on **real hardware** (`ubuntu-24.04-arm`), per repo policy |
| Ubuntu (24.04) | The CI distro; other distros "expected to work, untested" until evidence |
| Android Linux environments (Termux et al.) | PROPOSED validation task (Phase 7): termios + TIOCGWINSZ behave, but no claim until tested on device |
| Common terminal emulators | Capability matrix via TERM/COLORTERM (xterm, gnome-terminal, alacritty, kitty, tmux/screen passthrough) — F.5 matrix |
| SSH sessions | Ordinary TTY case; pacer coexists with latency (fps auto-softens when frames exceed pacer budget — PROPOSED) |
| TTY output | Full rendering, partial refresh, live mode |
| non-TTY output | Static final frame, ANSI stripped under `--ascii`, interactive builtins → `GX004` |
| Windows / macOS | **EXPLICIT NON-CLAIM** (out of 3.12 scope today: JIT is Linux-only, `engine:162-168`) |

Detection coverage: color level, unicode, truecolor, dimensions, cursor control
(implied by TERM family; explicit `--no-cursor-addr` escape hatch), interactive
availability — all in `gxterm` (C.5), all reported by `mz help capabilities`.

---

# Part K — Risks, open questions, explicit non-claims

## K.1 Risk register

| Risk | Impact | Mitigation |
| --- | --- | --- |
| Interactive editor scope creep (§13 is the largest surface) | Phase 5 slip | Editor is bounded to the listed features, declared EXPERIMENTAL, and ships after all non-interactive phases; timeline UI minimal first (Part G §13) |
| Raw mode + signals without `libc` crate | Hand-rolled bindings are subtle | Isolated behind `gxterm` traits; PTY test suite; PROPOSED alternative: approve `libc` (explicit decision needed, C.1.3) |
| Scalar language expressiveness (no arrays) forces host-side state | API must be handle-based | Design accepts it (C.2); grammar extension Option B remains available post-stabilization |
| Fuel exhaustion on large animation programs | Runtime error mid-animation | Document per-frame block cost; `--fuel` guidance; frame budget tests (F.3 limits suite) |
| PNG/GIF encoder correctness | Corrupt outputs | Golden bytes + independent-decoder round-trips mandatory before any claim (F.3/F.8) |
| GIF LZW patent-era pitfalls / color reduction quality | Visual artifacts | Median-cut with documented quality knobs; dithering optional |
| Terminal diversity (ambiguous-width chars, CJK) | Layout glitches | Width table ported from diagnostic renderer (`mz_diag_render.cpp:61-63` precedent); non-printable/zero-width rejected `GX003` |
| Unicode fallback fidelity | Art degrades | ASCII equivalence table + `--ascii` escape hatch; documented per-glyph |
| JPEG decode scope | Spec §14 "image to ASCII" over-claim risk | Deferred explicitly; PNG/BMP only (C.10) |

## K.2 Open questions (need a maintainer decision before the named phase)

1. Approve the `libc` crate vs hand-rolled syscall bindings (Phase 5 blocker).
2. Naming: confirm `canvas_create`-style flat builtins now, with `canvas.create` as the
   target vocabulary for a later grammar phase (Part B.2 Option B).
3. MZX asset embedding (kind=2) — pursue after Phase 6, or keep MZX frozen (C.9).
4. Frame-channel quota defaults (256 KiB/frame proposed) — confirm against the 1 MiB
   output default.
5. Android/Termux: schedule device testing (Phase 7) or declare out of support.

## K.3 Explicit non-claims (repeating, because it matters)

- Nothing in Parts B–K is implemented today; the specification's own examples **do not
  run** on any current Mozhi build.
- No AOT claims: standalone executables remain embedded-lazy-JIT
  (`main.rs:110`, `:225-229`), unchanged by this plan.
- No full-language claims: the graphics API is scalar-profile only; npm-3.10-style
  examples (string defaults, concatenation, `import web`) are not valid for this
  profile and are excluded from all documentation.
- No PNG/SVG/GIF/BMP claim before its encoder passes independent-decoder round-trips in
  CI on both architectures (rule 22.8).
- No Windows/macOS graphics claim (JIT and tests are Linux x64/ARM64 only).
- No Android claim before on-device testing (K.2.5).
- No fixed FPS/performance numbers in any document unless measured by the F.6 harness.

---

# Appendix — Evidence index (key citations used above)

| Claim | Citation |
| --- | --- |
| Token set excludes `.`, `:`, `[`, `]`, `..` | `compiler/frontend/src/lib.rs:136-150` (personally verified) |
| C-style `for` only; no for-in | `frontend:342-360`; negative tests `tests/native311_test.py:112-117` |
| Builtins = exactly `echo`/`print` | `frontend:690-697` (personally verified) |
| Flat function-call resolution only | `frontend:698-701` |
| String escapes whitelist; Unicode literals preserved | `frontend:112-126` |
| Numeric-only operators / string reject | `runtime/engine/src/lib.rs:250-253`; `compiler/mir/src/lib.rs:219` |
| Function args/returns Numbers only | `mir:176-181, 236-238, 251-253` |
| Batch output flushed once | `compiler/main/src/main.rs:77-83` (personally verified) |
| Import table = 7 host intrinsics | `engine:464-486`; emitter stubs `backend/native/src/lib.rs:7-15` |
| Fuel charged per basic block | `backend/native` x64 `:199`, ARM64 `:467`; `engine:429-437` |
| Limits and quotas | `frontend:5-7`; `mir:3-10`; `engine:56-58, 113-119, 218-225`; `mzx:16` |
| No TTY/env/signal handling in Rust path | exhaustive searches, A.3.3/A.3.4 (0 hits listed) |
| Capability-detection precedent | `interpreter/src/mz_diag.cpp:160-173`; `main.cpp:74-75` |
| SGR palette + width precedent | `interpreter/src/mz_diag_render.cpp:61-63, 130-132` |
| Spinner/block-char prior art | `cmd/mozhi-tui/internal/spinner/spinner.go:9-49` |
| Non-TTY fallback idiom | `site/public/install.sh:26-28, 67-105` |
| Host-adapter animation precedent (PROPOSED) | `docs/FUTURES_312.md:94-127` |
| MZX 1.0/2.0 structure + fail-closed decode | `compiler/mzx/src/lib.rs:16-29,150-167`; `package.rs:42-69,79-115` |
| Golden fixture discipline | `tests/fixtures/native311/scalar.mz:1`; `native311_test.py:79-85` |
| Corruption/mutation fuzz precedent | `native311_test.py:279-292`; `universal312_test.py:154-182` |
| Docs-fence execution + help mirror | `tests/native311_docs_test.py:20-55` |
| Real-ARM64 CI policy | `.github/workflows/native-311.yml:101-102, 120-122` |
| Benchmark verification discipline | `benchmarks/compare.py:74,182-183`; `native311.py` |
| Honesty norms | `docs/UNIVERSAL_IMPORT.md:8-10, 214-216`; `docs/native311/language.md:55-59` |
| Standalone = lazy JIT, not AOT | `compiler/main/src/main.rs:110, 225-229`; `standalone.rs:8-31` |
