export const productStatus = "Proprietary Software – All Rights Reserved.";
export const copyright = "© 2026 Mozhi. All Rights Reserved.";

/* Hero examples (the small window on the landing page). */
export const examples = [
  {
    id: "hello",
    label: "Hello, Mozhi",
    file: "hello.mz",
    description: "A familiar first line. A new place to start.",
    code: '# Your first Mozhi program\necho("Hello, world!")\n\nlet language = "Mozhi"\necho(language)',
    output: "Hello, world!\nMozhi",
    note: "Strings, mutable variables and one-argument output calls in the native scalar profile.",
  },
  {
    id: "functions",
    label: "Make it reusable",
    file: "functions.mz",
    description: "Small functions. Clear intent. Less ceremony.",
    code: "# A little function goes a long way\nfn add(a, b) {\n    return a + b\n}\n\nlet answer = add(20, 22)\necho(answer)",
    output: "42",
    note: "The native scalar profile supports numeric parameters and explicit return values.",
  },
  {
    id: "loops",
    label: "Find your rhythm",
    file: "count.mz",
    description: "Readable control flow that gets out of your way.",
    code: "# One step at a time\nlet count = 1\nwhile (count <= 3) {\n    echo(count)\n    count += 1\n}",
    output: "1\n2\n3",
    note: "Mutable scalars and bounded execution through the native runtime’s existing fuel limits.",
  },
] as const;

export type ExampleCategory =
  | "Start here"
  | "Variables"
  | "Print & output"
  | "Functions"
  | "Control flow"
  | "Strings"
  | "Arrays & maps"
  | "Math"
  | "Import";

/*
 * Playground examples: every one is executed by the real interpreter
 * (3.11.0) when this site is built and by the parity test in
 * scripts/mz-eval-parity.test.mjs. `output` is the real CLI's stdout —
 * the in-browser evaluator reproduces it for every entry without
 * `browserError`.
 */
