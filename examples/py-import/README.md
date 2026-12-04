# py-import — First Implementation Milestone demo

Import a Python module into a Mozhi program and run it with the Mozhi
runtime — no Python interpreter involved anywhere.

```console
$ mozhi app.mz
42
49
55

# convert a standalone Python program into reviewable Mozhi source:
$ mozhi import app.py --to mz -o app_py.mz
$ mozhi app_py.mz
42
```

Packaging with the experimental native compiler CLI (MZX 2.0, must be
built from compiler/ with a Rust toolchain — see docs/UNIVERSAL_312_FORMAT.md):

```console
$ mz build app_py.mz --format mzx --mode portable -o app.mzx
$ mz verify app.mzx
$ mz run app.mzx
```

Supported Python subset, rejected constructs, and semantic notes:
docs/UNIVERSAL_IMPORT.md.
