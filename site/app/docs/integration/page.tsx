import type { Metadata } from "next";
import Link from "next/link";
import {
  ArrowRight,
  BookOpen,
  Boxes,
  Cable,
  CircleCheck,
  FileCode2,
  Info,
  Package,
  ShieldCheck,
  TriangleAlert,
} from "lucide-react";
import { CodeBlock } from "@/components/ui";

export const metadata: Metadata = {
  title: "Integration guide",
  description:
    "Run Mozhi packages from C, C++, Python, Rust and Node.js through the tested engine C ABI. Complete guides for the implemented cross-language integration, with the shipped capability matrix.",
};

const matrix = [
  {
    feature: "Execute .mz source",
    cli: "mz run",
    abi: "packages only",
    interp: "yes",
  },
  {
    feature: "Compile to MZX 2.0",
    cli: "mz build --format mzx",
    abi: "no",
    interp: "no",
  },
  {
    feature: "Verify / inspect package",
    cli: "verify, inspect",
    abi: "header + SHA256 at load",
    interp: "no",
  },
  {
    feature: "Execute MZX package",
    cli: "yes",
    abi: "yes",
    interp: "no",
  },
  {
    feature: "Capture program stdout",
    cli: "terminal",
    abi: "out / required buffers",
    interp: "terminal",
  },
  {
    feature: "Entrypoint scalar return",
    cli: "no (stdout is the result)",
    abi: "not exposed",
    interp: "no",
  },
  {
    feature: "Module imports (import x)",
    cli: "no — SRC001",
    abi: "not applicable",
    interp: "yes",
  },
  {
    feature: "Native builtin modules",
    cli: "no",
    abi: "not applicable",
    interp: "math json fs db web http hash template",
  },
  {
    feature: "Host-registered native functions",
    cli: "planned",
    abi: "planned",
    interp: "planned",
  },
  {
    feature: "Per-function calls with arguments",
    cli: "planned",
    abi: "planned",
    interp: "in-language only",
  },
];

const cApi = [
  [
    "mz_runtime_abi_version()",
    "uint32_t",
    "runtime ABI implemented by the library (1)",
  ],
  [
    "mz_runtime_new(data, len, error, cap)",
    "mz_runtime *",
    "decode a MZX package, create a runtime; NULL + diagnostic on failure",
  ],
  [
    "mz_runtime_run(rt, out, cap, required, error, cap)",
    "int",
    "execute entrypoint, capture stdout; 0 ok, 1 error, 2 buffer too small",
  ],
  ["mz_runtime_free(rt)", "void", "destroy exactly once; NULL is a no-op"],
];

