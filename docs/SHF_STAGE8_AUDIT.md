# SHF Stage 8 — Architecture Audit (PHASE 1)

| | |
|---|---|
| Branch | `feat/selfhost-mz-stage8` (base `33ac843`, PHASE 0 `2351cbc`) |
| Date | 2026-12-23 |
| Scope | Dynamic Value MIR & aggregate support: audit of the current value/MIR representation across every layer, gap analysis, and the Stage 8 contract that the remaining PHASEs implement. |
| Method | Every claim below was re-verified against the working tree (file:line citations). No prior report is trusted without re-checking. Baseline evidence re-run on 2026-12-23 (§7). |

## 1. Problem statement

The self-hosting frontend today lowers only the **scalar MIR profile**. Dynamic
values — null literals, array/map literals, index expressions, method calls —
and user-defined aggregates are rejected at lowering with `SHM001`
(`selfhost/frontend/mir.mz:328-348`). The measured consequence
(`docs/SHF_STAGE7_AUDIT.md:100-107`): `mzc build -O0` lowers **0 of 16** core
modules because 341 index sites are `SHM001`. Stage 8 replaces the scalar-only
value domain with a dynamic `Value` MIR and aggregate support, end to end:
Rust normative implementation → interchange → Pure-Mozhi port → frontend
integration → differential evidence.

## 2. Verified pipeline overview

```
Source (.mz)
  → Lexer → Parser → Semantic            (selfhost/frontend: lexer/parser/semantic.mz)
  → Lowering  (ml_lower, mir.mz:1255)
  → MIR in memory (JSON-shaped maps, mir.mz:61-73)
  → Interchange v1/v2 (ml_to_interchange mir.mz:1610 ⇄ compiler/mir/src/interchange.rs:175)
  → Verification (mir_check.mz mc_module; mir_safety.mz msf_verify ⇄ compiler/mir/src/safety/)
  → Reference evaluation (mir_interp.mz)
  → Differential evidence (parity/safety corpus, tools/run_safety_differential.py)
```

The single Rust → Mozhi channel is the verified interchange export
(`compiler/main/src/main.rs:667`): the Mozhi side never reads Rust source; both
sides speak the same frozen wire format.

## 3. Current value representation, layer by layer

### 3.1 Rust normative MIR — `compiler/mir` (crate `mozhi-mir` 3.12.0)

Values: `Constant { Int(i64), Float(u64 /* raw f64 bits */), Bool(bool), String(u32 /* pool idx */) }`
(`compiler/mir/src/lib.rs:88-94`). Values enter blocks only via
`Inst::Const(Slot, Constant)` (`lib.rs:106`). Types
(`lib.rs:33-55`):

```rust
pub enum Type { Number, Bool, String,
    Owned(Scalar),            // MZ-Safe Phase 1, non-Copy
    Ref(Scalar, RefKind) }    // MZ-Safe Phase 2 loan handle
pub enum Scalar { Number, Bool, String }
```

`Scalar` is deliberately a separate enum so nested `Owned(Owned(..))` is
unrepresentable by construction (`lib.rs:48-49`). Instruction set
(`lib.rs:104-140`): `Const, Copy, Binary, Truthy, Not, Neg, Call, Print, Move,
Drop, AllocOwned, BorrowShared, BorrowMut, ReadRef, EndBorrow`. Terms
(`lib.rs:141-146`): `Return, Jump, Branch`. Budgets
(`lib.rs:6-16`): 256 functions / 256 slots / 4096 blocks / 100k insts / 1024
strings / 1 MiB string bytes / 1024 regions. MZ-Safe checker:
`compiler/mir/src/safety/` (`ownership.rs` Net, `loans.rs` Loan dataflow,
`diagnostics.rs` MZS codes), hooked into `Module::verify()`
(`lib.rs:253`).

**Absent:** null, arrays, maps, tuples, structs, method dispatch. Grep for
`Array|Map|Vec<Value>|HashMap` in `compiler/mir/src` → 0 matches. Nested
aggregates are pinned-out by tests (`interchange.rs:1123` unknown
`Owned:Vector` tag; `:1129` nested `Owned:Owned:Number`).

### 3.2 MIR interchange — `compiler/mir/src/interchange.rs`

- `FORMAT_NAME = "mozhi-mir-interchange"` (`:57`); **v1 scalar grammar frozen**
  (`FORMAT_VERSION = 1`, `:60`), **v2 adds memory-bearing slot types + move/drop/
  alloc_owned** (`FORMAT_VERSION_MEMORY = 2`, `:62`). Writer selects version via
  `m.is_memory_bearing()` (`:176-180`).
