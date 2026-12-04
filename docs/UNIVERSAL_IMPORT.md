# Universal Language Import — Specification and Status

Status of this document: **implemented subset, honestly scoped**. This is
the reference for Mozhi's source-level language-import system
(`import <lang> "file" as <alias>`, `mz import`), the Python frontend, and
how they connect to the existing MZX 2.0 packaging toolchain. Everything
described here as *implemented* is covered by the test suites
(`tests/py_frontend_test.sh`, `tests/import_mzx_test.sh`,
`tests/py_import.test.mz`). Everything described as *planned* is **not
implemented** and must not be presented as working anywhere.

Version: frontend `python v0.1`, this document covers interpreter 3.11.0.

Repository context: the full-language runtime is the C++17 interpreter in
`interpreter/` (the `mozhi`/`mz` CLI built by `make -C interpreter`). The
experimental native compiler CLI (`compiler/main`, version 3.12.0) owns
MZX 2.0 packaging — see docs/UNIVERSAL_312_FORMAT.md. These are separate
binaries; this document explains how the import feature fits both.

---

## 1. Goal

Mozhi is becoming a universal language platform: source files written in
other languages can be imported into a Mozhi project, converted to Mozhi
source (the textual IR the `mz` pipeline consumes), and executed by the
Mozhi runtime — then packaged with the existing MZX 2.0 toolchain so the
result runs on a computer with **no original-language runtime installed**.

A developer should eventually be able to use Python, JavaScript,
TypeScript, C, C++, Rust, Go, Java and more inside one Mozhi project. That
is the direction; the sections below separate what exists today from what
is planned.

## 2. What is implemented in this release

| Capability | Status |
| --- | --- |
| `import python "module.py" as alias` grammar (parser, diagnostics) | **implemented** |
| Python-subset frontend v0.1 (real tokenizer + recursive-descent parser) | **implemented** |
| Runtime conversion + execution of imported Python modules | **implemented** |
| `mz import <file> --to mz [-o out]` (conversion to reviewable `.mz`) | **implemented** |
| Grammar reserved for javascript, typescript, c, cpp, rust, go, java, kotlin, swift, zig, lua, ruby, php, csharp | **reserved, frontends not implemented** (`MZFR001` at run time) |
| MZX 2.0 packaging (`build --format mzx`, `inspect`, `verify`, portable `run`) | **exists in the experimental native compiler CLI** (pre-existing; not implemented by the import feature) |
| Registry of language frontend packages (`mz pkg install python`) | **not implemented** (roadmap phase 3) |
| Foreign-module ABI (`mz-abi-v1`) | **proposed** (docs/FUTURES_312.md) — different mechanism from source-level import |
| Standalone native executable from imported modules (`--format bin` for imported sources) | **not implemented** |
| WASM target | **not implemented** |

The existing project build (`mozhi build` with interpreter/native modes),
MZX-free `.mz` execution, the package manager, and every pre-existing CLI
behavior are unchanged.

## 3. Import grammar

```
import <language> "<relative-path>" as <alias>
```

- `<language>` is one of the reserved names listed above; unknown names
  are a parse error (`IMPORT003`).
- `"<relative-path>"` must be relative: no leading `/`, no `..` component,
  no backslashes (`IMPORT004` otherwise). It resolves against the
  **script's directory** first, then the current working directory.
- `as <alias>` is mandatory; the alias becomes the binding name of the
  imported module namespace (`alias.function(...)`).
- The extension must match the language (`.py` for python).

Classic Mozhi imports (`import math`, `import x from "pkg"`) are
unaffected. All three forms can coexist in one program.

## 4. Python frontend v0.1 — supported subset

Conversion is a **real parse**: an indentation-aware tokenizer plus a
recursive-descent parser emit Mozhi source text. Nothing regex-based, no
Python interpreter, no subprocess, no network, and the original source is
never executed during conversion.

Statements:

