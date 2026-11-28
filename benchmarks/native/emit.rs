//! Contributor-only C-emission driver. Public users still use mozhi/mz build.
#![allow(dead_code)]
#[path = "../../mozhi-fast/src/ast.rs"] mod ast;
#[path = "../../mozhi-fast/src/lexer.rs"] mod lexer;
#[path = "../../mozhi-fast/src/parser.rs"] mod parser;
#[path = "../../mozhi-fast/src/token.rs"] mod token;
#[cfg(not(mozhi_baseline))]
#[path = "../../mozhi-fast/src/native_build.rs"] mod native_build;
#[cfg(mozhi_baseline)]
#[path = "baseline_native_build.rs"] mod native_build;

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() != 3 {
        eprintln!("usage: emit INPUT.mz OUTPUT.c (contributor tooling only)");
        std::process::exit(2);
    }
    let result = std::fs::read_to_string(&args[1]).map_err(|e| e.to_string())
        .and_then(|s| native_build::generate(&s))
        .and_then(|c| std::fs::write(&args[2], c).map_err(|e| e.to_string()));
    if let Err(message) = result {
        eprintln!("{}", message);
        std::process::exit(1);
    }
}
