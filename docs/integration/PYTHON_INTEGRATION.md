# Python Integration

Status: **implemented and tested** (Linux x86_64, CPython 3.12, stdlib only).

## 1. What it does

Python applications execute Mozhi MZX packages and receive the printed
result through a small ctypes wrapper. No compiler or third-party package is
needed at runtime — `ctypes` talks directly to `libmozhi_engine.so`.

## 2. Requirements

- Python 3.8+ (tested on 3.12)
- `target/release/libmozhi_engine.so` (cargo build)
- A MZX package from `mz build`

## 3. Installation

No pip package is published. Use the in-repository package by path:

```sh
export PYTHONPATH=$REPO/bindings/python:$PYTHONPATH
export MOZHI_ENGINE_LIB=$REPO/target/release/libmozhi_engine.so
```

The library lookup order is: `MOZHI_ENGINE_LIB` →
`bindings/python/mozhi/lib/libmozhi_engine.so` → system loader.

## 4. Project layout

```
my-app/
├── program.mz      # Mozhi source
├── program.mzx     # built with mz build
└── app.py
```

## 5. Complete example (Example B)

`program.mz`:

```mozhi
echo(6 * 7)
```

Build once:

```sh
mz build program.mz --format mzx --mode portable -o program.mzx
```

`app.py` (complete — this file is `bindings/examples/python-app/python-app.py`):

```python
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "python"))

from mozhi import MozhiError, Runtime


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} program.mzx", file=sys.stderr)
        return 64

    try:
        with Runtime.load_file(sys.argv[1]) as runtime:
            print(f"engine ABI: {runtime.abi_version}")
            result = runtime.run()
            print(f"Mozhi said: {result.output}", end="")
    except (MozhiError, OSError) as exc:
        print(f"Mozhi error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
```

## 6. Run and expected output

```sh
python3 app.py program.mzx
```

```text
engine ABI: 1
Mozhi said: 42
```

## 7. API reference

| Symbol | Signature | Notes |
|---|---|---|
| `Runtime.load_file(path)` | → `Runtime` | reads the file, decodes, prepares |
| `Runtime.load_bytes(data)` | → `Runtime` | for packages fetched over a network |
| `runtime.run()` | → `RunResult` | fresh, independent execution |
| `RunResult.output` | `str` | UTF-8 (lossy) of captured stdout |
| `RunResult.output_bytes` | `bytes` | raw captured bytes |
| `runtime.abi_version` | `int` | engine ABI (1) |
| `runtime.close()` / `with` | — | deterministic teardown |
| `MozhiError` | exception | carries the engine diagnostic |

## 8. Error handling

```python
try:
    Runtime.load_file("broken.mzx")
except MozhiError as e:
    print(e)     # e.g. "PKG001: package SHA256 mismatch"
```

## 9. Troubleshooting

- `OSError: libmozhi_engine.so: cannot open` — set `MOZHI_ENGINE_LIB` or copy
  the library into `bindings/python/mozhi/lib/`.
- `engine ABI 2 != supported 1` — engine and binding disagree; rebuild both
  from the same source revision.
- Text looks mangled — output bytes are decoded lossily; the 3.12.0 scalar
  toolchain emits UTF-8 for `echo`.

## 10. Performance notes

`ctypes` adds one call-transition per API call; the program itself runs in
the native engine (JIT-compiled), so hot loops are unaffected. Load once,
run many times — `run()` re-executes the entrypoint with default limits.

## 11. Platforms

Tested with CPython 3.12 on Linux x86_64. ctypes works on any CPython that
can load the engine shared library; other platforms are listed in
`COMPATIBILITY_REPORT.md` only where actually tested.
