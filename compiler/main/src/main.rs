//! Native development CLI. The 3.10 distribution is intentionally not replaced yet.
mod help;
mod project;
mod standalone;
mod stdin_source;
use mozhi_engine::{Engine, Limits};
use mozhi_mir::Module;
use std::{
    fs::{self, File, OpenOptions},
    io::{Read, Write},
    path::{Path, PathBuf},
    sync::atomic::{AtomicU64, Ordering},
};
fn read_bounded(path: &Path, max: usize) -> Result<Vec<u8>, String> {
    let f = File::open(path).map_err(|e| format!("CLI001: {}: {e}", path.display()))?;
    let mut b = vec![];
    f.take(max as u64 + 1)
        .read_to_end(&mut b)
        .map_err(|e| format!("CLI001: {e}"))?;
    if b.len() > max {
        return Err("CLI001: input budget exceeded".into());
    }
    Ok(b)
}
fn load(path: &Path) -> Result<Module, String> {
    let b = read_bounded(path, mozhi_mzx::MAX_FILE)?;
    if path.extension().is_some_and(|x| x == "mzx") || b.starts_with(b"MZX\0") {
        mozhi_mzx::decode_program(&b)
    } else {
        let s = std::str::from_utf8(&b).map_err(|_| "SRC001: invalid UTF-8 source")?;
        mozhi_frontend::compile(s)
    }
}
fn output(path: &Path, input: &Path, bytes: &[u8], executable: bool) -> Result<(), String> {
    if let (Ok(a), Ok(b)) = (fs::canonicalize(path), fs::canonicalize(input)) {
        if a == b {
            return Err("CLI002: output must not overwrite input".into());
        }
    }
    if let Ok(m) = fs::symlink_metadata(path) {
        if !m.is_file() || m.file_type().is_symlink() {
            return Err("CLI002: output must be a regular file, not a symlink".into());
        }
    }
    let parent = path
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    fs::create_dir_all(parent).map_err(|e| format!("CLI002: {e}"))?;
    static NONCE: AtomicU64 = AtomicU64::new(0);
    let tmp = parent.join(format!(
        ".mz-write-{}-{}",
        std::process::id(),
        NONCE.fetch_add(1, Ordering::Relaxed)
    ));
    struct Cleanup(PathBuf);
    impl Drop for Cleanup {
        fn drop(&mut self) {
            let _ = fs::remove_file(&self.0);
        }
    }
    let mut options = OpenOptions::new();
    options.write(true).create_new(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        options.mode(if executable { 0o755 } else { 0o644 });
    }
    let mut f = options.open(&tmp).map_err(|e| format!("CLI002: {e}"))?;
    let _cleanup = Cleanup(tmp.clone());
    f.write_all(bytes)
        .and_then(|_| f.sync_all())
        .map_err(|e| format!("CLI002: {e}"))?;
    drop(f);
    fs::rename(&tmp, path).map_err(|e| format!("CLI002: {e}"))
}
fn run(m: Module, limits: Limits, stats: bool) -> Result<(), String> {
    let e = Engine::new(m)?;
    let r = e.run(limits)?;
    std::io::stdout()
        .lock()
        .write_all(&r.output)
        .map_err(|e| format!("CLI003: stdout: {e}"))?;
    if stats {
        for (id, s) in e.stats().iter().enumerate() {
            eprintln!(
                "function={id} state={:?} compilations={} compile_ns={} code_bytes={}",
                s.state, s.compilations, s.compile_ns, s.code_bytes
            );
        }
        eprintln!("blocks={}", r.blocks);
    }
    Ok(())
}
fn help() {
    println!(
        "Mozhi {} — EXPERIMENTAL native scalar toolchain\n\
Not a full-language replacement for 3.10.0. -O0 (default), -O1 local constants/CFG. No VM fallback or external compiler.\n\
Usage: mz [--json] <command> <file> [options]\n\
  - [--fuel N] [--deny-output] [--stats] [-O0|-O1]  execute UTF-8 source from stdin\n\
  run [file.mz|file.mzx|-] [--fuel N] [--deny-output] [--stats]\n\
  build [file.mz|file.mzx|-] [-o output.mzx] [--standalone]\n\
  check <file.mz>    compile and verify, without executing\n\
  verify <file.mzx>  validate the MZX format and MIR, without executing\n\
  inspect <file.mzx> bounded non-executable format/MIR summary\n\
  build [file] --format mzx --mode portable [-o app.mzx]  package 2.0, scalar MIR only\n\
  build [file] --format bin --mode native [-o app]  host Linux standalone\n\
  mz app.mzx        execute legacy MIR or package 2.0 (no foreign adapters yet)\n\
  --version | --help\n\
Standalone means embedded lazy JIT, NOT AOT. See mz help standalone for startup/stripping. --native/AOT is not implemented.\n\
Stdin is source-only, max 1 MiB; build - requires -o. Stdin does not enable shell or HTTP access.\n\
Offline documentation: mz help [topic]; try universal, stdin, language, compiler, runtime, jit, mzx, build, run, install, examples.",
        env!("CARGO_PKG_VERSION")
    );
}
fn cli(args: &[String]) -> Result<(), String> {
    if args.is_empty() {
        help();
        return Ok(());
    }
    // `mz -` is a source-stream execution shorthand, not a filename. Keep
    // argument parsing and all runtime limits shared with the normal run path.
    let stdin_args;
    let args = if args[0] == "-" || (!args[0].starts_with('-') && Path::new(&args[0]).extension().is_some_and(|e| e == "mzx")) {
        stdin_args = std::iter::once("run".to_string())
            .chain(args.iter().cloned())
            .collect::<Vec<_>>();
        stdin_args.as_slice()
    } else {
        args
    };
    if args[0] == "help" {
        if args.len() > 2 {
            return Err("CLI004: usage: mz help [topic]".into());
        }
        print!(
            "{}",
            help::topic(args.get(1).map(String::as_str).unwrap_or("index"))?
        );
        return Ok(());
    }
    match args[0].as_str() {
        "--version" | "version" if args.len() == 1 => {
            println!("Mozhi {} (experimental native)", env!("CARGO_PKG_VERSION"));
            return Ok(());
        }
        "--help" | "help" if args.len() == 1 => {
            help();
            return Ok(());
        }
        _ => {}
    }
    let command = &args[0];
    if !matches!(
        command.as_str(),
        "run" | "build" | "check" | "verify" | "inspect"
    ) {
        return Err(format!("CLI003: unknown command '{command}'"));
    }
    let from_stdin = args.get(1).is_some_and(|s| s == "-");
    if from_stdin && !matches!(command.as_str(), "run" | "build" | "check") {
        return Err("CLI003: stdin is source-only; verify/inspect require an MZX file".into());
    }
    let explicit = args
        .get(1)
        .filter(|s| s.as_str() == "-" || !s.starts_with('-'));
    let config = if explicit.is_none() && matches!(command.as_str(), "run" | "build" | "check") {
        project::load()?
    } else {
        project::Project::default()
    };
    if explicit.is_none() && matches!(command.as_str(), "verify" | "inspect") {
        return Err("CLI003: command requires an MZX input file".into());
    }
    let input = explicit.map(PathBuf::from).unwrap_or(config.entry);
    let path = input.as_path();
    let mut out = config.output;
    let mut standalone = config.standalone;
    let mut stats = false;
    let mut optimize = config.optimize;
    let mut limits = Limits::default();
    let mut p = if explicit.is_some() { 2 } else { 1 };
    let mut output_flag = false;
    let mut format: Option<String> = None;
    let mut mode: Option<String> = None;
    let mut target: Option<String> = None;
    while p < args.len() {
        match args[p].as_str() {
            "-O0" if matches!(command.as_str(), "build" | "run" | "check") => optimize = false,
            "-O1" if matches!(command.as_str(), "build" | "run" | "check") => optimize = true,
            "--format" | "--mode" | "--target" if command == "build" => {
                let flag = args[p].as_str();
                p += 1;
                let value = args.get(p).ok_or_else(|| format!("CLI003: {flag} requires a value"))?;
                let slot = match flag { "--format" => &mut format, "--mode" => &mut mode, _ => &mut target };
                if slot.is_some() { return Err(format!("CLI003: duplicate {flag}")); }
                *slot = Some(value.clone());
            }
            "-o" if command == "build" => {
                p += 1;
                if output_flag {
                    return Err("CLI003: duplicate output option".into());
                }
                output_flag = true;
                out = Some(PathBuf::from(
                    args.get(p).ok_or("CLI003: -o requires a path")?,
                ));
            }
            "--standalone" if command == "build" => {
                if standalone {
                    return Err("CLI003: duplicate standalone flag".into());
                }
                standalone = true;
            }
            "--fuel" if command == "run" => {
                p += 1;
                limits.fuel = args
                    .get(p)
                    .ok_or("CLI003: missing fuel")?
                    .parse()
                    .map_err(|_| "CLI003: invalid fuel")?;
            }
            "--deny-output" if command == "run" => limits.allow_output = false,
            "--stats" if command == "run" => stats = true,
            "--native" => {
                return Err(
                    "CLI003: AOT is not implemented; --standalone embeds the lazy JIT".into(),
                )
            }
            x => return Err(format!("CLI003: unsupported/incomplete option '{x}'")),
        }
        p += 1;
    }
    let package_output = format.as_deref() == Some("mzx");
    if format.is_none() && (mode.is_some() || target.is_some()) {
        return Err("CLI003: --mode/--target require explicit --format".into());
    }
    if let Some(kind) = format.as_deref() {
        if standalone { return Err("CLI003: do not combine standalone project/flag mode with --format; use an explicit input or a mzx project mode".into()); }
        match kind {
            "mzx" => {
                if mode.as_deref().unwrap_or("portable") != "portable" || target.is_some() {
                    return Err("CLI003: phase 1 packages support --mode portable (Mozhi MIR only), without --target; native/both/WASM adapters not implemented".into());
                }
            }
            "bin" => {
                if mode.as_deref().unwrap_or("native") != "native" || target.is_some() {
                    return Err("CLI003: phase 1 bin output supports host Linux only, --mode native, without --target".into());
                }
                standalone = true;
            }
            "all" => return Err("CLI003: --format all/multi-target builds are not implemented; build mzx and host bin separately".into()),
            _ => return Err("CLI003: --format must be mzx or bin; all is not implemented yet".into()),
        }
    }
    // Validate all options before blocking for input. No implicit filename or
    // project output is appropriate for a source stream with no source path.
    if from_stdin && command == "build" && out.is_none() {
        return Err("CLI003: mz build - requires an explicit -o output path".into());
    }
    if from_stdin && out.as_deref() == Some(Path::new("-")) {
        return Err("CLI003: '-' is a source stream, not a build output path".into());
    }
    if command == "verify" || command == "inspect" {
        // Inspection is non-executing. Standalone images can be larger than MIR;
        // keep an independent bounded reader and validate their embedded payload.
        let mut probe = [0u8; 4];
        let n = File::open(path).and_then(|mut f| f.read(&mut probe))
            .map_err(|e| format!("CLI001: {e}"))?;
        if n == 4 && &probe == b"\x7fELF" {
            let image = read_bounded(path, 160 << 20)?;
            let m = standalone::decode_image(&image)?;
            println!("verified standalone ELF; embedded MIR 1.0; runtime ABI {}; functions {}; bytes {}; integrity CRC32 only, not signed; dependencies not certified", mozhi_mzx::RUNTIME_ABI, m.functions.len(), image.len());
            return Ok(());
        }
        let b = read_bounded(path, mozhi_mzx::MAX_FILE)?;
        let packaged = b.get(..6) == Some(&b"MZX\0\x02\0"[..]);
        let m = if packaged {
            let package = mozhi_mzx::package::decode(&b)?;
            println!("MZX package 2.0; name {}; profile {}; minimum runtime {}; artifact MIR 1.0; integrity SHA256; unsigned", package.manifest.name, package.manifest.profile, package.manifest.minimum_runtime);
            package.module
        } else { mozhi_mzx::decode(&b)? };
        if command == "verify" {
            println!(
                "verified: MZX {}.{} runtime ABI {}",
                mozhi_mzx::FORMAT_MAJOR,
                mozhi_mzx::FORMAT_MINOR,
                mozhi_mzx::RUNTIME_ABI
            );
        } else {
            let blocks: usize = m.functions.iter().map(|f| f.blocks.len()).sum();
            let instructions: usize = m
                .functions
                .iter()
                .flat_map(|f| &f.blocks)
                .map(|b| b.instructions.len())
                .sum();
            println!(
                "MZX {}.{}; ABI {}; functions {}; blocks {}; instructions {}; strings {}; bytes {}",
                mozhi_mzx::FORMAT_MAJOR,
                mozhi_mzx::FORMAT_MINOR,
                mozhi_mzx::RUNTIME_ABI,
                m.functions.len(),
                blocks,
                instructions,
                m.strings.len(),
                b.len()
            );
        }
        return Ok(());
    }
    let mut m = if from_stdin {
        stdin_source::compile(std::io::stdin().lock())?
    } else {
        load(path)?
    };
    if optimize {
        mozhi_optimizer::local_constants_and_cfg(&mut m)?;
    }
    match command.as_str() {
        "run" => run(m, limits, stats).map_err(|error| {
            if from_stdin {
                format!("<stdin>: {error}")
            } else {
                error
            }
        }),
        "check" => {
            m.verify()?;
            println!("checked (experimental scalar profile)");
            Ok(())
        }
        "build" => {
            let data = if package_output {
                // A bounded canonical name, not a filesystem path in the package.
                let name = path.file_stem().and_then(|s| s.to_str()).filter(|s| *s != "-").unwrap_or("app");
                mozhi_mzx::package::encode(&m, name)?
            } else { mozhi_mzx::encode(&m)? };
            let output_path = out
                .unwrap_or_else(|| path.with_extension(if standalone { "native" } else { "mzx" }));
            let bytes = if standalone {
                if !cfg!(all(
                    target_os = "linux",
                    any(target_arch = "x86_64", target_arch = "aarch64")
                )) {
                    return Err("CLI003: standalone target unsupported".into());
                }
                let exe = std::env::current_exe().map_err(|e| e.to_string())?;
                standalone::build(read_bounded(&exe, 128 << 20)?, &data)?
            } else {
                data
            };
            output(&output_path, path, &bytes, standalone)?;
            println!("built {} (experimental)", output_path.display());
            Ok(())
        }
        _ => unreachable!(),
    }
}
fn json_escape(s: &str) -> String {
    let mut out = String::from("\"");
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if c < ' ' => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out.push('"');
    out
}
fn main() {
    // Select program startup before argument decoding, project lookup or CLI help.
    // Marked executables fail closed if the embedded program is damaged/missing.
    match standalone::is_standalone() {
        Ok(true) => {
            if let Err(e) = standalone::entry() {
                eprintln!("{e}");
                std::process::exit(1);
            }
            return;
        }
        Ok(false) => {}
        Err(e) => {
            eprintln!("{e}");
            std::process::exit(1);
        }
    }
    let mut args: Vec<String> = match std::env::args_os()
        .skip(1)
        .map(|s| s.into_string())
        .collect::<Result<_, _>>()
    {
        Ok(args) => args,
        Err(_) => {
            eprintln!("CLI003: arguments/paths must be UTF-8");
            std::process::exit(1);
        }
    };
    let json = args.first().is_some_and(|x| x == "--json");
    if json {
        args.remove(0);
    }
    if let Err(e) = cli(&args) {
        if json {
            eprintln!("{{\"error\":{},\"experimental\":true}}", json_escape(&e));
        } else {
            eprintln!("{e}");
        }
        std::process::exit(1);
    }
}
