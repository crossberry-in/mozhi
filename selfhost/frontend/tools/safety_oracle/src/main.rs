// SHF stage 5 — differential oracle for the MZ-Safe Phase 1 ownership
// verifier. Runs the NORMATIVE Rust verifier over the frozen v2 corpus and
// prints one verdict line per document:
//
//   <name>: accept
//   <name>: reject: <first error text>
//
// tools/run_safety_differential.py compares these lines with the Mozhi
// port's (mir_safety.mz) verdicts. The oracle is a test tool only — per
// docs/SELFHOST_POLICY.md it never ships as compiler infrastructure.
//
// Build (offline; mozhi-mir has zero dependencies):
//   cargo build --release --offline --manifest-path tools/safety_oracle/Cargo.toml

use mozhi_mir::interchange::from_interchange;
use std::fs;

fn main() {
    let dir = std::env::args().nth(1).expect("usage: safety_oracle <corpus-dir>");
    let mut names: Vec<String> = Vec::new();
    for entry in fs::read_dir(&dir).expect("corpus dir") {
        let path = entry.expect("entry").path();
        let name = path.file_name().unwrap().to_string_lossy().to_string();
        if name.starts_with('s') && name.ends_with(".mir.json") {
            names.push(name);
        }
    }
    names.sort();
    for name in &names {
        let text = fs::read_to_string(format!("{}/{}", dir, name)).expect("read doc");
        match from_interchange(&text) {
            Ok(_) => println!("{}: accept", name),
            Err(e) => println!("{}: reject: {}", name, e),
        }
    }
}
