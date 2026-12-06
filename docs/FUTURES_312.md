# Mozhi 3.12 Futures

> **Cycle note (2026-12-06).** This document describes the 3.12 planning horizon.
> The active futures cycle is now [`docs/FUTURES_313.md`](FUTURES_313.md); the
> graphics engine plan of record lives in [`docs/GRAPHICS_SPEC.md`](GRAPHICS_SPEC.md).
> Items marked PROPOSED here carry over into the 3.13 cycle document.

Status: documentation only. Nothing in this file is implemented in the
published 3.12.0 native runtime. This document is the repository-side mirror
of the website futures page (`site/app/futures/page.tsx`).

---

## 1. What a "future" is

A future is language work that is written down before it is built. Each
future carries exactly one status:

| Status | Meaning |
| --- | --- |
| PROPOSED | Documented and discussed. No runtime work has started; syntax can still change or be dropped. |
| PLANNED | Accepted for an upcoming release behind an explicit plan; design details are being pinned down. |
| RESEARCH | An open question under study. No committed timeline; may not ship at all. |

A future only enters the main user documentation (`site/app/docs/page.tsx`
and the release notes) once a published CLI actually runs its syntax. The
published 3.12.0 runtime rejects every sketch in this document.

Measured behavior of the published 3.12.0 Linux x86_64 CLI against the
sketches below (recorded during the futures documentation work):

```text
$ mz run sketch-import.mz          # import physics from "c:physics"
SRC001 at byte 0: unsupported construct in experimental native frontend

$ mz run sketch-lerp.mz            # let x = lerp(0, 10, 0.5)
SRC002: unknown function 'lerp'

$ mz run sketch-show.mz            # show(1, 2)
SRC002: unknown function 'show'
```

## 2. Multi-language integration (PROPOSED)

Roadmap alignment: phases 02 ("Connect the first foreign language") and 03
("More languages. Honest boundaries.") of the Universal Build System
roadmap.

Status note (3.11.0): the *source-level* variant of this future — importing
a Python-subset module into a Mozhi program and running it on the
interpreter runtime — is now implemented (see docs/UNIVERSAL_IMPORT.md).
The foreign module ABI described below remains PROPOSED and is a different
mechanism.

The first integration future is the **foreign module ABI**, internally
`mz-abi-v1`. It defines:

- **Value ownership.** A module borrows caller memory for the duration of a
  call and never retains pointers across calls. Values cross the boundary
  one scalar at a time; no implicit boxing or aggregate copies in v1.
- **Error contracts.** A failed call stops the program with a bounded
  runtime error. No silent zeros, no null returns, no process crashes
  crossing the boundary.
- **Export registration.** A module declares its exported functions in a
  versioned table the runtime verifies before the first call.

The roadmap proves the contract with **one tested C adapter** before any
other language is attempted. C++, Rust, Go, Zig and an embedded Python
worker follow only after that contract holds. Per-language toolchain
adapters remain independent; no blanket portability claims are made.

### Sketch (not available in any published release)

```mz
# orbit.mz - proposed mz-abi-v1 sketch
import physics from "c:physics"   # foreign module via export registration

let energy = physics.kinetic(2.0, 3.0)
echo(energy)                      # one value crossing the boundary
```

```c
/* physics.c - the first adapter (host side) */
/* Registered through the proposed mz-abi-v1 export table. */
double kinetic(double mass, double speed);

/* Ownership rule: the module borrows caller memory for the duration
   of a call and never retains pointers across calls. */
```

### Boundaries

- A foreign module runs with the full privileges of the process. The
  proposed ABI defines ownership and errors, **not** isolation. Adapters
  are not a sandbox.
- Native modules are not inherently sandboxed today, and this future does
  not change that.

## 3. Virtual animation (PROPOSED)

A **virtual animation profile** treats a frame as a pure function of time:
deterministic scalar expressions evaluated by the native runtime, one
bounded value per frame, in a fixed frame loop.

The division of work is deliberate:

- **Mozhi** computes the pose. It stays free of windows, canvases and GPUs.
- **A host adapter in another language** (the first one C, through
  `mz-abi-v1`) receives the per-frame values and owns pixels, input and
  timing. The same program could later drive a Python scene-graph worker, a
  Zig renderer or a Go compositor without changing expression code.

### Sketch (not available in any published release)

```mz
# bounce.mz - proposed animation sketch: a frame loop with easing
const fps = 60
const frames = 60
let frame = 0

while (frame < frames) {
    let t = frame / frames
    let x = lerp(0, 240, ease_in_out(t))   # proposed helpers
    let y = 40 * sin(t * 3.14159)          # proposed trig builtins
    show(x, y)     # proposed frame event consumed by the host adapter
    frame += 1
}
```

Determinism is the point: given the same frame count, two runs produce the
same sequence of values, so animation programs stay testable with the same
expected-output discipline the main documentation already uses.

## 4. 3D animation expressions (PROPOSED)

Layered on the frame loop, this future covers positions, rotations and
keyframes written with **explicit scalar components**. No arrays and no
objects: `x`, `y` and `z` stay separate values, matching the scalar
profile.

The proposal separates three layers, each independently useful:

1. **Math helpers.** Bounded trigonometry and interpolation builtins
   (`sin`, `cos`, `lerp`, `ease_in_out`) evaluated inside the existing fuel
   and output limits.
2. **Keyframe expressions.** Value-at-time evaluation over scalar tracks, so
   a pose is a pure function of a frame number and nothing else.
3. **Host hand-off.** The proposed `show` frame event carrying values to an
   adapter through `mz-abi-v1`, one frame at a time.

### Sketch (not available in any published release)

```mz
# quarter-turn.mz - proposed 3D expression sketch: an eased quarter turn
# Scalar functions return one value, so each component gets its own
# function until a tuple-return proposal lands.

fn rx(x, y, angle) {
    return x * cos(angle) - y * sin(angle)
}
fn ry(x, y, angle) {
    return x * sin(angle) + y * cos(angle)
}

let angle = lerp(0, 1.5707963, ease_in_out(t))
let x = rx(1, 0, angle)
let y = ry(1, 0, angle)
let z = 0          # depth stays an explicit scalar
show(x, y, z)
```

Quaternion records and a `vec3` type are deliberately out of the first
sketch. They would need aggregate values in the scalar profile — a separate
proposal with its own ownership questions — so rotation begins with
explicit trigonometry on separate components.

## 5. Lifecycle

A future moves in one direction only:

1. **Proposed** on the futures page and in this document. Nothing merges
   into the runtime.
2. **Planned** in a roadmap phase with an explicit engineering scope.
3. **Documented as real** only when a published CLI runs the syntax, at
   which point it moves to the main documentation with its release version
   attached.

Futures are proposals. Releases are promises kept.
