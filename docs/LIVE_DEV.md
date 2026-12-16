# Live Development — `mz dev`, watch, hot reload, diagnostics, diff

Mozhi 3.18.0 turns the CLI into a live development ecosystem: edit a `.mz`
(or `.mzx`) file and the runtime keeps executing it, streaming output,
capturing diagnostics per run and showing the exact diff each restart
applies. Everything is implemented in the native interpreter binary
(`interpreter/`); no external watcher, launcher or runtime dependency.

```
╔══════════════════════════════════════╗
║       MOZHI LIVE DEVELOPMENT       ║
╚══════════════════════════════════════╝
  FILE       app.mz
  STATUS     ● RUNNING
  WATCH      ENABLED
  PID        2841
  RUN TIME   00:00:02
  ── LIVE OUTPUT ────────────────────────
  > Server started
  > Hello from Mozhi
  ● EXITED  exit 0  (00:00:02)
  ── DIAGNOSTICS ────────────────────────
  No errors
  ────────────────────────────────────────
  Watching for changes...  Ctrl+C  Stop
```

---

## 1. Commands

```sh
mz dev app.mz                      # live run: watch + auto-restart
mz dev app.mz --watch              # explicit (same as above)
mz dev app.mzx                     # live run of an MZX program
mz dev app.mz --verbose            # also show watcher events
mz dev app.mz --no-ui              # plain streaming, no status scaffolding
mz dev app.mz --protocol           # JSON-lines events for editors
mz dev app.mz --debounce-ms 400    # coalescing window (default 250)
mz dev app.mz --stable-ms 200      # file stability window (default 150)
mz dev app.mz -- arg1 arg2         # script arguments for the program
mz run app.mz --watch              # the live engine from `run`
mz diff                            # git working-tree diff of .mz files
mz diff app.mz                     # vs the last live-run version (or git)
mz diff app.mz --git               # force git HEAD as the base
mz diff app.mz --base other.mz     # explicit base file
mz diff app.mz --stat              # per-file +/- summary only
mz diff app.mz --color|--no-color  # ANSI control (auto on TTYs)
```

`mz dev` **without** a file argument keeps the 3.17 project behavior
(`mozhi.toml` entry + in-process web-server reload) unchanged.

### Exit codes

| code | meaning |
| --- | --- |
| 0 | clean stop (`--protocol` stop command or non-watch completion) |
| 1 | startup error (file missing, MZDV001, bad options) |
| 130 | Ctrl+C / SIGTERM graceful stop |

## 2. Execution model

Each run is a **child process**: the live runtime re-executes the same
interpreter binary (`mozhi run <file>`) with the program's stdout/stderr
wired to the watcher. This gives the spec guarantees directly:

- the previous generation is **cancelled** (SIGTERM to the child's
  process GROUP, 700 ms grace, then SIGKILL) before a new one starts —
  no overlapping executions, no orphaned grandchildren;
- every child is reaped by a dedicated reaper thread (no zombies);
- output streams live: bytes are forwarded the moment they arrive, never
  buffered until exit;
- each byte is tagged with a **generation ID**; late bytes from a killed
  run are kept in the history but never attributed to (or streamed
  during) the next run;
- restarts are counted (`↻ restart N`) and the runtime stays alive when a
  run fails — the watcher survives crashes, exit codes and Ctrl+C.

Generations start at 1 and increment on every (re)start, including manual
restarts from the editor protocol.

## 3. File watcher (`mz_watch`)

- **Linux**: inotify (non-blocking fd). Every watched file also
  registers its parent directory, so writes, atomic saves (editor
  write-temp-then-rename shows up as `IN_MOVED_TO`/`IN_CLOSE_WRITE` on
  the target) and deletes arrive event-driven.
- **Other platforms** (and `MZ_WATCH_FORCE_POLL=1`): portable
  millisecond-resolution mtime/size/inode scan — the same coalescing,
  the same events.
- Events are coalesced per path with a **trailing-edge debounce**
  (250 ms default): 10 rapid saves produce one restart — and the LAST
  content always executes (deferred emission, never dropped).
- Directories are watched recursively (caps: 512 dirs / 8192 files;
  overflow is reported as a truncated watch list and re-scanned).
