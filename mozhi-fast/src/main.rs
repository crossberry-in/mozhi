mod ast;
mod builtins;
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

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() < 2 {
        eprintln!("usage: mozhi-fast <file.mz>");
        std::process::exit(1);
    }
    let path = &args[1];
    let source = match std::fs::read_to_string(path) {
        Ok(s) => s,
        Err(e) => { eprintln!("Cannot open file: {}", e); std::process::exit(1); }
    };
    match run_source(&source) {
        Ok(_) => {}
        Err(e) => { eprintln!("Error: {}", e); std::process::exit(1); }
    }
}
