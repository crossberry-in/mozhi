// JavaScript code generator: transpile the Mozhi AST to JavaScript.
// Output is a standalone .js file that can run with Node.js or in a browser.
use crate::ast::{Expr, Stmt};
use crate::token::Tok;
use std::collections::HashSet;

pub struct JSCodegen {
    out: String,
    indent: usize,
    declared: HashSet<String>,
    tmp: usize,
}

impl JSCodegen {
    pub fn new() -> Self {
        JSCodegen { out: String::new(), indent: 0, declared: HashSet::new(), tmp: 0 }
    }

    fn line(&mut self, s: &str) {
        for _ in 0..self.indent { self.out.push_str("  "); }
        self.out.push_str(s);
        self.out.push('\n');
    }

    fn expr(&mut self, e: &Expr) {
        match e {
            Expr::Int(i) => self.out.push_str(&format!("{}", i)),
            Expr::Float(f) => self.out.push_str(&format!("{}", f)),
            Expr::Str(s) => {
                self.out.push('`');
                self.out.push_str(&s.replace('\\', "\\\\").replace('`', "\\`").replace('$', "\\$"));
                self.out.push('`');
            }
            Expr::Bool(b) => self.out.push_str(if *b { "true" } else { "false" }),
            Expr::Null => self.out.push_str("null"),
            Expr::Ident(n) => self.out.push_str(n),
            Expr::Infix(l, op, r) => {
                self.out.push('(');
                self.expr(l);
                match op {
                    Tok::Plus => self.out.push('+'),
                    Tok::Minus => self.out.push('-'),
                    Tok::Star => self.out.push('*'),
                    Tok::Slash => self.out.push('/'),
                    Tok::Mod => self.out.push('%'),
                    Tok::Power => { self.out.push_str("**"); self.expr(r); self.out.push(')'); return; }
                    Tok::Eq => self.out.push_str("==="),
                    Tok::Ne => self.out.push_str("!=="),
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
                self.out.push('[');
                self.expr(idx);
                self.out.push(']');
            }
            Expr::Call(f, args) => {
                let fname = match &**f {
                    Expr::Ident(n) => n.clone(),
                    _ => "_unknown".to_string(),
                };

                match fname.as_str() {
                    "echo" | "print" => {
                        self.out.push_str("console.log(");
                        for (i, a) in args.iter().enumerate() {
                            if i > 0 { self.out.push_str(", "); }
                            self.expr(a);
                        }
                        self.out.push(')');
                    }
                    "len" => {
                        self.expr(&args[0]);
                        self.out.push_str(".length");
                    }
                    "push" => {
                        self.expr(&args[0]);
                        self.out.push_str(".push(");
                        self.expr(&args[1]);
                        self.out.push(')');
                    }
                    "pop" => {
                        self.expr(&args[0]);
                        self.out.push_str(".pop()");
                    }
                    "int" => {
                        self.out.push_str("Math.trunc(");
                        self.expr(&args[0]);
                        self.out.push(')');
                    }
                    "float" => {
                        self.out.push_str("Number(");
                        self.expr(&args[0]);
                        self.out.push(')');
                    }
                    "string" => {
                        self.out.push_str("String(");
                        self.expr(&args[0]);
                        self.out.push(')');
                    }
                    "typeof" => {
                        self.out.push_str("typeof ");
                        self.expr(&args[0]);
                    }
                    "sqrt" => {
                        self.out.push_str("Math.sqrt(");
                        self.expr(&args[0]);
                        self.out.push(')');
                    }
                    "abs" => {
                        self.out.push_str("Math.abs(");
                        self.expr(&args[0]);
                        self.out.push(')');
                    }
                    "floor" => {
                        self.out.push_str("Math.floor(");
                        self.expr(&args[0]);
                        self.out.push(')');
                    }
                    "ceil" => {
                        self.out.push_str("Math.ceil(");
                        self.expr(&args[0]);
                        self.out.push(')');
                    }
                    "round" => {
                        self.out.push_str("Math.round(");
                        self.expr(&args[0]);
                        self.out.push(')');
                    }
                    "min" => {
                        self.out.push_str("Math.min(");
                        self.expr(&args[0]);
                        self.out.push_str(", ");
                        self.expr(&args[1]);
                        self.out.push(')');
                    }
                    "max" => {
                        self.out.push_str("Math.max(");
                        self.expr(&args[0]);
                        self.out.push_str(", ");
                        self.expr(&args[1]);
                        self.out.push(')');
                    }
                    "pow" => {
                        self.out.push_str("Math.pow(");
                        self.expr(&args[0]);
                        self.out.push_str(", ");
                        self.expr(&args[1]);
                        self.out.push(')');
                    }
                    "sin" => { self.out.push_str("Math.sin("); self.expr(&args[0]); self.out.push(')'); }
                    "cos" => { self.out.push_str("Math.cos("); self.expr(&args[0]); self.out.push(')'); }
                    "tan" => { self.out.push_str("Math.tan("); self.expr(&args[0]); self.out.push(')'); }
                    "exp" => { self.out.push_str("Math.exp("); self.expr(&args[0]); self.out.push(')'); }
                    "log" | "ln" => { self.out.push_str("Math.log("); self.expr(&args[0]); self.out.push(')'); }
                    "log10" => { self.out.push_str("Math.log10("); self.expr(&args[0]); self.out.push(')'); }
                    "input" => {
                        self.out.push_str("prompt(");
                        if !args.is_empty() { self.expr(&args[0]); }
                        self.out.push_str(")");
                    }
                    "sort" => {
                        self.expr(&args[0]);
                        self.out.push_str(".slice().sort((a,b)=>a-b)");
                    }
                    "reverse" => {
                        self.expr(&args[0]);
                        self.out.push_str(".slice().reverse()");
                    }
                    "contains" => {
                        self.expr(&args[0]);
                        self.out.push_str(".includes(");
                        self.expr(&args[1]);
                        self.out.push(')');
                    }
                    "split" => {
                        self.expr(&args[0]);
                        self.out.push_str(".split(");
                        self.expr(&args[1]);
                        self.out.push(')');
                    }
                    "join" => {
                        self.expr(&args[0]);
                        self.out.push_str(".join(");
                        self.expr(&args[1]);
                        self.out.push(')');
                    }
                    "replace" => {
                        self.expr(&args[0]);
                        self.out.push_str(".replaceAll(");
                        self.expr(&args[1]);
                        self.out.push_str(", ");
                        self.expr(&args[2]);
                        self.out.push(')');
                    }
                    "starts_with" => {
                        self.expr(&args[0]);
                        self.out.push_str(".startsWith(");
                        self.expr(&args[1]);
                        self.out.push(')');
                    }
                    "ends_with" => {
                        self.expr(&args[0]);
                        self.out.push_str(".endsWith(");
                        self.expr(&args[1]);
                        self.out.push(')');
                    }
                    "range" => {
                        self.out.push_str("Array.from({length: ");
                        self.expr(&args[0]);
                        self.out.push_str("}, (_,i) => i)");
                    }
                    "json_encode" => {
                        self.out.push_str("JSON.stringify(");
                        self.expr(&args[0]);
                        self.out.push(')');
                    }
                    "json_decode" => {
                        self.out.push_str("JSON.parse(");
                        self.expr(&args[0]);
                        self.out.push(')');
                    }
                    "keys" => {
                        self.out.push_str("Object.keys(");
                        self.expr(&args[0]);
                        self.out.push(')');
                    }
                    "values" => {
                        self.out.push_str("Object.values(");
                        self.expr(&args[0]);
                        self.out.push(')');
                    }
                    "write_file" => {
                        self.out.push_str("(require('fs').writeFileSync(");
                        self.expr(&args[0]);
                        self.out.push_str(", ");
                        self.expr(&args[1]);
                        self.out.push_str("))");
                    }
                    "read_file" => {
                        self.out.push_str("(require('fs').readFileSync(");
                        self.expr(&args[0]);
                        self.out.push_str(", 'utf8'))");
                    }
                    "file_exists" => {
                        self.out.push_str("(require('fs').existsSync(");
                        self.expr(&args[0]);
                        self.out.push_str("))");
                    }
                    "run" | "exec" => {
                        self.out.push_str("(require('child_process').execSync(");
                        self.expr(&args[0]);
                        self.out.push_str(").toString())");
                    }
                    "sleep" => {
                        self.out.push_str("(Atomics.wait(new Int32(new SharedArrayBuffer(4)), 0, 0, ");
                        self.expr(&args[0]);
                        self.out.push_str(" * 1000))");
                    }
                    "now" | "timestamp" => {
                        self.out.push_str("Date.now()");
                    }
                    _ => {
                        // Generic function call
                        self.expr(f);
                        self.out.push('(');
                        for (i, a) in args.iter().enumerate() {
                            if i > 0 { self.out.push_str(", "); }
                            self.expr(a);
                        }
                        self.out.push(')');
                    }
                }
            }
            Expr::Assign(target, value) => {
                self.out.push('(');
                self.expr(target);
                self.out.push_str(" = ");
                self.expr(value);
                self.out.push(')');
            }
            Expr::Array(items) => {
                self.out.push('[');
                for (i, item) in items.iter().enumerate() {
                    if i > 0 { self.out.push_str(", "); }
                    self.expr(item);
                }
                self.out.push(']');
            }
            Expr::Map(entries) => {
                self.out.push_str("({");
                for (i, (k, v)) in entries.iter().enumerate() {
                    if i > 0 { self.out.push_str(", "); }
                    self.out.push_str("[");
                    self.expr(&Expr::Str(k.clone()));
                    self.out.push_str("]: ");
                    self.expr(v);
                }
                self.out.push_str("})");
            }
            _ => self.out.push_str("undefined"),
        }
    }

    fn stmt(&mut self, s: &Stmt) {
        match s {
            Stmt::Let(name, expr) => {
                if self.declared.insert(name.clone()) {
                    self.line(&format!("let {};", name));
                }
                self.out.push_str("  ".repeat(self.indent).as_str());
                self.out.push_str(name);
                self.out.push_str(" = ");
                self.expr(expr);
                self.out.push_str(";\n");
            }
            Stmt::Const(name, expr) => {
                self.line(&format!("const {} = ", name));
                // rewrite last line to include expr
                let last = self.out.rfind('\n').unwrap_or(0);
                self.out.truncate(last + 1);
                for _ in 0..self.indent { self.out.push_str("  "); }
                self.out.push_str(&format!("const {} = ", name));
                self.expr(expr);
                self.out.push_str(";\n");
            }
            Stmt::Expr(e) => {
                for _ in 0..self.indent { self.out.push_str("  "); }
                self.expr(e);
                self.out.push_str(";\n");
            }
            Stmt::Block(body) => {
                self.line("{"); self.indent += 1;
                for st in body { self.stmt(st); }
                self.indent -= 1; self.line("}");
            }
            Stmt::For { init, cond, post, body } => {
                self.line("{"); self.indent += 1;
                if let Some(init) = init { self.stmt(init); }
                self.out.push_str("for (; ");
                if let Some(cond) = cond { self.expr(cond); }
                self.out.push_str("; ");
                if let Some(post) = post { self.expr(post); }
                self.out.push_str(") {\n"); self.indent += 1;
                for st in body { self.stmt(st); }
                self.indent -= 1; self.line("}");
                self.indent -= 1; self.line("}");
            }
            Stmt::If(cond, body, else_body) => {
                for _ in 0..self.indent { self.out.push_str("  "); }
                self.out.push_str("if (");
                self.expr(cond);
                self.out.push_str(") {\n");
                self.indent += 1;
                for s in body { self.stmt(s); }
                self.indent -= 1;
                if let Some(eb) = else_body {
                    for _ in 0..self.indent { self.out.push_str("  "); }
                    self.out.push_str("} else {\n");
                    self.indent += 1;
                    self.stmt(eb);
                    self.indent -= 1;
                }
                for _ in 0..self.indent { self.out.push_str("  "); }
                self.out.push_str("}\n");
            }
            Stmt::While(cond, body) => {
                for _ in 0..self.indent { self.out.push_str("  "); }
                self.out.push_str("while (");
                self.expr(cond);
                self.out.push_str(") {\n");
                self.indent += 1;
                for s in body { self.stmt(s); }
                self.indent -= 1;
                for _ in 0..self.indent { self.out.push_str("  "); }
                self.out.push_str("}\n");
            }
            Stmt::ForIn(name, iter, body) => {
                for _ in 0..self.indent { self.out.push_str("  "); }
                self.out.push_str(&format!("for (const {} of ", name));
                self.expr(iter);
                self.out.push_str(") {\n");
                self.indent += 1;
                for s in body { self.stmt(s); }
                self.indent -= 1;
                for _ in 0..self.indent { self.out.push_str("  "); }
                self.out.push_str("}\n");
            }
            Stmt::FuncDecl { name, params, body } => {
                for _ in 0..self.indent { self.out.push_str("  "); }
                self.out.push_str(&format!("function {}(", name));
                self.out.push_str(&params.join(", "));
                self.out.push_str(") {\n");
                self.indent += 1;
                for s in body { self.stmt(s); }
                self.indent -= 1;
                for _ in 0..self.indent { self.out.push_str("  "); }
                self.out.push_str("}\n");
            }
            Stmt::Return(expr) => {
                for _ in 0..self.indent { self.out.push_str("  "); }
                self.out.push_str("return ");
                self.expr(expr);
                self.out.push_str(";\n");
            }
            Stmt::Break => {
                for _ in 0..self.indent { self.out.push_str("  "); }
                self.out.push_str("break;\n");
            }
            Stmt::Continue => {
                for _ in 0..self.indent { self.out.push_str("  "); }
                self.out.push_str("continue;\n");
            }
            _ => {}
        }
    }

    pub fn generate(&mut self, stmts: &[Stmt]) -> String {
        self.out = String::new();
        self.declared.clear();

        // Header
        self.line("// Generated by Mozhi Fast v2.7.0 — JavaScript target");
        self.line("// Run with: node <file>.js");
        self.line("");

        for s in stmts {
            self.stmt(s);
        }

        self.out.clone()
    }
}
