//! Native development CLI. The 3.10 distribution is intentionally not replaced yet.
mod help;
mod project;
use mozhi_engine::{Engine, Limits};
use mozhi_mir::Module;
use std::{
    fs::{self, File, OpenOptions},
    io::{Read, Seek, SeekFrom, Write},
    path::{Path, PathBuf},
    sync::atomic::{AtomicU64, Ordering},
};
const EMBED: &[u8; 8] = b"MZEMBED\0";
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
        mozhi_mzx::decode(&b)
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
fn embedded() -> Result<Option<Module>, String> {
    let mut f = File::open(std::env::current_exe().map_err(|e| format!("CLI001: {e}"))?)
        .map_err(|e| format!("CLI001: {e}"))?;
    let n = f.metadata().map_err(|e| format!("CLI001: {e}"))?.len();
    if n < 24 {
        return Ok(None);
    }
    f.seek(SeekFrom::End(-24)).map_err(|e| e.to_string())?;
    let mut footer = [0; 24];
    f.read_exact(&mut footer).map_err(|e| e.to_string())?;
    if &footer[..8] != EMBED {
        return Ok(None);
    }
    let len = u64::from_le_bytes(footer[8..16].try_into().unwrap());
    if footer[16..20] != 1u32.to_le_bytes()
        || footer[20..] != [0; 4]
        || len > mozhi_mzx::MAX_FILE as u64
        || len > n - 24
    {
        return Err("MZX001: malformed embedded trailer".into());
    }
    f.seek(SeekFrom::Start(n - 24 - len))
        .map_err(|e| e.to_string())?;
    let mut b = vec![0; len as usize];
    f.read_exact(&mut b).map_err(|e| e.to_string())?;
    Ok(Some(mozhi_mzx::decode(&b)?))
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
  run [file.mz|file.mzx] [--fuel N] [--deny-output] [--stats]\n\
  build [file.mz|file.mzx] [-o output.mzx] [--standalone]\n\
  check <file.mz>    compile and verify, without executing\n\
  verify <file.mzx>  validate the MZX format and MIR, without executing\n\
  inspect <file.mzx> bounded non-executable format/MIR summary\n\
  --version | --help\n\
Standalone means embedded lazy JIT, NOT AOT. --native/AOT is not implemented.\n\
Offline documentation: mz help [topic]; try language, compiler, runtime, jit, mzx, build, run, install, examples.",
        env!("CARGO_PKG_VERSION")
    );
}
fn cli(args: &[String]) -> Result<(), String> {
    if let Some(m) = embedded()? {
        return run(m, Limits::default(), false);
    }
    if args.is_empty() {
        help();
        return Ok(());
    }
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
    let explicit = args.get(1).filter(|s| !s.starts_with('-'));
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
    while p < args.len() {
        match args[p].as_str() {
            "-O0" if matches!(command.as_str(), "build" | "run" | "check") => optimize = false,
            "-O1" if matches!(command.as_str(), "build" | "run" | "check") => optimize = true,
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
    if command == "verify" || command == "inspect" {
        let b = read_bounded(path, mozhi_mzx::MAX_FILE)?;
        let m = mozhi_mzx::decode(&b)?;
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
    let mut m = load(path)?;
    if optimize {
        mozhi_optimizer::local_constants_and_cfg(&mut m)?;
    }
    match command.as_str() {
        "run" => run(m, limits, stats),
        "check" => {
            m.verify()?;
            println!("checked (experimental scalar profile)");
            Ok(())
        }
        "build" => {
            let data = mozhi_mzx::encode(&m)?;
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
                let mut b = read_bounded(&exe, 128 << 20)?;
                b.extend(&data);
                b.extend(EMBED);
                b.extend((data.len() as u64).to_le_bytes());
                b.extend(1u32.to_le_bytes());
                b.extend(0u32.to_le_bytes());
                b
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