- Ignored: `.git`, `node_modules`, `dist`, `build`, `out`, editor
  scratch files (`*~`, `.swp`, `#..#`, `.#*`), object/archive artifacts.
- Import-aware: local file imports in the entry source
  (`import x from "src/lib.mz"`) are watched too — editing a dependency
  restarts the program.
- Rename pairing: `MOVED_FROM`+`MOVED_TO` inside the window becomes one
  RENAMED event; deletes keep the watcher alive (recreate → restart).

## 4. Hot reload lifecycle

1. change event → debounce window
2. **stability check**: size+mtime+inode unchanged across `--stable-ms`
   (default 150) — partially written files never execute
3. **content hash** (FNV-1a): writing identical bytes back never
   restarts
4. cancel the previous generation (process-group TERM→KILL, reaped)
5. spawn the next generation, stream its output
6. capture diagnostics, show the live diff, update the snapshot

`.mzx` targets skip steps that don't apply (no rebuild — the binary is
the artifact; a changed `.mzx` file restarts it directly).

## 5. Live diagnostics

Diagnostics reuse the interpreter's existing structured engine
(`mz_diag`, codes registry, `mozhi.diagnostics.v1` JSON). The live layer:

- captures the child's stderr diagnostics for every generation,
- shows them in the DIAGNOSTICS panel (code, file:line:col, title),
- suppresses duplicates: when a new run produces exactly the previous
  run's diagnostics, the panel says so instead of re-printing them,
- preserves the previous run's diagnostics until the new run replaces
  them,
- forwards structured items on the editor protocol
  (`run.diagnostics` events with severity/code/file/line/column/title).

Example (error run keeps the watcher alive):

```
  ── DIAGNOSTICS ────────────────────────
  error[NAME001] /tmp/proj/app.mz:2:8  Undefined variable
```

## 6. Live diff (`mz_diff`)

- line-based Myers diff with prefix/suffix trimming; bounded trace
  (edit distance ≤ 512, larger inputs degrade to a coarse block report
  instead of unbounded memory);
- green `+` added, red `-` removed, yellow `~ modified` block headers,
  gray context;
- **live source of truth**: at every accepted change the pre-change
  content is stored under `$MOZHI_HOME/live/` (atomic write), so
  `mz diff app.mz` shows the change the last restart applied even after
  the session ended;
- git-backed: `mz diff` (no file) walks the working tree; with a file
  argument the base resolution order is *explicit `--base` → last
  live-run snapshot → `git show HEAD:<file>` → empty*; `--git` forces
  git; git is spawned with an argv array (never a shell).

## 7. Terminal UI

Drawn on **stderr** (stdout stays pipe-friendly — programs can be piped,
redirected and CI-captured without scaffolding pollution). Colors:
cyan running, green success, red errors, yellow stop/cancel, gray
secondary, bold package/file names. Gated exactly like the 3.17 UI:
off when stderr is not a TTY, `NO_COLOR` is set, `TERM=dumb`, or
`MZ_NO_UI` is set; UTF-8 icons fall back to ASCII in non-UTF-8 locales.
No terminal mode changes are made, so there is nothing to restore and
Ctrl+C cannot corrupt state; resize just affects the next redraw.
`Ctrl+C`/`SIGTERM`: the child's process group is terminated, pumps
drained, the watcher released, and the process exits 130 — repeated
Ctrl+C is safe (state-machine guarded, no double cleanup).

`--no-ui` prints machine-style lines instead:

```
mozhi dev: EXITED (exit 0)
mozhi dev: watching for changes...
  ↻ restart 1 (/tmp/proj/app.mz)
```

## 8. Editor integration protocol (`mozhi.live.v1`)

`mz dev app.mz --protocol` turns stdout into JSON-lines events and reads
JSON commands from stdin. In protocol mode the child runs with `--json`
and its raw output is NOT mixed into stdout — output arrives as events.

Events (one JSON object per line):

| event | fields |
| --- | --- |
| `live.started` | `file`, `watch` |
| `run.started` | `run`, `pid` |
| `run.output` | `run`, `lines: [{stream: "stdout"\|"stderr", data}]` |
| `diff.update` | `added`, `removed`, `changed` |
| `run.diagnostics` | `run`, `file`, `count`, `items: [{severity, code, file, line, column, title}]` |
| `run.finished` | `run`, `exit_code`, `duration_ms`, `state` |
| `watch.event` | `kind` (modified/created/deleted/renamed), `path` |
| `live.clear` | — |
| `live.stopped` | — |

