//! Proof-directed integer specialization. A failed proof leaves the original
//! emitter in charge; never guess a type from a variable's initializer alone.
use crate::ast::{Expr, Stmt};
use crate::token::Tok;
use std::collections::{HashMap, HashSet};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Range { lo: i128, hi: i128 }
impl Range {
    fn exact(n: i64) -> Self { Self { lo: n as i128, hi: n as i128 } }
    fn new(lo: i128, hi: i128) -> Option<Self> {
        (lo <= hi && lo >= i64::MIN as i128 && hi <= i64::MAX as i128).then_some(Self { lo, hi })
    }
    fn union(self, other: Self) -> Self { Self { lo: self.lo.min(other.lo), hi: self.hi.max(other.hi) } }
    fn contains(self, other: Self) -> bool { self.lo <= other.lo && self.hi >= other.hi }
    fn singleton(self) -> bool { self.lo == self.hi }
}
#[derive(Clone, Copy)]
struct Fact { range: Range, boolean: bool }
type Env = HashMap<String, Range>;
fn key(e: &Expr) -> usize { e as *const Expr as usize }
fn refs(e: &Expr, out: &mut HashSet<String>) {
    match e {
        Expr::Ident(n) => { out.insert(n.clone()); }
        Expr::Prefix(_, a) => refs(a, out),
        Expr::Infix(a, _, b) => { refs(a, out); refs(b, out); }
        _ => (),
    }
}
fn writes<'a>(stmts: &'a [Stmt], out: &mut HashMap<String, Vec<&'a Expr>>) -> Option<()> {
    for s in stmts {
        match s {
            Stmt::Expr(Expr::Assign(t, v)) => match &**t {
                Expr::Ident(n) => out.entry(n.clone()).or_default().push(v),
                _ => return None,
            },
            Stmt::While(_, b) | Stmt::Block(b) => writes(b, out)?,
            Stmt::If(_, a, b) => { writes(a, out)?; if let Some(b) = b { writes(std::slice::from_ref(&**b), out)?; } }
            Stmt::Expr(Expr::Call(_, _)) => (), // checked separately: only printing pure values
            // No declarations, hidden assignment expressions, function calls,
            // break or continue inside a specialized loop.
            _ => return None,
        }
    }
    Some(())
}
struct Analysis {
    facts: HashMap<usize, Fact>,
    storage: Env,
    immutable: HashSet<String>,
    depth: usize,
    budget: usize,
}
impl Analysis {
    fn expr(&mut self, e: &Expr, env: &Env) -> Option<Fact> {
        self.budget = self.budget.checked_sub(1)?;
        let int = |r| Fact { range: r, boolean: false };
        let fact = match e {
            Expr::Int(n) => int(Range::exact(*n)),
            Expr::Ident(n) => int(*env.get(n)?),
            Expr::Bool(b) => Fact { range: Range::exact(i64::from(*b)), boolean: true },
            Expr::Prefix(Tok::Minus, v) => {
                let a = self.expr(v, env)?; if a.boolean { return None; }
                int(Range::new(-a.range.hi, -a.range.lo)?)
            }
            Expr::Infix(a, op, b) => {
                let a = self.expr(a, env)?; let b = self.expr(b, env)?;
                if a.boolean || b.boolean { return None; }
                let (a, b) = (a.range, b.range);
                match op {
                    Tok::Plus => int(Range::new(a.lo + b.lo, a.hi + b.hi)?),
                    Tok::Minus => int(Range::new(a.lo - b.hi, a.hi - b.lo)?),
                    Tok::Star => {
                        let p = [a.lo*b.lo, a.lo*b.hi, a.hi*b.lo, a.hi*b.hi];
                        int(Range::new(*p.iter().min()?, *p.iter().max()?)?)
                    }
                    Tok::Slash | Tok::Mod => {
                        // Never emit C division/remainder if zero or MIN/-1 is
                        // reachable. Those cases require the dynamic fallback.
                        if b.lo <= 0 && b.hi >= 0 || a.lo == i64::MIN as i128 && b.lo <= -1 && b.hi >= -1 { return None; }
                        if matches!(op, Tok::Slash) {
                            let q = [a.lo/b.lo, a.lo/b.hi, a.hi/b.lo, a.hi/b.hi];
                            int(Range::new(*q.iter().min()?, *q.iter().max()?)?)
                        } else if a.singleton() && b.singleton() {
                            int(Range::new(a.lo % b.lo, a.lo % b.lo)?)
                        } else {
                            let m = b.lo.abs().max(b.hi.abs()) - 1;
                            int(Range::new(if a.lo < 0 { a.lo.max(-m) } else { 0 }, if a.hi > 0 { a.hi.min(m) } else { 0 })?)
                        }
                    }
                    Tok::Lt | Tok::Le | Tok::Gt | Tok::Ge | Tok::Eq | Tok::Ne => {
                        let (yes, no) = match op {
                            Tok::Lt => (a.hi < b.lo, a.lo >= b.hi),
                            Tok::Le => (a.hi <= b.lo, a.lo > b.hi),
                            Tok::Gt => (a.lo > b.hi, a.hi <= b.lo),
                            Tok::Ge => (a.lo >= b.hi, a.hi < b.lo),
                            Tok::Eq => (a.singleton() && a == b, a.hi < b.lo || b.hi < a.lo),
                            Tok::Ne => (a.hi < b.lo || b.hi < a.lo, a.singleton() && a == b),
                            _ => unreachable!(),
                        };
                        Fact { range: Range { lo: i128::from(yes), hi: i128::from(!no) }, boolean: true }
                    }
                    _ => return None,
                }
            }
            _ => return None,
        };
        // Repeated analysis only widens recorded facts. A constant from a
        // zero-iteration entrance must never fold a loop-body expression.
        self.facts.entry(key(e)).and_modify(|old| old.range = old.range.union(fact.range)).or_insert(fact);
        Some(fact)
    }
    fn record(&mut self, n: &str, r: Range) {
        self.storage.entry(n.to_owned()).and_modify(|old| *old = old.union(r)).or_insert(r);
    }
    fn block(&mut self, stmts: &[Stmt], env: &mut Env) -> Option<()> {
        if self.depth > 64 { return None; }
        self.depth += 1;
        for stmt in stmts { self.stmt(stmt, env)?; }
        self.depth -= 1;
        Some(())
    }
    fn stmt(&mut self, s: &Stmt, env: &mut Env) -> Option<()> {
        match s {
            Stmt::Let(n, e) | Stmt::Const(n, e) => {
                // Global unique names only. Lexical shadowing stays on the
                // general emitter; it must not alias an outer C local.
                if self.storage.contains_key(n) { return None; }
                let v = self.expr(e, env)?; if v.boolean { return None; }
                if matches!(s, Stmt::Const(..)) { self.immutable.insert(n.clone()); }
                env.insert(n.clone(), v.range); self.record(n, v.range);
            }
            Stmt::Expr(Expr::Assign(t, v)) => {
                let n = if let Expr::Ident(n) = &**t { n } else { return None; };
                if self.immutable.contains(n) { return None; }
                let v = self.expr(v, env)?; if v.boolean { return None; }
                env.insert(n.clone(), v.range); self.record(n, v.range);
            }
            Stmt::Expr(Expr::Call(f, args)) => {
                if !matches!(&**f, Expr::Ident(n) if (n == "echo" || n == "print") && !env.contains_key(n)) { return None; }
                for e in args { if !matches!(e, Expr::Str(_)) { self.expr(e, env)?; } }
            }
            Stmt::If(c, a, b) => {
                self.expr(c, env)?;
                let mut left = env.clone(); let mut right = env.clone();
                self.block(a, &mut left)?;
                if let Some(b) = b { self.stmt(b, &mut right)?; }
                // Do not make branch-local declarations visible outside it.
                if left.keys().collect::<HashSet<_>>() != env.keys().collect::<HashSet<_>>() || right.keys().collect::<HashSet<_>>() != env.keys().collect::<HashSet<_>>() { return None; }
                for (n, r) in env.iter_mut() { *r = left[n].union(right[n]); }
            }
            Stmt::Block(b) => {
                let before: HashSet<_> = env.keys().cloned().collect();
                self.block(b, env)?;
                if env.keys().cloned().collect::<HashSet<_>>() != before { return None; }
            },
            Stmt::While(c, body) => self.loop_(c, body, env)?,
            _ => return None,
        }
        Some(())
    }
    fn counters(&mut self, c: &Expr, body: &[Stmt], env: &Env, hints: &mut Env) -> Option<()> {
        let (name, limit, inclusive) = match c {
            Expr::Infix(a, op @ (Tok::Lt | Tok::Le), b) => match &**a { Expr::Ident(n) => (n, &**b, matches!(op, Tok::Le)), _ => return None },
            _ => return None,
        };
        let all = { let mut w = HashMap::new(); writes(body, &mut w)?; w };
        let mut names = HashSet::new(); refs(limit, &mut names);
        if names.iter().any(|n| all.contains_key(n)) { return None; }
        let bound = self.expr(limit, env)?; if bound.boolean { return None; }
        let updates = all.get(name)?; if updates.len() != 1 { return None; }
        let step = match updates[0] {
            Expr::Infix(a, Tok::Plus, b) if matches!(&**a, Expr::Ident(n) if n == name) => {
                let r = self.expr(b, env)?; if !r.range.singleton() || r.boolean || r.range.lo <= 0 { return None; } r.range.lo
            }
            _ => return None,
        };
        let initial = *env.get(name)?;
        let hi = (bound.range.hi + i128::from(inclusive) - 1 + step).max(initial.hi);
        let candidate = Range::new(initial.lo, hi)?;
        hints.entry(name.clone()).and_modify(|old| *old = old.union(candidate)).or_insert(candidate);
        // Nested canonical counters may be reset in the outer body. Their
        // complete proposed ranges are subsequently verified inductively.
        for s in body {
            if let Stmt::While(c, b) = s { self.counters(c, b, env, hints)?; }
        }
        Some(())
    }
    fn loop_(&mut self, c: &Expr, body: &[Stmt], env: &mut Env) -> Option<()> {
        let mut updates = HashMap::new(); writes(body, &mut updates)?;
        // Try a nonnegative invariant first for modular state; if it cannot be
        // proved, retry a signed invariant. Never assume '%' is Euclidean.
        for positive in [true, false] {
            let saved_facts = self.facts.clone(); let saved_storage = self.storage.clone();
            let saved_depth = self.depth;
            let attempt = (|| {
                let mut hints = HashMap::new(); self.counters(c, body, env, &mut hints)?;
                for (n, expressions) in &updates {
                    if hints.contains_key(n) { continue; }
                    let mut range = *env.get(n)?;
                    for e in expressions {
                        let r = if let Expr::Infix(_, Tok::Mod, divisor) = e {
                            let mut names = HashSet::new(); refs(divisor, &mut names);
                            if names.iter().any(|n| updates.contains_key(n)) { return None; }
                            let d = self.expr(divisor, env)?;
                            if d.boolean || !d.range.singleton() || d.range.lo <= 0 { return None; }
                            Range::new(if positive { 0 } else { 1 - d.range.lo }, d.range.lo - 1)?
                        } else {
                            let mut names = HashSet::new(); refs(e, &mut names);
                            if names.iter().any(|n| updates.contains_key(n)) { return None; }
                            let f = self.expr(e, env)?; if f.boolean { return None; } f.range
                        };
                        range = range.union(r);
                    }
                    hints.insert(n.clone(), range);
                }
                let mut state = env.clone();
                for (n, r) in &hints { state.insert(n.clone(), *r); self.record(n, *r); }
                self.expr(c, &state)?;
                // The true edge narrows the induction variable before checking
                // every arithmetic intermediate, not just the final store.
                if let Expr::Infix(a, op, b) = c {
                    if let Expr::Ident(n) = &**a {
                        let bound = self.expr(b, &state)?.range;
                        let old = state[n]; let hi = old.hi.min(bound.hi - i128::from(matches!(op, Tok::Lt)));
                        if hi < old.lo { return None; } // zero-trip case stays general
                        state.insert(n.clone(), Range::new(old.lo, hi)?);
                    }
                }
                self.block(body, &mut state)?;
                // The body must preserve every proposed loop-carried invariant.
                for (n, r) in &hints { if !r.contains(state[n]) { return None; } }
                Some(hints)
            })();
            if let Some(hints) = attempt {
                for (n, r) in hints { env.insert(n, r); }
                return Some(());
            }
            self.facts = saved_facts; self.storage = saved_storage;
            // A failed nested block may have left the depth counter elevated.
            self.depth = saved_depth;
        }
        None
    }
}
#[derive(Clone, Copy, PartialEq)]
enum Type { U32, U64, I64, Bool }
impl Type {
    fn of(r: Range) -> Self { if r.lo < 0 { Self::I64 } else if r.hi <= u32::MAX as i128 { Self::U32 } else { Self::U64 } }
    fn c(self) -> &'static str { match self { Self::U32 => "uint32_t", Self::U64 => "uint64_t", Self::I64 => "int64_t", Self::Bool => "int" } }
}
struct Value { text: String, ty: Type }
impl Value {
    fn cast(self, ty: Type) -> String {
        if self.ty == ty { self.text } else { format!("({}){}", ty.c(), self.text) }
    }
}
struct Emit<'a> {
    a: &'a Analysis,
    declared: HashSet<String>,
    hoisted: HashMap<usize, String>,
    serial: usize,
}
fn literal(n: i128) -> Value {
    if n < 0 {
        Value { text: if n == i64::MIN as i128 { "INT64_MIN".into() } else { format!("(-INT64_C({}))", -n) }, ty: Type::I64 }
    } else { Value { text: format!("UINT64_C({})", n), ty: Type::U64 } }
}
impl Emit<'_> {
    fn expr(&self, e: &Expr) -> Value {
        let f = self.a.facts[&key(e)];
        if let Some(n) = self.hoisted.get(&key(e)) { return Value { text: n.clone(), ty: Type::of(f.range) }; }
        if f.range.singleton() { let mut v = literal(f.range.lo); if f.boolean { v.ty = Type::Bool; } return v; }
        match e {
            Expr::Ident(n) => Value { text: format!("mzv_{}", n), ty: Type::of(self.a.storage[n]) },
            Expr::Prefix(Tok::Minus, a) => Value { text: format!("-({})", self.expr(a).cast(Type::I64)), ty: Type::I64 },
            Expr::Infix(a, op, b) => {
                let af = self.a.facts[&key(a)]; let bf = self.a.facts[&key(b)];
                let common = if af.range.lo < 0 || bf.range.lo < 0 || f.range.lo < 0 { Type::I64 } else { Type::U64 };
                let left = self.expr(a).cast(common); let right = self.expr(b).cast(common);
                if matches!(op, Tok::Mod) && af.range.lo >= 0 && bf.range == Range::exact(4_294_967_296) {
                    // Proof already established all original intermediates fit
                    // signed int64 and the numerator is nonnegative. Truncating
                    // to uint32 is therefore EXACTLY integer remainder here.
                    return Value { text: format!("(uint32_t)({})", left), ty: Type::U32 };
                }
                let symbol = match op { Tok::Plus => "+", Tok::Minus => "-", Tok::Star => "*", Tok::Slash => "/", Tok::Mod => "%", Tok::Lt => "<", Tok::Le => "<=", Tok::Gt => ">", Tok::Ge => ">=", Tok::Eq => "==", Tok::Ne => "!=", _ => unreachable!() };
                Value { text: format!("({} {} {})", left, symbol, right), ty: if f.boolean { Type::Bool } else { common } }
            }
            _ => unreachable!("only analyzed expressions reach integer emission"),
        }
    }
    fn invariants(&mut self, e: &Expr, written: &HashMap<String, Vec<&Expr>>, declarations: &mut String) {
        let fact = self.a.facts[&key(e)];
        if matches!(e, Expr::Infix(_, Tok::Plus | Tok::Minus | Tok::Star | Tok::Slash | Tok::Mod, _)) && !fact.range.singleton() {
            let mut names = HashSet::new(); refs(e, &mut names);
            if names.iter().all(|n| !written.contains_key(n)) {
                if self.hoisted.contains_key(&key(e)) { return; }
                let name = format!("mz_invariant_{}", self.serial); self.serial += 1;
                let ty = Type::of(fact.range);
                declarations.push_str(&format!("const {} {} = {};\n", ty.c(), name, self.expr(e).cast(ty)));
                self.hoisted.insert(key(e), name); return;
            }
        }
        match e { Expr::Infix(a, _, b) => { self.invariants(a, written, declarations); self.invariants(b, written, declarations); }, Expr::Prefix(_, a) => self.invariants(a, written, declarations), _ => () }
    }
    fn scan_invariants(&mut self, body: &[Stmt], written: &HashMap<String, Vec<&Expr>>, decl: &mut String) {
        for s in body {
            match s {
                Stmt::Expr(Expr::Assign(_, v)) => self.invariants(v, written, decl),
                Stmt::Expr(Expr::Call(_, args)) => for e in args { if !matches!(e, Expr::Str(_)) { self.invariants(e, written, decl); } },
                Stmt::If(c, a, b) => { self.invariants(c, written, decl); self.scan_invariants(a, written, decl); if let Some(b) = b { self.scan_invariants(std::slice::from_ref(&**b), written, decl); } }
                Stmt::Block(b) | Stmt::While(_, b) => self.scan_invariants(b, written, decl),
                _ => (),
            }
        }
    }
    fn block(&mut self, body: &[Stmt]) -> String { body.iter().map(|s| self.stmt(s)).collect() }
    fn binding(&mut self, n: &str, e: &Expr) -> String {
        let ty = Type::of(self.a.storage[n]); let value = self.expr(e).cast(ty);
        if self.declared.insert(n.to_owned()) {
            format!("{}{} mzv_{} = {};\n", if self.a.immutable.contains(n) { "const " } else { "" }, ty.c(), n, value)
        } else { format!("mzv_{} = {};\n", n, value) }
    }
    fn stmt(&mut self, s: &Stmt) -> String {
        match s {
            Stmt::Let(n, e) | Stmt::Const(n, e) => self.binding(n, e),
            Stmt::Expr(Expr::Assign(t, e)) => { let Expr::Ident(n) = &**t else { unreachable!() }; self.binding(n, e) }
            Stmt::Expr(Expr::Call(_, args)) => {
                let mut out = String::new();
                for e in args {
                    if let Expr::Str(s) = e { out.push_str(&format!("fputs({}, stdout);\n", super::quote(s))); continue; }
                    let v = self.expr(e); let f = self.a.facts[&key(e)];
                    if f.boolean { out.push_str(&format!("fputs({} ? \"true\" : \"false\", stdout);\n", v.text)); }
                    else if f.range.lo < 0 { out.push_str(&format!("printf(\"%\" PRId64, {});\n", v.cast(Type::I64))); }
                    else { out.push_str(&format!("printf(\"%\" PRIu64, {});\n", v.cast(Type::U64))); }
                }
                out.push_str("putchar('\\n');\n"); out
            }
            Stmt::While(c, b) => {
                let old = self.hoisted.clone(); let mut written = HashMap::new(); writes(b, &mut written).unwrap();
                let mut decl = String::new(); self.scan_invariants(b, &written, &mut decl);
                let cond = self.expr(c).text; let body = self.block(b); self.hoisted = old;
                format!("{{\n{}while ({}) {{\n{}}}\n}}\n", decl, cond, body)
            }
            Stmt::If(c, a, b) => {
                let f = self.a.facts[&key(c)];
                if f.range.singleton() {
                    if f.range.lo != 0 { return format!("{{\n{}}}\n", self.block(a)); }
                    return b.as_ref().map(|b| self.stmt(b)).unwrap_or_default();
                }
                let mut out = format!("if ({}) {{\n{}}}\n", self.expr(c).text, self.block(a));
                if let Some(b) = b { out.push_str(&format!("else {{\n{}}}\n", self.stmt(b))); } out
            }
            Stmt::Block(b) => format!("{{\n{}}}\n", self.block(b)),
            _ => unreachable!(),
        }
    }
}