export const playgroundExamples: {
  id: string;
  label: string;
  file: string;
  category: ExampleCategory;
  description: string;
  code: string;
  output: string;
  browserError?: string;
  note?: string;
}[] = [
  {
    id: "hello",
    label: "Hello, Mozhi",
    file: "hello.mz",
    category: "Start here",
    description: "Two lines. Instant feedback.",
    code: '# Your first Mozhi program\necho("Hello, world!")\n\nlet language = "Mozhi"\necho(language)',
    output: "Hello, world!\nMozhi",
    note: "echo prints values; string variables hold text.",
  },
  {
    id: "fizzbuzz",
    label: "FizzBuzz",
    file: "fizzbuzz.mz",
    category: "Start here",
    description: "The classic, in fifteen lines of plain code.",
    code: 'for n = 1; n <= 15; n += 1 {\n    if n % 15 == 0 {\n        echo("FizzBuzz")\n    } else if n % 3 == 0 {\n        echo("Fizz")\n    } else if n % 5 == 0 {\n        echo("Buzz")\n    } else {\n        echo(n)\n    }\n}',
    output:
      "1\n2\nFizz\n4\nBuzz\nFizz\n7\n8\nFizz\nBuzz\n11\nFizz\n13\n14\nFizzBuzz",
    note: "A C-style for loop, if / else if / else and the % remainder operator working together.",
  },
  {
    id: "variables",
    label: "Variables",
    file: "variables.mz",
    category: "Variables",
    description: "let for values that change, const for ones that don’t.",
    code: 'let name = "Mozhi"\nlet year = 2026\nconst first_release = 2023\n\nyear += 1\n\necho(name)\necho(year)\necho(first_release)\n\nlet width = 8\nlet height = 4.5\necho(width * height)',
    output: "Mozhi\n2027\n2023\n36.0",
    note: "Integers are 64-bit exact; mixing an int with a float gives a float (printed with .0 when whole).",
  },
  {
    id: "types",
    label: "Numbers & types",
    file: "types.mz",
    category: "Variables",
    description: "Every value carries a type you can ask for.",
    code: 'echo(typeof(42))\necho(typeof(4.5))\necho(typeof("hello"))\necho(typeof(true))\necho(typeof(null))\n\necho(int("42"))\necho(float("3.5"))\necho(string(99))\necho(int(3.9))',
    output: "int\nfloat\nstring\nboolean\nnull\n42\n3.5\n99\n3",
    note: "int() truncates toward zero; string() converts any value to text.",
  },
  {
    id: "print",
    label: "Printing values",
    file: "print.mz",
    category: "Print & output",
    description: "echo and print — one idea, two names.",
    code: 'echo("plain text")\necho(42)\necho(3.5)\necho(true)\necho(null)\necho(1, 2, 3)\necho("a" + "b")\n\nlet items = [1, 2, 3]\necho(items)\n\nprint("print works too")',
    output:
      "plain text\n42\n3.5\ntrue\nnull\n1 2 3\nab\n[1, 2, 3]\nprint works too",
    note: "Multiple values print space-separated. Arrays print as [a, b, c] and maps as {k: v}.",
  },
  {
    id: "functions",
    label: "Functions",
    file: "functions.mz",
    category: "Functions",
    description: "fn declares, return answers, defaults fill in.",
    code: 'fn add(a, b) {\n    return a + b\n}\necho(add(20, 22))\n\nfn greet(name, greeting="Hello") {\n    return greeting + ", " + name + "!"\n}\necho(greet("Mozhi"))\necho(greet("Mozhi", "Hi"))\n\nfn sign(n) {\n    if n > 0 {\n        return "positive"\n    } else if n < 0 {\n        return "negative"\n    }\n    return "zero"\n}\necho(sign(5))\necho(sign(-3))\necho(sign(0))',
    output: "42\nHello, Mozhi!\nHi, Mozhi!\npositive\nnegative\nzero",
    note: "Default arguments kick in when a call omits them. return exits immediately.",
  },
  {
    id: "recursion",
    label: "Recursion",
    file: "recursion.mz",
    category: "Functions",
    description: "A function that calls itself, bounded and exact.",
    code: "fn factorial(n) {\n    if n <= 1 {\n        return 1\n    }\n    return n * factorial(n - 1)\n}\n\necho(factorial(5))\necho(factorial(20))",
    output: "120\n2432902008176640000",
    note: "factorial(20) still fits in a 64-bit int — Mozhi integers are exact to 2⁶³−1.",
  },
  {
    id: "while",
    label: "While loops",
    file: "while.mz",
    category: "Control flow",
    description: "Repeat while a condition holds; break and continue to steer.",
    code: "let count = 1\nwhile count <= 5 {\n    echo(count)\n    count += 1\n}\n\nlet n = 0\nwhile true {\n    n += 1\n    if n >= 3 {\n        break\n    }\n}\necho(n)",
    output: "1\n2\n3\n4\n5\n3",
    note: "break exits the loop; continue skips to the next round. Long-running loops are bounded by the runtime.",
  },
  {
    id: "for-loops",
    label: "For loops",
    file: "for-loops.mz",
    category: "Control flow",
    description: "Counting loops and walk-over-everything loops.",
    code: "for i = 0; i < 3; i += 1 {\n    echo(i)\n}\n\nfor v in [10, 20, 30] {\n    echo(v)\n}\n\nlet total = 0\nfor n = 1; n <= 100; n += 1 {\n    total += n\n}\necho(total)",
    output: "0\n1\n2\n10\n20\n30\n5050",
    note: "for-in iterates arrays (and maps, by key). The counting form runs init; condition; step.",
  },
  {
    id: "conditionals",
    label: "If / else if / else",
    file: "grade.mz",
    category: "Control flow",
    description: "Branches read the way they execute.",
    code: 'let score = 85\nif score >= 90 {\n    echo("A")\n} else if score >= 80 {\n    echo("B")\n} else if score >= 70 {\n    echo("C")\n} else {\n    echo("F")\n}\n\nlet sunny = true\nlet warm = false\necho(sunny and not warm)\necho(sunny or warm)',
    output: "B\ntrue\ntrue",
    note: "Conditions are booleans. and / or short-circuit; not flips one.",
  },
  {
    id: "strings",
    label: "Strings & methods",
    file: "strings.mz",
    category: "Strings",
    description: "Text you can ask things of.",
    code: 'let s = "Hello World"\necho(s.upper())\necho(s.lower())\necho(s.contains("World"))\necho(s.replace("World", "Mozhi"))\necho(s.slice(0, 5))\necho(s.index("World"))\necho("a,b,c".split(","))\necho(" pad ".trim())\necho(s.len())\necho(s[0])\necho(len(s))',
    output:
      "HELLO WORLD\nhello world\ntrue\nHello Mozhi\nHello\n6\n[a, b, c]\npad\n11\nH\n11",
    note: "Methods are called with a dot; len() works on strings and arrays. Indexing gives single characters.",
  },
  {
    id: "string-building",
    label: "Building strings",
    file: "labels.mz",
    category: "Strings",
    description: "Concatenate, convert, join.",
    code: 'let user = "Ada"\nlet count = 3\n\necho("Hi, " + user + " — " + string(count) + " tasks left")\n\nlet tags = ["dev", "language", "fun"]\necho(join(tags, " · "))\n\nlet line = ""\nfor i = 1; i <= 5; i += 1 {\n    line += string(i * i) + " "\n}\necho(line)',
    output: "Hi, Ada — 3 tasks left\ndev · language · fun\n1 4 9 16 25 ",
    note: "Use + to concatenate two strings; string() converts numbers; join() glues an array with a separator.",
  },
  {
    id: "arrays",
    label: "Arrays",
    file: "arrays.mz",
    category: "Arrays & maps",
    description: "Ordered collections with push and pop.",
    code: 'let colors = ["red", "green", "blue"]\necho(colors.len())\necho(colors[1])\n\npush(colors, "gold")\necho(colors)\n\nlet last = pop(colors)\necho(last)\n\necho(colors)\nfor c in colors {\n    echo(c)\n}',
    output:
      "3\ngreen\n[red, green, blue, gold]\ngold\n[red, green, blue]\nred\ngreen\nblue",
    note: "Index from 0. push() appends, pop() removes the last item.",
  },
  {
    id: "maps",
    label: "Maps",
    file: "maps.mz",
    category: "Arrays & maps",
    description: "Key → value lookups that keep their order.",
    code: 'let scores = {"ada": 90, "linus": 82}\necho(scores["ada"])\necho(scores.ada)\n\nscores.mozhi = 99\nscores["grace"] = 95\n\necho(scores)\n\necho(scores.len())\necho(scores["missing"])\n\nfor name in scores {\n    echo(name)\n}',
    output:
      "90\n90\n{ada: 90, linus: 82, mozhi: 99, grace: 95}\n4\nnull\nada\nlinus\nmozhi\ngrace",
    note: 'Two access styles: m["k"] and m.k. Missing keys give null, not errors. for-in walks the keys.',
  },
  {
    id: "math-import",
    label: "import math",
    file: "math.mz",
    category: "Math",
    description: "One import line and the math toolbox is yours.",
    code: "import math\n\necho(math.pi)\necho(math.sqrt(2))\necho(math.pow(2, 10))\necho(math.floor(3.7))\necho(math.ceil(3.1))\necho(math.round(3.14159, 2))\necho(math.sum([1, 2, 3, 4]))\necho(math.average([2, 4, 6]))\necho(math.max(4, 9, 2))\necho(math.safe_div(10, 0))",
    output: "3.14159\n1.41421\n1024.0\n3\n4\n3.14\n10\n4.0\n9\nnull",
    note: "math is a native module. safe_div() returns null for a zero divisor instead of failing.",
  },
  {
    id: "math-builtin",
    label: "Math builtins",
    file: "numbers.mz",
    category: "Math",
    description: "No import needed for the everyday functions.",
    code: "echo(abs(-5))\necho(sqrt(16))\necho(pow(2, 8))\necho(floor(3.9))\necho(ceil(3.1))\necho(round(3.5))\necho(round(-3.5))\necho(min(3, 1, 2))\necho(max(3, 1, 2))\necho(clamp(15, 0, 10))\necho(7 / 2)\necho(7.0 / 2)\necho(7 % 3)\necho(2 ** 10)",
    output: "5\n4.0\n256.0\n3\n4\n4\n-4\n1\n3\n10\n3\n3.5\n1\n1024",
    note: "Integer / truncates; use a float operand for a decimal result. ** is power. round() is half-away-from-zero.",
  },
  {
    id: "import-python",
    label: "import python",
    file: "app.mz",
    category: "Import",
    description: "Run a Python module from Mozhi — with no Python installed.",
    code: '# The first language-import milestone:\n# a real Python file, converted by the python frontend,\n# executed by the Mozhi runtime, packaged and shipped.\nimport python "modules/math.py" as math\n\necho(math.add(20, 22))\necho(math.square(7))\necho(math.fib(10))',
    output: "42\n49\n55",
    browserError: "MZFR001",
    note: "Conversion runs on your computer with the real CLI (mz import app.py --to mz), so the browser evaluator reports MZFR001 honestly. See the Import guide.",
  },
  {
    id: "project-primes",
    label: "Small project: primes",
    file: "primes.mz",
    category: "Start here",
    description: "Everything together — a sieve you can read.",
    code: "fn is_prime(n) {\n    if n < 2 {\n        return false\n    }\n    let d = 2\n    while d * d <= n {\n        if n % d == 0 {\n            return false\n        }\n        d += 1\n    }\n    return true\n}\n\nlet found = []\nfor n = 2; n <= 30; n += 1 {\n    if is_prime(n) {\n        push(found, n)\n    }\n}\n\necho(found)\necho(found.len())",
    output: "[2, 3, 5, 7, 11, 13, 17, 19, 23, 29]\n10",
    note: "Functions, loops, conditionals, arrays and echo — one program, no ceremony.",
  },
];

