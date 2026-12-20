# Self-Hosted Reconstruction — Phase 1 Repository Audit

Status: **audit record, no implementation claims**. Scope: `crossberry-in/mozhi` at `main` @ `96be1c1` (post MZ-Safe Phase 1 merge, PR #17). Method: full-tree mechanical inventory (files/LOC by language and directory) plus four independent deep-dive audits (Rust workspace, C++ interpreter, Mozhi-language + tooling code, pipeline/formats/tests/CI) with cross-verification of load-bearing claims against source lines. No source was modified during this audit.

Mission context: reconstruct and progressively migrate the complete Mozhi toolchain into Mozhi itself (`.mz`), keeping Rust/C++ only as bootstrap and interoperability layers, with verified bootstrap before any legacy removal.

---

## 1. Executive summary — what this repository actually is

1. **The production `mz` is the C++ tree-walking interpreter.** Users on npm and the Go-installer channel run `interpreter/` (34.4k LOC C++, vendored RFC 6234 SHA, optional libsqlite3/OpenSSL). It lexes, Pratt-parses, and directly tree-walks an AST. There is **no bytecode, no MZX program execution, no MIR** in the production path (MZXL *library* containers are the exception; see §4).
2. **The Rust workspace is real but narrow, and mostly stub.** Of 33 workspace crates, **7 are real** (~7,613 src LOC: frontend, mir, mzx, optimizer, backend/native, main, runtime/engine) and **26 are byte-identical 13-line TODO stubs** (all of compiler/{lexer,parser,ast,semantic,codegen,diagnostics}, backend/{llvm,wasm,c}, 9 runtime crates, cli, package, formatter, linter, language-server, debugger, repl, tools). The workspace has **zero crates.io dependencies** — serde/tokio/rayon/inkwell are declared in `[workspace.dependencies]` but consumed by nothing (dead config).
3. **Three full language stacks and four lexers coexist**: C++ interpreter (production), `mozhi-fast` Rust VM (embedded as `libmozhi_compiler.a` staticlib into the interpreter for `build --mode native`; contributor-only standalone), and the Rust scalar toolchain (`compiler/frontend` monolith + MIR + JIT engine, shipped on the website 3.12.0 channel). Plus `pkgs/lexer/native` (a Rust tooling lexer, unrelated to all three).
4. **The self-hosting seed is `native/` — 27 `.mz` files, ~4,980 LOC, genuinely working**: a complete AOT compiler *backend* written in Mozhi (MIR verify, constant-fold, strength-reduce, DCE, CFG cleanup, peephole with liveness, linear-scan register allocation, GNU-assembly emission for x86_64/ARM64/RISCV64), executed by the C++ interpreter under the Rust CLI's `--backend=mozhi` differential mode, cross-tested by `tests/native_mz_backend_test.py` (3 targets × O0–O3 vs the Rust engine, arm64/riscv64 via zig cc + qemu).
5. **The frontend cannot compile the backend's own source.** `mz export native/main.mz` fails with `SRC001` — the Rust scalar frontend is the bootstrap bottleneck, and the Mozhi backend is reachable only *through* the C++ interpreter. Self-hosting currently has a circular dependency: Rust CLI → C++ interpreter → Mozhi backend.
6. **Formats fragment into three "MZX"s**: MZX 1.0 program container (Rust, magic `MZX\0`), MZX package 2.0 envelope (Rust, SHA-256 manifest), MZXL library container (C++, magic `MZXL`, dlopen'd native modules, ABI v1 frozen/v2). The C++ interpreter **rejects** the Rust program containers; the Rust toolchain **never produces** MZXL. `MZ_HAVE_MZX` (program execution inside the interpreter) is referenced once and defined nowhere.
7. **`std/` is substantially non-functional** (`crypto`/`os`/`random`/`regex`/`datetime` return placeholders; `std/core` defines self-recursive wrappers like `fn typeof(v){return typeof(v)}`); the real stdlib surface lives in the interpreter's 8 native C++ modules and ~68 builtins. `libs/` (8 pure-Mozhi packages, ~1.4k LOC) is real and published; `public/libs/` is a verified byte-identical release snapshot of it.
8. Version drift is pervasive: C++ source says 3.18.0, Cargo workspace 3.12.0, mozhi-fast 2.7.0, npm package 3.18.0 bundling a v3.10-line interpreter, installers 0.1.0/3.11.0 and 0.3.1/3.12.0. The MZ-Safe roadmap (docs/MZ_SAFE.md) adds interchange v2 with engine/MZX/backend fail-closed on memory-bearing MIR (`MZS010`).

## 2. Language inventory (measured, source languages only)

| Language | Files | LOC | Where it lives |
|---|---:|---:|---|
| C++ | 38 | 34,454 | interpreter/ (34,416), bindings (38) |
| C/C++ headers | 34 | 3,278 | interpreter/include (3,019), bindings |
| Rust | 87 | 16,543 | workspace 8,484; mozhi-fast 5,404; pkgs/lexer/native 1,633; bindings 291; aux 731 |
| C | 8 | 677 | vendored RFC 6234 (build-only), tests, docs |
| Mozhi (.mz) | 117 | 9,706 | native/ 4,980; libs/ 1,429; std/ 531; examples/bench/bindings/pkgs/npm/tests ~2,800 |
| Go | 20 | 4,820 | installer/ 3,514; cmd/mozhi-tui 1,306 |
| TypeScript+JS | 57 | 15,554 | site/ 11,039; npm/ 4,039; bindings |
| Python | 69 | 8,587 | tests/ 5,811; benchmarks/ 1,189; scripts/ 1,144 |
| Shell | 33 | 7,381 | tests/ 5,469 (≈640 assertions); installer bootstrap |
| Assembly | 1 | 475 | interpreter/native/fast_ops.S (x86_64+AArch64 leaf ops, Linux-only, C-fallback contract) |
| Markdown | 124 | 16,869 | docs/, help topics, release notes |

Build systems: 1 root Cargo workspace (33 members), 2 side Cargo projects (mozhi-fast, pkgs/lexer/native, bindings/rust), 1 C++ Makefile (interpreter/), 2 Go modules (installer, mozhi-tui), 2 npm packages (site, npm), 1 vendored C library.

## 3. Compiler entry points and the actual execution pipeline

**Entry points.** `interpreter/src/main.cpp:2215` (`main()`, command dispatch 2250–2357: run/new/test/fmt/lint/build/dev/serve/repl/errors/explain/check/doctor/fix/bg/rg/install/add/uninstall/update/list/search/info/pkg/cache/diff/import) — this is the production `mz`/`mozhi`. `compiler/main/src/main.rs` (1,586 LOC, bin `mz`) — the experimental Rust toolchain CLI (run/build/check/verify/inspect/export, `--backend=mozhi|rust|both`). `mozhi-fast` is embedded, not user-facing. `cmd/mozhi-tui` (Go) is a styled wrapper that locates and execs the C++ interpreter.

**Which `mz` a user has, by channel** (docs/SINGLE_CLI.md is the contract; `mz --version` is the only way to tell):
- npm `@crossberryweb/mozhi` v3.18.0 → JS launcher `npm/bin/mozhi.js` → prebuilt C++ interpreter binary (package-manager subcommands handled in pure JS).
- Go installer 0.1.0 (nxmirror, 3.11.0) → installs the C++ interpreter runtime as `mz`.
- Website installer 0.3.1 (`site/public/install.sh` → pinned Go `.bin`) → installs the **Rust** `compiler/main` 3.12.0 experimental toolchain to `~/.local/bin/mz`.

**`mz build foo.mz` on the production CLI** (interpreter/src/main.cpp:926–1052):
1. `--mode interpreter` (default): import resolution (`collect_imports`, `.pkg/` → `~/.mozhi` → `MZ_LIB` → native modules → MZXL branch), strip bundled imports, emit a **text-bundled `.mz` source file** to `dist/`. Not an executable, not MZX.
2. `--mode native`: call `extern "C" mz_compile_native[_profile]` — the Rust staticlib linked into the C++ binary (interpreter/Makefile:103 compiles `mozhi-fast/src/embedded.rs` with `rustc --crate-type staticlib`) — which **transpiles a numeric-scalar subset to C source** and shells out to `cc -std=c11 -O3` for a real executable. Fail-closed on unsupported constructs.
3. `mz run` on a project may `execl()` the native output directly.

**`mz build` on the Rust toolchain** (compiler/main): `.mz` → `mozhi_frontend::compile` (monolithic lex→parse→lower→verify, scalar subset, hard budgets) → optional `mozhi_optimizer` (-O1) → re-verify → output = JIT run / MZX 1.0 encode / package 2.0 / standalone ELF (self-patching `MZLAUNCH` image) / `--backend=mozhi` differential path: write interchange JSON → spawn the **C++ interpreter** running `native/main.mz` (`MOZHI_INTERPRETER`, main.rs:475–508) → assemble/link with the gcc/zig argv returned by `native/object_elf.mz`.

**MZX/inspect semantics are per-CLI and disjoint**: `mz pkg verify/inspect` (C++) = MZXL library-container integrity; `mz verify/inspect` (Rust) = MZX program/MIR validation. The strict rule "preserve existing `mz build` / `mz inspect` / `mz verify` workflows" therefore means **both** CLIs' behaviors.

## 4. Binary formats and ABIs (the compatibility surface to preserve)

| Format | Magic | Owner | Purpose | Spec |
|---|---|---|---|---|
| MZX 1.0 | `MZX\0` maj 1 | Rust `compiler/mzx` | scalar MIR program container, CRC32 integrity (not authentication) | docs/NATIVE_311_DESIGN.md §format, docs/native311/mzx.md |
| MZX package 2.0 | `MZX\0` maj 2 | Rust `compiler/mzx` (package.rs) | SHA-256 envelope, ≤1 KiB canonical manifest, `mozhi/entry.mzx` | docs/UNIVERSAL_312_FORMAT.md |
| MZXL 1 | `MZXL` | C++ `mzx_module.cpp` | native **library** module container; SHA-256 ×2, 0700 cache, dlopen | include/mzx_module.h, docs/MZX_MODULES.md |
| Module ABI | — | C++ | **frozen v1** (`mz_module_init`, `mz_value` tagged union, module-owned returns); v2 adds callbacks | include/mzx_abi.h:55–66 |
| JIT runtime ABI 1 | — | Rust engine/backend | `extern C fn(context, *const Value, *mut Value) -> u64`; Value = 16-byte repr(C) bits+tag; strings are pool indices; no unwinding through JIT frames | docs/NATIVE_311_DESIGN.md:36–49 |
| Embedded compiler ABI | — | C++↔Rust | `mz_compile_native[_profile]`; borrowed NUL paths, caller-owned diag buffer, Rust allocs never cross ABI | interpreter/src/main.cpp:905–924 |
| Bindings C ABI | — | Rust engine cdylib | `mz_runtime_new/run/free`, ABI 1, MZX-package input only | bindings/include/mozhi.h |
| Standalone ELF v2 | `MZLAUNCH` | Rust `compiler/main` | self-patching ELF (`.mozhi.mode` + `.mozhi.mzx`), survives `strip` | compiler/main/src/standalone.rs |
| MIR interchange | JSON | Rust `compiler/mir` | v1 frozen scalar; v2 memory-bearing (`Owned:` slots, move/drop/alloc_owned); decode **always re-verifies**; floats as hex bit strings | compiler/mir/src/interchange.rs |

## 5. Module status classification

### 5.1 Implemented (real, tested)
- **C++ interpreter**: lexer (477), Pratt parser (1,528), AST (42 node types), tree-walking evaluator (3,552) with closures/refcounted scopes/loop fast paths/interned names, 8 native modules (web 2,178 / template 1,500 / db 478 / json 461 / fs 427 / math 358 / hash 245), package manager (3,899), multi-registry (2,247), live-dev (watch/reload/output/diff ~2,900), diagnostics + error-intelligence + AI-diagnosis (~2,300), hardened ZIP/HTTP fetch (~1,200), MZXL loader (1,777), asm fast-ops with exact C-fallback contract.
- **Rust workspace (7 crates)**: `mir` (2,352; typed bounded MIR, 11 binops, must-init dataflow, interchange v1+v2, MZ-Safe ownership verifier 691), `frontend` (999; scalar subset lex→parse→lower→verify in one file), `mzx` (711; MZX 1.0 + package 2.0 + hand-rolled SHA-256/CRC32), `backend/native` (776; real x86_64+ARM64 machine-code emission, stack slots, guarded int fast paths), `engine` (974; lazy JIT, mmap RW→RX, AArch64 icache flush, C host ABI), `main` (1,586; 6-subcommand driver, standalone ELF, project loader), `optimizer` (215; local const fold + CFG cleanup, re-verifying).
- **Mozhi-language code (`native/` 27 files)**: full backend pipeline in .mz — mir_model/mir_verify (450-LOC verifier port with greatest-fixed-point must-init dataflow), 4 optimizer passes, peephole (matcher/rules/rewrite/liveness), reg_model/reg_liveness/reg_allocator (linear-scan, furthest-end spill), target_arm64 (643) / target_x86_64 (622) / target_riscv64 (538, honest execution gate), object_writer/object_elf (rodata layout + cc driver contract), main.mz driver with built-in selftest (idempotency, determinism, verifier-refusal).
- **`libs/`**: strings, math_utils, json (encoder), html, http_server — pure-Mozhi, published to the registry.
- **`mozhi-fast/`**: full lexer/parser/AST/bytecode-VM stack (closures, modules, ~45 builtins), JS + C transpilers, embedded staticlib ABI (18 tests).

### 5.2 Incomplete (real code with documented gaps)
- `interpreter`: struct/enum/trait/impl/try/catch/defer **parse then silently evaluate to null** (interpreter.cpp:1318–1325); throw/async/await are parse errors; no generics; string interpolation is dead code; maps are linear-scan, string-keys-only.
- `native/object_elf.mz`: ELF emission is layout math + driver contract only (direct ELF is a documented roadmap item).
- `target_riscv64.mz`: codegen complete, refuses link/run until a test environment exists ("honest gate").
- Rust `frontend`: scalar subset only; cannot parse `native/*.mz` (SRC001) — the bootstrap blocker.
- MZ-Safe: interchange v2 + ownership verifier done; engine/MZX/native backend fail-closed on memory-bearing MIR (MZS010); Phases 2–7 (loans, owned runtime, GC, unsafe FFI, MZX safety sections) planned.

### 5.3 Duplicated (same role, independent implementations)
- **4 lexers**: interpreter/lexer.cpp (production), compiler/frontend (embedded scalar), mozhi-fast/lexer.rs (VM), pkgs/lexer/native (tooling).
- **3 execution engines**: C++ tree-walker, mozhi-fast stack VM, Rust JIT engine.
- **3 "native build" paths**: mozhi-fast C-transpile (production), compiler/backend/native machine-code JIT (experimental), native/*.mz assembly emission (differential).
- `public/libs/` = byte-identical copy of `libs/` + release metadata (verified in sync; no regen script → drift hazard).

### 5.4 Unused / dead
- 26 stub crates (338 LOC) + dead `[workspace.dependencies]` (serde, serde_json, toml, tokio, rayon, inkwell — consumed by nothing).
- `interpreter/native/mozhi_runtime.rs` (321 LOC, orphaned Rust runtime prototype with a GC stub that frees live objects; built by nothing).
- `interpreter/interpreter.c.orig` (2,852 LOC frozen C copy; never compiled).
- `std/` stub modules (crypto/os/random/regex/datetime) and self-recursive `std/core` wrappers.
- Dead/vestigial interpreter code: NODE_INTERPOLATED producers, OBJ_CLASS creation paths.

### 5.5 Defects found during audit (housekeeping backlog)
- `pkgs/lexer/mozhi.toml` and `package.toml`: `odules]` instead of `[modules]` (corrupt section header, both files).
- `mozhi.lock`: stale pin to deleted `/tmp/mozhi-pkgman-atff5cqk/` (committed test litter).
- npm package 3.18.0 bundles v3.10.0-line interpreter binaries (version skew).
- `std/string` uses C-style `for i = 0; …` syntax unused elsewhere (frontend-incompatible).

## 6. Dependency map

**External (runtime)**: libsqlite3 (db module), optional OpenSSL (AI-diagnosis HTTPS), `curl` binary spawned by package manager, system `cc`/`rustc`/`zig cc`/`gcc` (native build + backend assembly), qemu-user (cross-target tests). **Vendored**: RFC 6234 SHA C library (3,323 LOC). **Linked system libs**: -lm -lpthread -lsqlite3 -ldl. **Rust workspace**: zero external crates (all parsing/checksumming hand-rolled). **Go installer/TUI**: stdlib-only. **site**: Next.js/React/TS (Netlify). **npm runtime**: Node ≥22 launcher.

**Internal dependency loops that matter for self-hosting**: Rust `compiler/main` --backend=mozhi → **C++ interpreter** (subprocess) → runs `native/main.mz`; C++ interpreter → embedded **Rust** staticlib (mozhi-fast) for `--mode native`; Rust engine executes code emitted by Rust backend/native. Any migration must break these loops deliberately, phase by phase.

## 7. Tests, benchmarks, CI

**Tests (~1,500–1,600 discrete cases + 1,000-case MZX fuzz smoke)**: Python suites (native311 26, stdin 21, universal312 19, pkg_manager 32, pkg_resolve 23, live_dev 19, native_build 15, speed/perf guards, asm-ops ~20 comparisons, fuzz smoke 1000); shell suites ≈640 assertions (MZXL lifecycle 72, pkg_native 78, pkg 71, error engine 73, diagnostics 39, hardening, alias, http/TLS-refusal…); .mz `.test.mz` ≈192 asserts + 79 in pkgs/examples; Rust 143 `#[test]` (mir 40, mzx 11, engine 12, main 12, native 7, frontend 5, optimizer 4; mozhi-fast 18; lexer 28); Go ~43; JS/TS ~46; bindings integration ~26 checks. **CI (19 workflows)**: interpreter matrix + sanitizers on push/PR; PR-path-gated Rust conformance (universal-312, native-311, native-integer, runtime-performance); dispatch-gated release fan-out (release.yml → docs repo); website deploy; live installer verification.

**Benchmarks**: bench/ micro suite (median-of-7, output-verified, .mz+py twins); benchmarks/ rigorous harness comparing optimized Rust/Python/C-interpreter/mozhi-fast with Rust reference verification and git-pinned A/B builds; committed result matrices incl. native311 arm64/LCG-500M.

## 8. Self-hosting gap analysis (Phase 2 scope, evidence-based)

| Component | Today | In .mz already | Migration shape |
|---|---|---|---|
| Lexer | C++ (production), Rust ×3 | none | implement in .mz; pkgs/lexer provides span/diag conventions (Rust) |
| Parser + AST | C++ Pratt (42 nodes), Rust scalar | none | implement in .mz; must match production precedence table + reserved-inert keywords |
| Semantic / types | implicit in C++ evaluator; Rust verifier for MIR only | none | new work; MZ-Safe Phases 2–5 land in parallel |
| MIR lowering | Rust frontend (scalar) | `native/mir_model.mz` opcodes model | extend .mz model from consumer to producer |
| MIR verification | Rust (2,352) + `native/mir_verify.mz` (450, complete port) | **yes** | keep .mz verifier as normative mirror (differential tests exist) |
| Optimizers | Rust optimizer; native/*.mz passes (fold/strength/DCE/CFG/peephole) | **yes (backend-side)** | extend to frontend IR; reuse pass structure |
| Reg-alloc / isel | native/*.mz linear-scan + 3 target emitters | **yes (3 targets)** | extend instruction coverage beyond integer subset |
| ELF emission | cc/zig driver contract | layout math exists | implement writer in .mz (roadmap already documented) |
| Runtime services | 8 C++ modules + 68 builtins | none | largest gap; FFI to OS is allowed by mission |
| Stdlib | libs/ real; std/ mostly fake | libs/ (1.4k) | implement std/ modules in .mz over the runtime ABI |
| MZX generation | Rust mzx | none | port encode/CRC32/SHA-256 to .mz (algorithms small, hand-rolled in Rust today) |
| Package manager | C++ 3.9k + JS + Go | none | separate workstream (mzpkg track) |
| Driver/build | Rust main 1.6k; C++ main.cpp dispatch | none | new .mz driver behind existing `mz` surface |

Bootstrap facts to respect: the Rust frontend must first grow to parse real .mz (fix SRC001) before Stage 1 of Phase 4 can compile Mozhi-written components; the Mozhi backend currently depends on the C++ interpreter for execution; replacement removal (Phase 5) is gated on full test-suite parity (~1,500+ cases) plus verified reproducible bootstrap.

## 9. Discipline rules for the migration (derived from this audit)

1. Preserve both `mz` behaviors (C++ production, Rust experimental) until each is replaced behind the same surface; `mz --version` per channel is part of observable behavior.
2. Never reinterpret MZX 1.0 / package 2.0 / MZXL bytes; interchange v1 stays frozen; new memory features ride v2 with fail-closed gates (already enforced).
3. Keep the verifier chain (Rust + .mz mirror + engine re-verify) invariant under every migration step; differential tests (`native_mz_backend_test.py`, engine differential, fastops harness) are the parity oracle.
4. Do not grow the stub crates or dead dependency table further; every new module ships with tests and a caller, or it does not land (existing MZ-Safe rule, adopted repo-wide).
5. Every performance claim requires a `benchmarks/` A/B run with verification; no claims from code shape (repo-wide existing rule).
6. Fix the audit defects (§5.5) in housekeeping commits before frontend work, so the bootstrap source tree is clean.
