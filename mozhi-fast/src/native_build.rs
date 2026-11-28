//! Ahead-of-time scalar compiler. Unsupported language features fail closed;
//! unlike the older experimental JIT, this path never silently drops imports.
#[path = "native_build/integer.rs"]
mod integer;

use crate::ast::{Expr, Stmt};
use crate::lexer::Lexer;
use crate::parser::Parser;
use crate::token::Tok;
use std::collections::{HashMap, HashSet};
use std::path::Path;
use std::process::Command;

fn quote(s: &str) -> String {
    let mut out = String::from("\"");
    for b in s.bytes() {
        match b {
            b'"' => out.push_str("\\\""),
            b'\\' => out.push_str("\\\\"),
            32..=126 => out.push(b as char),
            _ => out.push_str(&format!("\\{:03o}", b)),
        }
    }
    out.push('"');
    out
}

struct Emitter {
    functions: HashMap<String, usize>,
    scopes: Vec<HashMap<String, bool>>, // true = immutable
    loops: usize,
    in_function: bool,
}
impl Emitter {
    fn lookup(&self, name: &str) -> Option<bool> {
        self.scopes.iter().rev().find_map(|s| s.get(name).copied())
    }
    fn expr(&self, e: &Expr) -> Result<String, String> {
        Ok(match e {
            Expr::Int(n) if (*n as i128).abs() <= 9_007_199_254_740_991 => format!("{}.0", n),
            Expr::Float(n) if n.is_finite() => format!("{:.17e}", n),
            Expr::Bool(b) => if *b { "1.0" } else { "0.0" }.into(),
            Expr::Ident(n) if self.lookup(n).is_some() => format!("mzv_{}", n),
            Expr::Prefix(op, value) => {
                let op = match op { Tok::Minus => "-", Tok::Bang => "!", _ => return Err("unsupported native unary operator".into()) };
                format!("({}({}))", op, self.expr(value)?)
            }
            Expr::Infix(a, op, b) => {
                let a = self.expr(a)?;
                let b = self.expr(b)?;
                match op {
                    Tok::Power => format!("pow({}, {})", a, b),
                    Tok::Mod => format!("fmod({}, {})", a, b),
                    _ => {
                        let op = match op {
                            Tok::Plus => "+", Tok::Minus => "-", Tok::Star => "*", Tok::Slash => "/",
                            Tok::Eq => "==", Tok::Ne => "!=", Tok::Lt => "<", Tok::Le => "<=",
                            Tok::Gt => ">", Tok::Ge => ">=", Tok::And => "&&", Tok::Or => "||",
                            _ => return Err("unsupported native binary operator".into()),
                        };
                        format!("(({}) {} ({}))", a, op, b)
                    }
                }
            }
            Expr::Assign(target, value) => {
                let name = match &**target { Expr::Ident(n) => n, _ => return Err("native assignment requires a numeric variable".into()) };
                if self.lookup(name) != Some(false) { return Err(format!("native assignment to undeclared/constant '{}'", name)); }
                format!("(mzv_{} = {})", name, self.expr(value)?)
            }
            Expr::Call(f, args) => {
                let name = match &**f { Expr::Ident(n) => n, _ => return Err("native calls must name a function".into()) };
                if self.lookup(name).is_some() {
                    return Err(format!("native function '{}' is shadowed by a variable", name));
                }
                let (symbol, arity) = if let Some(arity) = self.functions.get(name) {
                    (format!("mzf_{}", name), *arity)
                } else {
                    let (symbol, arity) = match name.as_str() {
                        "sqrt" => ("sqrt", 1), "abs" => ("fabs", 1), "floor" => ("floor", 1),
                        "ceil" => ("ceil", 1), "round" => ("round", 1), "exp" => ("exp", 1),
                        "log" | "ln" => ("log", 1), "pow" => ("pow", 2),
                        "min" => ("fmin", 2), "max" => ("fmax", 2),
                        "int" => ("trunc", 1), "float" => ("mz_identity", 1),
                        _ => return Err(format!("unsupported native function '{}'", name)),
                    };
                    (symbol.into(), arity)
                };
                if args.len() != arity { return Err(format!("native function '{}' expects {} arguments", name, arity)); }
                let values: Result<Vec<_>, _> = args.iter().map(|a| self.expr(a)).collect();
                format!("{}({})", symbol, values?.join(", "))
            }
            _ => return Err("native mode supports numeric scalars/functions/control flow and literal print strings only; use interpreter mode for imports, arrays, maps, closures and full 64-bit integers".into()),
        })
    }
    fn block(&mut self, stmts: &[Stmt]) -> Result<String, String> {
        self.scopes.push(HashMap::new());
        let result = self.statements(stmts);
        self.scopes.pop();
        result.map(|s| format!("{{\n{}\n}}\n", s))
    }
    fn statements(&mut self, stmts: &[Stmt]) -> Result<String, String> {
        let mut out = String::new();
        for stmt in stmts { out.push_str(&self.stmt(stmt)?); }
        Ok(out)
    }
    fn stmt(&mut self, stmt: &Stmt) -> Result<String, String> {
        Ok(match stmt {
            Stmt::Let(n, e) | Stmt::Const(n, e) => {
                let value = self.expr(e)?;
                let immutable = matches!(stmt, Stmt::Const(..));
                let scope = self.scopes.last_mut().unwrap();
                if scope.contains_key(n) { return Err(format!("duplicate native binding '{}'", n)); }
                scope.insert(n.clone(), immutable);
                format!("{}double mzv_{} = {};\n", if immutable { "const " } else { "" }, n, value)
            }
            Stmt::Expr(Expr::Assign(target, value)) if matches!(&**target, Expr::Ident(_)) => {
                let name = match &**target { Expr::Ident(n) => n, _ => unreachable!() };
                if self.lookup(name).is_none() {
                    let value = self.expr(value)?;
                    self.scopes.last_mut().unwrap().insert(name.clone(), false);
                    format!("double mzv_{} = {};\n", name, value)
                } else { format!("{};\n", self.expr(match stmt { Stmt::Expr(e) => e, _ => unreachable!() })?) }
            }
            Stmt::Expr(Expr::Call(f, args)) if matches!(&**f, Expr::Ident(n) if n == "print" || n == "echo") => {
                if let Expr::Ident(name) = &**f {
                    if self.lookup(name).is_some() { return Err("native print function is shadowed by a variable".into()); }
                }
                let mut out = String::new();
                for arg in args {
                    match arg {
                        Expr::Str(s) => out.push_str(&format!("fputs({}, stdout);\n", quote(s))),
                        Expr::Bool(b) => out.push_str(&format!("fputs({}, stdout);\n", quote(if *b { "true" } else { "false" }))),
                        _ => out.push_str(&format!("printf(\"%.15g\", (double)({}));\n", self.expr(arg)?)),
                    }
                }
                out.push_str("putchar('\\n');\n");
                out
            }
            Stmt::Expr(e) => format!("(void)({});\n", self.expr(e)?),
            Stmt::Return(e) if self.in_function => format!("return {};\n", self.expr(e)?),
            Stmt::Block(stmts) => self.block(stmts)?,
            Stmt::If(cond, body, alt) => {
                let mut out = format!("if ({}) {}", self.expr(cond)?, self.block(body)?);
                if let Some(alt) = alt { out.push_str(&format!("else {}", self.stmt(alt)?)); }
                out
            }
            Stmt::While(cond, body) => {
                let cond = self.expr(cond)?;
                self.loops += 1;
                let body = self.block(body)?;
                self.loops -= 1;
                format!("while ({}) {}", cond, body)
            }
            Stmt::For { init, cond, post, body } => {
                self.scopes.push(HashMap::new());
                let init = if let Some(s) = init { self.stmt(s)? } else { String::new() };
                let cond = if let Some(e) = cond { self.expr(e)? } else { "1".into() };
                let post = if let Some(e) = post { self.expr(e)? } else { String::new() };
                self.loops += 1;
                let body = self.block(body)?;
                self.loops -= 1;
                self.scopes.pop();
                format!("{{\n{}for (; {}; {}) {}\n}}\n", init, cond, post, body)
            }
            Stmt::Break if self.loops > 0 => "break;\n".into(),
            Stmt::Continue if self.loops > 0 => "continue;\n".into(),
            _ => return Err("unsupported statement in native mode (imports/modules, nested functions and dynamic features require interpreter mode)".into()),
        })
    }
}

