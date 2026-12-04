# Native Modules and the Import System

Statuses below are per toolchain and verified by tests
(`bindings/tests/run-integration.sh`, layer 9).

## 1. Two toolchains, two answers

| Feature | 3.10 full interpreter | 3.12.0 native scalar |
|---|---|---|
| `import math` and other builtins | works | rejects with `SRC001` |
| `import accel from "./accel.mz"` (local file) | works | rejects with `SRC001` |
| Package-internal imports (MZX) | n/a | single-file packages only |
| Bundling (`mz bundle`) | available | not in scalar profile |

The 3.12.0 native scalar toolchain is single-file by design ("no foreign
adapters yet"); the CLI prints exactly:

```text
SRC001 at byte 21: unsupported character/token
```

**Do not document imports as a native-CLI feature.** Guides that need
modules target the interpreter build.

## 2. Import resolution (interpreter)

`import x` / `import name from "x"` resolve in order (documented in
`docs/PACKAGES.md`):

1. builtin native module registry (math, json, fs, db, web, http, hash,
   template) — compiled C++ inside the interpreter binary
2. installed packages (`nx_modules/<x>/` starting at the importing file)
3. file-path imports (`import m from "./accel.mz"`) resolve against the
   importing script's directory

A local module exposes its top-level functions as attributes:
`accel.mz` defining `fn gain(a, b) { … }` becomes `accel.gain(...)`.

## 3. Complete example (Example E)

`bindings/examples/native-modules/accel.mz`:

```mozhi
fn gain(sum, sample) {
    return sum + sample * 2.0
}
```

`bindings/examples/native-modules/stats.mz`:

```mozhi
import math
import json
import accel from "./accel.mz"

let reading = json.parse("{\"samples\": [1.5, 2.0, 2.5]}")
let total = 0.0
for i = 0; i < 3; i += 1 {
    total = accel.gain(total, reading.samples[i])
}
echo(math.floor(total * 100.0))
```

Build the interpreter and run:

```sh
make -C interpreter MOZHI_NATIVE=0
interpreter/build/mozhi run bindings/examples/native-modules/stats.mz
```

Expected output:

```text
1200
```

## 4. Native function registry

The builtin modules are registered in `interpreter/src/modules/mz_native.cpp`
(`native_module_exists` / `native_module_create`); each module is a C++
object graph (`mz_math.o`, `mz_json.o`, …) linked into the binary. This is
the shipped mechanism for "Mozhi calling native code".

**Planned** — not implemented in either toolchain:

- host applications registering their own functions into a running runtime
- exporting Mozhi functions as C-callable symbols
- argument/return marshalling for non-scalar types

The layered architecture (C ABI at layer 5) is the intended insertion point
for host registration; it will be an additive extension of `mozhi.h`.

## 5. Errors

| Message | Toolchain | Meaning |
|---|---|---|
| `SRC001: unsupported character/token` | native CLI | `import` is not in the scalar grammar |
| `Cannot import 'x': file 'y' not found` | interpreter | path resolution failed |
| `PARSE001/002/004` | both | syntax errors, with line/column and docs link |

## 6. Performance notes

Builtin module calls cross from interpreted evaluation into compiled C++
per call — cheap for parse/format, amortise heavier work inside a single
call instead of looping over many small calls in interpreted code.

## 7. Platforms

Both toolchains build from source; imports were tested on Linux x86_64 in
this repository. See `COMPATIBILITY_REPORT.md` for the tested matrix.
