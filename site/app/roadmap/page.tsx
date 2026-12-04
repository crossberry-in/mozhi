import type { Metadata } from "next";
import Link from "next/link";
import {
  ArrowRight,
  Box,
  Braces,
  Check,
  CircleDashed,
  Cpu,
  GitBranch,
  Globe,
  Layers3,
  ShieldCheck,
} from "lucide-react";

export const metadata: Metadata = {
  title: "Roadmap",
  description:
    "Mozhi’s Universal Build System roadmap, with implemented package-core features clearly separated from planned adapters and platforms.",
};
const phases = [
  {
    number: "01",
    icon: Box,
    title: "A package core to build on.",
    status: "Implemented · experimental",
    done: true,
    text: "A deterministic, integrity-checked MZX envelope for one scalar MIR artifact. Build, inspect, verify and run, with legacy MIR compatibility.",
    items: [
      "MZX package 2.0 + SHA256",
      "Bounded parsing and semantic verification",
      "CLI integration + host Linux standalone reuse",
    ],
    link: "/docs/#packages",
    linkLabel: "Explore the package core",
  },
  {
    number: "02",
    icon: Braces,
    title: "Connect the first foreign language.",
    status: "Proposed",
    done: false,
    text: "Build the dynamic value/module foundation and a bounded foreign ABI, then prove it with one working C adapter before expanding.",
    items: [
      "Value ownership and error contracts",
      "Export registration + proposed mz-abi-v1",
      "One tested C integration",
    ],
    link: "/docs/#compiler",
    linkLabel: "Understand the compiler and ABI",
  },
  {
    number: "03",
    icon: Layers3,
    title: "More languages. Honest boundaries.",
    status: "Planned",
    done: false,
    text: "Independent adapters for C++, Rust, Go and Zig, plus an embedded Python worker and dependency-closure strategy. No blanket portability claims.",
    items: [
      "Per-language toolchain adapters",
      "Embedded Python worker",
      "Dependency and license compatibility checks",
    ],
    link: "/futures/#languages",
    linkLabel: "Read the integration future",
  },
  {
    number: "04",
    icon: Globe,
    title: "Reach more places.",
    status: "Planned / research",
    done: false,
    text: "Develop and validate WASM/WASI execution, multi-target builds, artifact selection and generalized standalone bundling.",
    items: [
      "WASM runtime and capability model",
      "Target-specific packaging and loaders",
      "Actual platform execution gates",
    ],
  },
  {
    number: "05",
    icon: ShieldCheck,
    title: "Earn the right to call it ready.",
    status: "Planned",
    done: false,
    text: "Harden supply-chain boundaries, add reproducible caching and signatures, and validate real applications across supported platforms.",
    items: [
      "Dependency lock and cache design",
      "Signing and explicit trust policy",
      "Security review + platform conformance",
    ],
  },
];
export default function Roadmap() {
  return (
    <div className="container roadmap-page">
      <div className="page-heading">
        <span className="kicker">
          <span />
          BUILT STEP BY STEP. WITH INTENTION.
        </span>
        <h1>
          A bigger vision.
          <br />
          <span>An honest roadmap.</span>
        </h1>
        <p>
          One Mozhi project. More ways to build and run.
          <br />
          Here’s where we are, and what still needs to be done.
        </p>
      </div>
      <div className="roadmap-notice">
        <GitBranch size={20} />
        <p>
          These are engineering phases, not promised release dates. The complete
          seven-language, five-platform system is{" "}
          <strong>not implemented</strong>. The first import milestone is,
          though: the interpreter CLI now converts and runs Python modules
          (frontend v0.1) —{" "}
          <Link href="/docs/import/">read the import guide</Link>. The phases
          below are the road from here.
        </p>
      </div>
      <div className="roadmap-timeline">
        {phases.map((phase) => (
          <article
            className={`roadmap-phase ${phase.done ? "phase-done" : ""}`}
            key={phase.number}
          >
            <div className="phase-marker">
              {phase.done ? <Check size={18} /> : <span>{phase.number}</span>}
            </div>
            <div className="phase-card">
              <div className="phase-top">
                <span className="kicker">PHASE {phase.number}</span>
                <span className={`tag ${phase.done ? "tag-green" : ""}`}>
                  {phase.status}
                </span>
              </div>
              <phase.icon size={27} strokeWidth={1.5} />
              <h2>{phase.title}</h2>
              <p>{phase.text}</p>
              <ul>
                {phase.items.map((item) => (
                  <li key={item}>
                    {phase.done ? (
                      <Check size={12} />
                    ) : (
                      <CircleDashed size={12} />
                    )}
                    {item}
                  </li>
                ))}
              </ul>
              {phase.link && (
                <Link className="text-link" href={phase.link}>
                  {phase.linkLabel}
                  <ArrowRight size={14} />
                </Link>
              )}
            </div>
          </article>
        ))}
      </div>
      <div className="roadmap-progress">
        <Cpu size={25} />
        <h2>Good foundations. Thoughtful progress.</h2>
        <p>
          Explore the documented core, understand the limitations, and follow
          the next step.
        </p>
        <Link className="button button-green" href="/releases/">
          Follow project announcements
          <ArrowRight size={15} />
        </Link>
      </div>
    </div>
  );
}
