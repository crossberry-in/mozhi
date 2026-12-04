//! Locates the built engine shared library and links it.
//!
//! Search order:
//!   1. MOZHI_ENGINE_LIB_DIR environment variable
//!   2. <repo>/target/release derived from this crate's location
//!         (bindings/rust/mozhi -> ../../../target/release)
//!
//! Hosts that install libmozhi_engine.so elsewhere can set
//! MOZHI_ENGINE_LIB_DIR or use LD_LIBRARY_PATH at runtime instead.
use std::path::PathBuf;

fn main() {
    let manifest = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap());
    let libdir = std::env::var("MOZHI_ENGINE_LIB_DIR")
        .map(PathBuf::from)
        .unwrap_or_else(|_| manifest.join("../../../target/release"));

    let dylib = libdir.join("libmozhi_engine.so");
    if !dylib.exists() {
        println!(
            "cargo:warning=libmozhi_engine.so not found at {} — build it with `cargo build -p mozhi-engine --release` or set MOZHI_ENGINE_LIB_DIR",
            dylib.display()
        );
    }
    println!("cargo:rustc-link-search=native={}", libdir.display());
    println!("cargo:rustc-link-lib=dylib=mozhi_engine");
    // Bake the absolute library directory into binaries so tests/examples
    // run without LD_LIBRARY_PATH; relocated installs can override it with
    // LD_LIBRARY_PATH or MOZHI_ENGINE_LIB_DIR + a copy of the .so.
    println!("cargo:rustc-link-arg=-Wl,-rpath,{}", libdir.display());
    println!("cargo:rerun-if-env-changed=MOZHI_ENGINE_LIB_DIR");
    println!("cargo:rerun-if-changed={}", dylib.display());
}
