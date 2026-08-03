// Native code generator: transpile the Mozhi AST to C, compile with a C
// compiler, and run it. This gives near-C execution speed for compute-heavy
// programs (fib, loops, etc.) while keeping a single Rust source.
use crate::ast::{Expr, Stmt};
use crate::token::Tok;
use std::collections::HashSet;
use std::process::Command;

pub struct Codegen {
    out: String,
    indent: usize,
    declared: HashSet<String>,
    tmp: usize,
}

impl Codegen {
    pub fn new() -> Self {
        Codegen { out: String::new(), indent: 0, declared: HashSet::new(), tmp: 0 }
    }

    // declare a numeric variable if not already declared; emit `double name;`
    fn declare_num(&mut self, name: &str) {
        if self.declared.insert(name.to_string()) {
            self.out.push_str(&format!("double {};\n", name));
        }
    }

    fn line(&mut self, s: &str) {
        for _ in 0..self.indent { self.out.push_str("    "); }
        self.out.push_str(s);
        self.out.push('\n');
    }

    fn expr(&mut self, e: &Expr) {
        match e {
            Expr::Int(i) => self.out.push_str(&format!("{}.0", i)),
            Expr::Float(f) => self.out.push_str(&format!("{}", f)),
            Expr::Str(s) => {
                self.out.push('"');
                self.out.push_str(&s.replace('\\', "\\\\").replace('"', "\\\""));
                self.out.push('"');
            }
            Expr::Bool(b) => self.out.push_str(if *b { "1.0" } else { "0.0" }),
            Expr::Null => self.out.push_str("0.0"),
            Expr::Ident(n) => self.out.push_str(n),
            Expr::Infix(l, op, r) => {
                if *op == Tok::Mod || *op == Tok::Power {
                    // fmod(a, b) / pow(a, b)
                    self.out.push_str(if *op == Tok::Mod { "fmod(" } else { "pow(" });
                    self.expr(l);
                    self.out.push(',');
                    self.expr(r);
                    self.out.push(')');
                    return;
                }
                self.out.push('(');
                self.expr(l);
                match op {
                    Tok::Plus => self.out.push('+'),
                    Tok::Minus => self.out.push('-'),
                    Tok::Star => self.out.push('*'),
                    Tok::Slash => self.out.push('/'),
                    Tok::Eq => self.out.push_str("=="),
                    Tok::Ne => self.out.push_str("!="),
                    Tok::Lt => self.out.push('<'),
                    Tok::Gt => self.out.push('>'),
                    Tok::Le => self.out.push_str("<="),
                    Tok::Ge => self.out.push_str(">="),
                    Tok::And => self.out.push_str("&&"),
                    Tok::Or => self.out.push_str("||"),
                    _ => {}
                }
                self.expr(r);
                self.out.push(')');
            }
            Expr::Prefix(op, e) => {
                match op {
                    Tok::Minus => self.out.push('-'),
                    Tok::Bang => self.out.push('!'),
                    _ => {}
                }
                self.out.push('(');
                self.expr(e);
                self.out.push(')');
            }
            Expr::Index(obj, idx) => {
                self.expr(obj);
                self.out.push_str("[(int)(");
                self.expr(idx);
                self.out.push_str(")]");
            }
            Expr::Call(f, args) => {
                let name = match &**f { Expr::Ident(n) => Some(n.clone()), _ => None };
                if let Some(n) = &name {
                    match n.as_str() {
                        "len" => {
                            let on = match &args[0] { Expr::Ident(x) => x.clone(), _ => "_".into() };
                            self.out.push_str(&format!("{}_len", on));
                            return;
                        }
                        "string" => { /* numeric no-op */ return; }
                        "sqrt" => { self.out.push_str("sqrt("); self.expr(&args[0]); self.out.push(')'); return; }
                        "abs" => { self.out.push_str("fabs("); self.expr(&args[0]); self.out.push(')'); return; }
                        "int" | "float" | "round" => { self.expr(&args[0]); return; }
                        "min" => { self.out.push_str("mz_min("); self.expr(&args[0]); self.out.push(','); self.expr(&args[1]); self.out.push(')'); return; }
                        "max" => { self.out.push_str("mz_max("); self.expr(&args[0]); self.out.push(','); self.expr(&args[1]); self.out.push(')'); return; }
                        "clamp" => { self.out.push_str("mz_clamp("); for (i,a) in args.iter().enumerate(){ if i>0{self.out.push(',');} self.expr(a);} self.out.push(')'); return; }
                        "exp" => { self.out.push_str("exp("); self.expr(&args[0]); self.out.push(')'); return; }
                        "log" | "ln" => { self.out.push_str("log("); self.expr(&args[0]); self.out.push(')'); return; }
                        "pow" => { self.out.push_str("pow("); self.expr(&args[0]); self.out.push(','); self.expr(&args[1]); self.out.push(')'); return; }
                        "floor" => { self.out.push_str("floor("); self.expr(&args[0]); self.out.push(')'); return; }
                        "ceil" => { self.out.push_str("ceil("); self.expr(&args[0]); self.out.push(')'); return; }
                        _ => {}
                    }
                }
                self.expr(f);
                self.out.push('(');
                for (i, a) in args.iter().enumerate() {
                    if i > 0 { self.out.push(','); }
                    self.expr(a);
                }
                self.out.push(')');
            }
            Expr::Method(obj, method, args) => {
                let on = match &**obj { Expr::Ident(x) => x.clone(), _ => "_".into() };
                match method.as_str() {
                    "len" => { self.out.push_str(&format!("{}_len", on)); }
                    _ => { self.expr(obj); self.out.push_str("_m_"); self.out.push_str(method); self.out.push('('); for (i,a) in args.iter().enumerate(){ if i>0{self.out.push(',');} self.expr(a);} self.out.push(')'); }
                }
            }
            Expr::Map(_) => {}
            Expr::Fn { .. } => {}
            Expr::Assign(_, value) => self.expr(value),
            Expr::Array(items) => {
                // arrays in expression context: reference the array var; but a
                // standalone array literal in expr isn't supported; emit as-is
                for (i, it) in items.iter().enumerate() {
                    if i > 0 { self.out.push(','); }
                    self.expr(it);
                }
            }
        }
    }

