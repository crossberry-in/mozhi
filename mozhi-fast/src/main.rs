mod ast;
mod builtins;
mod bytecode;
mod codegen;
mod compiler;
mod foreign;
mod jscodegen;
mod lexer;
mod module;
mod native_build;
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
        eprintln!("  mozhi-fast build <file.mz>                      compile to bytecode (.mzb)");
        eprintln!("  mozhi-fast build <file.mz> --target js          compile to JavaScript (.js)");
        eprintln!("  mozhi-fast build <file.mz> --target c           compile to C (.c)");
        eprintln!("  mozhi-fast build <file.mz> --target native      compile to native binary (executable)");
        eprintln!("  mozhi-fast build <file.mz> --target native -o app");
        eprintln!("  mozhi-fast build <file.mz> --encrypt            encrypt bytecode (closed source)");
        eprintln!("  mozhi-fast build <file.mz> --encrypt --password <pw>");
        eprintln!("");
        eprintln!("targets:");
        eprintln!("  mzbc     — Mozhi bytecode (default, .mzb)");
        eprintln!("  js       — JavaScript (.js, run with node)");
        eprintln!("  c        — C source (.c, compile with gcc/cc)");
        eprintln!("  native   — Native machine code binary (no interpreter needed)");
        std::process::exit(1);
    }

    let input = &args[1];
    let mut target = "mzbc".to_string();
    let mut output = String::new();
    let mut encrypt = false;
    let mut release = true;
    let mut password: Option<String> = None;

    let mut i = 2;
    while i < args.len() {
        match args[i].as_str() {
            "-o" | "--target" | "-t" | "--password" | "-p" => {
                let option = &args[i];
                i += 1;
                if i >= args.len() { eprintln!("Missing value for {}", option); std::process::exit(1); }
                match option.as_str() {
                    "-o" => output = args[i].clone(),
                    "--target" | "-t" => target = args[i].clone(),
                    _ => password = Some(args[i].clone()),
                }
            }
            "--release" => release = true,
            "--debug" => release = false,
            "--encrypt" | "-e" => encrypt = true,
            _ => { eprintln!("Unknown build option: {}", args[i]); std::process::exit(1); }
        }
        i += 1;
    }
    if (encrypt || password.is_some()) && target != "mzbc" && target != "bytecode" {
        eprintln!("Encryption is only supported for bytecode, not machine-code executables");
        std::process::exit(1);
    }

    // Read source
    let source = match std::fs::read_to_string(input) {
        Ok(s) => s,
        Err(e) => { eprintln!("Cannot open file: {}", e); std::process::exit(1); }
    };

    let base_name = input.replace(".mz", "");

    match target.as_str() {
        // ── JavaScript ──────────────────────────────────
        "js" | "javascript" => {
            eprintln!("Compiling {} → JavaScript...", input);
            let mut parser = parser::Parser::new(&source);
            let program = match parser.parse() {
                Ok(p) => p,
                Err(e) => { eprintln!("Parse error: {}", e); std::process::exit(1); }
            };
            let mut jsgen = jscodegen::JSCodegen::new();
            let js_code = jsgen.generate(&program.statements);

            let out_file = if output.is_empty() { format!("{}.js", base_name) } else { output };
            match std::fs::write(&out_file, &js_code) {
                Ok(_) => {
                    eprintln!("✓ Built JavaScript: {} ({} bytes)", out_file, js_code.len());
                    eprintln!("  Run with: node {}", out_file);
                }
                Err(e) => { eprintln!("Cannot write: {}", e); std::process::exit(1); }
            }
        }

        // ── C source ────────────────────────────────────
        "c" => {
            eprintln!("Compiling {} → C...", input);
            let c_code = match native_build::generate(&source) {
                Ok(c) => c,
                Err(e) => { eprintln!("Native code generation failed: {}", e); std::process::exit(1); }
            };

            let out_file = if output.is_empty() { format!("{}.c", base_name) } else { output };
            match std::fs::write(&out_file, &c_code) {
                Ok(_) => {
                    eprintln!("✓ Built C source: {} ({} bytes)", out_file, c_code.len());
                    eprintln!("  Compile: cc -O2 {} -o {} -lm", out_file, base_name);
                }
                Err(e) => { eprintln!("Cannot write: {}", e); std::process::exit(1); }
            }
        }

        // ── Native binary (compile via C → machine code) ──
        "native" | "bin" | "binary" | "exe" => {
            eprintln!("Compiling {} → native binary...", input);
            let out_file = if output.is_empty() { base_name.clone() } else { output };
            let input_path = std::fs::canonicalize(input).ok();
            let output_path = std::fs::canonicalize(&out_file).ok();
            if input_path.is_some() && input_path == output_path {
                eprintln!("native output must not overwrite its source");
                std::process::exit(1);
            }
            if let Err(e) = native_build::build(&source, std::path::Path::new(&out_file), release) {
                eprintln!("Native build failed: {}", e);
                std::process::exit(1);
            }
            eprintln!("Built native machine-code executable: {} ({})", out_file,
                      if release { "release -O3" } else { "debug -O0" });

        }

        // ── Bytecode (default) ──────────────────────────
        "mzbc" | "bytecode" => {
            eprintln!("Compiling {}...", input);
            let chunks = match compile_source(&source) {
                Ok(c) => c,
                Err(e) => { eprintln!("Compilation error: {}", e); std::process::exit(1); }
            };

            let total_ops: usize = chunks.iter().map(|c| c.code.len()).sum();
            let total_consts: usize = chunks.iter().map(|c| c.consts.len()).sum();
            eprintln!("  {} chunk(s), {} opcodes, {} constants", chunks.len(), total_ops, total_consts);

            let binary = match bytecode::serialize(&chunks, encrypt, password.as_deref()) {
                Ok(b) => b,
                Err(e) => { eprintln!("Serialization error: {}", e); std::process::exit(1); }
            };

            let out_file = if output.is_empty() { format!("{}.mzb", base_name) } else { output };
            match std::fs::write(&out_file, &binary) {
                Ok(_) => {
                    if encrypt {
                        eprintln!("✓ Built encrypted bytecode: {} ({} bytes)", out_file, binary.len());
                        eprintln!("  Run with: mozhi-fast run {} --password <pw>", out_file);
                    } else {
                        eprintln!("✓ Built bytecode: {} ({} bytes)", out_file, binary.len());
                        eprintln!("  Run with: mozhi-fast run {}", out_file);
                    }
                }
                Err(e) => { eprintln!("Cannot write: {}", e); std::process::exit(1); }
            }
        }
        _ => {
            eprintln!("Unknown build target: {}", target);
            std::process::exit(1);
        }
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
        eprintln!("Mozhi Fast v2.7.0 — Bytecode VM + Multi-target Compiler");
        eprintln!("");
        eprintln!("usage:");
        eprintln!("  mozhi-fast <file.mz>                    run a script (bytecode VM)");
        eprintln!("  mozhi-fast --native <file.mz>           run with native codegen");
        eprintln!("  mozhi-fast build <file.mz>              compile to bytecode (.mzb)");
        eprintln!("  mozhi-fast build <file.mz> --target js  compile to JavaScript (.js)");
        eprintln!("  mozhi-fast build <file.mz> --target c   compile to C (.c)");
        eprintln!("  mozhi-fast build <file.mz> --target native  compile to machine code binary");
        eprintln!("  mozhi-fast build <file.mz> --encrypt    encrypt bytecode (closed source)");
        eprintln!("  mozhi-fast run <file.mzb>               run compiled bytecode");
        eprintln!("  mozhi-fast add <spec>                   install a library");
        eprintln!("  mozhi-fast foreign-run <file> [args...] run C/C++/Rust/Python/Go/Zig source");
        eprintln!("");
        eprintln!("build targets:");
        eprintln!("  mzbc (default) — Mozhi bytecode (.mzb)");
        eprintln!("  js             — JavaScript (.js) — run with node");
        eprintln!("  c              — C source (.c) — compile with gcc/cc");
        eprintln!("  native         — Machine code binary — no interpreter needed");
        eprintln!("");
        eprintln!("examples:");
        eprintln!("  mozhi-fast hello.mz");
        eprintln!("  mozhi-fast build hello.mz                         # → hello.mzb");
        eprintln!("  mozhi-fast build hello.mz --target js             # → hello.js");
        eprintln!("  mozhi-fast build hello.mz --target native -o app  # → app (binary)");
        eprintln!("  mozhi-fast build hello.mz --encrypt               # → hello.mzb (encrypted)");
        std::process::exit(1);
    }

    match args[1].as_str() {
        "foreign-run" => {
            if args.len() < 3 { eprintln!("usage: mozhi-fast foreign-run <file.{{c,cpp,rs,py,go,zig}}> [args...]"); std::process::exit(2); }
            let options = foreign::RunOptions { args: args[3..].to_vec(), ..Default::default() };
            match foreign::run(&args[2], &options) {
                Ok(result) => {
                    print!("{}", result.stdout);
                    eprint!("{}", result.stderr);
                    std::process::exit(result.status_code.unwrap_or(1));
                }
                Err(error) => { eprintln!("{}", error); std::process::exit(1); }
            }
        }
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