export default function Integration() {
  return (
    <div className="container docs-layout">
      <aside className="docs-sidebar">
        <Link href="/docs/integration/" className="sidebar-title">
          <Cable size={17} />
          Integration guide
        </Link>
        <div className="sidebar-group">
          <span>CROSS-LANGUAGE INTEGRATION</span>
          <a href="#overview">Overview and status</a>
          <a href="#architecture">Architecture layers</a>
          <a href="#c-cpp">C and C++</a>
          <a href="#python">Python</a>
          <a href="#rust">Rust</a>
          <a href="#nodejs">Node.js</a>
        </div>
        <div className="sidebar-group">
          <span>RUNTIME INTEROP</span>
          <a href="#native-functions">Native functions</a>
          <a href="#imports">Module imports</a>
          <a href="#mzx">MZX interoperability</a>
          <a href="#testing">Tests and compatibility</a>
        </div>
        <Link className="sidebar-reference" href="/docs/">
          Back to Documentation
          <ArrowRight size={13} />
        </Link>
        <div className="sidebar-tip">
          <CircleCheck size={17} />
          <strong>Everything here is tested.</strong>
          <p>
            The suite bindings/tests/run-integration.sh runs 25 checks across
            all layers; 25 passed on Linux x86_64 at the time of writing.
          </p>
        </div>
      </aside>
      <article className="docs-article">
        <div className="breadcrumbs">
          <BookOpen size={12} />
          <Link href="/docs/">Documentation</Link>
          <span>/</span>
          <span>Integration</span>
        </div>
        <h1>Cross-language integration</h1>
        <p className="doc-lede">
          Host applications written in other languages execute verified Mozhi
          packages through one stable C ABI. The guide covers what is
          implemented and tested in 3.12.0 — and is explicit about what is
          planned.
        </p>

        <section id="overview" className="doc-section">
          <h2>
            <span>00</span>Overview and status
          </h2>
          <p>
            The integration substrate is the engine shared library shipped with
            the repository toolchain (engine ABI 1). Bindings for C, C++,
            Python, Rust and Node.js map directly onto its four functions.
            Results travel as captured program stdout; the 3.12.0 scalar
            entrypoint does not return a value.
          </p>
          <div className="callout">
            <Info size={18} />
            <div>
              <strong>Tested, not promised.</strong>
              <p>
                Every command and output shown on this page is executed by the
                integration suite. Rows marked <b>planned</b> have no
                implementation — the language accepts no foreign adapters yet,
                and hosts cannot register functions or call individual Mozhi
                functions.
              </p>
            </div>
          </div>
          <div className="profile-list">
            {matrix.map((row) => (
              <div key={row.feature}>
                <span className="tag">{row.feature}</span>
                <p>
                  <b>CLI:</b> {row.cli} · <b>C ABI:</b> {row.abi} ·{" "}
                  <b>Interpreter:</b> {row.interp}
                </p>
              </div>
            ))}
          </div>
          <CodeBlock
            title="One-time setup"
            code={`# Mozhi CLI (official installer)
curl -fsSL https://cbmozhi.netlify.app/install.sh | sh

# Engine shared library: shipped with the repository toolchain,
# see the repository integration guide (docs/integration/README.md)
# for the exact build command.

# Full integration suite (25 checks)
bindings/tests/run-integration.sh`}
          />
        </section>

        <section id="architecture" className="doc-section">
          <h2>
            <span>01</span>Architecture layers
          </h2>
          <p>
            Seven layers, one direction of dependency: hosts reach Mozhi through
            bindings, bindings through the C ABI, the ABI through the runtime,
            the runtime through MIR, and MIR through the compiler. No binding
            invents semantics of its own.
          </p>
          <CodeBlock
            title="Layer map"
            language="mozhi"
            code={`Layer 7   external applications        C, C++, Python, Rust, Node.js
Layer 6   language bindings            mozhi.h / mozhi.hpp / ctypes / mozhi crate / koffi
Layer 5   stable C ABI                 libmozhi_engine.so  (mz_runtime_*)
Layer 4   runtime library              runtime/engine — limits, fuel, stdout capture
Layer 3   native backend               lazy JIT, machine code per function
Layer 2   MIR 1.0 scalar               verified intermediate representation
Layer 1   compiler + CLI               lexer / parser / optimizer, MZX 2.0 packages`}
          />
          <p>
            The contract between layers 5 and 6 is{" "}
            <code>bindings/include/mozhi.h</code>. It fixes the ownership rules:
            the host owns every buffer, the library keeps no pointer after a
            call returns, and the runtime handle is freed exactly once.
          </p>
        </section>

        <section id="c-cpp" className="doc-section">
          <h2>
            <span>02</span>C and C++
          </h2>
          <p>
            C is the foundation layer — every other binding calls these four
            symbols. The header <code>bindings/include/mozhi.h</code> documents
            the full contract, including every error code.
          </p>
          <div className="profile-list">
            {cApi.map(([sig, ret, note]) => (
              <div key={sig}>
                <span className="tag">{ret}</span>
                <p>
                  <code>{sig}</code> — {note}
                </p>
              </div>
            ))}
          </div>
          <CodeBlock
            title="Host flow (C, from bindings/examples/c-package-runner)"
            code={`uint32_t abi = mz_runtime_abi_version();          /* expect 1 */\nchar error[256] = {0};\nmz_runtime *rt = mz_runtime_new(data, len, error, sizeof error);\nif (!rt) { /* error: "MZX001: ..." or "PKG001: package SHA256 mismatch" */ }\n\nsize_t required = 0;\nint rc = mz_runtime_run(rt, NULL, 0, &required, error, sizeof error);\nif (rc == 2 && required > 0) {                    /* size, then capture */\n    uint8_t *out = malloc(required);\n    rc = mz_runtime_run(rt, out, required, NULL, error, sizeof error);\n    /* out[0..required) is the program's stdout */\n}\nmz_runtime_free(rt);\nmz_runtime_free(NULL);                            /* documented no-op */`}
          />
          <p>
            The C++ wrapper <code>bindings/include/mozhi.hpp</code> adds RAII
            ownership, move semantics, the two-step stdout sizing and error
            transport without exceptions.
          </p>
          <CodeBlock
            title="Example A — C++ application"
            language="mozhi"
            code={`#include "mozhi.hpp"\n#include <iostream>\n\nint main(int argc, char **argv) {\n    if (argc != 2) {\n        std::cerr << "usage: " << argv[0] << " app.mzx\\n";\n        return 64;\n    }\n    std::cout << "engine ABI: " << mozhi::abi_version() << '\\n';\n\n    mozhi::Runtime runtime;\n    auto result = runtime.execute_file(argv[1]);\n    if (!result.ok()) {\n        std::cerr << "Mozhi error: " << result.error() << '\\n';\n        return 1;\n    }\n    std::cout << "Mozhi said: " << result.output();\n    return 0;\n}`}
          />
          <CodeBlock
            title="Build, package, run — with the real output"
            code={`$ g++ -std=c++17 -O2 -I bindings/include bindings/examples/cpp-app/cpp-app.cpp \\\n      -L target/release -Wl,-rpath,"$PWD/target/release" -lmozhi_engine -o cpp-app\n$ mz build hello.mz --format mzx --mode portable -o hello.mzx\n$ ./cpp-app hello.mzx\nengine ABI: 1\nMozhi said: hello from Mozhi`}
          />
          <div className="callout">
            <TriangleAlert size={18} />
            <div>
              <strong>Ownership rules.</strong>
              <p>
                Free the handle exactly once and never use it afterwards.
                Concurrent runs on one handle are permitted; freeing while
                another thread is running the same handle is not. Output and
                error buffers are caller-owned and write-only from the library's
                side.
              </p>
            </div>
          </div>
        </section>

        <section id="python" className="doc-section">
          <h2>
            <span>03</span>Python
          </h2>
          <p>
            A ctypes binding with no third-party dependencies: stdlib talks to
            the shared library directly. Installation is by path — no PyPI
            package exists.
          </p>
          <CodeBlock
            title="Example B — Python application (bindings/examples/python-app)"
            language="mozhi"
            code={`import sys\nfrom pathlib import Path\n\nsys.path.insert(0, str(Path(__file__).resolve().parents[2] / "python"))\n\nfrom mozhi import MozhiError, Runtime\n\n\ndef main() -> int:\n    if len(sys.argv) != 2:\n        print(f"usage: {sys.argv[0]} program.mzx", file=sys.stderr)\n        return 64\n\n    try:\n        with Runtime.load_file(sys.argv[1]) as runtime:\n            print(f"engine ABI: {runtime.abi_version}")\n            result = runtime.run()\n            print(f"Mozhi said: {result.output}", end="")\n    except (MozhiError, OSError) as exc:\n        print(f"Mozhi error: {exc}", file=sys.stderr)\n        return 1\n    return 0\n\n\nif __name__ == "__main__":\n    raise SystemExit(main())`}
          />
          <CodeBlock
            title="Run and expected output"
            code={`$ export MOZHI_ENGINE_LIB=$PWD/target/release/libmozhi_engine.so\n$ python3 bindings/examples/python-app/python-app.py multiply.mzx\nengine ABI: 1\nMozhi said: 42\n\n# tampered package -> clean diagnostic, exit 1\n$ python3 bindings/examples/python-app/python-app.py tampered.mzx\nMozhi error: PKG001: package SHA256 mismatch`}
          />
          <p>
            API surface:{" "}
            <code>Runtime.load_file / load_bytes / run / close</code>,{" "}
            <code>RunResult.output</code> and <code>.output_bytes</code>,{" "}
            <code>runtime.abi_version</code>, <code>MozhiError</code>. The
            context manager closes the runtime deterministically.
          </p>
        </section>

        <section id="rust" className="doc-section">
          <h2>
            <span>04</span>Rust
          </h2>
          <p>
            The <code>mozhi</code> crate wraps the C ABI in a safe API: owned
            handle, Drop-based teardown, typed errors, no borrowed C memory
            across calls. In-repository path dependency — not on crates.io.
          </p>
          <CodeBlock
            title="Cargo.toml"
            code={`[dependencies]\nmozhi = { path = "bindings/rust/mozhi" }`}
          />
          <CodeBlock
            title="Example C — Rust application (bindings/examples/rust-app)"
            language="mozhi"
            code={`use std::error::Error;\n\nfn main() -> Result<(), Box<dyn Error>> {\n    let path = std::env::args().nth(1).expect("usage: rust-app app.mzx");\n\n    println!("engine ABI: {}", mozhi::Runtime::abi_version());\n\n    let runtime = mozhi::Runtime::load_file(&path)?;\n    let result = runtime.run()?;\n    println!("Mozhi said: {}", result.output());\n    Ok(())\n}`}
          />
          <CodeBlock
            title="Run and expected output"
            code={`$ cargo run --manifest-path bindings/examples/rust-app/Cargo.toml --release -- multiply.mzx\nengine ABI: 1\nMozhi said: 42`}
          />
          <p>
            FFI safety: the raw handle lives only inside <code>Runtime</code>;{" "}
            <code>Drop</code> frees exactly once; engine panics are caught in
            the C ABI and surface as <code>ABI001</code> diagnostics instead of
            unwinding into Rust; error strings are copied into owned{" "}
            <code>String</code>s before they leave a call.
          </p>
        </section>

        <section id="nodejs" className="doc-section">
          <h2>
            <span>05</span>Node.js
          </h2>
          <p>
            koffi (prebuilt FFI) loads the shared library without a node-gyp
            compile step. The module is local — there is no published npm API.
          </p>
          <CodeBlock
            title="Setup"
            code={`$ cd bindings/nodejs && npm install koffi\n$ export MOZHI_ENGINE_LIB=$PWD/target/release/libmozhi_engine.so`}
          />
          <CodeBlock
            title="Example D — Node.js application (bindings/examples/nodejs-app)"
            language="mozhi"
            code={`const path = require('node:path');\nconst { Runtime, MozhiError } = require(\n  path.join(__dirname, '..', '..', 'nodejs', 'mozhi.js'));\n\nasync function main() {\n  const target = process.argv[2];\n  if (!target) {\n    console.error(\`usage: node \${path.basename(__filename)} app.mzx\`);\n    process.exitCode = 64;\n    return;\n  }\n  try {\n    const runtime = Runtime.loadFile(target);\n    try {\n      const result = await runtime.run();\n      console.log(\`Mozhi said: \${result.output}\`);\n    } finally {\n      runtime.close();\n    }\n  } catch (err) {\n    if (err instanceof MozhiError) {\n      console.error(\`Mozhi error: \${err.message}\`);\n      process.exitCode = 1;\n      return;\n    }\n    throw err;\n  }\n}\n\nmain().catch((err) => { console.error(err); process.exitCode = 1; });`}
          />
          <CodeBlock
            title="Run and expected output"
            code={`$ node bindings/examples/nodejs-app/nodejs-app.js multiply.mzx\nMozhi said: 42`}
          />
        </section>

        <section id="native-functions" className="doc-section">
          <h2>
            <span>06</span>Native functions
          </h2>
          <span className="tag">PARTIAL — interpreter only</span>
          <p>
            The full interpreter (3.10 line, built from{" "}
            <code>interpreter/</code>) registers its module registry as compiled
            C++ functions inside the binary: <code>math</code>,{" "}
            <code>json</code>, <code>fs</code>, <code>db</code>,{" "}
            <code>web</code>, <code>http</code>, <code>hash</code> and{" "}
            <code>template</code>. This is the shipped mechanism for Mozhi
            programs calling native code.
          </p>
          <p>
            <b>Planned:</b> hosts registering their own functions into a running
            runtime, exporting Mozhi functions as C-callable symbols, and
            marshalling for non-scalar types. None of this exists in 3.12.0 —
            the C ABI is the intended insertion point when it lands.
          </p>
        </section>

        <section id="imports" className="doc-section">
          <h2>
            <span>07</span>Module imports
          </h2>
          <span className="tag">INTERPRETER ONLY</span>
          <p>
            Imports work in the interpreter build and are rejected by the native
            scalar CLI with <code>SRC001</code> — verified by the integration
            suite. Resolution order (documented in the repository packages
            guide): builtin native registry first, then installed packages, then
            file-path imports against the importing script's directory.
          </p>
          <CodeBlock
            title="accel.mz — a local module"
            language="mozhi"
            code={`fn gain(sum, sample) {\n    return sum + sample * 2.0\n}`}
          />
          <CodeBlock
            title="stats.mz — imports resolved by the interpreter"
            language="mozhi"
            code={`import math\nimport json\nimport accel from "./accel.mz"\n\nlet reading = json.parse("{\\"samples\\": [1.5, 2.0, 2.5]}")\nlet total = 0.0\nfor i = 0; i < 3; i += 1 {\n    total = accel.gain(total, reading.samples[i])\n}\necho(math.floor(total * 100.0))`}
          />
          <CodeBlock
            title="Build the interpreter and run — with the real output"
            code={`$ make -C interpreter MOZHI_NATIVE=0\n$ interpreter/build/mozhi run bindings/examples/native-modules/stats.mz\n1200\n\n# the same import on the native scalar CLI:\n$ mz run stats.mz\nSRC001 at byte 21: unsupported character/token`}
          />
        </section>

        <section id="mzx" className="doc-section">
          <h2>
            <span>08</span>MZX interoperability
          </h2>
          <span className="tag">IMPLEMENTED</span>
          <p>
            A MZX package carries the scalar MIR artifact and a SHA256 integrity
            seal; the engine verifies the header, format version and runtime ABI
            at load. One package runs identically through the CLI and through
            every host binding.
          </p>
          <CodeBlock
            title="Example F — compile, seal, verify, execute (bindings/examples/mzx-portable)"
            code={`$ mz build portable.mz --format mzx --mode portable -o portable.mzx\n$ sha256sum portable.mzx | sed 's| .*/| |' > portable.sha256\n$ mz verify portable.mzx\nMZX package 2.0; name portable; profile mozhi-native-scalar; minimum runtime 3.12.0; artifact MIR 1.0; integrity SHA256; unsigned\nverified: MZX 1.0 runtime ABI 1\n$ ./c-package-runner portable.mzx\nengine ABI: 1\npackage loaded\nprogram output (4 bytes):\n385\nruntime released`}
          />
          <div className="callout">
            <ShieldCheck size={18} />
            <div>
              <strong>What the seal proves.</strong>
              <p>
                The SHA256 seal detects corruption — one flipped payload byte
                fails with <code>PKG001: package SHA256 mismatch</code> (in the
                test suite). Packages are unsigned in 3.12.0, so integrity
                checks prove bytes, not intent; distribute checksums over a
                separate channel.
              </p>
            </div>
          </div>
        </section>

        <section id="testing" className="doc-section">
          <h2>
            <span>09</span>Tests and compatibility
          </h2>
          <p>
            The suite <code>bindings/tests/run-integration.sh</code> builds
            every layer from source and asserts observable behaviour — engine
            unit tests, ABI symbols, package fixtures, all four bindings
            (success and tampered-package paths), interpreter imports, and the
            portable MZX flow.
          </p>
          <CodeBlock
            title="Suite summary (Linux x86_64, Debian 13)"
            code={`integration summary: 25 passed, 0 failed, 0 skipped`}
          />
          <div className="profile-list">
            <div>
              <span className="tag">Linux x86_64</span>
              <p>
                Full matrix tested: engine 1.100.1, gcc/g++ 14, CPython 3.12,
                Node 24 + koffi 3.4, released CLI 3.12.0.
              </p>
            </div>
            <div>
              <span className="tag">Linux aarch64</span>
              <p>
                Installer-verified only (Ubuntu 24.04 host, CLI runs); the
                bindings and suite are not yet exercised there.
              </p>
            </div>
            <div>
              <span className="tag">Android/Termux, Windows, macOS</span>
              <p>
                Not tested — no published runtime, no verified claims. The
                engine crate builds as a plain cdylib wherever Rust runs.
              </p>
            </div>
          </div>
          <p>
            Full details live in the repository compatibility report,{" "}
            <code>docs/integration/COMPATIBILITY_REPORT.md</code>, which
            separates tested rows from untested ones.
          </p>
        </section>

        <div className="doc-next">
          <Link href="/docs/#packages" className="doc-next-card">
            <Boxes size={18} />
            <div>
              <strong>MZX packages</strong>
              <span>Build, verify and distribute packages with the CLI.</span>
            </div>
            <ArrowRight size={15} />
          </Link>
          <Link href="/docs/" className="doc-next-card">
            <FileCode2 size={18} />
            <div>
              <strong>Documentation</strong>
              <span>Language, CLI and runtime reference.</span>
            </div>
            <ArrowRight size={15} />
          </Link>
          <Link href="/docs/#next" className="doc-next-card">
            <Package size={18} />
            <div>
              <strong>Where to go next</strong>
              <span>The rest of the published documentation.</span>
            </div>
            <ArrowRight size={15} />
          </Link>
        </div>
      </article>
    </div>
  );
}