    fn stmt(&mut self, s: &Stmt) {
        match s {
            Stmt::Expr(e) => self.expr_stmt(e),
            Stmt::Let(name, e) | Stmt::Const(name, e) => {
                if let Expr::Array(items) = e {
                    self.out.push_str(&format!("double {}[] = {{", name));
                    for (i, it) in items.iter().enumerate() {
                        if i > 0 { self.out.push(','); }
                        self.expr(it);
                    }
                    self.out.push_str(&format!("}}; long {}_len = {};\n", name, items.len()));
                } else {
                    self.out.push_str(&format!("double {} = ", name));
                    self.expr(e);
                    self.out.push_str(";\n");
                }
            }
            Stmt::Return(e) => { self.out.push_str("return "); self.expr(e); self.out.push_str(";\n"); }
            Stmt::Block(b) => {
                self.out.push_str("{\n");
                self.indent += 1;
                for st in b { self.stmt(st); }
                self.indent -= 1;
                self.out.push_str("}\n");
            }
            Stmt::If(cond, then_b, alt) => {
                self.out.push_str("if (");
                self.expr(cond);
                self.out.push_str(") ");
                self.stmt(&Stmt::Block(then_b.clone()));
                if let Some(alt) = alt {
                    self.out.push_str("else ");
                    self.stmt(&**alt);
                }
            }
            Stmt::While(cond, body) => {
                self.out.push_str("while (");
                self.expr(cond);
                self.out.push_str(") ");
                self.stmt(&Stmt::Block(body.clone()));
            }
            Stmt::ForIn(var, iter, body) => {
                let on = var_name(iter);
                self.out.push_str(&format!("for (long _i = 0; _i < {}_len; _i++) {{ double {} = {}[_i]; ", on, var, on));
                for st in body { self.stmt(st); }
                self.out.push_str("}\n");
            }
            Stmt::For { init, cond, post, body } => {
                self.out.push_str("for (");
                if let Some(i) = init { self.stmt_flat(i); } else { self.out.push_str("; "); }
                if let Some(c) = cond { self.expr(c); }
                self.out.push_str("; ");
                if let Some(p) = post { self.expr(p); }
                self.out.push_str(") ");
                self.stmt(&Stmt::Block(body.clone()));
            }
            Stmt::Break => self.line("break;"),
            Stmt::Continue => self.line("continue;"),
            Stmt::FuncDecl { name, params, body } => {
                self.out.push_str("double ");
                self.out.push_str(name);
                self.out.push('(');
                for (i, p) in params.iter().enumerate() {
                    if i > 0 { self.out.push(','); }
                    self.out.push_str("double ");
                    self.out.push_str(p);
                }
                self.out.push_str(") {\n");
                self.indent += 1;
                for st in body { self.stmt(st); }
                self.indent -= 1;
                self.line("return 0.0;");
                self.line("}");
            }
            Stmt::Import { .. } => { /* native codegen ignores imports for now */ }
            Stmt::Match(expr, cases, default) => {
                self.out.push_str("{\n");
                self.indent += 1;
                self.out.push_str("double _mv = ");
                self.expr(expr);
                self.out.push_str(";\n");
                let mut first = true;
                for (pat, val) in cases {
                    self.out.push_str(if first { "if (" } else { "else if (" });
                    first = false;
                    self.out.push_str("_mv == ");
                    self.expr(pat);
                    self.out.push_str(") { ");
                    self.expr_stmt(val);
                    self.out.push_str(" }\n");
                }
                if let Some(d) = default {
                    self.out.push_str("else { ");
                    self.expr_stmt(d);
                    self.out.push_str(" }\n");
                }
                self.indent -= 1;
                self.out.push_str("}\n");
            }
        }
    }