- Reader re-verifies what it parses (`from_interchange`, `:499`) and
  **hard-rejects v3** (`:510-514`; pinned by test `v3_is_rejected_by_version_check`,
  `:1134-1137`).
- Wire value tags (`:33-37`, writer `:237-249`): `{"int":…}`,
  `{"int_str":"…"}` (exact i64 when |v| ≥ 2^53), `{"float_bits":"<16 lowercase
  hex>"}`, `{"bool":…}`, `{"string":<idx>}`. Determinism is by construction:
  hand-rolled serializer with fixed field order, no JSON crate; pinned by the
  `deterministic_output` test (`:991-995`).
- Slot type tags: `Number|Bool|String|Owned:<scalar>|Ref:<Shared|Mut>:<scalar>`
  (`:76-122`).

**Implication for Stage 8:** every dynamic-value kind must enter the wire
format as a new version (v3) or a tagged superset — the current reader
structurally cannot express them, and v1 must stay frozen.

### 3.3 `mozhi-fast/` — staticlib vs standalone VM (do not confuse)

The staticlib that the C++ interpreter links (`embedded.rs`, crate
`mozhi_compiler`, crate-type `staticlib`) compiles only
`ast/lexer/parser/token/native_build` (`mozhi-fast/src/embedded.rs:4-8`) and
exposes exactly two `#[no_mangle]` C ABI functions
(`mz_compile_native`, `mz_compile_native_profile`, `:35-57`). **It defines no
Value type.** The *standalone* `mozhi-fast` bin has a full dynamic VM value
(`mozhi-fast/src/value.rs:12-32`):

```rust
pub enum Value { Int(i64), Float(f64), Str(String), Bool(bool), Null,
    Array(Arr), Map(MapT),            // Rc<RefCell<…>> containers
    Func(Closure), Module(Rc<Env>), Builtin(String), Ret(Box<Value>),
    Break, Continue }
```

This is existence proof that a dynamic Value domain works in this codebase's
Rust; the native emitter itself remains a strict numeric subset
(`mozhi-fast/README.md:17-20`).

### 3.4 C++ interpreter — `interpreter/`

Runtime value: tagged union `Object` with **17 tags** — `OBJ_NULL, OBJ_INT,
OBJ_FLOAT, OBJ_STRING, OBJ_BOOLEAN, OBJ_ARRAY, OBJ_MAP, OBJ_FUNCTION,
OBJ_BUILTIN, OBJ_RETURN, OBJ_ERROR, OBJ_BREAK, OBJ_CONTINUE, OBJ_CLASS,
OBJ_INSTANCE, OBJ_MODULE, OBJ_NATIVE` (`interpreter/include/object.h:33-51`),
i64 `int_val` (`object.h:56`), insertion-ordered map, ref-counted
(`:106`). The evaluator is an **AST** interpreter (`interpreter.cpp:2661+`);
arithmetic promotes to double when either side is `OBJ_FLOAT`
(`interpreter.cpp:1622-1654`); `NODE_INDEX` dispatches array[i]/map["key"]
(`interpreter.cpp:2437,2455`). `NODE_STRUCT/ENUM/TRAIT/IMPL` parse but
evaluate to a no-op null (`interpreter.cpp:1318-1325`).

**Absent:** a MIR reader. Grep for `mozhi-mir-interchange|interchange|alloc_owned`
in `interpreter/` → 0 matches. The C++ side never consumes interchange
documents; any "interpreter executes dynamic-value MIR" path in Stage 8 is
greenfield. Version constant: `MOZHI_VERSION "3.18.0"`
(`interpreter/include/mz_version.h:17`).

### 3.5 Self-host frontend — `selfhost/frontend/*.mz`

In-memory MIR is JSON-shaped maps, not an enum (`mir.mz:61-73`). Value
definition sites: `ml_write_const_value` (`mir.mz:1467-1484`) emits the five
wire tags; slot types validated as string tags (`ml_slot_tag_ok`,
`mir.mz:1704`); f64 bits via `ml_f64_bits` (`mir.mz:1398`). The v2 writer
mirrors the Rust field order exactly (`mir.mz:1513-1531`) and returns `""` on
unknown opcodes rather than inventing an encoding (`driver.mz:189-193`).
Verifiers: `mir_check.mz` (structure/budgets/slot typing), `mir_safety.mz`
(`msf_verify`, the Rust `safety/` port), `region.mz`/`loan.mz`/`borrow_check.mz`
(Stage 6 loan machinery), reference evaluator `mir_interp.mz` with use-of-moved
/ double-drop traps. Driver: `driver.mz` (`drv_compile_source`, verify gate
`drv_verify_text` at `:203-219`), CLI `mzc.mz`, whole-program imports
`modload.mz` (Stage 7).

