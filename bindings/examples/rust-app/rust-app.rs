// Example C — a Rust application that loads and executes a Mozhi MZX
// package through the safe mozhi crate (C ABI under the hood).
//
// Build the engine first, then run from bindings/:
//   cargo build -p mozhi-engine --release
//   cargo run --manifest-path examples/rust-app/Cargo.toml -- app.mzx
//
// LD_LIBRARY_PATH is not needed: the binding crate links with an absolute
// search path baked at build time (see bindings/rust/mozhi/build.rs).
use std::error::Error;

fn main() -> Result<(), Box<dyn Error>> {
    let path = std::env::args().nth(1).expect("usage: rust-app app.mzx");

    println!("engine ABI: {}", mozhi::Runtime::abi_version());

    let runtime = mozhi::Runtime::load_file(&path)?;
    let result = runtime.run()?;
    println!("Mozhi said: {}", result.output());
    Ok(())
}
