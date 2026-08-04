mod ast;
mod builtins;
mod codegen;
mod compiler;
mod lexer;
mod module;
mod opcode;
mod parser;
mod token;
mod value;
mod vm;

use compiler::Compiler;
use parser::Parser;

fn run_source(source: &str) -> Result<Option<value::Value>, String> {
    let mut parser = Parser::new(source);
    let program = parser.parse()?;
    let mut compiler = Compiler::new();
    compiler.compile(&program.statements);
    if let Some(e) = &compiler.module_error {
        return Err(e.clone());
    }
    let chunks = compiler.finish_main();
    let mut vm = vm::Vm::new(chunks);
    vm.run_main()
}

fn run_native(source: &str) -> Result<(), String> {
    let mut parser = Parser::new(source);
    let program = parser.parse()?;
    let mut cg = codegen::Codegen::new();
    let c = cg.generate(&program.statements);
    if std::env::var("EMITC").is_ok() { eprintln!("{}", c); }
    cg.compile_and_run(&c)
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() < 2 {
        eprintln!("usage:");
        eprintln!("  mozhi-fast <file.mz>                  run a script (bytecode VM)");
        eprintln!("  mozhi-fast --native <file.mz>         run with native codegen (JIT)");
        eprintln!("  mozhi-fast add <spec>                 install a library (mz add)");
        eprintln!("      add @user/repo[:subpath]          git-based");
        eprintln!("      add /path/to/file.mz              local file");
        eprintln!("      add <pkgname>                     fetch from mozhi-doc registry");
        std::process::exit(1);
    }
    // `mozhi-fast add <spec>` -> install a library
    if args[1] == "add" || args[1] == "install" {
        let spec = args.get(2).map(|s| s.as_str()).unwrap_or("");
        match module::add(spec) {
            Ok(msg) => { println!("{}", msg); std::process::exit(0); }
            Err(e) => { eprintln!("Error: {}", e); std::process::exit(1); }
        }
    }
    // environment space (ens) management
    if args[1] == "ens-create" || args[1] == "ens-new" {
        let name = args.get(2).map(|s| s.as_str()).unwrap_or("default");
        match module::ens_create(name) {
            Ok(msg) => { println!("{}", msg); std::process::exit(0); }
            Err(e) => { eprintln!("Error: {}", e); std::process::exit(1); }
        }
    }
    if args[1] == "ens-list" {
        match module::ens_list() {
            Ok(msg) => { println!("{}", msg); std::process::exit(0); }
            Err(e) => { eprintln!("Error: {}", e); std::process::exit(1); }
        }
    }
    let native = args.len() >= 2 && args[1] == "--native";
    let path = if native { &args[2] } else { &args[1] };
    let source = match std::fs::read_to_string(path) {
        Ok(s) => s,
        Err(e) => { eprintln!("Cannot open file: {}", e); std::process::exit(1); }
    };
    let result = if native { run_native(&source) } else { run_source(&source).map(|_| ()) };
    match result {
        Ok(_) => {}
        Err(e) => { eprintln!("Error: {}", e); std::process::exit(1); }
    }
}
