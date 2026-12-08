#!/usr/bin/env bash
# ============================================================
# error_engine_test.sh — Universal Error Intelligence Engine
# end-to-end tests: unified registry, smart formatter, error IDs,
# JSON additions (errorId/unifiedCode), error history (--last,
# --history, --json, --clear, --code), explain, check, doctor,
# fix preview/apply safety, fuel (RT002), unicode positions and
# MZX/import compatibility of the diagnostics pipeline.
# ============================================================
set -u
cd "$(dirname "$0")"
BIN="$(cd ../interpreter/build && pwd)/mozhi"
PASS=0
FAIL=0
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

# isolated history store for every test
export MOZHI_ERROR_LOG="$TMP/errors.jsonl"
export MOZHI_NO_AI=1

check() { # name, condition-result (0/1)
    if [ "$2" -eq 0 ]; then PASS=$((PASS+1)); echo "  errors: $1"
    else FAIL=$((FAIL+1)); echo "  errors: FAIL — $1"; fi
}

# --- fixture: illegal '^' (SRC002 family) ---
printf 'echo(string(5 ^ 3))\n' > "$TMP/bad1.mz"
# --- fixture: fuel loop (RT002) ---
printf 'let x = 0\nwhile (true) {\n  x = x + 1\n}\n' > "$TMP/fuel.mz"
# --- fixture: type mismatch (TYP001 family) ---
printf 'print(1 + "a")\n' > "$TMP/typ.mz" 2>/dev/null || true

# --- 1. registry: every unified code is explainable ---
for code in SRC001 SRC002 TYP001 IMP001 BLD001 RT001 RT002 MEM001 ABI001 IO001 USG001; do
    OUT="$("$BIN" --no-color explain "$code" 2>&1)"
    check "explain $code prints Cause" "$(echo "$OUT" | grep -qc '^Cause:'; echo $?)"
    check "explain $code prints Suggestion" "$(echo "$OUT" | grep -qc '^Suggestion:'; echo $?)"
done

# --- 2. explain legacy code maps to unified family ---
OUT="$("$BIN" --no-color explain LEX001 2>&1)"
check "explain LEX001 maps to SRC002" "$(echo "$OUT" | grep -qc 'maps to the SRC002 family'; echo $?)"

# --- 3. explain unknown code: did-you-mean + USG001 ---
OUT="$("$BIN" --no-color explain RT00X 2>&1)"; RC=$?
check "unknown code exits 1" "$([ $RC -eq 1 ]; echo $?)"
check "unknown code suggests RT001" "$(echo "$OUT" | grep -qE "did you mean 'RT001|RT002"; echo $?)"

# --- 4. fuel: RT002 with the documented layout ---
OUT="$("$BIN" --no-color --fuel 100 run "$TMP/fuel.mz" 2>&1)"; RC=$?
check "fuel exhaustion exits 1" "$([ $RC -eq 1 ]; echo $?)"
check "RT002 emitted" "$(echo "$OUT" | grep -qc 'error\[RT002\]'; echo $?)"
check "RT002 names the limit" "$(echo "$OUT" | grep -qc 'fuel limit of 100 steps'; echo $?)"
check "RT002 suggests --fuel" "$(echo "$OUT" | grep -qc 'increase the fuel limit'; echo $?)"
check "no duplicate wrapper diagnostic" "$(echo "$OUT" | grep -qc 'RUNTIME009'; [ $? -eq 1 ]; echo $?)"

# --- 5. fuel via MOZHI_FUEL env ---
OUT="$(MOZHI_FUEL=50 "$BIN" --no-color run "$TMP/fuel.mz" 2>&1)"
check "MOZHI_FUEL env works (50 steps)" "$(echo "$OUT" | grep -qc 'fuel limit of 50 steps'; echo $?)"

# --- 6. unlimited default: loop still finishes (regression) ---
printf 'let s = 0\nlet i = 0\nwhile (i < 100000) {\n  s = s + i\n  i = i + 1\n}\nprint(s)\n' > "$TMP/loop.mz"
"$BIN" run "$TMP/loop.mz" >/dev/null 2>&1
check "unlimited fuel: big loop completes" "$([ $? -eq 0 ]; echo $?)"