Commands (one JSON object per line on stdin):

```json
{"cmd":"clear"}     // drop output history
{"cmd":"restart"}   // stop + rerun now
{"cmd":"stop"}      // graceful shutdown
```

Minimal editor loop: spawn `mz dev app.mz --protocol`, parse
`run.diagnostics` into error markers, render `run.output` in an output
panel, send `{"cmd":"restart"}` on save. For LSP-grade diagnostics the
repo already ships `language-server/`; the live protocol complements it
with run/output/restart events and deliberately does not duplicate it.

## 9. `.mzx` live execution

An `.mzx` target is detected by extension or the `MZX\0` magic. This
interpreter build does not embed an MZX program runner, so:

- with `MOZHI_MZX_RUNNER=<path>` set, the live engine spawns
  `<runner> <file.mzx> [args...]` (argv array, exit code passthrough)
  and treats it exactly like a source program — watching, restarts and
  streaming apply;
- without a runner, a structured diagnostic is reported:

```
error[MZDV001]: MZX runner unavailable
help:  install the experimental native toolchain and set MOZHI_MZX_RUNNER,
       or run the live session on the .mz source instead
```

Nothing is executed that has not been resolved through the runner; there
is no silent fallback.

## 10. Benchmarks (measured, Linux x86_64, 2-core sandbox, 3.18.0)

| metric | value | note |
| --- | --- | --- |
| baseline `mz run` startup | 2.6 ms | min of 5 |
| dev time-to-first-output | 5.2 ms | baseline + watcher + child spawn |
| save → next-generation output | 93 ms | incl. 30 ms debounce + 30 ms stability (test settings) |
| watcher idle CPU | 0.0 % | 5 s window, single core |
| dev peak RSS (whole session) | ≈ 6.9 MB | includes the interpreter itself |
| 10 rapid saves (150 ms apart) | 2 restarts | trailing-edge coalescing, final content executed |
| diff of a 5000-line file (1-line change) | 7.2 ms | incl. CLI startup |

`MOZHI_BIN=interpreter/build/mozhi python3 tests/live_bench.py` reproduces
these on any machine.

## 11. Configuration

| env / flag | meaning |
| --- | --- |
| `--debounce-ms N` | watcher coalescing window (default 250) |
| `--stable-ms N` | file stability window (default 150) |
| `MOZHI_HOME` | snapshot store root (`$MOZHI_HOME/live/`) |
| `MOZHI_MZX_RUNNER` | external MZX program runner |
| `MZ_WATCH_FORCE_POLL=1` | force the portable scan backend |
| `MZ_NO_UI` | disable the panel (same as `--no-ui`) |
| `NO_COLOR` / `TERM=dumb` | disable colors (spec-compliant) |

## 12. Platform notes and limitations

- Linux: inotify event-driven watching. macOS/Windows: portable scan
  backend (FSEvents/ReadDirectoryChangesW are future work — the watcher
  API is backend-ready).
- Process-level restart only: no in-memory hot swapping of native
  modules (the MZX module ABI loads at import time; swapping is not
  safe today and is not attempted).
- The panel is a status block + streamed output, not a full-screen
  alternate-buffer UI — terminal scrollback is the log history, which
  keeps piping and CI behavior byte-compatible.
- Full-screen extras (timeline, CPU panel, debugger attach) are
  architecture-ready future work; nothing speculative ships in this
  release.

## 13. Troubleshooting

| symptom | cause / fix |
| --- | --- |
| `MZDV001` on `mz dev app.mzx` | no MZX runner in this build; set `MOZHI_MZX_RUNNER` or run the `.mz` source |
| no restarts on save | file outside the watch set (ignored artifact list) or identical content (hash check); use `--verbose` to see watcher events |
| restart storms | lower `--debounce-ms`? no — raise it; editors saving temp files are coalesced automatically |
| output appears only at exit | that is the `--no-ui`-less child behavior never — output streams live; if stdout is redirected the panel is off by design, streaming remains |
| diagnostics panel stale | it shows the LAST run by design; it is replaced as soon as the next run reports |