| Python | Mozhi output |
| --- | --- |
| `def name(a, b):` / `def name(a, b=expr):` | `fn name(a, b) {` / `fn name(a, b=expr) {` |
| `if / elif / else` | `if { } else if { } else { }` |
| `while cond:` | `while cond { }` |
| `for x in iterable:` | `for x in iterable { }` |
| `for i in range(n)` / `range(a, b)` / `range(a, b, s)` | C-style `for i = 0; i < n; i += 1 { }` (step must be a non-zero **integer literal**) |
| `break` / `continue` / `return [expr]` / `pass` | same (pass emits nothing; empty bodies get a `null` filler) |
| `x = expr`, `x[i] = expr` | same |
| `x += -= *= /= %= expr` | same (Mozhi operators) |
| `x //= e` | `x = math.floor(float(x) / float(e))` |
| `x **= e` | `x = x ** e` |
| expression statements | emitted as-is |

Expressions and values:

| Python | Mozhi output |
| --- | --- |
| `True` / `False` / `None` | `true` / `false` / `null` |
| `and` / `or` / `not` | same keywords |
| `== != < <= > >=`, `+ - *`, `**` (right-assoc, `-x**2 == -(x**2)`) | same |
| `[1, 2, 3]`, `{"k": v}`, indexing `a[i]`, attribute `obj.attr` | same |
| parentheses (incl. `not (a and b)`) | preserved verbatim |
| `print(x)` / `print()` | `echo(x)` / `echo()` |
| `len(x)` | `(x).len()` — works on arrays, strings **and maps** |
| `str(x)` / `int(x)` / `float(x)` / `ord(x)` | `string(x)` / `int(x)` / `float(x)` / `ord(x)` |
| `chr(x)` | `char(x)` |
| `sum(iterable)` | `math.sum(iterable)` (module gets `import math`) |
| `abs min max round sqrt floor ceil pow exp log ln sin cos tan asin acos atan` | passthrough (arity-checked; `log` single-arg only, `pow` two-arg only) |
| method calls (`s.upper()`, `s.replace(a, b)`) | passthrough to Mozhi methods (`upper`, `lower`, `trim`, `contains`, `replace`, `split`, `len` exist) |
| unknown function calls | passthrough — the Mozhi runtime reports them by name at runtime |

Type mapping: Python `int` → Mozhi int (64-bit), `float` → double,
`str` → string, `bool` → bool, `list` → array, `dict` → map.

### 4.1 Explicitly rejected constructs (never silently mistranslated)

Every rejection is a positioned `PYFR###` diagnostic pointing into the
**Python** source; conversion aborts (fail-fast). This list is enforced by
tests:

classes, nested `def`, `try/except/finally`, `lambda`, `global`/`nonlocal`,
`import`/`from` inside Python source, decorators, f-strings and any string
prefix (`f"..."`, `r"..."`, `b"..."`), bitwise operators (`~ & | ^ << >>`),
walrus `:=`, `is`, `in` (membership), chained comparisons (`a < b < c`),
keyword arguments (`f(x=1)`), star-args (`f(*args)`), slices (`a[1:2]`),
tuples, sets, `x.y = ...` attribute assignment, `open()`, `input()`,
`sorted()`, `list()/dict()/set()/tuple()` constructors, `map/filter/zip/
enumerate/type/isinstance/repr/format/hex/bin/oct/id/any/all/super/
getattr/setattr/hasattr/exec/eval/compile/reversed/iter/next/bytes/
frozenset/globals/locals/exit/quit/help`, `hex/octal/binary/underscore`
numeric literals, imaginary literals, `str()`/`int()`/`float()` with more
than one argument, `print()` with more than one argument, `range()` with a
non-literal or zero step, integer literals outside 64-bit range,
unsupported string escapes (`\xNN`, `\uNNNN`, ...), `for c in <string>`
(the Mozhi runtime only iterates arrays and maps).

### 4.2 Documented semantic divergences (accepted, listed, tested)