# --- 7. JSON run output carries errorId + unifiedCode (additive v1) ---
OUT="$("$BIN" --json --fuel 100 run "$TMP/fuel.mz" 2>&1 >/dev/null)"
echo "$OUT" | python3 -c "
import json,sys
d = json.load(sys.stdin)
assert d['schema'] == 'mozhi.diagnostics.v1', 'schema unchanged'
rt = [x for x in d['diagnostics'] if x['code'] == 'RT002']
assert rt, 'RT002 present'
assert rt[0].get('unifiedCode') == 'RT002', 'unifiedCode'
assert rt[0].get('errorId', '').startswith('#'), 'errorId'
assert 'documentation' in rt[0], 'docs url'
" 2>/dev/null
check "JSON: errorId + unifiedCode + v1 schema" "$?"

# --- 8. history: run records the error ---
"$BIN" --fuel 100 run "$TMP/fuel.mz" >/dev/null 2>&1
OUT="$("$BIN" --no-color errors --history 2>&1)"
check "history contains RT002 record" "$(echo "$OUT" | grep -qc 'RT002'; echo $?)"

# --- 9. errors --last: smart format shape ---
OUT="$("$BIN" --no-color errors --last 2>&1)"
check "errors --last: [ERROR] header" "$(echo "$OUT" | grep -qc '^\[ERROR\]'; echo $?)"
check "errors --last: File line" "$(echo "$OUT" | grep -qc '^File: '; echo $?)"
check "errors --last: Line line" "$(echo "$OUT" | grep -qc '^Line: '; echo $?)"
check "errors --last: Column line" "$(echo "$OUT" | grep -qc '^Column: '; echo $?)"
check "errors --last: Cause section" "$(echo "$OUT" | grep -qc '^Cause:'; echo $?)"
check "errors --last: Suggestion section" "$(echo "$OUT" | grep -qc '^Suggestion:'; echo $?)"
check "errors --last: Error ID" "$(echo "$OUT" | grep -qE '^Error ID: #[0-9]{6}'; echo $?)"

# --- 10. errors --code filter + --json ---
OUT="$("$BIN" --json errors --code RT002 2>/dev/null)"
echo "$OUT" | python3 -c "
import json,sys
d = json.load(sys.stdin)
assert len(d) >= 1, 'filtered records'
assert all(r['code'] == 'RT002' or r['unifiedCode'] == 'RT002' for r in d), 'filter'
" 2>/dev/null
check "errors --code RT002 --json filter" "$?"

# --- 11. errors --clear ---
"$BIN" errors --clear >/dev/null 2>&1
N="$("$BIN" --json errors 2>/dev/null | python3 -c "import json,sys; print(len(json.load(sys.stdin)))" 2>/dev/null)"
check "errors --clear empties the store" "$([ "$N" = "0" ]; echo $?)"

# --- 12. history disabled mode ---
OUT="$(MOZHI_NO_ERROR_HISTORY=1 "$BIN" run "$TMP/bad1.mz" >/dev/null 2>&1; "$BIN" --no-color errors --history 2>&1)"
check "clean run leaves nothing to show after clear" "$(echo "$OUT" | grep -qc 'no recorded errors'; echo $?)"
OUT="$(MOZHI_NO_ERROR_HISTORY=1 "$BIN" --no-color errors --history 2>&1)"
check "MOZHI_NO_ERROR_HISTORY disables store" "$(echo "$OUT" | grep -qc 'disabled'; echo $?)"

# --- 13. check: exit codes + analysis ---
OUT="$("$BIN" --no-color check "$TMP/bad1.mz" 2>&1)"; RC=$?
check "check exits 1 on parse error" "$([ $RC -eq 1 ]; echo $?)"
check "check prints analysis root cause" "$(echo "$OUT" | grep -qc 'root cause:'; echo $?)"
check "check prints dependency chain" "$(echo "$OUT" | grep -qc 'chain:'; echo $?)"
printf 'echo("ok")\n' > "$TMP/good.mz"
"$BIN" --no-color check "$TMP/good.mz" >/dev/null 2>&1
check "check exits 0 on clean file" "$([ $? -eq 0 ]; echo $?)"