pub(super) fn generate(stmts: &[Stmt]) -> Option<String> {
    let mut a = Analysis { facts: HashMap::new(), storage: HashMap::new(), immutable: HashSet::new(), depth: 0, budget: 100_000 };
    a.block(stmts, &mut HashMap::new())?;
    let mut emitter = Emit { a: &a, declared: HashSet::new(), hoisted: HashMap::new(), serial: 0 };
    let body = emitter.block(stmts);
    // Pure, proved-safe initializers may be removed if constant propagation
    // eliminated every use. Never remove an assignment or an effectful call.
    let tokens: Vec<_> = body.split(|c: char| !(c.is_ascii_alphanumeric() || c == '_')).collect();
    let mut clean = String::new();
    for line in body.lines() {
        let unused = a.storage.keys().any(|n| {
            let symbol = format!("mzv_{}", n);
            let is_decl = line.starts_with("uint32_t ") || line.starts_with("uint64_t ") || line.starts_with("int64_t ") || line.starts_with("const ");
            is_decl && line.contains(&format!(" {} = ", symbol)) && tokens.iter().filter(|t| **t == symbol).count() == 1
        });
        if !unused { clean.push_str(line); clean.push('\n'); }
    }
    Some(format!("/* Mozhi: proved int64-domain integer specialization. */\n#include <stdint.h>\n#include <inttypes.h>\n#include <stdio.h>\nint main(void) {{\n{}return 0;\n}}\n", clean))
}