Dynamic constructs are explicitly rejected at lowering (`mir.mz:328-348`):
`array literal`, `map literal`, `index expression`, `method call`, `null` →
`SHM001`.

### 3.6 Parity/safety infrastructure (frozen)

`selfhost/frontend/parity/safety/`: exactly **41** frozen `s*.mir.json`
documents (s01…s41), `documents.json` ordered manifest (45 lines, consumed by
`safety_corpus_run.mz` — no list_dir), `expected.txt` frozen Rust-oracle
verdicts (41 lines). Differential runner
`tools/run_safety_differential.py` builds the Rust oracle offline, runs both
verifiers, and requires byte-identical stdout verdict lines (`:72-84`).
**These are frozen evidence: Stage 8 must not modify the corpus; new dynamic
value cases land as new suites/fixtures (s42+).**

## 4. The three divergent runtime value models

Three value models coexist today, none shared with MIR's `Constant`:

1. C++ tagged union `Object` (17 tags, ref-counted, insertion-ordered maps) —
   executes source, never MIR.
2. Rust VM `Value` in the standalone `mozhi-fast` bin (13 variants, Rc-shared
   containers) — contributor VM only.
3. Rust engine NaN-tagged struct (`runtime/engine/src/lib.rs:15-18`, tags
   0=int/1=float/2=bool/3=string-handle, `lib.rs:360-371`).

Stage 8 must define the **canonical MIR Value contract first** (§6) and then
map each consumer to it, rather than letting a fourth model appear.

## 5. Gap analysis

| Value kind | Rust ref MIR | staticlib | mozhi-fast VM | C++ interpreter | frontend .mz | interchange |
|---|---|---|---|---|---|---|
| Null | absent | absent | `Null` | `OBJ_NULL` | rejected SHM001 | no tag |
| Boolean | `Bool` | absent | `Bool` | `OBJ_BOOLEAN` | `{"bool"}` | yes |
| Float | `Float(u64 bits)` (no distinct Type) | absent | `Float(f64)` | `OBJ_FLOAT` | `float_bits` | yes |
| String | `String(u32)` pool | absent | `Str` | `OBJ_STRING` | `{"string":idx}` | yes |
| Integer | i64 only (`int`/`int_str` exact) | absent | `Int(i64)` | i64 | i64 exact, SHP009 | i64 only |
| Array | absent | absent | `Array(Rc<RefCell<Vec>>)` | `OBJ_ARRAY` | rejected SHM001 | absent |
| Map | absent | absent | `Map(Rc<RefCell<HashMap>>)` | `OBJ_MAP` (insertion-ordered) | rejected SHM001 | absent |
| References | function-local loans only, never cross fn boundary | absent | Rc-sharing only | raw `Object*` internal | v2 loan opcodes | v2 `Ref:` tags |
| Aggregates | absent (nested Owned unrepresentable) | absent | absent | `OBJ_CLASS/INSTANCE` inert | reserved-inert keywords | absent |

Bootstrap gap (Stage 7 audit): `mzc build -O0` lowers 0/16 core modules; 341
index sites are the dominant blocker.

## 6. Stage 8 Value contract (to be ratified in PHASE 2)

Target canonical MIR value domain:

```
Value := Null
       | Bool(bool)
       | Int(i64)                     # exact; wire: int / int_str beyond 2^53
       | Float(bits:f64)
       | Str(string)                  # dynamic string value, pool-backed on wire
       | Array(Vec<Value>)            # heterogeneous, indexable
       | Map(insertion-ordered map<string, Value>)
       | Ref(loan-handle)             # unchanged MZ-Safe Phase 2 semantics
       | Aggregate(type-name, fields: ordered map<Value>)   # user-defined record
```

Invariants carried over unchanged from the scalar profile:

- Deterministic writer, strict re-verifying reader; **v1 stays frozen
  byte-identically; v2 stays frozen for memory-bearing scalar modules;
  dynamic values require a new wire version (v3)** with new value tags and
  aggregate descriptors. The v3 reader is additive: it must accept every v1/v2
  document byte-identically and reject malformed extensions closed-world.
- Budgets extend to nested values with explicit byte/element ceilings
  (numbers to be fixed in PHASE 2, mirroring `MAX_STRING_BYTES` discipline).
- MZ-Safe ownership: `Owned`/`Ref` semantics remain scalar-internal at first;
  aggregates enter as owned values with defined drop order (field order),
  before any loans-through-aggregates are considered (explicit non-goal for
  Stage 8).
- Pure-Mozhi port parity: every v3 feature added to `compiler/mir` must land in
  `mir.mz`/`mir_interp.mz`/`mir_check.mz` with byte-identical writer output,
  proven by differential tests.