# --- 14. unicode source positions ---
printf 'let s = "héllo wörld"\nprint(s[20])\n' > "$TMP/uni.mz"
OUT="$("$BIN" --json run "$TMP/uni.mz" 2>&1 >/dev/null)"
echo "$OUT" | python3 -c "
import json,sys
d = json.load(sys.stdin)
assert d['diagnostics'], 'diag for out-of-range index'
x = d['diagnostics'][0]
assert x['line'] == 2, 'line is 1-based'
" 2>/dev/null
check "unicode file: 1-based line in JSON" "$?"

# --- 15. fix: preview never modifies; apply does; re-check improves ---
cp "$TMP/bad1.mz" "$TMP/fix.mz"
BEFORE=$(md5sum "$TMP/fix.mz" | cut -d' ' -f1)
"$BIN" --no-color fix "$TMP/fix.mz" >/dev/null 2>&1
AFTER=$(md5sum "$TMP/fix.mz" | cut -d' ' -f1)
check "fix default (preview) does NOT modify" "$([ "$BEFORE" = "$AFTER" ]; echo $?)"
"$BIN" --no-color fix "$TMP/fix.mz" --preview >/dev/null 2>&1
AFTER2=$(md5sum "$TMP/fix.mz" | cut -d' ' -f1)
check "fix --preview does NOT modify" "$([ "$BEFORE" = "$AFTER2" ]; echo $?)"
OUT="$("$BIN" --no-color fix "$TMP/fix.mz" --apply 2>&1)"
check "fix --apply reports applied count" "$(echo "$OUT" | grep -qc 'applied 1 fix'; echo $?)"
grep -q '\*\*' "$TMP/fix.mz"
check "fix --apply rewrote ^ to **" "$([ $? -eq 0 ]; echo $?)"

# --- 16. fix --json candidates ---
OUT="$("$BIN" --json fix "$TMP/bad1.mz" 2>/dev/null)"
echo "$OUT" | python3 -c "
import json,sys
d = json.load(sys.stdin)
assert d['file'].endswith('bad1.mz')
assert len(d['candidates']) == 1
c = d['candidates'][0]
assert c['old'] == '^' and c['new'] == '**', c
assert c['code'] == 'LEX001'
" 2>/dev/null
check "fix --json candidate shape" "$?"

# --- 17. doctor: checks list + registry integrity ---
OUT="$("$BIN" --no-color doctor 2>&1)"
check "doctor prints version" "$(echo "$OUT" | grep -qc '\[ok\] *version'; echo $?)"
check "doctor: registry integrity ok" "$(echo "$OUT" | grep -q 'registered codes.*mapped to unified families'; echo $?)"
OUT="$("$BIN" --json doctor 2>/dev/null)"
echo "$OUT" | python3 -c "
import json,sys
d = json.load(sys.stdin)
labels = [c['check'] for c in d['checks']]
assert 'error-registry' in labels, labels
assert 'error-history' in labels
" 2>/dev/null
check "doctor --json structure" "$?"

# --- 18. build pipeline: BLD001/IMP001 wiring ---
mkdir -p "$TMP/bld"
printf 'print("single")\n' > "$TMP/bld/main.mz"
(cd "$TMP/bld" && "$BIN" build >/dev/null 2>&1)
check "single-file build still works" "$([ $? -eq 0 ]; echo $?)"
mkdir -p "$TMP/bld2"
(cd "$TMP/bld2" && "$BIN" --no-color build 2>&1); RC=$?
OUT="$(cd "$TMP/bld2" && "$BIN" --no-color build 2>&1)"
check "missing entry -> BLD001" "$(echo "$OUT" | grep -qc 'BLD001'; echo $?)"
check "missing entry -> exit 1" "$([ $RC -eq 1 ]; echo $?)"