#[cfg(test)]
mod tests {
    use super::*;
    fn c(s: &str) -> Option<String> { generate(&crate::parser::Parser::new(s).parse().unwrap().statements) }
    #[test] fn lcg_is_proved_and_unsigned() {
        let c = c("n=500000000 x=123456789 i=0 while i<n { x=(x*1664525+1013904223)%4294967296 i=i+1 } echo(x)").unwrap();
        assert!(c.contains("uint32_t mzv_x")); assert!(c.contains("uint32_t mzv_i"));
        assert!(!c.contains("fmod")); assert!(!c.contains("double")); assert!(!c.contains("4294967296"));
    }
    #[test] fn integer_intermediates_must_fit() {
        assert!(c("x=1 i=0 while i<5 { x=(x*9223372036854775807)%4294967296 i=i+1 } echo(x)").is_none());
        assert!(c("x=9223372036854775807 echo(x+1)").is_none());
        assert!(c("echo(1/0)").is_none());
    }
    #[test] fn negative_modulo_is_not_truncated_to_unsigned() {
        let c = c("x=-5 i=0 while i<3 { x=(x-7)%4294967296 i=i+1 } echo(x)").unwrap();
        assert!(c.contains("int64_t mzv_x")); assert!(c.contains(" % "));
    }
    #[test] fn mixed_float_and_shadowing_fall_back() {
        assert!(c("x=1.5 echo(x+1)").is_none());
        assert!(c("let x=1 {let x=2 echo(x)} echo(x)").is_none());
        assert!(c("x=0 while x<3 { x=x+1 continue }").is_none());
    }
}
