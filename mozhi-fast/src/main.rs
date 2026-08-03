mod ast;
mod builtins;
mod codegen;
mod compiler;
mod lexer;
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
        eprintln!("usage: mozhi-fast [--native] <file.mz>");
        std::process::exit(1);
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
