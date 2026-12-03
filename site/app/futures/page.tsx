import type { Metadata } from "next";
import Link from "next/link";
import {
  ArrowRight,
  Boxes,
  ChevronRight,
  Code2,
  FlaskConical,
  Info,
  Route,
} from "lucide-react";
import { CodeBlock } from "@/components/ui";

export const metadata: Metadata = {
  title: "Futures",
  description:
    "Documented futures for the Mozhi language: multi-language integration, virtual animation and 3D animation expressions. Proposed sketches, clearly separated from the published 3.12.0 runtime.",
};

const legend = [
  {
    tag: "PROPOSED",
    text: "Written down and discussed. No runtime work has started, and the syntax can still change or be dropped.",
  },
  {
    tag: "PLANNED",
    text: "Accepted for an upcoming release behind an explicit plan. Design details are being pinned down before code exists.",
  },
  {
    tag: "RESEARCH",
    text: "An open question we are studying. Futures in this state have no committed timeline and may not ship at all.",
  },
];

export default function Futures() {
  return (
    <div className="container docs-layout">
      <aside className="docs-sidebar">
        <Link href="/futures/" className="sidebar-title">
          <FlaskConical size={17} />
          Futures
        </Link>
        <div className="sidebar-group">
          <span>DOCUMENTED FUTURES</span>
          <a href="#languages">Multi-language integration</a>
          <a href="#animation">Virtual animation</a>
          <a href="#expressions">3D animation expressions</a>
          <a href="#track">How futures ship</a>
        </div>
        <Link className="sidebar-reference" href="/roadmap/">
          The engineering roadmap
          <ArrowRight size={13} />
        </Link>
        <div className="sidebar-tip">
          <Info size={17} />
          <strong>Nothing here runs yet.</strong>
          <p>
            Every sketch on this page is rejected by the published 3.12.0 CLI
            with its normal compiler errors.
          </p>
        </div>
      </aside>
      <article className="docs-article">
        <div className="breadcrumbs">
          <FlaskConical size={12} />
          <span>Futures</span>
          <ChevronRight size={12} />
          <span>Proposed language work</span>
        </div>
        <header className="doc-intro">
          <span className="kicker">
            <span />
            PROPOSED. PLANNED. WRITTEN DOWN ANYWAY.
          </span>
          <h1>Where 3.12 goes next.</h1>
          <p>
            Futures are the ideas we document before we build them: the
            multi-language integration path, virtual animation driven by
            expressions, and 3D animation expressions. Each one is a sketch with
            an explicit status, not an announcement of shipped work.
          </p>
        </header>
        <div className="roadmap-notice">
          <FlaskConical size={20} />
          <p>
            Nothing on this page is implemented. The published 3.12.0 native
            runtime rejects every sketch below with its existing compiler
            errors, such as <code>SRC001</code> and <code>SRC002</code>. Futures
            only enter the main documentation once a released CLI actually runs
            them.
          </p>
        </div>
        <section id="legend" className="doc-section">
          <h2>
            <span>00</span>Read the status first
          </h2>
          <p>
            Every future carries one of three states. The state always overrides
            the excitement of the example code.
          </p>
          <div className="profile-list">
            {legend.map((item) => (
              <div key={item.tag}>
                <span className="tag">{item.tag}</span>
                <p>{item.text}</p>
              </div>
            ))}
          </div>
        </section>
        <section id="languages" className="doc-section">
          <h2>
            <span>01</span>Many languages, one runtime
          </h2>
          <span className="tag">PROPOSED</span>
          <p>
            The first integration future is the <b>foreign module ABI</b>,
            internally <code>mz-abi-v1</code>. It defines value ownership, error
            contracts and export registration between a Mozhi program and a
            compiled module written in another language. The roadmap proves the
            contract with one tested C adapter before anything else is promised;
            C++, Rust, Go, Zig and an embedded Python worker follow only after
            that contract holds.
          </p>
          <p>
            A sketch of the intended shape, with the host side written in C. The
            language stays scalar: values cross the boundary one number or one
            checked status at a time.
          </p>
          <CodeBlock
            title="orbit.mz — sketch, not available in 3.12.0"
            language="mozhi"
            code={
              '# Proposed mz-abi-v1 sketch. The published CLI answers:\n# SRC001 at byte 0: unsupported construct in experimental native frontend\n\nimport physics from "c:physics"   # foreign module via export registration\n\nlet energy = physics.kinetic(2.0, 3.0)\necho(energy)                      # one value crossing the boundary\n\n# Error contract: a failed call stops the program with a bounded\n# runtime error. No silent zeros, no null returns, no crashes.'
            }
          />
          <CodeBlock
            title="physics.c — the first adapter (host side)"
            code={
              "/* Registered through the proposed mz-abi-v1 export table. */\ndouble kinetic(double mass, double speed);\n\n/* Ownership rule: the module borrows caller memory for the duration\n   of a call and never retains pointers across calls. */"
            }
          />
          <div className="callout">
            <Info size={18} />
            <div>
              <strong>Adapters are not a sandbox.</strong>
              <p>
                A foreign module runs with the full privileges of the process.
                The proposed ABI defines ownership and errors, not isolation.
                Trust follows the same rule as packages today: integrity checks
                prove bytes, not intent.
              </p>
            </div>
          </div>
          <p>
            This future is the foundation for everything below: the animation
            futures connect to hosts through the same ABI, which is why the
            language work comes first.
          </p>
        </section>
        <section id="animation" className="doc-section">
          <h2>
            <span>02</span>Virtual animation, expressed in Mozhi
          </h2>
          <span className="tag">PROPOSED</span>
          <p>
            The second future keeps Mozhi small and gives it motion. A{" "}
            <b>virtual animation profile</b> would treat a frame as a pure
            function of time: deterministic scalar expressions evaluated by the
            native runtime, one bounded value per frame, in a fixed frame loop.
            The language computes the pose; a{" "}
            <b>host adapter in another language</b> — the first one C — receives
            those values through the foreign ABI and draws the actual frame.
          </p>
          <p>
            The division of work is deliberate. Mozhi stays free of windows,
            canvases and GPUs; the host owns pixels, input and timing. The same
            program could later drive a Python scene-graph worker, a Zig
            renderer or a Go compositor without changing one line of expression
            code.
          </p>
          <CodeBlock
            title="bounce.mz — sketch, not available in 3.12.0"
            language="mozhi"
            code={
              "# Proposed animation sketch: a frame loop with easing.\n# Today the CLI answers: SRC002: unknown function 'lerp'\n\nconst fps = 60\nconst frames = 60\nlet frame = 0\n\nwhile (frame < frames) {\n    let t = frame / frames\n    let x = lerp(0, 240, ease_in_out(t))   # proposed helpers\n    let y = 40 * sin(t * 3.14159)          # proposed trig builtins\n    show(x, y)     # proposed frame event consumed by the host adapter\n    frame += 1\n}"
            }
          />
          <p>
            Determinism is the point. Given the same frame count, two runs
            produce the same sequence of values, which makes animation programs
            testable with the same expected-output discipline the docs already
            use.
          </p>
        </section>
        <section id="expressions" className="doc-section">
          <h2>
            <span>03</span>3D animation expressions
          </h2>
          <span className="tag">PROPOSED</span>
          <p>
            On top of the frame loop sits a third future:{" "}
            <b>3D animation expressions</b> for positions, rotations and
            keyframes, written with explicit scalar components. No arrays and no
            objects are involved — <code>x</code>, <code>y</code> and{" "}
            <code>z</code> stay separate values, matching the scalar profile
            instead of reaching past it.
          </p>
          <CodeBlock
            title="quarter-turn.mz — sketch, not available in 3.12.0"
            language="mozhi"
            code={
              "# Proposed 3D expression sketch: an eased quarter turn.\n# Scalar functions return one value, so each component gets\n# its own function until a tuple-return proposal lands.\n\nfn rx(x, y, angle) {\n    return x * cos(angle) - y * sin(angle)\n}\nfn ry(x, y, angle) {\n    return x * sin(angle) + y * cos(angle)\n}\n\nlet angle = lerp(0, 1.5707963, ease_in_out(t))\nlet x = rx(1, 0, angle)\nlet y = ry(1, 0, angle)\nlet z = 0          # depth stays an explicit scalar\nshow(x, y, z)"
            }
          />
          <p>The proposal separates three layers, each independently useful:</p>
          <div className="profile-list">
            <div>
              <span className="tag">LAYER 1</span>
              <h3>Math helpers</h3>
              <p>
                Bounded trigonometry and interpolation builtins —{" "}
                <code>sin</code>, <code>cos</code>, <code>lerp</code>,{" "}
                <code>ease_in_out</code> — evaluated inside the existing fuel
                and output limits.
              </p>
            </div>
            <div>
              <span className="tag">LAYER 2</span>
              <h3>Keyframe expressions</h3>
              <p>
                Value-at-time evaluation over scalar tracks, so a pose is a pure
                function of a frame number and nothing else.
              </p>
            </div>
            <div>
              <span className="tag">LAYER 3</span>
              <h3>Host hand-off</h3>
              <p>
                The proposed <code>show</code> frame event carrying values to an
                adapter through mz-abi-v1, one frame at a time.
              </p>
            </div>
          </div>
          <p>
            Quaternion records and a <code>vec3</code> type are deliberately out
            of the first sketch. They would need aggregate values in the scalar
            profile — a separate proposal with its own ownership questions — so
            rotation begins with explicit trigonometry on separate components.
          </p>
        </section>
        <section id="track" className="doc-section">
          <h2>
            <span>04</span>How a future becomes a feature
          </h2>
          <p>
            A future moves in one direction only, and every step is visible in
            public documentation before it is visible in a release.
          </p>
          <div className="profile-list">
            <div>
              <span className="tag">STEP 1</span>
              <h3>Proposed on this page</h3>
              <p>
                The sketch, its boundaries and its honest limits are written
                down. Nothing is merged into the runtime.
              </p>
            </div>
            <div>
              <span className="tag">STEP 2</span>
              <h3>Planned in the roadmap</h3>
              <p>
                A roadmap phase picks it up with an explicit engineering scope,
                and this page hands its section over to a pointer.
              </p>
            </div>
            <div>
              <span className="tag">STEP 3</span>
              <h3>Documented as real</h3>
              <p>
                Only when a published CLI runs the syntax does it move to{" "}
                <Link href="/docs/">the main documentation</Link> with its
                release version attached.
              </p>
            </div>
          </div>
        </section>
        <section id="next" className="doc-section">
          <h2>Keep the boundaries sharp.</h2>
          <div className="doc-next-links">
            <Link href="/roadmap/">
              <Route size={20} />
              <div>
                <strong>The engineering roadmap</strong>
                <p>Phases, not promised dates.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <Link href="/docs/#compiler">
              <Code2 size={20} />
              <div>
                <strong>Compiler &amp; interpreter today</strong>
                <p>What the 3.12 runtime actually does.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
            <Link href="/playground/">
              <Boxes size={20} />
              <div>
                <strong>Example explorer</strong>
                <p>Programs that run right now.</p>
              </div>
              <ArrowRight size={17} />
            </Link>
          </div>
        </section>
        <div className="doc-bottom">
          <span>Futures are proposals. Releases are promises kept.</span>
          <Link href="/releases/">
            Release status
            <ArrowRight size={12} />
          </Link>
        </div>
      </article>
    </div>
  );
}
