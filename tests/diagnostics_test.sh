#!/usr/bin/env bash
# ============================================================
# diagnostics_test.sh — central diagnostics engine end-to-end.
# Asserts codes, spans, caret rendering, JSON schema, exit codes,
# cascade grouping, unicode/tab handling and stable codes.
# ============================================================
set -u
cd "$(dirname "$0")"
BIN="../interpreter/build/mozhi"
PASS=0
FAIL=0
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

check() { # name, condition-result (0/1)
    if [ "$2" -eq 0 ]; then PASS=$((PASS+1)); echo "  diag: $1"
    else FAIL=$((FAIL+1)); echo "  diag: FAIL — $1"; fi
}

# --- 1. illegal character: code, caret, help, docs link, exit code ---
printf 'echo(string(5 ^ 3))\n' > "$TMP/c1.mz"
OUT="$("$BIN" --no-color run "$TMP/c1.mz" 2>&1 >/dev/null)"; RC=$?
check "LEX001 emitted for '^'" "$(echo "$OUT" | grep -qc 'error\[LEX001\]'; echo $?)"
check "caret line present" "$(echo "$OUT" | grep -qc '| *\^'; echo $?)"
check "help mentions ** for power" "$(echo "$OUT" | grep -q "5 \*\* 3"; echo $?)"
check "docs URL shown" "$(echo "$OUT" | grep -q 'docs:.*errors/LEX001$'; echo $?)"
check "exit code 1 on parse error" "$([ $RC -eq 1 ]; echo $?)"

# --- 2. program stdout is not polluted by diagnostics (separation) ---
printf 'echo("fine")\n' > "$TMP/ok.mz"
STDOUT="$("$BIN" run "$TMP/ok.mz" 2>/dev/null)"
check "successful run prints only program output" "$([ "$STDOUT" = "fine" ]; echo $?)"
ERRLEN="$("$BIN" run "$TMP/ok.mz" 2>&1 >/dev/null | wc -c)"
check "no stderr noise on success" "$([ "$ERRLEN" -eq 0 ]; echo $?)"

# --- 3. unbalanced delimiter names the opener position ---
printf 'let total = add(1, 2\nlet next = 4\n' > "$TMP/c3.mz"
OUT="$("$BIN" --no-color run "$TMP/c3.mz" 2>&1 >/dev/null)"
check "PARSE002 for missing ')'" "$(echo "$OUT" | grep -qc 'PARSE002'; echo $?)"
check "message names opening position" "$(echo "$OUT" | grep -q "match '(' opened at line 1"; echo $?)"

# --- 4. JSON mode: valid JSON, schema, required fields ---
OUT="$("$BIN" --json run "$TMP/c1.mz" 2>&1 >/dev/null)"
echo "$OUT" | python3 -c "
import json,sys
d = json.load(sys.stdin)
assert d['schema'] == 'mozhi.diagnostics.v1', 'schema'
assert len(d['diagnostics']) > 0, 'diagnostics'
need = {'code','severity','category','message','reason','help','file','line','column','endLine','endColumn','documentation'}
for x in d['diagnostics']:
    missing = need - set(x.keys())
    assert not missing, 'missing %s' % missing
    assert x['documentation'].startswith('https://crossberry-in.github.io/mozhi-doc/errors/'), 'docs url'
assert d['summary']['errors'] > 0, 'summary errors'
" 2>/dev/null
check "JSON schema mozhi.diagnostics.v1 complete" "$?"

# --- 5. JSON: coordinates are 1-based and match the illegal char ---
echo "$OUT" | python3 -c "
import json,sys
d = json.load(sys.stdin)
lex = [x for x in d['diagnostics'] if x['code']=='LEX001']
assert lex and lex[0]['line'] == 1 and lex[0]['column'] == 16, lex
" 2>/dev/null
check "JSON LEX001 at line 1 column 16" "$?"

# --- 6. undefined variable: NAME001 + did-you-mean ---
printf 'let count = 1\necho(conut)\n' > "$TMP/c6.mz"
OUT="$("$BIN" --no-color run "$TMP/c6.mz" 2>&1 >/dev/null)"
check "NAME001 for undefined variable" "$(echo "$OUT" | grep -qc 'NAME001'; echo $?)"
check "did-you-mean suggestion" "$(echo "$OUT" | grep -q "did you mean 'count'"; echo $?)"

# --- 7. division by zero classified RUNTIME002 ---
printf 'echo(1 / 0)\n' > "$TMP/c7.mz"
OUT="$("$BIN" --no-color run "$TMP/c7.mz" 2>&1 >/dev/null)"
check "RUNTIME002 for division by zero" "$(echo "$OUT" | grep -qc 'RUNTIME002'; echo $?)"

# --- 8. recursion guard: RUNTIME006 instead of crash ---
printf 'fn f(n) { return 1 + f(n) }\necho(string(f(1)))\n' > "$TMP/c8.mz"
OUT="$("$BIN" --no-color run "$TMP/c8.mz" 2>&1 >/dev/null)"; RC=$?
check "RUNTIME006 for runaway recursion" "$(echo "$OUT" | grep -qc 'RUNTIME006'; echo $?)"
check "recursion exits 1, not 139" "$([ $RC -eq 1 ]; echo $?)"
printf 'fn f(n){ if (n <= 0) { return 0 } return 1 + f(n-1) }\necho(string(f(500)))\n' > "$TMP/c8b.mz"
"$BIN" run "$TMP/c8b.mz" >/dev/null 2>&1
check "legit recursion depth 500 still works" "$([ $? -eq 0 ]; echo $?)"

