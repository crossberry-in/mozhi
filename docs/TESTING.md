# Testing in Mozhi (v3.0)

## Native assertions

Assertions are built into the interpreter — no import needed. On failure
they abort the running script with a runtime error; `mozhi test` reports
the file as FAILED.

```mozhi
assert(cond[, message])
assert_eq(actual, expected[, message])
assert_ne(a, b[, message])
assert_null(value[, message])
```

`assert_eq` compares ints, floats (cross-type numeric equality), strings,
booleans and null; failure messages include both values.

## Writing tests

Test files end with `.test.mz`. Put them in `tests/`:

```mozhi
# tests/math.test.mz
import math
assert_eq(math.sqrt(16), 4, "sqrt")
assert_eq(math.round(3.14159, 2), 3.14, "round")
```

## Running

```bash
mozhi test              # runs every tests/*.test.mz
mozhi test tests/db.test.mz   # one file
```

Output:

```
Running 4 test file(s) from tests
  tests/fs_sandbox.test.mz                 PASS
  tests/json.test.mz                       PASS
  tests/map.test.mz                        PASS
  tests/math.test.mz                       PASS

4 passed, 0 failed
```

Exit code is 0 when everything passes, 1 otherwise — suitable for CI.

## HTTP integration tests

`tests/integration_test.sh` starts the example app on a scratch port and
exercises routing, JSON APIs, template escaping, SQL-injection resistance,
static-file traversal guards, 404/413 handling, and security headers with
curl. Run it from the repo root:

```bash
bash tests/integration_test.sh
```

## Test guidance

- Tests run in a fresh interpreter per file, in sorted filename order.
- The fs module's sandbox root is the process working directory; tests that
  write files should clean up with `fs.remove`.
- Paths that escape the sandbox raise runtime errors by design — cover them
  in shell-level integration tests where a nonzero exit is the assertion.