    fn expr_stmt(&mut self, e: &Expr) {
        if let Expr::Assign(target, value) = e {
            self.assign_stmt(target, value);
            self.line(";");
            return;
        }
        if let Expr::Call(f, args) = e {
            if let Expr::Ident(n) = &**f {
                if n == "echo" || n == "print" {
                    self.emit_echo(args);
                    self.line("");
                    return;
                }
            }
        }
        self.expr(e);
        self.line(";");
    }

    fn assign_stmt(&mut self, target: &Expr, value: &Expr) {
        match target {
            Expr::Ident(n) => {
                if let Expr::Array(items) = value {
                    // declare as array
                    self.out.push_str(&format!("double {}[] = {{", n));
                    for (i, it) in items.iter().enumerate() {
                        if i > 0 { self.out.push(','); }
                        self.expr(it);
                    }
                    self.out.push_str(&format!("}}; long {}_len = {};\n", n, items.len()));
                } else {
                    self.declare_num(n);
                    self.out.push_str(n);
                    self.out.push_str(" = ");
                    self.expr(value);
                }
            }
            Expr::Index(obj, idx) => { self.expr(obj); self.out.push_str("[(int)("); self.expr(idx); self.out.push_str(")] = "); self.expr(value); }
            _ => {}
        }
    }

    fn emit_echo(&mut self, args: &[Expr]) {
        // Build printf-style output handling strings and numbers.
        // If any arg is a string expression (literal or concat), assemble a
        // C buffer with snprintf/strcat.
        let mut fmt = String::new();
        let mut parts: Vec<String> = Vec::new();
        for (idx, a) in args.iter().enumerate() {
            if let Expr::Str(s) = a {
                fmt.push_str("%s");
                parts.push(format!("\"{}\"", s.replace('\\',"\\\\").replace('"',"\\\"")));
            } else if is_string_expr(a) {
                // string concatenation / string() builtin: build into buffer
                self.tmp += 1;
                let buf = format!("_sb{}", self.tmp);
                self.out.push_str(&format!("char {}[1024]=\"\";", buf));
                self.collect_concat(a, &buf);
                self.out.push('\n');
                fmt.push_str("%s");
                parts.push(buf);
            } else {
                match a {
                    Expr::Null => { fmt.push_str("%s"); parts.push("\"null\"".into()); }
                    Expr::Bool(b) => { fmt.push_str("%s"); parts.push(if *b {"\"true\""} else {"\"false\""}.into()); }
                    _ => {
                        fmt.push_str("%g");
                        let mut c = Codegen::new();
                        c.expr(a);
                        parts.push(c.out);
                    }
                }
            }
        }
        self.out.push_str(&format!("printf(\"{}\\n\", ", fmt));
        for (i, p) in parts.iter().enumerate() {
            if i > 0 { self.out.push_str(", "); }
            self.out.push_str(&p);
        }
        self.out.push_str(");\n");
    }

