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
    } else if is_interchange(path, &b) {
        let s = std::str::from_utf8(&b).map_err(|_| "MIR002: interchange is not UTF-8")?;
        mozhi_mir::interchange::from_interchange(s)
    } else {
        let s = std::str::from_utf8(&b).map_err(|_| "SRC001: invalid UTF-8 source")?;
        mozhi_frontend::compile(s)
    }
}
/// Interchange inputs are recognized by the documented extension or by
/// content sniffing, so `mz run program.mir.json` works without flags.
fn is_interchange(path: &Path, b: &[u8]) -> bool {
    let by_ext = path
        .file_name()
        .and_then(|n| n.to_str())
        .is_some_and(|n| n.ends_with(".mir.json"));
    let by_magic = b.starts_with(b"{\"format\":\"mozhi-mir-interchange\"")
        || b.trim_ascii_start().starts_with(b"{\"format\":\"mozhi-mir-interchange\"");
    by_ext || by_magic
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
  export <file> [-o out.mir.json]  write the versioned MIR interchange v1\n\
  build <file> --backend=mozhi|rust|both --target=arm64|x86_64 --mode=native\n\
                     drive the Mozhi-written backend (native/); rust stays\n\
                     the default and the fallback\n\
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
        "run" | "build" | "check" | "verify" | "inspect" | "export"
    ) {
        return Err(format!("CLI003: unknown command '{command}'"));
    }
    // Spec-style `--flag=value` is accepted for the backend build options,
    // alongside the space-separated form (`--backend mozhi`). Splitting is
    // purely syntactic; validation below is unchanged.
    let norm: Vec<String> = args
        .iter()
        .flat_map(|a| {
            let split = ["--backend=", "--target=", "--mode=", "--format="]
                .iter()
                .find_map(|pfx| a.strip_prefix(pfx).map(|v| (&pfx[..pfx.len() - 1], v)));
            match split {
                Some((flag, value)) => vec![flag.to_string(), value.to_string()],
                None => vec![a.clone()],
            }
        })
        .collect();
    let from_stdin = args.get(1).is_some_and(|s| s == "-");
    if from_stdin && !matches!(command.as_str(), "run" | "build" | "check" | "export") {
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
    let mut backend: Option<String> = None;
    while p < norm.len() {
        match norm[p].as_str() {
            "-O0" if matches!(command.as_str(), "build" | "run" | "check") => optimize = false,
            "-O1" if matches!(command.as_str(), "build" | "run" | "check") => optimize = true,
            "--format" | "--mode" | "--target" if command == "build" => {
                let flag = norm[p].as_str();
                p += 1;
                let value = norm.get(p).ok_or_else(|| format!("CLI003: {flag} requires a value"))?;
                let slot = match flag { "--format" => &mut format, "--mode" => &mut mode, _ => &mut target };
                if slot.is_some() { return Err(format!("CLI003: duplicate {flag}")); }
                *slot = Some(value.clone());
            }
            "-o" if matches!(command.as_str(), "build" | "export") => {
                p += 1;
                if output_flag {
                    return Err("CLI003: duplicate output option".into());
                }
                output_flag = true;
                out = Some(PathBuf::from(
                    norm.get(p).ok_or("CLI003: -o requires a path")?,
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
                limits.fuel = norm
                    .get(p)
                    .ok_or("CLI003: missing fuel")?
                    .parse()
                    .map_err(|_| "CLI003: invalid fuel")?;
            }
            "--backend" if command == "build" => {
                p += 1;
                let value = norm.get(p).ok_or("CLI003: --backend requires a value")?;
                if backend.is_some() {
                    return Err("CLI003: duplicate --backend".into());
                }
                if !matches!(value.as_str(), "rust" | "mozhi" | "both") {
                    return Err("CLI003: --backend must be rust, mozhi or both".into());
                }
                backend = Some(value.clone());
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
    if backend.is_none() && format.is_none() && (mode.is_some() || target.is_some()) {
        return Err("CLI003: --mode/--target require explicit --format".into());
    }
    if backend.is_some() && command != "build" {
        return Err("CLI003: --backend requires 'mz build'".into());
    }
    if backend.is_some() {
        // Backend builds are native executables; --mode=native is accepted for
        // spec compatibility, anything else (or --format) does not apply.
        if let Some(md) = mode.as_deref() {
            if md != "native" {
                return Err(format!("CLI003: backend builds support --mode native only (got '{md}')"));
            }
        }
        if format.is_some() {
            return Err("CLI003: --format does not apply to backend builds".into());
        }
    }
    if let Some(b) = backend.as_deref() {
        if b != "rust" && !matches!(target.as_deref(), Some("arm64") | Some("x86_64") | Some("riscv64") | None) {
            return Err(format!("CLI003: backend '{b}' does not support target '{}'", target.as_deref().unwrap_or("")));
        }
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
        "export" => {
            // Versioned interchange for the Mozhi-written backend (native/).
            m.verify()?;
            let output_path = out.unwrap_or_else(|| {
                let mut s = path.to_path_buf().into_os_string();
                s.push(".mir.json");
                PathBuf::from(s)
            });
            let text = mozhi_mir::interchange::to_interchange(&m);
            output(&output_path, path, text.as_bytes(), false)?;
            println!("exported {} (interchange v{})", output_path.display(), mozhi_mir::interchange::FORMAT_VERSION);
            Ok(())
        }
        "build" => {
            if backend.is_some() && !from_stdin {
                return native_backend::build(
                    path,
                    &m,
                    backend.as_deref().unwrap(),
                    target.as_deref().unwrap_or(host_target()),
                    optimize,
                    out.as_deref(),
                );
            }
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
/// Host target name used when --target is omitted.
fn host_target() -> &'static str {
    if cfg!(target_arch = "aarch64") {
        "arm64"
    } else {
        "x86_64"
    }
}
/// Bridge between the Rust toolchain and the Mozhi-written backend (native/).
/// The backend itself is .mz code executed by the interpreter; from here it is
/// driven as a deterministic, sandboxed subprocess. The Rust backend stays the
/// default and the fallback for every failure path.
mod native_backend {
    use super::{output, read_bounded};
    use mozhi_mir::Module;
    use std::path::{Path, PathBuf};
    use std::process::Command;

    struct Toolchain {
        interpreter: Option<PathBuf>,
        backend_dir: PathBuf,
    }

    fn discover() -> Result<Toolchain, String> {
        // native/ lives at the repository root, three levels above compiler/main.
        let backend_dir = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../native");
        let backend_dir = backend_dir.canonicalize().unwrap_or(backend_dir);
        let interpreter = std::env::var_os("MOZHI_INTERPRETER")
            .map(PathBuf::from)
            .or_else(|| which("mozhi"))
            .or_else(|| which("mz"))
            .or_else(|| {
                let repo = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../interpreter/build/mozhi");
                repo.canonicalize().ok()
            });
        Ok(Toolchain { interpreter, backend_dir })
    }

    fn which(name: &str) -> Option<PathBuf> {
        let paths = std::env::var_os("PATH")?;
        for dir in std::env::split_paths(&paths) {
            let candidate = dir.join(name);
            if candidate.is_file() {
                return Some(candidate);
            }
        }
        None
    }

    fn run_mozhi_backend(
        tool: &Toolchain,
        interchange: &Path,
        target: &str,
        opt: &str,
        out_s: &Path,
        workdir: &Path,
    ) -> Result<String, String> {
        let interpreter = tool
            .interpreter
            .as_ref()
            .ok_or("BLD001: backend=mozhi needs the Mozhi interpreter (set MOZHI_INTERPRETER or put 'mozhi' on PATH)")?;
        let main_mz = tool.backend_dir.join("main.mz");
        if !main_mz.is_file() {
            return Err(format!("BLD001: Mozhi backend entry not found: {}", main_mz.display()));
        }
        let out_str = out_s.to_str().ok_or("BLD001: output path must be UTF-8")?;
        let in_str = interchange.to_str().ok_or("BLD001: interchange path must be UTF-8")?;
        // The interpreter resolves `import` against its working directory, so
        // the backend is driven from native/ exactly like the test runner;
        // --cwd re-roots the fs sandbox at the user's build directory, which
        // must contain the interchange and receive the assembly output.
        let out_run = Command::new(interpreter)
            .arg(&main_mz)
            .args([
                "build",
                in_str,
                "--cwd",
                workdir.to_str().ok_or("BLD001: workdir path must be UTF-8")?,
                "--target",
                target,
                "--opt",
                opt,
                "--out",
                out_str,
            ])
            .current_dir(&tool.backend_dir)
            .env_remove("MOZHI_FUEL")
            .output()
            .map_err(|e| format!("BLD001: cannot run Mozhi backend: {e}"))?;
        let stdout = String::from_utf8_lossy(&out_run.stdout).to_string();
        if !out_run.status.success() {
            let stderr = String::from_utf8_lossy(&out_run.stderr);
            let detail = stdout.trim();
            return Err(format!(
                "BLD001: Mozhi backend failed: {}{}",
                if detail.is_empty() { stderr.trim() } else { detail },
                ""
            ));
        }
        Ok(stdout)
    }

    fn assemble_and_link(
        asm: &Path,
        exe: &Path,
        target: &str,
    ) -> Result<(), String> {
        // Cross gcc when installed; zig cc is the portable fallback that
        // assembles .s for every supported triple from one toolchain.
        let (gcc, triple): (&str, &str) = match target {
            "arm64" => ("aarch64-linux-gnu-gcc", "aarch64-linux-musl"),
            "riscv64" => ("riscv64-linux-gnu-gcc", "riscv64-linux-musl"),
            "x86_64" => ("cc", ""),
            other => return Err(format!("BLD001: no assembler driver for target '{other}'")),
        };
        if triple.is_empty() || which(gcc).is_some() {
            let extra: &[&str] = if triple.is_empty() { &["-O2"] } else { &["-static", "-O2"] };
            let status = Command::new(gcc)
                .args(extra)
                .arg(asm)
                .arg("-o")
                .arg(exe)
                .status()
                .map_err(|e| format!("BLD001: cannot run '{gcc}' ({e}); install the target C toolchain"))?;
            if !status.success() {
                return Err(format!("BLD001: '{gcc}' failed to assemble {}", asm.display()));
            }
            return Ok(());
        }
        let zig = std::env::var_os("MOZHI_ZIG")
            .map(PathBuf::from)
            .or_else(|| which("zig"))
            .ok_or_else(|| format!("BLD001: no cross assembler for target '{target}'; install the target gcc or zig"))?;
        let status = Command::new(zig)
            .args(["cc", "-target", triple, "-O2"])
            .arg(asm)
            .arg("-o")
            .arg(exe)
            .status()
            .map_err(|e| format!("BLD001: cannot run zig cc ({e})"))?;
        if !status.success() {
            return Err(format!("BLD001: zig cc failed to assemble {}", asm.display()));
        }
        Ok(())
    }

    fn run_and_capture(exe: &Path, workdir: &Path) -> Result<(i32, String, String), String> {
        let out = Command::new(exe)
            .current_dir(workdir)
            .output()
            .map_err(|e| format!("BLD001: cannot execute {}: {e}", exe.display()))?;
        Ok((
            out.status.code().unwrap_or(-1),
            String::from_utf8_lossy(&out.stdout).to_string(),
            String::from_utf8_lossy(&out.stderr).to_string(),
        ))
    }

    /// Cross-target differential runs go through qemu-user; the emulator is
    /// discovered from MOZHI_QEMU_<ARCH> or PATH. None found -> Ok(None), so
    /// the caller reports execution as skipped instead of failing the build
    /// (assembly + link already verified the target pipeline).
    fn run_target_capture(
        exe: &Path,
        workdir: &Path,
        target: &str,
    ) -> Result<Option<(i32, String, String)>, String> {
        let host_matches = (target == "x86_64" && !cfg!(target_arch = "aarch64"))
            || (target == "arm64" && cfg!(target_arch = "aarch64"));
        if host_matches {
            return Ok(Some(run_and_capture(exe, workdir)?));
        }
        let qemu = match target {
            "arm64" => std::env::var_os("MOZHI_QEMU_AARCH64").map(PathBuf::from),
            "riscv64" => std::env::var_os("MOZHI_QEMU_RISCV64").map(PathBuf::from),
            _ => None,
        }
        .or_else(|| which(match target {
            "arm64" => "qemu-aarch64",
            "riscv64" => "qemu-riscv64",
            _ => "qemu-x86_64",
        }));
        let Some(qemu) = qemu else { return Ok(None) };
        let out = Command::new(qemu.clone())
            .arg(exe)
            .current_dir(workdir)
            .output()
            .map_err(|e| format!("BLD001: cannot execute {} under {}: {e}", exe.display(), qemu.display()))?;
        Ok(Some((
            out.status.code().unwrap_or(-1),
            String::from_utf8_lossy(&out.stdout).to_string(),
            String::from_utf8_lossy(&out.stderr).to_string(),
        )))
    }

    pub fn build(
        input: &Path,
        m: &Module,
        backend: &str,
        target: &str,
        optimize: bool,
        out_flag: Option<&Path>,
    ) -> Result<(), String> {
        let tool = discover()?;
        let workdir = std::env::current_dir().map_err(|e| format!("BLD001: {e}"))?;
        let stem = input
            .file_stem()
            .and_then(|s| s.to_str())
            .filter(|s| *s != "-")
            .unwrap_or("app")
            .to_string();
        let opt = if optimize { "O1" } else { "O0" };

        // 1. Verified interchange export (the single Rust → Mozhi channel).
        m.verify()?;
        let interchange_path = workdir.join(format!(".{stem}.mir.json"));
        output(
            &interchange_path,
            input,
            mozhi_mir::interchange::to_interchange(m).as_bytes(),
            false,
        )?;

        let mozhi_out = match out_flag {
            Some(p) => p.to_path_buf(),
            None => workdir.join(format!("{stem}-{target}")),
        };
        let rust_out = workdir.join(format!("{stem}-rust"));

        match backend {
            "mozhi" => {
                let asm = workdir.join(format!("{stem}-{target}.s"));
                let log = run_mozhi_backend(&tool, &interchange_path, target, opt, &asm, &workdir)?;
                if !log.trim().is_empty() {
                    print!("{log}");
                }
                assemble_and_link(&asm, &mozhi_out, target)?;
                println!("built {} (backend=mozhi, target={target}, {opt})", mozhi_out.display());
                Ok(())
            }
            "rust" => {
                let rust_target = match out_flag {
                    Some(p) => p.to_path_buf(),
                    None => rust_out,
                };
                build_rust(&rust_target, input, m)?;
                println!("built {} (backend=rust)", rust_target.display());
                Ok(())
            }
            "both" => {
                // Differential build: same interchange through both backends,
                // then behavioral comparison of the two executables. Cross
                // targets run under qemu-user when an emulator is available;
                // otherwise execution is skipped and reported honestly.
                build_rust(&rust_out, input, m)?;
                let asm = workdir.join(format!("{stem}-{target}.s"));
                run_mozhi_backend(&tool, &interchange_path, target, opt, &asm, &workdir)?;
                assemble_and_link(&asm, &mozhi_out, target)?;
                // The Rust output is always a host binary (lazy JIT image);
                // only the Mozhi side needs target-aware execution.
                let r = run_and_capture(&rust_out, &workdir)?;
                let z = run_target_capture(&mozhi_out, &workdir, target)?;
                match z {
                    Some(z) => {
                        let (match_status, match_stdout, match_stderr) =
                            (r.0 == z.0, r.1 == z.1, r.2 == z.2);
                        println!(
                            "differential: exit {} stdout {} stderr {}",
                            if match_status { "match" } else { "MISMATCH" },
                            if match_stdout { "match" } else { "MISMATCH" },
                            if match_stderr { "match" } else { "MISMATCH" }
                        );
                        if !(match_status && match_stdout && match_stderr) {
                            return Err(format!(
                                "BLD001: differential mismatch rust={} mozhi={}",
                                rust_out.display(),
                                mozhi_out.display()
                            ));
                        }
                        println!("built {} (backend=both, outputs equivalent)", mozhi_out.display());
                        Ok(())
                    }
                    _ => {
                        println!(
                            "differential: execution skipped (no emulator for {target}; assembly verified)"
                        );
                        println!("built {} (backend=both, target={target}, {opt})", mozhi_out.display());
                        Ok(())
                    }
                }
            }
            _ => Err("CLI003: unreachable backend".into()),
        }
    }

    fn build_rust(out: &Path, input: &Path, m: &Module) -> Result<(), String> {
        // The existing Rust path: MZX package + standalone image with the lazy JIT.
        let data = mozhi_mzx::encode(m)?;
        let mz_cli = std::env::current_exe().map_err(|e| e.to_string())?;
        let image = super::standalone::build(read_bounded(&mz_cli, 128 << 20)?, &data)?;
        output(out, input, &image, true)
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
