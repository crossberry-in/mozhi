# Polyglot speed benchmark (Mozhi / Python / C / Rust)

Reproducible, checksum-verified end-to-end process benchmark for the most
common Mozhi performance question: "how fast is `mz run` compared with
other languages on the same machine?" Every implementation runs the same
`while` loop (sum of 1..1,000,000, `src/`), the expected checksum
`500000500000` is asserted for every run, and no timing is ever cached,
extrapolated, or invented.

## Run

```sh
python3 run_bench.py --runs 10 --warmups 2
```

Requirements: a built Mozhi CLI (`--mozhi path`, `MOZHI_BIN`, or `mz` on
PATH), `python3`, `cc`, and — for the chart — matplotlib. `rustc` is
OPTIONAL: when present the Rust column is measured, when absent the run
still produces verified Mozhi/Python/C results and says so.

Outputs: `results.csv` (mean/median/min/max per language) and
`speed-chart.png` (bar chart, lower is faster). `results-*/` directories
hold committed snapshots together with a NOTES.md describing the machine
and the interpreter state they measured; see
`results-2026-12-12-optimized/NOTES.md` for the v3.13 interpreter
optimization round (loop1m 104.0 -> 56.0 ms, loop10m 984.7 -> 543.0 ms on
the dev container, ~2.5x faster than CPython there).

## Interpretation rules

- End-to-end wall time includes interpreter startup (about 2 ms for the
  C interpreter) and is measured with the same protocol for every
  language on the same machine.
- C/Rust compilation is excluded; C and Rust will always be far ahead of
  ANY interpreter for this workload. For compiled-speed Mozhi use
  `mz build --mode native`.
- One CPU-loop benchmark is not a language ranking; run
  `benchmarks/run.sh` for the full verified workload matrix (loops,
  arithmetic, calls, recursion, arrays, strings) with per-sample
  verification against a Rust reference.

## CI

`runtime-performance.yml` runs this benchmark on `ubuntu-24.04` and
`ubuntu-24.04-arm` with rustc available and uploads `results.csv` +
`speed-chart.png` as workflow artifacts, so the four-language chart is
always reproducible from a real run.