pub fn generate(source: &str) -> Result<String, String> {
    // The general VM parser deliberately skips some declarations. Never allow
    // that permissive behavior to silently drop code from a release binary.
    let mut lexer = Lexer::new(source);
    loop {
        let token = lexer.next_token();
        if token == Tok::Eof { break; }
        if matches!(token, Tok::Illegal | Tok::Struct | Tok::Enum | Tok::Trait | Tok::Impl |
                    Tok::Async | Tok::Await | Tok::Try | Tok::Catch | Tok::Throw | Tok::Defer |
                    Tok::Public | Tok::Private | Tok::Import) {
            return Err(format!("unsupported native token {:?}; use interpreter mode", token));
        }
    }
    let program = Parser::new(source).parse()?;
    if let Some(c) = integer::generate(&program.statements) { return Ok(c); }
    let mut emitter = Emitter { functions: HashMap::new(), scopes: vec![HashMap::new()], loops: 0, in_function: false };
    let mut out = String::from("#include <stdio.h>\n#include <math.h>\nstatic double mz_identity(double x) { return x; }\n");
    for stmt in &program.statements {
        if let Stmt::FuncDecl { name, params, .. } = stmt {
            if name == "print" || name == "echo" || emitter.functions.insert(name.clone(), params.len()).is_some() {
                return Err(format!("duplicate/reserved native function '{}'", name));
            }
            let args = if params.is_empty() { "void".into() } else { vec!["double"; params.len()].join(", ") };
            out.push_str(&format!("static double mzf_{}({});\n", name, args));
        }
    }
    for stmt in &program.statements {
        if let Stmt::FuncDecl { name, params, body } = stmt {
            emitter.scopes = vec![HashMap::new()];
            emitter.in_function = true;
            let mut seen = HashSet::new();
            for p in params {
                if !seen.insert(p) { return Err("duplicate native parameter".into()); }
                emitter.scopes[0].insert(p.clone(), false);
            }
            let args = if params.is_empty() { "void".into() } else {
                params.iter().map(|p| format!("double mzv_{}", p)).collect::<Vec<_>>().join(", ")
            };
            out.push_str(&format!("static double mzf_{}({}) {{\n{}return 0.0;\n}}\n", name, args, emitter.statements(body)?));
        }
    }
    emitter.scopes = vec![HashMap::new()];
    emitter.in_function = false;
    out.push_str("int main(void) {\n");
    for stmt in &program.statements {
        if !matches!(stmt, Stmt::FuncDecl { .. }) { out.push_str(&emitter.stmt(stmt)?); }
    }
    out.push_str("return 0;\n}\n");
    Ok(out)
}

