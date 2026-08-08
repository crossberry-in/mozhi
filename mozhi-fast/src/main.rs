mod ast;
mod builtins;
mod bytecode;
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

fn compile_source(source: &str) -> Result<Vec<opcode::Chunk>, String> {
    let mut parser = Parser::new(source);
    let program = parser.parse()?;
    let mut compiler = Compiler::new();
    compiler.compile(&program.statements);
    if let Some(e) = &compiler.module_error {
        return Err(e.clone());
    }
    Ok(compiler.finish_main())
}

fn run_source(source: &str) -> Result<Option<value::Value>, String> {
    let chunks = compile_source(source)?;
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

fn cmd_build(args: &[String]) {
    if args.len() < 2 {
        eprintln!("usage:");
        eprintln!("  mozhi-fast build <file.mz>                    compile to bytecode binary (.mzb)");
        eprintln!("  mozhi-fast build <file.mz> -o <output.mzb>    specify output file");
        eprintln!("  mozhi-fast build <file.mz> --encrypt          encrypt bytecode (closed source)");
        eprintln!("  mozhi-fast build <file.mz> --encrypt --password <pw>");
        std::process::exit(1);
    }

    let input = &args[1];
    let mut output = input.replace(".mz", ".mzb");
    let mut encrypt = false;
    let mut password: Option<String> = None;

    let mut i = 2;
    while i < args.len() {
        match args[i].as_str() {
            "-o" => { i += 1; if i < args.len() { output = args[i].clone(); } }
            "--encrypt" | "-e" => { encrypt = true; }
            "--password" | "-p" => { i += 1; if i < args.len() { password = Some(args[i].clone()); } }
            _ => {}
        }
        i += 1;
    }

    // Read source
    let source = match std::fs::read_to_string(input) {
        Ok(s) => s,
        Err(e) => { eprintln!("Cannot open file: {}", e); std::process::exit(1); }
    };

    // Compile
    eprintln!("Compiling {}...", input);
    let chunks = match compile_source(&source) {
        Ok(c) => c,
        Err(e) => { eprintln!("Compilation error: {}", e); std::process::exit(1); }
    };

    let total_ops: usize = chunks.iter().map(|c| c.code.len()).sum();
    let total_consts: usize = chunks.iter().map(|c| c.consts.len()).sum();
    eprintln!("  {} chunk(s), {} opcodes, {} constants", chunks.len(), total_ops, total_consts);

    // Serialize
    let binary = match bytecode::serialize(&chunks, encrypt, password.as_deref()) {
        Ok(b) => b,
        Err(e) => { eprintln!("Serialization error: {}", e); std::process::exit(1); }
    };

    // Write
    match std::fs::write(&output, &binary) {
        Ok(_) => {
            if encrypt {
                eprintln!("✓ Built encrypted bytecode: {} ({} bytes)", output, binary.len());
                eprintln!("  Run with: mozhi-fast run {} --password <pw>", output);
            } else {
                eprintln!("✓ Built bytecode: {} ({} bytes)", output, binary.len());
                eprintln!("  Run with: mozhi-fast run {}", output);
            }
        }
        Err(e) => { eprintln!("Cannot write file: {}", e); std::process::exit(1); }
    }
}

fn cmd_run(args: &[String]) {
    if args.len() < 2 {
        eprintln!("usage:");
        eprintln!("  mozhi-fast run <file.mzb>                   run bytecode binary");
        eprintln!("  mozhi-fast run <file.mzb> --password <pw>   run encrypted bytecode");
        std::process::exit(1);
    }

    let input = &args[1];
    let mut password: Option<String> = None;

    let mut i = 2;
    while i < args.len() {
        match args[i].as_str() {
            "--password" | "-p" => { i += 1; if i < args.len() { password = Some(args[i].clone()); } }
            _ => {}
        }
        i += 1;
    }

    // Read binary
    let data = match std::fs::read(input) {
        Ok(d) => d,
        Err(e) => { eprintln!("Cannot open file: {}", e); std::process::exit(1); }
    };

    // Deserialize
    let chunks = match bytecode::deserialize(&data, password.as_deref()) {
        Ok(c) => c,
        Err(e) => {
            eprintln!("Error: {}", e);
            if data.len() >= 4 && &data[0..4] == b"MZBE" {
                eprintln!("File is encrypted. Use --password <pw> to decrypt.");
            }
            std::process::exit(1);
        }
    };

    // Run
    let mut vm = vm::Vm::new(chunks);
    match vm.run_main() {
        Ok(_) => {}
        Err(e) => { eprintln!("Runtime error: {}", e); std::process::exit(1); }
    }
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() < 2 {
        eprintln!("Mozhi Fast v2.7.0 — Bytecode VM");
        eprintln!("");
        eprintln!("usage:");
        eprintln!("  mozhi-fast <file.mz>                  run a script (bytecode VM)");
        eprintln!("  mozhi-fast --native <file.mz>         run with native codegen (JIT)");
        eprintln!("  mozhi-fast build <file.mz>            compile to .mzb bytecode binary");
        eprintln!("  mozhi-fast build <file.mz> --encrypt  compile encrypted (closed source)");
        eprintln!("  mozhi-fast run <file.mzb>             run compiled bytecode");
        eprintln!("  mozhi-fast add <spec>                 install a library");
        eprintln!("");
        eprintln!("examples:");
        eprintln!("  mozhi-fast hello.mz                   # run script");
        eprintln!("  mozhi-fast build hello.mz             # compile to hello.mzb");
        eprintln!("  mozhi-fast build hello.mz --encrypt   # compile encrypted");
        eprintln!("  mozhi-fast run hello.mzb              # run bytecode");
        eprintln!("  mozhi-fast run hello.mzb -p secret    # run encrypted bytecode");
        std::process::exit(1);
    }

    match args[1].as_str() {
        "add" | "install" => {
            let spec = args.get(2).map(|s| s.as_str()).unwrap_or("");
            match module::add(spec) {
                Ok(msg) => { println!("{}", msg); std::process::exit(0); }
                Err(e) => { eprintln!("Error: {}", e); std::process::exit(1); }
            }
        }
        "ens-create" | "ens-new" => {
            let name = args.get(2).map(|s| s.as_str()).unwrap_or("default");
            match module::ens_create(name) {
                Ok(msg) => { println!("{}", msg); std::process::exit(0); }
                Err(e) => { eprintln!("Error: {}", e); std::process::exit(1); }
            }
        }
        "ens-list" => {
            match module::ens_list() {
                Ok(msg) => { println!("{}", msg); std::process::exit(0); }
                Err(e) => { eprintln!("Error: {}", e); std::process::exit(1); }
            }
        }
        "build" | "compile" | "c" => {
            cmd_build(&args[1..]);
        }
        "run" | "exec" | "r" => {
            cmd_run(&args[1..]);
        }
        _ => {
            let native = args[1] == "--native";
            let path = if native { &args[2] } else { &args[1] };

            // Check if it's a .mzb file (bytecode binary)
            if path.ends_with(".mzb") {
                let data = match std::fs::read(path) {
                    Ok(d) => d,
                    Err(e) => { eprintln!("Cannot open file: {}", e); std::process::exit(1); }
                };
                let chunks = match bytecode::deserialize(&data, None) {
                    Ok(c) => c,
                    Err(e) => { eprintln!("Error loading bytecode: {}", e); std::process::exit(1); }
                };
                let mut vm = vm::Vm::new(chunks);
                match vm.run_main() {
                    Ok(_) => {}
                    Err(e) => { eprintln!("Runtime error: {}", e); std::process::exit(1); }
                }
                return;
            }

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
    }
}
