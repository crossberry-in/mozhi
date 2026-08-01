// Mozhi Compiler — Main Entry Point
//
// This is the main binary for the Mozhi compiler.
// It orchestrates the full compilation pipeline:
//   Source → Lexer → Parser → AST → Semantic → Optimizer → Codegen → Output

use std::path::PathBuf;
use std::process;

mod cli;
mod pipeline;
mod config;

fn main() {
    let args: Vec<String> = std::env::args().collect();
    
    if args.len() < 2 {
        print_help();
        return;
    }

    let command = &args[1];
    
    match command.as_str() {
        "build" => {
            let config = config::load_config("mozhi.toml");
            pipeline::compile_project(&config);
        }
        "run" => {
            let file = args.get(2).expect("Usage: mozhi run <file.mz>");
            pipeline::compile_and_run(PathBuf::from(file));
        }
        "check" => {
            let config = config::load_config("mozhi.toml");
            pipeline::check_project(&config);
        }
        "version" | "--version" | "-v" => {
            println!("Mozhi 0.1.0 (Rust Implementation)");
            println!("Build: {}", env!("CARGO_PKG_VERSION"));
            println!("Target: {}", std::env::consts::ARCH);
        }
        "help" | "--help" | "-h" => {
            print_help();
        }
        _ => {
            eprintln!("Unknown command: {}", command);
            eprintln!("Run 'mozhi help' for usage.");
            process::exit(1);
        }
    }
}

fn print_help() {
    println!("Mozhi Compiler v0.1.0");
    println!();
    println!("USAGE:");
    println!("    mozhi <command> [options]");
    println!();
    println!("COMMANDS:");
    println!("    build       Compile the current project");
    println!("    run         Compile and run a .mz file");
    println!("    check       Type-check without generating output");
    println!("    version     Show version information");
    println!("    help        Show this help message");
    println!();
    println!("EXAMPLES:");
    println!("    mozhi build");
    println!("    mozhi run src/main.mz");
    println!("    mozhi check");
}
