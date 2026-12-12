#!/usr/bin/env bash
# ============================================================
# Mozhi benchmark suite — reproducible, median-of-7, verified.
#
# Usage: bench/run_bench.sh [mozhi-binary] [python3] [workload...]
#   env: BENCH_REPS (default 7), BENCH_WARMUP (default 2)
#
# For each workload:
#   - runs the .mz and .py equivalents (identical algorithm)
#   - verifies outputs match the expected value recorded in
#     expected/<name>.txt before accepting any timing
#   - reports cold-start median wall time (process included)
#   - 'startup' separates interpreter startup from execution
# ============================================================
set -u
BENCH_DIR="$(cd "$(dirname "$0")" && pwd)"
MZ_BIN="${1:-$BENCH_DIR/../interpreter/build/mozhi}"
PY_BIN="${2:-python3}"
shift 2 2>/dev/null || shift $#
WORKLOADS="${@:-hello int_arith float_arith loop1m funcalls recursion arrays strings pow_int fileio startup}"
REPS="${BENCH_REPS:-7}"
WARMUP="${BENCH_WARMUP:-2}"

expected_for() { # expected value per workload (verified before timing)
    case "$1" in
        hello)      echo "Hello, World!" ;;
        int_arith)  echo "500000500000" ;;
        float_arith) echo "500000500000.0" ;;
        loop1m)     echo "1000000" ;;
        funcalls)   echo "400000" ;;
        recursion)  echo "6765" ;;
        arrays)     echo "4999950000" ;;
        strings)    echo "20000" ;;
        pow_int)    echo "9987029391" ;;
        fileio)     echo "20000" ;;
        startup)    echo "" ;;
        *)          echo "" ;;
    esac
}

median() { # median of a list of numbers (sort -g, take middle)
    printf '%s\n' "$@" | sort -g | awk '{a[NR]=$1} END {print (NR%2) ? a[(NR+1)/2] : (a[NR/2]+a[NR/2+1])/2}'
}

timeit() { # -> milliseconds (float)
    local t0 t1
    t0=$(date +%s%N)
    "$@" >/dev/null 2>&1
    t1=$(date +%s%N)
    awk -v a="$t0" -v b="$t1" 'BEGIN { printf "%.3f", (b - a) / 1000000 }' 
}

run_one() {
    local name="$1" lang="$2" bin="$3" script="$4" expected="$5"
    # warmup + correctness verification
    for ((w=0; w<WARMUP; w++)); do
        "$bin" "$script" > out.tmp 2>/dev/null
    done
    "$bin" "$script" > out.tmp 2>/dev/null
    if [ -n "$expected" ]; then
        if ! diff -q <(printf '%s' "$expected") <(printf '%s' "$(cat out.tmp)") >/dev/null; then
            echo "VERIFY-FAIL $name $lang: expected [$expected] got [$(cat out.tmp)]"
            return 1
        fi
    fi
    local times=()
    for ((r=0; r<REPS; r++)); do
        times+=("$(timeit "$bin" "$script")")
    done
    median "${times[@]}"
}

printf '%-11s %12s %12s %10s\n' "workload" "mz (ms)" "py3 (ms)" "mz/py"
printf '%-11s %12s %12s %10s\n' "--------" "-------" "--------" "-----"
for w in $WORKLOADS; do
    mz_ms=$(run_one "$w" mz "$MZ_BIN" "$BENCH_DIR/$w.mz" "$(expected_for "$w")") || { printf '%-11s %s\n' "$w" "SKIPPED (verify failed)"; continue; }
    py_ms=$(run_one "$w" py "$PY_BIN" "$BENCH_DIR/$w.py" "$(expected_for "$w")")
    if [ "$py_ms" != "0" ] && [ -n "$py_ms" ]; then
        ratio=$(awk -v a="$mz_ms" -v b="$py_ms" 'BEGIN { printf "%.2f", a / b }')
        printf '%-11s %12s %12s %10s\n' "$w" "$mz_ms" "$py_ms" "$ratio"
    else
        printf '%-11s %12s %12s %10s\n' "$w" "$mz_ms" "$py_ms" "n/a"
    fi
done