    fn snprintf_into(&mut self, buf: &str, expr: &str) {
        self.tmp += 1;
        let sn = format!("_sn{}", self.tmp);
        self.out.push_str(&format!("char {}[64]; snprintf({},64,\"%g\",({})); strcat({},{});", sn, sn, expr, buf, sn));
    }

    // Append string-concat expression pieces into buffer `buf`.
    fn collect_concat(&mut self, e: &Expr, buf: &str) {
        match e {
            Expr::Str(s) => {
                self.out.push_str(&format!("strcat({}, \"{}\");", buf, s.replace('\\',"\\\\").replace('"',"\\\"")));
            }
            Expr::Infix(l, Tok::Plus, r) => {
                if is_string_expr(l) {
                    self.collect_concat(l, buf);
                    self.collect_concat(r, buf);
                } else if is_string_expr(r) {
                    self.collect_concat(r, buf);
                    self.collect_concat(l, buf);
                } else {
                    self.collect_concat(r, buf);
                    self.collect_concat(l, buf);
                }
            }
            Expr::Call(f, args) if matches!(&**f, Expr::Ident(n) if n == "string") => {
                // string(X) -> numeric to buffer
                let mut c = Codegen::new();
                c.expr(&args[0]);
                self.snprintf_into(buf, &c.out);
            }
            _ => {
                let mut c = Codegen::new();
                c.expr(e);
                self.snprintf_into(buf, &c.out);
            }
        }
    }

    fn stmt_flat(&mut self, s: &Stmt) {
        if let Stmt::Let(name, e) = s {
            self.out.push_str(&format!("double {} = ", name));
            self.expr(e);
            self.out.push_str("; ");
        } else if let Stmt::Expr(e) = s {
            if let Expr::Assign(t, v) = e { self.assign_stmt(t, v); self.out.push_str("; "); }
            else { self.expr(e); self.out.push_str("; "); }
        } else {
            self.stmt(s);
        }
    }

    pub fn generate(&mut self, stmts: &[Stmt]) -> String {
        self.out.push_str("#include <stdio.h>\n#include <math.h>\n#include <string.h>\n");
        self.out.push_str("static double mz_min(double a,double b){return a<b?a:b;}\n");
        self.out.push_str("static double mz_max(double a,double b){return a>b?a:b;}\n");
        self.out.push_str("static double mz_clamp(double x,double lo,double hi){return x<lo?lo:(x>hi?hi:x);}\n");
        // top level: only function declarations (needed before main)
        for st in stmts {
            if let Stmt::FuncDecl { .. } = st {
                self.stmt(st);
            }
        }
        self.out.push_str("int main(){\n");
        self.indent += 1;
        for st in stmts {
            if !matches!(st, Stmt::FuncDecl { .. }) {
                self.stmt(st);
            }
        }
        self.indent -= 1;
        self.out.push_str("return 0;}\n");
        self.out.clone()
    }

    pub fn compile_and_run(&self, source: &str) -> Result<(), String> {
        let dir = std::env::temp_dir();
        let src_path = dir.join("mz_native.c");
        let bin_path = dir.join("mz_native_bin");
        std::fs::write(&src_path, source).map_err(|e| e.to_string())?;
        let cc = std::env::var("CC").unwrap_or_else(|_| "gcc".to_string());
        let ok = Command::new(&cc)
            .args(["-O2", "-o"]).arg(&bin_path).arg(&src_path).arg("-lm")
            .status().map(|s| s.success()).unwrap_or(false);
        if !ok {
            let _ = std::fs::remove_file(&src_path);
            return Err("native compile failed".into());
        }
        let run = Command::new(&bin_path).status();
        let _ = std::fs::remove_file(&src_path);
        let _ = std::fs::remove_file(&bin_path);
        match run {
            Ok(s) if s.success() => Ok(()),
            Ok(_) => Err("native program error".into()),
            Err(e) => Err(format!("run failed: {}", e)),
        }
    }
}

fn var_name(e: &Expr) -> String {
    match e { Expr::Ident(n) => n.clone(), _ => "_".into() }
}

fn is_string_expr(e: &Expr) -> bool {
    match e {
        Expr::Str(_) => true,
        Expr::Infix(l, Tok::Plus, r) => is_string_expr(l) || is_string_expr(r),
        Expr::Call(f, _) => matches!(&**f, Expr::Ident(n) if n == "string"),
        _ => false,
    }
}