## 7. Baseline re-verification (fresh evidence, 2026-12-23)

Rebuilt interpreter `3.18.0` from clean tree (`interpreter && make`, rustc in
PATH). All evidence from this session's runs:

| Gate | Command | Result |
|---|---|---|
| Core suites | `scripts/stage7_baseline.sh` | 16/16 PASS |
| Dogfood | `selfhost_dogfood_test.mz` (5 parts) | 5/5 PASS |
| Stage 7 additions | `import_test.mz`, `v2_test.mz`, `borrow_src_test.mz` | 3/3 PASS |
| MZ-Safe differential | `python3 selfhost/frontend/tools/run_safety_differential.py` (SKIP_BUILD=1 after oracle rebuild) | **41/41 documents, verdicts byte-identical** |
| Rust workspace | `cargo test` (root workspace, incl. `mozhi-mir`) | **122 passed, 0 failed** |
| mozhi-fast | `cargo test --manifest-path mozhi-fast/Cargo.toml` | 27 passed, 0 failed |
| Tree state | `git status --porcelain` | clean |

Note: the differential runner hardcodes `cargo build --release --offline` with
a repo-local `toolchain/cargo` CARGO_HOME (runner lines 46-49); after an
environment reset that home is empty and the offline build fails. The oracle
builds fine without `--offline` (deps lockfile unchanged). Recorded here as an
environment fragility, not a code defect.

## 8. Implementation plan mapping (PHASE 2–13)

| PHASE | Deliverable | Key files |
|---|---|---|
| 2 | Value contract ratification (this doc §6 finalized, budgets fixed) | docs |
| 3 | Rust normative: `Value`-bearing MIR, lower/verify for dynamic ops | `compiler/mir/src/*` |
| 4 | Interchange v3: writer/reader/tags, v1+v2 frozen proofs | `compiler/mir/src/interchange.rs` |
| 5 | Pure-Mozhi port: writer/reader/checker parity | `mir.mz`, `mir_check.mz` |
| 6 | Aggregate lowering: array/map/struct/index/method lowering, SHM001 lifted case-by-case | `mir.mz`, `parser.mz`, `semantic.mz` |
| 7 | MZ-Safe interaction: owned aggregates, drop order; loans stay scalar | `mir_safety.mz`, `compiler/mir/src/safety/` |
| 8 | Reference evaluator: dynamic op execution + traps | `mir_interp.mz` |
| 9 | Frontend integration: `mzc build` lifts 341 index sites; module targets | `driver.mz`, `mzc.mz`, `modload.mz` |
| 10 | Differential s42+: frozen new corpus + expected verdicts + oracle | `parity/safety/`, `tools/` |
| 11 | Performance: compile-time budget sanity, no regression gates | scripts |
| 12 | Docs: `SHF_STAGE8_REPORT.md` | docs |
| 13 | Completion review, cleanup, final evidence run | — |

Commits: one per PHASE, conventional prefixes (`feat:`/`test:`/`docs:`/`perf:`),
each landing with its own green gates.

## 9. Risks, non-goals, acceptance gates

**Risks**
- v1/v2 freeze breakage: every writer change must re-prove byte-identity on
  the 41-document corpus + frozen v1 fixtures; the v3 test
  (`interchange.rs:1134-1137`) pins reader version discipline — it must keep
  passing against *scalar* v3-less modules.
- Budget explosion via nested values: without element/depth ceilings, a
  malicious document can defeat the 100k-inst budget (a single Const can
  encode a huge array). PHASE 2 must fix ceilings before PHASE 3.
- Divergence between the three runtime value models (§4): the contract in §6
  is the single source of truth; no layer may add value kinds not in it.
- `mozhi-fast` standalone VM's `Value` is a *reference*, not the contract —
  do not copy its variants blindly (it lacks `int_str` exactness discipline).

**Non-goals for Stage 8**
- Loans/borrows through aggregates (scalar-only `Ref` retained).
- C++ interpreter consuming MIR (no reader exists; not required by Stage 8's
  frontend goal).
- Breaking any frozen corpus/fixture (`parity/safety/`, `native_inventory.mz`
  ground truth).
- Performance claims without measured evidence.

**Acceptance gates (every PHASE)**
1. Frozen corpora byte-identical (v1+v2 fixtures, 41 safety documents).
2. `cargo test` workspace green; mozhi-fast green.
3. All 20 `*_test.mz` suites + dogfood green via `interpreter/build/mozhi`.
4. Differential runner green (Rust oracle ⇄ Mozhi port).
5. `MOZHI_NATIVE=0` bootstrap proof unaffected (source-only path compiles).
6. No file in `parity/safety/` modified (git diff must be empty there).