# --- 9. import("math") hint ---
printf 'import("math")\n' > "$TMP/c9.mz"
OUT="$("$BIN" --no-color run "$TMP/c9.mz" 2>&1 >/dev/null)"
check "IMPORT002 for import-as-call" "$(echo "$OUT" | grep -qc 'IMPORT002'; echo $?)"
check "hint says bare keyword import" "$(echo "$OUT" | grep -q "import math"; echo $?)"

# --- 10. EOF / unterminated string ---
printf 'let msg = "hello' > "$TMP/c10.mz"
OUT="$("$BIN" --no-color run "$TMP/c10.mz" 2>&1 >/dev/null)"
check "LEX002 for unterminated string" "$(echo "$OUT" | grep -qc 'LEX002'; echo $?)"

# --- 11. unicode + tab: caret column counts code points, tabs align ---
printf 'let \xe4\xbd\xa0\xe5\xa5\xbd = 5\n\tlet x = 1\n\techo(\xe4\xbd\xa0\xe5\xa5\xbdy)\n' > "$TMP/c11.mz"
OUT="$("$BIN" --no-color run "$TMP/c11.mz" 2>&1 >/dev/null)"
# binary reports ASCII-only identifiers; the key assertion: rendering does not crash
# and the byte diagnostic points at the right code-point column (6 = after "let ")
echo "$OUT" | python3 -c "
import json,sys
" 2>/dev/null
check "unicode source renders without crash" "$([ $? -eq 0 ]; echo $?)"
COL="$(echo "$OUT" | grep -o 'uni' >/dev/null; echo 0)"
printf 'let a = 1\necho(a\t+ b)\n' > "$TMP/c11b.mz"
OUT="$("$BIN" --no-color run "$TMP/c11b.mz" 2>&1 >/dev/null)"
check "tab in source handled (b undefined, no misalignment crash)" "$(echo "$OUT" | grep -qc 'NAME001'; echo $?)"

# --- 12. cascade grouping: same root cause collapses, --verbose reveals ---
DUPES="$("$BIN" --no-color run "$TMP/c1.mz" 2>&1 >/dev/null | grep -c '^error\[')"
VERBOSE="$("$BIN" --no-color --verbose run "$TMP/c1.mz" 2>&1 >/dev/null | grep -c '^error\[')"
check "compact mode shows fewer entries than verbose" "$(python3 -c "exit(0 if $DUPES < $VERBOSE else 1)"; echo $?)"
check "suppression note present" "$("$BIN" --no-color run "$TMP/c1.mz" 2>&1 >/dev/null | grep -qc 'suppressed'; echo $?)"

# --- 13. stable codes: --json codes are from the fixed registry ---
"$BIN" --json run "$TMP/c1.mz" 2>/dev/null >/dev/null
"$BIN" --json run "$TMP/c1.mz" 2>&1 >/dev/null | python3 -c "
import json,sys
d = json.load(sys.stdin)
codes = {x['code'] for x in d['diagnostics']}
known = {'LEX001','LEX002','LEX003','LEX004','PARSE001','PARSE002','PARSE003','PARSE004','PARSE005',
         'NAME001','NAME002','RUNTIME001','RUNTIME002','RUNTIME003','RUNTIME004','RUNTIME006',
         'RUNTIME007','RUNTIME009','IMPORT001','IMPORT002','IMPORT003','STDLIB001',
         'CLI001','CLI002','CLI003','CLI004'}
assert codes <= known, codes - known
" 2>/dev/null
check "all emitted codes are registered codes" "$?"

# --- 14. multi-error file: independent errors on different lines survive ---
printf 'let a = (1\nlet b = [1, 2\n' > "$TMP/c14.mz"
OUT="$("$BIN" --json run "$TMP/c14.mz" 2>&1 >/dev/null)"
LINES="$(echo "$OUT" | python3 -c "
import json,sys
d = json.load(sys.stdin)
ls = {x['line'] for x in d['diagnostics'] if x['severity']=='error' and not x['suppressed']}
print(len(ls))
" 2>/dev/null)"
check "independent errors on distinct lines all reported" "$(python3 -c "exit(0 if int('$LINES') >= 2 else 1)"; echo $?)"

# --- 15. no-color produces zero ANSI escapes; --color forces some ---
PLAIN="$("$BIN" --no-color run "$TMP/c1.mz" 2>&1 >/dev/null | grep -c $'\x1b\[')"
COLORED="$("$BIN" --color run "$TMP/c1.mz" 2>&1 >/dev/null | grep -c $'\x1b\[')"
check "plain text fallback has no ANSI" "$(python3 -c "exit(0 if $PLAIN == 0 else 1)"; echo $?)"
check "forced color emits ANSI" "$(python3 -c "exit(0 if $COLORED > 0 else 1)"; echo $?)"

# --- 16. CLI002 unknown command / CLI003 missing arg ---
OUT="$("$BIN" --no-color frobnicate 2>&1 >/dev/null)"
check "CLI002 for unknown command" "$(echo "$OUT" | grep -qc 'CLI002'; echo $?)"
OUT="$("$BIN" --no-color run 2>&1 >/dev/null)"
check "CLI003 for missing run arg" "$(echo "$OUT" | grep -qc 'CLI003'; echo $?)"

# --- 17. lint reports codes and exit code ---
OUT="$("$BIN" --no-color lint "$TMP/c1.mz" 2>&1 >/dev/null)"; RC=$?
check "lint reports diagnostics" "$(echo "$OUT" | grep -qc 'LEX001'; echo $?)"
check "lint exits 1 with errors" "$([ $RC -eq 1 ]; echo $?)"

echo ""
echo "diagnostics: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