| Python | Mozhi | Note |
| --- | --- | --- |
| `7 / 2 == 3.5` | `7 / 2 == 3` | Mozhi `/` truncates on two int operands. Converted code keeps Mozhi semantics; use `float(a) / float(b)` in Python for float division. |
| `round()` uses banker's rounding | Mozhi `round()` is half-up | documented divergence |
| large-integer floor division | `a // b` converts to `math.floor(float(a) / float(b))` | exact for values within double precision (< 2^53) |
| `a % b` (sign of divisor) | rewritten as `((a % b) + b) % b` | operand expressions evaluated more than once — keep `%` operands pure |
| `for x in dict` | Mozhi iterates map keys | matches Python |

`sum()` and `//` make the generated module import the native `math`
module; a Python source that also defines an identifier named `math`
cannot use those rewrites (documented limitation).

## 5. Diagnostics codes

| Code | Meaning |
| --- | --- |
| `PYFR001` | construct outside the v0.1 subset (with the construct named) |
| `PYFR002` | parse/indentation error in the Python source |
| `PYFR003` | resource limit (source size, token count, nesting depth) |
| `PYFR004` | semantic/arity problem (e.g. `print` with 2 args, bad `range` step) |
| `PYFR005` | numeric literal out of 64-bit range |
| `MZFR001` | language frontend not implemented in this build |
| `IMPORT003` | unknown language in `import <lang> ...` |
| `IMPORT004` | unsafe import path (absolute, `..`, backslash) |

## 6. Security model

- Imported source is **parsed, never executed** during conversion; the
  conversion runs in-process (no subprocess, no network, no shell).
- Resource limits: 512 KiB source size, 200 000 tokens, nesting depth 100,
  indentation depth 128 (`PYFR003`).
- Import paths: relative only, no `..`, no backslashes (`IMPORT004`).
- The converted text is re-parsed by the Mozhi parser before anything
  executes, so the IR is validated on every load.
- Package integrity (manifest + module hashes, bounds, no execution during
  inspection) is owned by the MZX 2.0 toolchain — docs/UNIVERSAL_312_FORMAT.md.

## 7. First milestone (spec section 20) — verified end-to-end

```console
$ mozhi app.mz
42
49
55

$ mozhi import app.py --to mz -o app_py.mz   # conversion to reviewable IR
$ mozhi app_py.mz
42
```

Portability of the interpreter path is verified in
`tests/import_mzx_test.sh`: the program with the imported Python module
runs under `env -i PATH=/nonexistent` (no Python, no shell tools on PATH).
`examples/py-import/` contains the runnable demo. Packaging the converted
`.mz` through the experimental native compiler CLI
(`mz build --format mzx --mode portable` → `inspect` → `verify` → portable
`run`) is wired in the same test but only runs when that binary has been
built locally (Rust toolchain required); the test prints an explicit skip
note otherwise — the integration point is real, not simulated.

## 8. Roadmap mapped to reality

| Phase | Scope | Status |
| --- | --- | --- |
| Foundation | inspect repo, document formats, grammar, specs | **this release** |
| Python frontend | subset conversion, diagnostics, examples, execution | **this release** |
| Package manager integration | `mz pkg install <frontend>`, lockfiles | planned |
| MZX multi-module | linker, signatures | MZX 2.0 exists (single verified program today); signatures marked not implemented there |
| JavaScript/TypeScript | frontends | planned (grammar reserved) |
| Native frontends (C/C++/Rust/Go/Java) | frontends + explicit ABI/wrappers | planned (grammar reserved) |
| Foreign-module ABI (`mz-abi-v1`) | C adapter first, then others | proposed (docs/FUTURES_312.md) |
| Standalone native build of imported sources | `--format bin` | **not implemented** |
| WASM | `--target wasm32-wasi` | **not implemented** |

Do not claim any planned item works. The `compiler/` crates other than
`main`/`mzx`/`mir` are unrelated stubs; the shipped full-language toolchain
is the C++17 interpreter in `interpreter/`.

## 9. Tested platforms

Everything in this document was tested on **Linux x86_64** (source-only
interpreter build: `make -C interpreter MOZHI_NATIVE=0`; native-linked
builds additionally require a Rust toolchain). No claims are made about
other operating systems or architectures until they are tested.
