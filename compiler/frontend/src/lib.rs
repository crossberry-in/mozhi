//! Bounded experimental scalar frontend. Unsupported syntax is an error, never a no-op.
use mozhi_mir::*;
use std::collections::HashMap;
/// Maximum UTF-8 source bytes accepted by the native frontend.
pub const MAX_SOURCE: usize = 1 << 20;
const MAX_TOKENS: usize = 8192;
const MAX_DEPTH: usize = 64;
#[derive(Clone, Debug, PartialEq)]
enum K {
    Id(String),
    Int(u64),
    Float(u64),
    Str(String),
    Sym(String),
    End,
}
#[derive(Clone, Debug)]
struct Token {
    kind: K,
    pos: usize,
}
fn error(pos: usize, msg: &str) -> String {
    format!("SRC001 at byte {pos}: {msg}")
}
fn lex(s: &str) -> Result<Vec<Token>, String> {
    if s.as_bytes().contains(&0) {
        return Err(error(0, "NUL byte in source"));
    }
    if s.len() > MAX_SOURCE {
        return Err(error(0, "source budget exceeded"));
    }
    let b = s.as_bytes();
    let mut p = 0;
    let mut out = Vec::new();
    let mut delimiters = Vec::new();
    while p < b.len() {
        let start = p;
        let c = b[p];
        if c.is_ascii_whitespace() {
            p += 1;
            continue;
        }
        if c == b'#' || (c == b'/' && b.get(p + 1) == Some(&b'/')) {
            while p < b.len() && b[p] != b'\n' {
                p += 1;
            }
            continue;
        }
        let kind = if c.is_ascii_alphabetic() || c == b'_' {
            p += 1;
            while p < b.len() && (b[p].is_ascii_alphanumeric() || b[p] == b'_') {
                p += 1;
            }
            K::Id(s[start..p].into())
        } else if c.is_ascii_digit() {
            p += 1;
            while p < b.len() && b[p].is_ascii_digit() {
                p += 1;
            }
            let mut float = false;
            if b.get(p) == Some(&b'.') {
                float = true;
                p += 1;
                while p < b.len() && b[p].is_ascii_digit() {
                    p += 1;
                }
            }
            if matches!(b.get(p), Some(b'e' | b'E')) {
                float = true;
                p += 1;
                if matches!(b.get(p), Some(b'+' | b'-')) {
                    p += 1;
                }
                let digits = p;
                while p < b.len() && b[p].is_ascii_digit() {
                    p += 1;
                }
                if p == digits {
                    return Err(error(start, "missing exponent digits"));
                }
            }
            if float {
                let f = s[start..p]
                    .parse::<f64>()
                    .map_err(|_| error(start, "invalid float"))?;
                if !f.is_finite() {
                    return Err(error(start, "nonfinite literal"));
                }
                K::Float(f.to_bits())
            } else {
                K::Int(
                    s[start..p]
                        .parse()
                        .map_err(|_| error(start, "integer literal out of range"))?,
                )
            }
        } else if c == b'"' || c == b'\'' {
            p += 1;
            let mut text = String::new();
            let mut closed = false;
            while p < b.len() {
                if b[p] == c {
                    p += 1;
                    closed = true;
                    break;
                }
                if b[p] == b'\\' {
                    p += 1;
                    let x = *b
                        .get(p)
                        .ok_or_else(|| error(start, "unterminated escape"))?;
                    text.push(match x {
                        b'n' => '\n',
                        b'r' => '\r',
                        b't' => '\t',
                        b'\\' => '\\',
                        b'"' => '"',
                        b'\'' => '\'',
                        _ => return Err(error(p, "unsupported escape")),
                    });
                    p += 1;
                } else {
                    let ch = s[p..].chars().next().unwrap();
                    text.push(ch);
                    p += ch.len_utf8();
                }
                if text.len() > MAX_STRING {
                    return Err(error(start, "string budget exceeded"));
                }
            }
            if !closed {
                return Err(error(start, "unterminated string"));
            }
            K::Str(text)
        } else {
            let two = b.get(p..p + 2).and_then(|x| std::str::from_utf8(x).ok());
            let sym = if let Some(
                x @ ("==" | "!=" | "<=" | ">=" | "+=" | "-=" | "*=" | "/=" | "%=" | "&&" | "||"),
            ) = two
            {
                p += 2;
                x.to_string()
            } else {
                p += 1;
                match c {
                    b'(' | b')' | b'{' | b'}' | b',' | b';' | b'+' | b'-' | b'*' | b'/' | b'%'
                    | b'<' | b'>' | b'=' | b'!' => (c as char).to_string(),
                    _ => return Err(error(start, "unsupported character/token")),
                }
            };
            match sym.as_str() {
                "(" | "{" => {
                    delimiters.push(c);
                    if delimiters.len() > MAX_DEPTH {
                        return Err(error(start, "nesting budget exceeded"));
                    }
                }
                ")" | "}" => {
                    let expected = if c == b')' { b'(' } else { b'{' };
                    if delimiters.pop() != Some(expected) {
                        return Err(error(start, "mismatched delimiter"));
                    }
                }
                _ => {}
            }
            K::Sym(sym)
        };
        out.push(Token { kind, pos: start });
        if out.len() > MAX_TOKENS {
            return Err(error(start, "token budget exceeded"));
        }
    }
    if !delimiters.is_empty() {
        return Err(error(p, "unclosed delimiter"));
    }
    out.push(Token {
        kind: K::End,
        pos: p,
    });
    Ok(out)
}
#[derive(Debug)]
struct E {
    kind: EK,
    height: usize,
}
#[derive(Debug)]
enum EK {
    Const(Constant),
    String(String),
    Name(String),
    Unary(String, Box<E>),
    Binary(String, Box<E>, Box<E>),
    Assign(String, Box<E>),
    Call(String, Vec<E>),
}
impl E {
    fn new(kind: EK) -> Result<Self, String> {
        let h = 1 + match &kind {
            EK::Unary(_, x) | EK::Assign(_, x) => x.height,
            EK::Binary(_, a, b) => a.height.max(b.height),
            EK::Call(_, a) => a.iter().map(|x| x.height).max().unwrap_or(0),
            _ => 0,
        };
        if h > MAX_DEPTH {
            return Err(error(0, "expression depth exceeded"));
        }
        Ok(Self { kind, height: h })
    }
}
#[derive(Debug)]
enum S {
    Let(String, E, bool),
    Expr(E),
    Return(E),
    If(E, Vec<S>, Vec<S>),
    While(E, Vec<S>),
    For(Option<E>, Option<E>, Option<E>, Vec<S>),
    Block(Vec<S>),
    Break,
    Continue,
}
struct SourceFunction {
    name: String,
    params: Vec<String>,
    body: Vec<S>,
}
struct Parser {
    tokens: Vec<Token>,
    p: usize,
    depth: usize,
}
impl Parser {
    fn current(&self) -> &K {
        &self.tokens[self.p].kind
    }
    fn fail(&self, msg: &str) -> String {
        error(self.tokens[self.p].pos, msg)
    }
    fn is(&self, s: &str) -> bool {
        matches!(self.current(),K::Id(x)|K::Sym(x) if x==s)
    }
    fn eat(&mut self, s: &str) -> bool {
        if self.is(s) {
            self.p += 1;
            true
        } else {
            false
        }
    }
    fn expect(&mut self, s: &str) -> Result<(), String> {
        if self.eat(s) {
            Ok(())
        } else {
            Err(self.fail(&format!("expected '{s}'")))
        }
    }
    fn name(&mut self) -> Result<String, String> {
        if let K::Id(s) = self.current().clone() {
            if matches!(
                s.as_str(),
                "let"
                    | "const"
                    | "fn"
                    | "if"
                    | "else"
                    | "while"
                    | "for"
                    | "in"
                    | "return"
                    | "true"
                    | "false"
                    | "null"
                    | "break"
                    | "continue"
                    | "and"
                    | "or"
            ) {
                return Err(self.fail("reserved identifier"));
            }
            self.p += 1;
            Ok(s)
        } else {
            Err(self.fail("expected identifier"))
        }
    }
    fn block(&mut self) -> Result<Vec<S>, String> {
        self.expect("{")?;
        self.depth += 1;
        if self.depth > MAX_DEPTH {
            return Err(self.fail("statement depth exceeded"));
        }
        let mut body = Vec::new();
        while !self.eat("}") {
            if matches!(self.current(), K::End) {
                return Err(self.fail("unclosed block"));
            }
            if self.eat(";") {
                continue;
            }
            body.push(self.stmt()?);
            self.eat(";");
        }
        self.depth -= 1;
        Ok(body)
    }
    fn stmt(&mut self) -> Result<S, String> {
        if self.eat("let") {
            let n = self.name()?;
            self.expect("=")?;
            return Ok(S::Let(n, self.expr(0, 0)?, false));
        }
        if self.eat("const") {
            let n = self.name()?;
            self.expect("=")?;
            return Ok(S::Let(n, self.expr(0, 0)?, true));
        }
        if self.eat("return") {
            return Ok(S::Return(self.expr(0, 0)?));
        }
        if self.eat("if") {
            let cond = self.expr(0, 0)?;
            let yes = self.block()?;
            let no = if self.eat("else") {
                if self.is("if") {
                    // A chain adds AST recursion even without nested braces.
                    self.depth += 1;
                    if self.depth > MAX_DEPTH {
                        return Err(self.fail("else-if depth exceeded"));
                    }
                    let branch = self.stmt()?;
                    self.depth -= 1;
                    vec![branch]
                } else {
                    self.block()?
                }
            } else {
                vec![]
            };
            return Ok(S::If(cond, yes, no));
        }
        if self.eat("for") {
            let initial = if self.is(";") {
                None
            } else {
                Some(self.expr(0, 0)?)
            };
            self.expect(";")?;
            let condition = if self.is(";") {
                None
            } else {
                Some(self.expr(0, 0)?)
            };
            self.expect(";")?;
            let increment = if self.is("{") {
                None
            } else {
                Some(self.expr(0, 0)?)
            };
            return Ok(S::For(initial, condition, increment, self.block()?));
        }
        if self.eat("while") {
            let cond = self.expr(0, 0)?;
            return Ok(S::While(cond, self.block()?));
        }
        if self.eat("break") {
            return Ok(S::Break);
        }
        if self.eat("continue") {
            return Ok(S::Continue);
        }
        if self.is("{") {
            return Ok(S::Block(self.block()?));
        }
        if matches!(self.current(),K::Id(s) if matches!(s.as_str(),"fn"|"import"|"for"|"match"|"enum"|"class"|"struct"|"trait"|"impl"|"async"|"await"|"try"|"catch"|"throw"|"defer"|"public"|"private"))
        {
            return Err(self.fail("unsupported construct in experimental native frontend"));
        }
        Ok(S::Expr(self.expr(0, 0)?))
    }
    fn expr(&mut self, min: u8, depth: usize) -> Result<E, String> {
        if depth > MAX_DEPTH {
            return Err(self.fail("expression recursion exceeded"));
        }
        let token = self.current().clone();
        self.p += 1;
        let mut left = match token {
            K::Int(n) => E::new(EK::Const(Constant::Int(
                i64::try_from(n).map_err(|_| self.fail("integer literal out of signed range"))?,
            )))?,
            K::Float(n) => E::new(EK::Const(Constant::Float(n)))?,
            K::Str(s) => E::new(EK::String(s))?,
            K::Id(s) if s == "true" || s == "false" => {
                E::new(EK::Const(Constant::Bool(s == "true")))?
            }
            K::Id(s) if s == "not" => {
                E::new(EK::Unary("!".into(), Box::new(self.expr(9, depth + 1)?)))?
            }
            K::Id(s) => {
                if matches!(s.as_str(), "null" | "fn" | "import" | "await" | "async") {
                    return Err(self.fail("unsupported expression"));
                }
                E::new(EK::Name(s))?
            }
            K::Sym(s) if s == "-" || s == "!" => {
                if s == "-" && matches!(self.current(), K::Int(9223372036854775808)) {
                    self.p += 1;
                    E::new(EK::Const(Constant::Int(i64::MIN)))?
                } else {
                    E::new(EK::Unary(s, Box::new(self.expr(9, depth + 1)?)))?
                }
            }
            K::Sym(s) if s == "(" => {
                let e = self.expr(0, depth + 1)?;
                self.expect(")")?;
                e
            }
            _ => {
                self.p -= 1;
                return Err(self.fail("expected expression"));
            }
        };
        loop {
            if self.is("(") && 10 >= min {
                self.p += 1;
                let mut args = Vec::new();
                if !self.eat(")") {
                    loop {
                        args.push(self.expr(0, depth + 1)?);
                        if args.len() > MAX_PARAMS {
                            return Err(self.fail("argument budget exceeded"));
                        }
                        if self.eat(")") {
                            break;
                        }
                        self.expect(",")?;
                    }
                }
                let EK::Name(n) = left.kind else {
                    return Err(self.fail("only named functions can be called"));
                };
                left = E::new(EK::Call(n, args))?;
                continue;
            }
            let op = match self.current() {
                K::Sym(s) | K::Id(s) => s.clone(),
                _ => break,
            };
            let prec = match op.as_str() {
                "=" | "+=" | "-=" | "*=" | "/=" | "%=" => 1,
                "or" | "||" => 2,
                "and" | "&&" => 3,
                "==" | "!=" => 4,
                "<" | "<=" | ">" | ">=" => 5,
                "+" | "-" => 6,
                "*" | "/" | "%" => 7,
                _ => break,
            };
            if prec < min {
                break;
            }
            self.p += 1;
            let right = self.expr(if prec == 1 { prec } else { prec + 1 }, depth + 1)?;
            left = if prec == 1 {
                let EK::Name(n) = left.kind else {
                    return Err(self.fail("assignment target must be a name"));
                };
                let value = if op == "=" {
                    right
                } else {
                    E::new(EK::Binary(
                        op[..1].into(),
                        Box::new(E::new(EK::Name(n.clone()))?),
                        Box::new(right),
                    ))?
                };
                E::new(EK::Assign(n, Box::new(value)))?
            } else {
                E::new(EK::Binary(op, Box::new(left), Box::new(right)))?
            };
        }
        Ok(left)
    }
    fn program(&mut self) -> Result<Vec<SourceFunction>, String> {
        let mut functions = Vec::new();
        let mut body = Vec::new();
        while !matches!(self.current(), K::End) {
            if self.eat(";") {
                continue;
            }
            if self.eat("fn") {
                let name = self.name()?;
                self.expect("(")?;
                let mut params = Vec::new();
                if !self.eat(")") {
                    loop {
                        params.push(self.name()?);
                        if params.len() > MAX_PARAMS {
                            return Err(self.fail("parameter budget exceeded"));
                        }
                        if self.eat(")") {
                            break;
                        }
                        self.expect(",")?;
                    }
                }
                let f = SourceFunction {
                    name,
                    params,
                    body: self.block()?,
                };
                functions.push(f);
                if functions.len() >= MAX_FUNCTIONS {
                    return Err(self.fail("function budget exceeded"));
                }
            } else {
                body.push(self.stmt()?);
            }
            self.eat(";");
        }
        functions.insert(
            0,
            SourceFunction {
                name: "__entry".into(),
                params: vec![],
                body,
            },
        );
        Ok(functions)
    }
}
struct Lower<'a> {
    f: Function,
    cur: Option<usize>,
    scopes: Vec<HashMap<String, (Slot, bool)>>,
    functions: &'a HashMap<String, (u32, usize)>,
    strings: &'a mut Vec<String>,
    loops: Vec<(usize, usize)>,
}
impl Lower<'_> {
    fn slot(&mut self, t: Type) -> Result<Slot, String> {
        if self.f.slots.len() >= MAX_SLOTS {
            return Err("SRC002: slot budget exceeded".into());
        }
        let s = self.f.slots.len() as Slot;
        self.f.slots.push(t);
        Ok(s)
    }
    fn block(&mut self) -> Result<usize, String> {
        if self.f.blocks.len() >= MAX_BLOCKS {
            return Err("SRC002: block budget exceeded".into());
        }
        let n = self.f.blocks.len();
        self.f.blocks.push(Block {
            instructions: vec![],
            term: Term::Jump(n as u32),
        });
        Ok(n)
    }
    fn emit(&mut self, i: Inst) {
        self.f.blocks[self.cur.expect("live lowering block")]
            .instructions
            .push(i);
    }
    fn term(&mut self, t: Term) {
        if let Some(b) = self.cur.take() {
            self.f.blocks[b].term = t;
        }
    }
    fn lookup(&self, n: &str) -> Option<(Slot, bool)> {
        self.scopes.iter().rev().find_map(|s| s.get(n).copied())
    }
    fn constant(&mut self, c: Constant) -> Result<Slot, String> {
        let d = self.slot(c.ty())?;
        self.emit(Inst::Const(d, c));
        Ok(d)
    }
    fn truthy(&mut self, s: Slot) -> Result<Slot, String> {
        let d = self.slot(Type::Bool)?;
        self.emit(Inst::Truthy(d, s));
        Ok(d)
    }
    fn expr(&mut self, e: &E) -> Result<Slot, String> {
        match &e.kind {
            EK::Const(c) => self.constant(c.clone()),
            EK::String(s) => {
                let id = if let Some(i) = self.strings.iter().position(|x| x == s) {
                    i
                } else {
                    if self.strings.len() >= MAX_STRINGS {
                        return Err("SRC002: string budget exceeded".into());
                    }
                    self.strings.push(s.clone());
                    self.strings.len() - 1
                };
                self.constant(Constant::String(id as u32))
            }
            EK::Name(n) => self.lookup(n).map(|(s, _)| s).ok_or_else(|| {
                format!("SRC002: undefined variable '{n}' (globals/closures not supported)")
            }),
            EK::Assign(n, e) => {
                let v = self.expr(e)?;
                let d = if let Some((d, c)) = self.lookup(n) {
                    if c {
                        return Err(format!("SRC002: assignment to constant '{n}'"));
                    }
                    d
                } else {
                    let d = self.slot(self.f.slots[v as usize])?;
                    self.scopes
                        .last_mut()
                        .unwrap()
                        .insert(n.clone(), (d, false));
                    d
                };
                if self.f.slots[d as usize] != self.f.slots[v as usize] {
                    return Err("SRC002: variable changes type".into());
                }
                self.emit(Inst::Copy(d, v));
                Ok(d)
            }
            EK::Unary(op, e) => {
                let s = self.expr(e)?;
                if op == "!" {
                    if self.f.slots[s as usize] != Type::Bool {
                        return Err("SRC002: ! requires Bool".into());
                    }
                    let d = self.slot(Type::Bool)?;
                    self.emit(Inst::Not(d, s));
                    Ok(d)
                } else {
                    let d = self.slot(Type::Number)?;
                    self.emit(Inst::Neg(d, s));
                    Ok(d)
                }
            }
            EK::Binary(op, a, b) if matches!(op.as_str(), "and" | "or" | "&&" | "||") => {
                let a = self.expr(a)?;
                let cond = self.truthy(a)?;
                let d = self.slot(Type::Bool)?;
                self.emit(Inst::Copy(d, cond));
                let rhs = self.block()?;
                let end = self.block()?;
                let and = op == "and" || op == "&&";
                self.term(Term::Branch {
                    cond,
                    yes: if and { rhs } else { end } as u32,
                    no: if and { end } else { rhs } as u32,
                });
                self.cur = Some(rhs);
                let b = self.expr(b)?;
                let b = self.truthy(b)?;
                self.emit(Inst::Copy(d, b));
                self.term(Term::Jump(end as u32));
                self.cur = Some(end);
                Ok(d)
            }
            EK::Binary(op, a, b) => {
                let a = self.expr(a)?; // Snapshot operands before evaluating side effects in RHS.
                let saved = self.slot(self.f.slots[a as usize])?;
                self.emit(Inst::Copy(saved, a));
                let b = self.expr(b)?;
                let op = match op.as_str() {
                    "+" => Bin::Add,
                    "-" => Bin::Sub,
                    "*" => Bin::Mul,
                    "/" => Bin::Div,
                    "%" => Bin::Rem,
                    "==" => Bin::Eq,
                    "!=" => Bin::Ne,
                    "<" => Bin::Lt,
                    "<=" => Bin::Le,
                    ">" => Bin::Gt,
                    ">=" => Bin::Ge,
                    _ => return Err("SRC002: unsupported operator".into()),
                };
                let ty = if matches!(
                    op,
                    Bin::Eq | Bin::Ne | Bin::Lt | Bin::Le | Bin::Gt | Bin::Ge
                ) {
                    Type::Bool
                } else {
                    Type::Number
                };
                let d = self.slot(ty)?;
                self.emit(Inst::Binary(d, op, saved, b));
                Ok(d)
            }
            EK::Call(n, args) => {
                if n == "echo" || n == "print" {
                    if args.len() != 1 {
                        return Err("SRC002: echo/print require one argument".into());
                    }
                    let a = self.expr(&args[0])?;
                    self.emit(Inst::Print(a));
                    return self.constant(Constant::Int(0));
                }
                let (id, arity) = *self
                    .functions
                    .get(n)
                    .ok_or_else(|| format!("SRC002: unknown function '{n}'"))?;
                if args.len() != arity {
                    return Err("SRC002: call arity mismatch".into());
                }
                let mut values = Vec::new();
                for a in args {
                    let s = self.expr(a)?;
                    let snapshot = self.slot(self.f.slots[s as usize])?;
                    self.emit(Inst::Copy(snapshot, s));
                    values.push(snapshot);
                }
                let dst = self.slot(Type::Number)?;
                self.emit(Inst::Call {
                    dst,
                    function: id,
                    args: values,
                });
                Ok(dst)
            }
        }
    }
    fn sequence(&mut self, body: &[S], scope: bool) -> Result<(), String> {
        if scope {
            self.scopes.push(HashMap::new());
        }
        for s in body {
            if self.cur.is_none() {
                return Err("SRC002: unreachable statement".into());
            }
            self.stmt(s)?;
        }
        if scope {
            self.scopes.pop();
        }
        Ok(())
    }
    fn stmt(&mut self, s: &S) -> Result<(), String> {
        match s {
            S::Let(n, e, c) => {
                let v = self.expr(e)?;
                let d = self.slot(self.f.slots[v as usize])?;
                if self.scopes.last().unwrap().contains_key(n) {
                    return Err("SRC002: duplicate variable".into());
                }
                self.scopes.last_mut().unwrap().insert(n.clone(), (d, *c));
                self.emit(Inst::Copy(d, v));
            }
            S::Expr(e) => {
                self.expr(e)?;
            }
            S::Return(e) => {
                let v = self.expr(e)?;
                self.term(Term::Return(v));
            }
            S::Block(b) => self.sequence(b, true)?,
            S::If(e, a, b) => {
                let v = self.expr(e)?;
                let cond = self.truthy(v)?;
                let yes = self.block()?;
                let no = self.block()?;
                let end = self.block()?;
                self.term(Term::Branch {
                    cond,
                    yes: yes as u32,
                    no: no as u32,
                });
                self.cur = Some(yes);
                self.sequence(a, true)?;
                let a_live = self.cur.is_some();
                self.term(Term::Jump(end as u32));
                self.cur = Some(no);
                self.sequence(b, true)?;
                let b_live = self.cur.is_some();
                self.term(Term::Jump(end as u32));
                self.cur = if a_live || b_live { Some(end) } else { None };
            }
            S::For(initial, condition, increment, b) => {
                // Like the existing interpreter, the initializer has loop scope;
                // continue targets the increment block, not the condition block.
                self.scopes.push(HashMap::new());
                if let Some(e) = initial {
                    self.expr(e)?;
                }
                let head = self.block()?;
                let body = self.block()?;
                let step = self.block()?;
                let end = self.block()?;
                self.term(Term::Jump(head as u32));
                self.cur = Some(head);
                let cond = if let Some(e) = condition {
                    let v = self.expr(e)?;
                    if self.f.slots[v as usize] != Type::Bool {
                        return Err("SRC002: native for condition requires Bool; use an explicit comparison".into());
                    }
                    v
                } else {
                    self.constant(Constant::Bool(true))?
                };
                self.term(Term::Branch {
                    cond,
                    yes: body as u32,
                    no: end as u32,
                });
                self.cur = Some(body);
                self.loops.push((step, end));
                self.sequence(b, true)?;
                self.loops.pop();
                self.term(Term::Jump(step as u32));
                self.cur = Some(step);
                if let Some(e) = increment {
                    self.expr(e)?;
                }
                self.term(Term::Jump(head as u32));
                self.cur = Some(end);
                self.scopes.pop();
            }
            S::While(e, b) => {
                let head = self.block()?;
                let body = self.block()?;
                let end = self.block()?;
                self.term(Term::Jump(head as u32));
                self.cur = Some(head);
                let v = self.expr(e)?;
                let cond = self.truthy(v)?;
                self.term(Term::Branch {
                    cond,
                    yes: body as u32,
                    no: end as u32,
                });
                self.cur = Some(body);
                self.loops.push((head, end));
                self.sequence(b, true)?;
                self.loops.pop();
                self.term(Term::Jump(head as u32));
                self.cur = Some(end);
            }
            S::Break | S::Continue => {
                let (head, end) = *self
                    .loops
                    .last()
                    .ok_or("SRC002: break/continue outside loop")?;
                self.term(Term::Jump(
                    if matches!(s, S::Break) { end } else { head } as u32
                ));
            }
        }
        Ok(())
    }
    fn finish(mut self) -> Result<Function, String> {
        if self.cur.is_some() {
            let zero = self.constant(Constant::Int(0))?;
            self.term(Term::Return(zero));
        }
        // Remove structural dead joins; this does not remove source statements.
        let mut live = vec![false; self.f.blocks.len()];
        let mut queue = vec![0];
        while let Some(i) = queue.pop() {
            if live[i] {
                continue;
            }
            live[i] = true;
            queue.extend(
                self.f.blocks[i]
                    .term
                    .edges()
                    .into_iter()
                    .map(|b| b as usize),
            );
        }
        let mut ids = vec![0; live.len()];
        let mut n = 0;
        for (i, b) in live.iter().enumerate() {
            if *b {
                ids[i] = n;
                n += 1;
            }
        }
        self.f.blocks = self
            .f
            .blocks
            .into_iter()
            .enumerate()
            .filter_map(|(i, mut b)| {
                if !live[i] {
                    return None;
                }
                b.term = match b.term {
                    Term::Jump(t) => Term::Jump(ids[t as usize]),
                    Term::Branch { cond, yes, no } => Term::Branch {
                        cond,
                        yes: ids[yes as usize],
                        no: ids[no as usize],
                    },
                    t => t,
                };
                Some(b)
            })
            .collect();
        Ok(self.f)
    }
}
pub fn compile(source: &str) -> Result<Module, String> {
    let tokens = lex(source)?;
    let parsed = Parser {
        tokens,
        p: 0,
        depth: 0,
    }
    .program()?;
    let mut names = HashMap::new();
    for (i, f) in parsed.iter().enumerate() {
        if (i != 0 && (f.name == "__entry" || f.name == "echo" || f.name == "print"))
            || names
                .insert(f.name.clone(), (i as u32, f.params.len()))
                .is_some()
        {
            return Err("SRC002: duplicate/reserved function".into());
        }
    }
    let mut m = Module {
        entry: 0,
        strings: vec![],
        functions: vec![],
    };
    for sf in parsed {
        let mut lower = Lower {
            f: Function {
                name: sf.name,
                params: sf.params.len() as u32,
                slots: vec![],
                blocks: vec![],
            },
            cur: None,
            scopes: vec![HashMap::new()],
            functions: &names,
            strings: &mut m.strings,
            loops: vec![],
        };
        for p in sf.params {
            let d = lower.slot(Type::Number)?;
            if lower.scopes[0].insert(p, (d, false)).is_some() {
                return Err("SRC002: duplicate parameter".into());
            }
        }
        lower.cur = Some(lower.block()?);
        lower.sequence(&sf.body, false)?;
        if lower.f.name != "__entry" && lower.cur.is_some() {
            return Err(
                "SRC002: explicit Number return required on all function paths in scalar profile"
                    .into(),
            );
        }
        m.functions.push(lower.finish()?);
    }
    m.verify()?;
    Ok(m)
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn lowers_loops_and_recursion() {
        compile("fn fib(n) { if n < 2 { return n } return fib(n-1)+fib(n-2) } x=0 while x<10 {x=x+1} echo(fib(x))").unwrap();
    }
    #[test]
    fn never_skips_unsupported_features() {
        for s in [
            "import math",
            "enum E { A }",
            "fn f(x=1) {}",
            "x=[1]",
            "fn f(){return true}",
            "a=1 a=true",
            "const a=1 a=2",
            "break",
            "echo(unknown)",
            "echo(1e+)",
            "echo(\"unclosed)",
            "fn f(x,x){}",
        ] {
            assert!(compile(s).is_err(), "{s}");
        }
    }
    #[test]
    fn parser_is_bounded() {
        assert!(compile(&format!("echo({}1{})", "-".repeat(200), " ")).is_err());
        assert!(compile(&format!("x={}", "1+".repeat(200) + "1")).is_err());
        assert!(compile(&format!("{}{}", "{".repeat(100), "}".repeat(100))).is_err());
    }
    #[test]
    fn preserves_utf8_literals_and_min_integer() {
        compile("echo(\"வணக்கம்\") echo(-9223372036854775808)").unwrap();
    }
    #[test]
    fn short_circuit_is_control_flow() {
        let m = compile("echo(false and (1/0>2))").unwrap();
        assert!(m.functions[0].blocks.len() > 1);
    }
}
