//! Mz-FLI runtime process adapter.
//!
//! Foreign runtimes stay outside the Mozhi process. C/C++/Rust/Go/Zig are
//! compiled on demand; Python is executed by its configured interpreter.
//! No shell is involved, and arguments are passed as argv entries.

use std::collections::hash_map::DefaultHasher;
use std::ffi::OsStr;
use std::hash::{Hash, Hasher};
use std::path::{Path, PathBuf};
use std::process::{Command, Output};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Language { C, Cpp, Rust, Python, Go, Zig }

#[derive(Debug, Clone, Default)]
pub struct RunOptions {
    pub cwd: Option<PathBuf>,
    pub args: Vec<String>,
    pub tool: Option<PathBuf>,
}

#[derive(Debug)]
pub struct RunResult {
    pub language: Language,
    pub source: PathBuf,
    pub executable: Option<PathBuf>,
    pub status_code: Option<i32>,
    pub stdout: String,
    pub stderr: String,
}

fn language_for(path: &Path) -> Result<Language, String> {
    match path.extension().and_then(OsStr::to_str).unwrap_or("").to_ascii_lowercase().as_str() {
        "c" => Ok(Language::C),
        "cc" | "cpp" | "cxx" | "c++" => Ok(Language::Cpp),
        "rs" => Ok(Language::Rust),
        "py" => Ok(Language::Python),
        "go" => Ok(Language::Go),
        "zig" => Ok(Language::Zig),
        ext => Err(format!("Mz-FLI: unsupported source extension '.{}'", ext)),
    }
}

fn tool_name(lang: Language) -> &'static str {
    match lang {
        Language::C => "cc",
        Language::Cpp => "c++",
        Language::Rust => "rustc",
        Language::Python => "python3",
        Language::Go => "go",
        Language::Zig => "zig",
    }
}

fn cache_executable(source: &Path, lang: Language) -> Result<PathBuf, String> {
    let metadata = std::fs::metadata(source).map_err(|e| e.to_string())?;
    let mut hasher = DefaultHasher::new();
    source.hash(&mut hasher);
    metadata.len().hash(&mut hasher);
    metadata.modified().ok().hash(&mut hasher);
    lang.hash(&mut hasher);
    let dir = std::env::temp_dir().join("mozhi-fli").join(format!("{:016x}", hasher.finish()));
    std::fs::create_dir_all(&dir).map_err(|e| format!("Mz-FLI: cannot create cache: {}", e))?;
    #[cfg(windows)]
    let name = "program.exe";
    #[cfg(not(windows))]
    let name = "program";
    Ok(dir.join(name))
}

fn compile(source: &Path, lang: Language, output: &Path, tool: Option<&Path>) -> Result<(), String> {
    let compiler = tool.map(PathBuf::from).unwrap_or_else(|| PathBuf::from(tool_name(lang)));
    let mut cmd = Command::new(compiler);
    match lang {
        Language::C => { cmd.arg(source).args(["-O2", "-std=c11", "-o"]).arg(output); }
        Language::Cpp => { cmd.arg(source).args(["-O2", "-std=c++17", "-o"]).arg(output); }
        Language::Rust => { cmd.arg(source).args(["-O", "-o"]).arg(output); }
        Language::Go => { cmd.args(["build", "-o"]).arg(output).arg(source); }
        Language::Zig => { cmd.arg("build-exe").arg(source).arg("-O").arg("ReleaseFast").arg(format!("-femit-bin={}", output.display())); }
        Language::Python => return Ok(()),
    }
    let result = cmd.output().map_err(|e| format!("Mz-FLI: cannot start {}: {}", tool_name(lang), e))?;
    if !result.status.success() {
        return Err(format!("Mz-FLI compile failed ({}):\n{}", result.status,
            String::from_utf8_lossy(&result.stderr)));
    }
    Ok(())
}

/// Run one foreign source file as a standalone program.
///
/// This is a process adapter, not in-process function FFI. The next layer can
/// expose a JSON-lines worker protocol over this boundary without changing
/// the Mozhi VM's value representation or native AOT backend.
pub fn run(source: impl AsRef<Path>, options: &RunOptions) -> Result<RunResult, String> {
    let source = source.as_ref().canonicalize()
        .map_err(|e| format!("Mz-FLI: source file not found: {}", e))?;
    if !source.is_file() { return Err(format!("Mz-FLI: not a file: {}", source.display())); }
    let lang = language_for(&source)?;
    let cwd = options.cwd.clone()
        .or_else(|| source.parent().map(Path::to_path_buf))
        .unwrap_or(std::env::current_dir().map_err(|e| e.to_string())?);

    let (program, executable) = if lang == Language::Python {
        (options.tool.clone().unwrap_or_else(|| PathBuf::from("python3")), None)
    } else {
        let exe = cache_executable(&source, lang)?;
        if !exe.is_file() { compile(&source, lang, &exe, options.tool.as_deref())?; }
        (exe.clone(), Some(exe))
    };

    let mut command = Command::new(&program);
    if lang == Language::Python { command.arg(&source); }
    command.args(&options.args).current_dir(&cwd);
    let output: Output = command.output()
        .map_err(|e| format!("Mz-FLI: cannot execute {}: {}", program.display(), e))?;

    Ok(RunResult {
        language: lang,
        source,
        executable,
        status_code: output.status.code(),
        stdout: String::from_utf8_lossy(&output.stdout).into_owned(),
        stderr: String::from_utf8_lossy(&output.stderr).into_owned(),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn recognizes_all_initial_languages() {
        assert_eq!(language_for(Path::new("a.c")).unwrap(), Language::C);
        assert_eq!(language_for(Path::new("a.cpp")).unwrap(), Language::Cpp);
        assert_eq!(language_for(Path::new("a.rs")).unwrap(), Language::Rust);
        assert_eq!(language_for(Path::new("a.py")).unwrap(), Language::Python);
        assert_eq!(language_for(Path::new("a.go")).unwrap(), Language::Go);
        assert_eq!(language_for(Path::new("a.zig")).unwrap(), Language::Zig);
    }

    #[test]
    fn rejects_unknown_extensions() {
        assert!(language_for(Path::new("a.mz")).is_err());
        assert!(language_for(Path::new("a.txt")).is_err());
    }
}
