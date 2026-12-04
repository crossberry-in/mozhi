/*
 * mz-eval-parity.test.mjs — the site's in-browser evaluator must produce
 * the same output as the real Mozhi interpreter for every example the
 * site teaches. Two layers:
 *
 *  1. Fixed expectations, verified by hand against interpreter/build/mozhi
 *     (3.11.0) on this machine.
 *  2. A live cross-check: when the interpreter binary exists, every case
 *     is executed by the real CLI and compared against the evaluator.
 */
import { test } from "node:test";
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { existsSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const siteRoot = join(here, "..");
const { runMozhi } = await import(join(siteRoot, "lib", "mz-eval.ts"));
const interpreter = join(siteRoot, "..", "interpreter", "build", "mozhi");
const hasInterpreter = existsSync(interpreter);

// [name, source, expected stdout lines]
const cases = [
  [
    "hello",
    'echo("Hello, world!")\necho("Hello, Mozhi!")',
    ["Hello, world!", "Hello, Mozhi!"],
  ],
  [
    "variables",
    "let x = 10\nconst y = 3\nx += 5\necho(x + y)\necho(x)\necho(y)",
    ["18", "15", "3"],
  ],
  [
    "arithmetic",
    "echo(7 / 2)\necho(7.0 / 2)\necho(7 % 3)\necho(-17 % 5)\necho(2 ** 10)\necho(-2 ** 2)\necho(2 ** 3 ** 2)",
    ["3", "3.5", "1", "-2", "1024", "4", "64"],
  ],
  [
    "int64-exact",
    "echo(9007199254740992 + 1)\necho(2 ** 62)\necho(2 ** 63)",
    ["9007199254740993", "4611686018427387904", "9.22337e+18"],
  ],
  [
    "strings",
    'let s = "Hello World"\necho(s.upper())\necho(s.lower())\necho(s.contains("World"))\necho(s.replace("World", "Mozhi"))\necho("a,b,c".split(","))\necho(s.slice(0, 5))\necho(s.index("World"))\necho("ab".index("z"))\necho(s.len())\necho(s + "!")\necho("line1\\nline2")',
    [
      "HELLO WORLD",
      "hello world",
      "true",
      "Hello Mozhi",
      "[a, b, c]",
      "Hello",
      "6",
      "-1",
      "11",
      "Hello World!",
      "line1",
      "line2",
    ],
  ],
  [
    "arrays",
    "let a = [1, 2, 3]\necho(a[0])\necho(a)\na[1] = 20\necho(a)\npush(a, 4)\necho(a)\necho(pop(a))\necho(len(a))\necho(a.len())",
    ["1", "[1, 2, 3]", "[1, 20, 3]", "[1, 20, 3, 4]", "4", "3", "3"],
  ],
  [
    "maps",
    'let m = {"k": 1, "z": 2}\necho(m["k"])\necho(m.k)\nm.w = 5\necho(m)\nfor k in m {\n    echo(k)\n}\necho(m["missing"])\necho(m.len())',
    ["1", "1", "{k: 1, z: 2, w: 5}", "k", "z", "w", "null", "3"],
  ],
  [
    "loops",
    "for i = 0; i < 3; i += 1 {\n    echo(i)\n}\nlet i = 0\nwhile i < 5 {\n    if i == 1 { i += 1; continue }\n    if i == 4 { break }\n    echo(i)\n    i += 1\n}\nfor v in [10, 20] {\n    echo(v)\n}",
    ["0", "1", "2", "0", "2", "3", "10", "20"],
  ],
  [
    "conditionals",
    'let grade = 85\nif grade >= 90 {\n    echo("A")\n} else if grade >= 80 {\n    echo("B")\n} else if grade >= 70 {\n    echo("C")\n} else {\n    echo("F")\n}\necho(not true and false)\necho(not (1 == 2))\necho(1 == 1.0 and true)',
    ["B", "false", "true", "true"],
  ],
  [
    "functions",
    'fn add(a, b) {\n    return a + b\n}\necho(add(20, 22))\nfn greet(name, greeting="Hello") {\n    return greeting + ", " + name + "!"\n}\necho(greet("Mozhi"))\necho(greet("Mozhi", "Hi"))\nfn early(n) {\n    if n > 0 {\n        return "pos"\n    }\n    return "neg"\n}\necho(early(5))\necho(early(-1))',
    ["42", "Hello, Mozhi!", "Hi, Mozhi!", "pos", "neg"],
  ],
  [
    "print-echo",
    'echo(1, 2)\necho()\necho(true)\necho(null)\nprint("via print")',
    ["1 2", "", "true", "null", "via print"],
  ],
  [
    "conversions",
    'echo(char(65))\necho(ord("A"))\necho(int("42"))\necho(float("3.5"))\necho(string(99))\necho(int(3.9))\necho(typeof(1) + "," + typeof(1.5) + "," + typeof("s") + "," + typeof(true) + "," + typeof(null))',
    ["A", "65", "42", "3.5", "99", "3", "int,float,string,boolean,null"],
  ],
  [
    "math-builtins",
    'echo(round(3.5))\necho(round(-3.5))\necho(floor(3.9))\necho(ceil(3.1))\necho(floor(-3.5))\necho(abs(-5))\necho(sqrt(16))\necho(pow(2, 8))\necho(min(3, 1, 2))\necho(max(3, 1, 2))\necho(clamp(15, 0, 10))\necho(sin(0))\necho(join(["a", "b"], "-"))\necho(index("hello", "llo"))\necho(slice("handbag", 0, 4))',
    [
      "4",
      "-4",
      "3",
      "4",
      "-4",
      "5",
      "4.0",
      "256.0",
      "1",
      "3",
      "10",
      "0.0",
      "a-b",
      "2",
      "hand",
    ],
  ],
  [
    "math-module",
    "import math\necho(math.pi)\necho(math.e)\necho(math.tau)\necho(math.sqrt(2))\necho(math.pow(3, 3))\necho(math.abs(-7))\necho(math.floor(3.7))\necho(math.ceil(3.1))\necho(math.round(3.14159, 2))\necho(math.round(3.7))\necho(math.round(-3.5))\necho(math.sum([1, 2, 3]))\necho(math.average([2, 4, 6]))\necho(math.min([4, 2, 9]))\necho(math.max([4, 2, 9]))\necho(math.max(4, 9, 2))\necho(math.safe_div(10, 0))\necho(math.safe_div(10, 4))",
    [
      "3.14159",
      "2.71828",
      "6.28319",
      "1.41421",
      "27.0",
      "7",
      "3",
      "4",
      "3.14",
      "4",
      "-4",
      "6",
      "4.0",
      "2",
      "9",
      "9",
      "null",
      "2.5",
    ],
  ],
  [
    "float-display",
    "echo(3.5)\necho(1.0)\necho(5.0)\necho(0.1 + 0.2)\necho(0.000001)\necho(3.14159265358979)\necho(123456789.0)\necho(1000000.0)\necho(1 / 3.0)",
    [
      "3.5",
      "1.0",
      "5.0",
      "0.3",
      "1e-06",
      "3.14159",
      "123456789.0",
      "1000000.0",
      "0.333333",
    ],
  ],
  ["errors-division", "echo(1 / 0)", null, "RUNTIME002"],
  ["errors-undefined", "echo(nothing_here)", null, "NAME001"],
  ["errors-index", "echo([1, 2, 3][10])", null, "RUNTIME003"],
  ["errors-syntax", "let x = ", null, "PARSE005"],
  [
    // A missing file fails on the real CLI with IMPORT001 before any frontend
    // work; the browser evaluator reports MZFR001 (no frontends in a tab).
    "errors-foreign-import",
    'import python "modules/math.py" as math',
    null,
    "MZFR001",
    "IMPORT001",
  ],
];

function normalize(lines) {
  // split entries that contain newlines (echo of a multi-line string),
  // strip trailing whitespace and trailing empty lines
  const out = lines.flatMap((l) => l.replace(/\s+$/, "").split("\n"));
  while (out.length && out[out.length - 1] === "") out.pop();
  return out;
}

function runReal(src) {
  const dir = mkdtempSync(join(tmpdir(), "mz-parity-"));
  try {
    const file = join(dir, "case.mz");
    writeFileSync(file, src);
    const stdout = execFileSync(interpreter, [file], {
      encoding: "utf8",
      timeout: 20000,
    });
    return { out: normalize(stdout.split("\n")), code: null };
  } catch (err) {
    const text = `${err.stdout ?? ""}${err.stderr ?? ""}`;
    const m = text.match(/error\[(\w+)\]/);
    return { out: null, code: m ? m[1] : "UNKNOWN" };
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}

for (const [name, src, expected, errCode, realErrCode] of cases) {
  test(`evaluator parity: ${name}`, () => {
    const r = runMozhi(src);
    if (errCode) {
      assert.ok(r.error, `${name}: expected an error, got none`);
      assert.equal(r.error.code, errCode);
      if (hasInterpreter) {
        const real = runReal(src);
        assert.equal(real.code, realErrCode ?? errCode);
      }
      return;
    }
    assert.deepEqual(normalize(r.output), expected, `${name}: output mismatch`);
    assert.equal(r.error, null);
    if (hasInterpreter) {
      const real = runReal(src);
      assert.ok(real.out !== null, `${name}: real CLI failed`);
      assert.deepEqual(real.out, expected, `${name}: real CLI output mismatch`);
    }
  });
}

test("evaluator parity: site examples all run cleanly", async () => {
  // Import the site's published example set and execute every one.
  const { playgroundExamples } = await import(
    join(siteRoot, "lib", "content.ts")
  );
  for (const ex of playgroundExamples) {
    const r = runMozhi(ex.code);
    assert.equal(
      r.error?.code ?? null,
      ex.browserError ?? null,
      `${ex.id}: ${r.error ? `${r.error.code} ${r.error.reason}` : "no error"}`,
    );
    if (!ex.browserError && ex.output) {
      assert.deepEqual(
        normalize(r.output),
        normalize(ex.output.split("\n")),
        ex.id,
      );
    }
  }
});

test("evaluator limits: infinite loop is stopped", () => {
  const r = runMozhi("let i = 0\nwhile true {\n    i += 1\n}", {
    maxSteps: 50000,
  });
  assert.ok(r.error, "expected the step limit to fire");
});

test("evaluator limits: output flood is capped", () => {
  const r = runMozhi('while true {\n    echo("x")\n}', {
    maxOutput: 50,
    maxSteps: 100000,
  });
  assert.ok(r.output.length <= 50);
  assert.ok(r.error, "expected the output limit to fire");
});
