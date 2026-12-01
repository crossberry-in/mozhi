//! Deliberately strict project TOML subset, not a general TOML parser. Unknown
//! settings fail rather than silently changing legacy build/interpreter behavior.
use std::{collections::HashSet, fs::File, io::Read, path::PathBuf};
#[derive(Debug)]
pub struct Project {
    pub entry: PathBuf,
    pub output: Option<PathBuf>,
    pub standalone: bool,
    pub optimize: bool,
}
impl Default for Project {
    fn default() -> Self {
        Self {
            entry: "main.mz".into(),
            output: None,
            standalone: false,
            optimize: false,
        }
    }
}
fn string(v: &str) -> Result<String, String> {
    if v.len() < 2 {
        return Err("CFG001: expected quoted string".into());
    }
    let quote = v.as_bytes()[0];
    if !matches!(quote, b'\'' | b'"') || v.as_bytes()[v.len() - 1] != quote {
        return Err("CFG001: expected quoted string".into());
    }
    let body = &v[1..v.len() - 1];
    let mut out = String::new();
    let mut chars = body.chars();
    while let Some(c) = chars.next() {
        if c == quote as char {
            return Err("CFG001: unescaped quote".into());
        }
        if c == '\\' && quote == b'"' {
            out.push(match chars.next() {
                Some('\\') => '\\',
                Some('"') => '"',
                Some('n') => '\n',
                Some('t') => '\t',
                Some('r') => '\r',
                _ => return Err("CFG001: unsupported string escape".into()),
            });
        } else {
            out.push(c);
        }
    }
    if out.is_empty() || out.contains('\0') {
        return Err("CFG001: empty/NUL string".into());
    }
    Ok(out)
}
fn uncomment(line: &str) -> &str {
    let mut quote = None;
    let mut escaped = false;
    for (p, c) in line.char_indices() {
        if escaped {
            escaped = false;
            continue;
        }
        if quote == Some('"') && c == '\\' {
            escaped = true;
            continue;
        }
        if let Some(q) = quote {
            if c == q {
                quote = None;
            }
        } else if c == '"' || c == '\'' {
            quote = Some(c);
        } else if c == '#' {
            return &line[..p];
        }
    }
    line
}
fn parse(text: &str) -> Result<Project, String> {
    let mut p = Project::default();
    let mut section = "";
    let mut seen = HashSet::new();
    let mut sections = HashSet::new();
    for (line_no, line) in text.lines().enumerate() {
        let line = uncomment(line).trim();
        if line.is_empty() {
            continue;
        }
        if line.starts_with('[') {
            if !sections.insert(line) {
                return Err("CFG001: duplicate table".into());
            }
            section = match line {
                "[project]" => "project",
                "[build]" => "build",
                _ => {
                    return Err(format!(
                        "CFG001: unsupported TOML section at line {}",
                        line_no + 1
                    ))
                }
            };
            continue;
        }
        let (key, value) = line
            .split_once('=')
            .ok_or_else(|| format!("CFG001: expected key = value at line {}", line_no + 1))?;
        let key = key.trim();
        let value = value.trim();
        if !seen.insert((section, key)) {
            return Err(format!("CFG001: duplicate {section}.{key}"));
        }
        match (section, key) {
            ("project", "entry") => p.entry = string(value)?.into(),
            ("build", "output") => p.output = Some(string(value)?.into()),
            ("build", "mode") => {
                p.standalone=match string(value)?.as_str(){"mzx"=>false,"standalone"=>true,"native"=>return Err("CFG001: AOT/native mode not implemented; use standalone for embedded JIT".into()),"interpreter"=>return Err("CFG001: interpreter mode belongs to the 3.10 CLI; no VM fallback in native development toolchain".into()),_=>return Err("CFG001: mode must be mzx or standalone".into())};
            }
            ("build", "opt_level") => {
                p.optimize = match value {
                    "0" => false,
                    "1" => true,
                    _ => return Err("CFG001: opt_level must be 0 or 1".into()),
                };
            }
            ("project", "name" | "version" | "license" | "description") => {
                string(value)?;
            }
            _ => return Err(format!("CFG001: unsupported setting {section}.{key}")),
        }
    }
    Ok(p)
}
pub fn load() -> Result<Project, String> {
    let new = std::path::Path::new("mz.toml").try_exists().map_err(|e| format!("CFG001: {e}"))?;
    let old = std::path::Path::new("mozhi.toml").try_exists().map_err(|e| format!("CFG001: {e}"))?;
    if new && old { return Err("CFG001: both mz.toml and mozhi.toml exist; choose one manifest".into()); }
    let file = match File::open(if new { "mz.toml" } else { "mozhi.toml" }) {
        Ok(f) => f,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(Project::default()),
        Err(e) => return Err(format!("CFG001: {e}")),
    };
    let mut bytes = vec![];
    file.take(65537)
        .read_to_end(&mut bytes)
        .map_err(|e| format!("CFG001: {e}"))?;
    if bytes.len() > 65536 {
        return Err("CFG001: project file budget exceeded".into());
    }
    parse(std::str::from_utf8(&bytes).map_err(|_| "CFG001: project file must be UTF-8")?)
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn single_mode_and_unicode_paths() {
        let p=parse("[project]\nentry='src/தமிழ் # file.mz'\n[build]\nmode=\"standalone\"\noutput=\"my output/tool\"\nopt_level=1").unwrap();
        assert!(p.standalone && p.optimize);
        assert_eq!(p.entry, PathBuf::from("src/தமிழ் # file.mz"));
    }
    #[test]
    fn invalid_legacy_ambiguous_or_unknown_settings_fail() {
        for s in [
            "[build]\nmode=\"interpreter\"",
            "[build]\nmode=\"native\"",
            "[build]\nmode=true",
            "[build]\ninterpreter=true",
            "[build]\nmode=\"mzx\"\nmode=\"standalone\"",
            "[build]\nopt_level=3",
            "[build]\noutput=\"bad\"extra\"",
            "[unknown]",
        ] {
            assert!(parse(s).is_err(), "{s}");
        }
    }
    #[test]
    fn default_is_mzx_not_source_bundle() {
        let p = parse("").unwrap();
        assert!(!p.standalone);
        assert_eq!(p.entry, PathBuf::from("main.mz"));
    }
}