/// Explicit CPU tuning is opt-in; Portable and Release have identical flags.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum BuildProfile { Debug, Release, Performance, Portable }
impl BuildProfile {
    pub fn parse(value: &str) -> Result<Self, String> {
        match value {
            "debug" => Ok(Self::Debug), "release" => Ok(Self::Release),
            "performance" => Ok(Self::Performance), "portable" => Ok(Self::Portable),
            _ => Err("profile must be debug, release, performance or portable".into()),
        }
    }
    pub fn flags(self) -> &'static [&'static str] {
        match self {
            Self::Debug => &["-O0", "-g", "-ffp-contract=off"],
            Self::Release | Self::Portable => &["-O3", "-ffp-contract=off"],
            Self::Performance => &["-O3", "-ffp-contract=off", "-march=native"],
        }
    }
}

pub fn build(source: &str, output: &Path, release: bool) -> Result<(), String> {
    build_with_profile(source, output, if release { BuildProfile::Release } else { BuildProfile::Debug })
}

pub fn build_with_profile(source: &str, output: &Path, profile: BuildProfile) -> Result<(), String> {
    let c = generate(source)?;
    let parent = output.parent().filter(|p| !p.as_os_str().is_empty()).unwrap_or(Path::new("."));
    std::fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    if output.symlink_metadata().map(|m| !m.is_file() || m.file_type().is_symlink()).unwrap_or(false) {
        return Err("native output must be a regular file, not a symlink".into());
    }
    let nonce = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_err(|e| e.to_string())?.as_nanos();
    let temp = parent.join(format!(".mozhi-native-{}-{}", std::process::id(), nonce));
    let mut builder = std::fs::DirBuilder::new();
    #[cfg(unix)] {
        use std::os::unix::fs::DirBuilderExt;
        builder.mode(0o700);
    }
    builder.create(&temp).map_err(|e| e.to_string())?;
    let result = (|| {
        let input = temp.join("program.c");
        let binary = temp.join("program");
        std::fs::write(&input, c).map_err(|e| e.to_string())?;
        let cc = std::env::var("CC").unwrap_or_else(|_| "cc".into());
        if profile == BuildProfile::Performance {
            // Never silently apply host flags to a cross compiler. Wrappers
            // must report their actual target through -dumpmachine.
            let target = Command::new(&cc).arg("-dumpmachine").output()
                .map_err(|e| format!("cannot inspect performance compiler '{}': {}", cc, e))?;
            let target = String::from_utf8_lossy(&target.stdout).to_ascii_lowercase();
            let arch = std::env::consts::ARCH;
            let os = std::env::consts::OS;
            let same_os = match os { "macos" => target.contains("darwin"), "windows" => target.contains("mingw") || target.contains("windows"), _ => target.contains(os) };
            if !target.starts_with(arch) || !same_os || !matches!(arch, "x86_64" | "aarch64") {
                return Err("performance profile requires a supported host-target GCC/Clang compiler; use portable for cross-compilation".into());
            }
            // An explicit profile is not permission to force an unsupported
            // flag. Probe it without involving the user's program.
            let probe = temp.join("probe.c");
            std::fs::write(&probe, "int mozhi_profile_probe;\n").map_err(|e| e.to_string())?;
            let status = Command::new(&cc).args(profile.flags()).arg("-std=c11")
                .arg("-c").arg(&probe).arg("-o").arg(temp.join("probe.o")).status()
                .map_err(|e| format!("cannot probe performance compiler: {}", e))?;
            if !status.success() { return Err("C compiler does not support the performance profile; use portable".into()); }
        }
        let mut cmd = Command::new(&cc);
        cmd.arg("-std=c11").args(profile.flags());
        let status = cmd.arg(&input).arg("-o").arg(&binary).arg("-lm").status()
            .map_err(|e| format!("cannot start C compiler '{}': {}", cc, e))?;
        if !status.success() { return Err(format!("native compiler failed: {}", status)); }
        std::fs::rename(&binary, output).map_err(|e| e.to_string())
    })();
    let _ = std::fs::remove_dir_all(temp);
    result
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn rejects_dynamic_features() {
        for source in ["import math", "enum A { B }", "x = [1, 2]", "x = {a: 1}", "return 1", "echo(sqrt())", "const x = 1 x = 2"] {
            assert!(generate(source).is_err(), "accepted {}", source);
        }
    }
    #[test]
    fn scalar_functions_and_loops() {
        let c = generate("fn twice(n) { return n * 2 } let x = 0 while x < 3 { x = x + 1 } echo(twice(x))").unwrap();
        assert!(c.contains("mzf_twice"));
        assert!(c.contains("while"));
    }
    #[test]
    fn profiles_are_explicit_and_portable_by_default() {
        assert_eq!(BuildProfile::parse("portable").unwrap(), BuildProfile::Portable);
        assert!(BuildProfile::parse("turbo").is_err());
        assert!(!BuildProfile::Release.flags().contains(&"-march=native"));
        assert!(!BuildProfile::Portable.flags().contains(&"-march=native"));
        assert!(BuildProfile::Performance.flags().contains(&"-march=native"));
    }
    #[test]
    fn oversized_literals_fail_closed_instead_of_becoming_zero() {
        assert!(generate("echo(18446744073709551615)").is_err());
        assert!(generate("echo(+1)").is_err());
    }
    #[test]
    fn strings_are_escaped() {
        assert_eq!(quote("a\n\"\\"), "\"a\\012\\\"\\\\\"");
    }
}