export const playgroundCategories: ExampleCategory[] = [
  "Start here",
  "Variables",
  "Print & output",
  "Functions",
  "Control flow",
  "Strings",
  "Arrays & maps",
  "Math",
  "Import",
];

export const docEntries = [
  {
    title: "Install Mozhi",
    description:
      "Verified Linux and Android Linux installation, update and uninstall.",
    href: "/install",
    category: "Start here",
  },
  {
    title: "Quick start",
    description: "Install the published CLI and run your first program.",
    href: "/docs/#quick-start",
    category: "Start here",
  },
  {
    title: "Language basics",
    description: "Variables, functions and control flow.",
    href: "/docs/#language",
    category: "The language",
  },
  {
    title: "Language guide",
    description:
      "Categorized examples: variables, printing, functions, loops, strings, arrays, maps, math and imports.",
    href: "/docs/language/",
    category: "The language",
  },
  {
    title: "The mz developer guide",
    description:
      "Every mz command: run, check, build, inspect, verify, import, test, fmt, lint and stdin.",
    href: "/docs/cli/",
    category: "The language",
  },
  {
    title: "Import features guide",
    description:
      'import python "file.py" as m — the grammar, the python subset, diagnostics and the security model.',
    href: "/docs/import/",
    category: "The language",
  },
  {
    title: "MZX packages",
    description: "Build, inspect and verify package 2.0 artifacts.",
    href: "/docs/#packages",
    category: "Build & run",
  },
  {
    title: "Standalone executables",
    description: "Create a target-specific host Linux executable.",
    href: "/docs/#standalone",
    category: "Build & run",
  },
  {
    title: "Terminal input",
    description: "Pipes, heredocs and stdin without temporary source files.",
    href: "/docs/#stdin",
    category: "Build & run",
  },
  {
    title: "Choose your CLI",
    description: "Understand native 3.12, native 3.11 and npm 3.10.",
    href: "/docs/#profiles",
    category: "Start here",
  },
  {
    title: "Playground",
    description:
      "Type Mozhi code and run it in real time, right in your browser.",
    href: "/playground/",
    category: "Learn by doing",
  },
  {
    title: "Example explorer",
    description: "Read scalar examples and their reference output.",
    href: "/playground/",
    category: "Learn by doing",
  },
  {
    title: "Release status",
    description: "What is published, and what is still in development.",
    href: "/releases/",
    category: "Project",
  },
  {
    title: "Roadmap",
    description: "The path toward the Universal Build System.",
    href: "/roadmap/",
    category: "Project",
  },
  {
    title: "Language futures",
    description:
      "Proposed and planned language work, documented before it ships.",
    href: "/futures/",
    category: "Project",
  },
  {
    title: "Multi-language integration",
    description:
      "The proposed foreign module ABI, adapters and value ownership contracts.",
    href: "/futures/#languages",
    category: "Futures",
  },
  {
    title: "Virtual animation",
    description:
      "Deterministic frame expressions evaluated by the runtime, rendered by a host adapter.",
    href: "/futures/#animation",
    category: "Futures",
  },
  {
    title: "3D animation expressions",
    description:
      "Scalar components for positions, rotations and keyframe interpolation.",
    href: "/futures/#expressions",
    category: "Futures",
  },
  {
    title: "Software terms",
    description: "Proprietary closed-source software and distribution terms.",
    href: "/legal/",
    category: "Project",
  },
  {
    title: "Cross-language integration",
    description:
      "Run Mozhi packages from C, C++, Python, Rust and Node.js through the tested engine C ABI.",
    href: "/docs/integration/#overview",
    category: "Docs",
  },
  {
    title: "C and C++ integration",
    description:
      "Embed the Mozhi runtime with mozhi.h and the mozhi.hpp RAII wrapper.",
    href: "/docs/integration/#c-cpp",
    category: "Docs",
  },
  {
    title: "Python, Rust and Node.js bindings",
    description:
      "ctypes, safe Rust crate and koffi bindings over the same stable C ABI.",
    href: "/docs/integration/#python",
    category: "Docs",
  },
  {
    title: "MZX interoperability",
    description:
      "Compile, verify and execute portable packages from any host language.",
    href: "/docs/integration/#mzx",
    category: "Docs",
  },
];