# --- 19. no-color vs color modes both render ---
OUT="$("$BIN" --no-color run "$TMP/bad1.mz" 2>&1)"
check "no-color output has no ANSI escapes" "$(echo "$OUT" | grep -qP '\x1b\['; [ $? -eq 1 ]; echo $?)"
OUT="$("$BIN" --color run "$TMP/bad1.mz" 2>&1)"
check "color output has ANSI escapes" "$(echo "$OUT" | grep -qP '\x1b\['; echo $?)"

# --- 20. program stdout stays clean on success (regression) ---
STDOUT="$("$BIN" run "$TMP/good.mz" 2>/dev/null)"
check "successful run stdout unchanged" "$([ "$STDOUT" = "ok" ]; echo $?)"

# --- 21. pixel-art error UI background (mz bg, MZ crest) ---
# color mode: ANSI truecolor background cells present, 12 crest rows
OUT="$("$BIN" --color bg 2>&1)"
check "bg: truecolor crest in --color" "$(echo "$OUT" | grep -qP '\x1b\[48;2;'; echo $?)"
check "bg: crest renders 12 rows" "$([ "$(echo "$OUT" | wc -l)" -ge 12 ]; echo $?)"
# plain mode: ASCII art, zero escape sequences
OUT="$("$BIN" --no-color bg 2>&1)"
check "bg plain: no ANSI escapes" "$(echo "$OUT" | grep -qP '\x1b\['; [ $? -eq 1 ]; echo $?)"
check "bg plain: MZ letters visible" "$(echo "$OUT" | grep -q '@'; echo $?)"
# every crest row is exactly 42 logical pixels wide (plain mode)
check "bg plain: uniform 42-char rows" "$([ "$(echo "$OUT" | sed -n '1,12p' | awk '{print length($0)}' | sort -u | wc -l)" -eq 1 ] && [ "$(echo "$OUT" | sed -n '1p' | awk '{print length($0)}')" -eq 42 ]; echo $?)"
# JSON descriptor
OUT="$("$BIN" --json bg 2>/dev/null)"
check "bg --json descriptor type" "$(echo "$OUT" | grep -q '"type": "mz-bg"'; echo $?)"
check "bg --json schema field" "$(echo "$OUT" | grep -q 'mozhi.pixel-art.v1'; echo $?)"
# MOZHI_BG=0 turns the crest off everywhere
OUT="$(MOZHI_BG=0 "$BIN" --no-color doctor 2>&1)"
check "doctor: MOZHI_BG=0 disables crest" "$(if echo "$OUT" | grep -q '@'; then echo 1; else echo 0; fi)"
# doctor shows the crest by default (plain ASCII, greps above stay intact)
OUT="$("$BIN" --no-color doctor 2>&1)"
check "doctor: ascii crest shown" "$(echo "$OUT" | grep -q '@'; echo $?)"
OUT="$("$BIN" --json doctor 2>/dev/null)"
check "doctor --json has no crest" "$(if echo "$OUT" | grep -q '@@@'; then echo 1; else echo 0; fi)"
# opt-in crest for error views (MOZHI_BG=1), never in JSON mode
OUT="$(MOZHI_BG=1 "$BIN" --color explain RT002 2>&1)"
check "explain: MOZHI_BG=1 opt-in crest" "$(echo "$OUT" | grep -qP '\x1b\[48;2;'; echo $?)"
OUT="$("$BIN" --no-color explain RT002 2>&1)"
check "compat: explain default has no crest" "$(if echo "$OUT" | grep -q '@'; then echo 1; else echo 0; fi)"
OUT="$(MOZHI_BG=1 "$BIN" --no-color errors --last 2>&1)"
check "errors: MOZHI_BG=1 opt-in crest" "$(echo "$OUT" | grep -q '@'; echo $?)"
# crest helper API sanity through the registry command surface
OUT="$("$BIN" --no-color bg 2>&1)"
check "bg: footer mentions MOZHI_BG=0" "$(echo "$OUT" | grep -q 'MOZHI_BG=0'; echo $?)"

echo ""
echo "error_engine_test: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
