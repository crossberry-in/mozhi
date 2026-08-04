// Compile AST to bytecode chunks (one chunk per function).
use crate::ast::{Expr, Stmt};
use crate::opcode::{Chunk, Op};
use crate::token::Tok;
use crate::value::Value;

pub struct Compiler {
    pub chunks: Vec<Chunk>,
    cur: usize,          // current chunk index
    loops: Vec<LoopInfo>,
    pub module_error: Option<String>,
}

struct LoopInfo {
    break_jumps: Vec<usize>,
    continue_target: usize,
}

impl Compiler {
    pub fn new() -> Self {
        let main = Chunk::new();
        Compiler { chunks: vec![main], cur: 0, loops: Vec::new(), module_error: None }
    }

    fn chunk(&mut self) -> &mut Chunk { &mut self.chunks[self.cur] }

    fn emit(&mut self, op: Op) { self.chunk().code.push(op); }
    fn pos(&self) -> usize { self.chunks[self.cur].code.len() }

    fn const_idx(&mut self, v: Value) -> usize { self.chunk().add_const(v) }
    fn emit_const(&mut self, v: Value) {
        let c = self.const_idx(v);
        self.emit(Op::Const(c));
    }
    fn emit_getvar(&mut self, name: &str) {
        let i = self.chunk().intern(name);
        self.emit(Op::GetVar(i));
    }
    fn emit_setvar(&mut self, name: &str) {
        let i = self.chunk().intern(name);
        self.emit(Op::SetVar(i));
    }

    pub fn finish_main(mut self) -> Vec<Chunk> {
        self.chunks[0].code.push(Op::Halt);
        self.chunks
    }

    pub fn compile(&mut self, stmts: &[Stmt]) {
        for s in stmts { self.compile_stmt(s); }
    }

    fn compile_stmt(&mut self, s: &Stmt) {
        match s {
            Stmt::Expr(e) => { self.compile_expr(e); self.emit(Op::Pop); }
            Stmt::Let(name, e) | Stmt::Const(name, e) => { self.compile_expr(e); self.emit_setvar(name); }
            Stmt::Return(e) => { self.compile_expr(e); self.emit(Op::Return); }
            Stmt::Block(b) => { for st in b { self.compile_stmt(st); } }
            Stmt::If(cond, then_b, alt) => {
                self.compile_expr(cond);
                let jf = self.emit_jump(Op::JumpIfFalse(0));
                for st in then_b { self.compile_stmt(st); }
                let jump = self.emit_jump(Op::Jump(0));
                self.patch_jump(jf);
                if let Some(alt) = alt {
                    match &**alt {
                        Stmt::Block(b) => { for st in b { self.compile_stmt(st); } }
                        Stmt::If(_, _, _) => {
                            // nested if/else: compile as if statement
                            self.compile_stmt(&**alt);
                        }
                        _ => {}
                    }
                }
                self.patch_jump(jump);
            }
            Stmt::While(cond, body) => {
                let start = self.pos();
                self.compile_expr(cond);
                let jf = self.emit_jump(Op::JumpIfFalse(0));
                self.loops.push(LoopInfo { break_jumps: Vec::new(), continue_target: start });
                for st in body { self.compile_stmt(st); }
                self.emit(Op::Jump((start as isize) - (self.pos() as isize) - 1));
                let breaks = self.loops.pop().unwrap();
                self.patch_jump(jf);
                for b in breaks.break_jumps { self.patch_jump(b); }
            }
            Stmt::ForIn(var, iter, body) => {
                self.compile_forin(var, iter, body);
            }
            Stmt::For { init, cond, post, body } => {
                if let Some(i) = init { self.compile_stmt(i); }
                let start = self.pos();
                if let Some(c) = cond {
                    self.compile_expr(c);
                    let jf = self.emit_jump(Op::JumpIfFalse(0));
                    self.loops.push(LoopInfo { break_jumps: Vec::new(), continue_target: 0 });
                    for st in body { self.compile_stmt(st); }
                    if let Some(p) = post {
                        let ct = self.pos();
                        if let Some(l) = self.loops.last_mut() { l.continue_target = ct; }
                        self.compile_expr(p); self.emit(Op::Pop);
                    }
                    self.emit(Op::Jump((start as isize) - (self.pos() as isize) - 1));
                    let breaks = self.loops.pop().unwrap();
                    self.patch_jump(jf);
                    for b in breaks.break_jumps { self.patch_jump(b); }
                } else {
                    self.loops.push(LoopInfo { break_jumps: Vec::new(), continue_target: 0 });
                    for st in body { self.compile_stmt(st); }
                    if let Some(p) = post { self.compile_expr(p); self.emit(Op::Pop); }
                    self.emit(Op::Jump((start as isize) - (self.pos() as isize) - 1));
                    let breaks = self.loops.pop().unwrap();
                    for b in breaks.break_jumps { self.patch_jump(b); }
                }
            }
            Stmt::Break => {
                let j = self.emit_jump(Op::Jump(0));
                if let Some(l) = self.loops.last_mut() {
                    l.break_jumps.push(j);
                }
            }
            Stmt::Continue => {
                if let Some(l) = self.loops.last() {
                    let target = l.continue_target;
                    self.emit(Op::Jump((target as isize) - (self.pos() as isize) - 1));
                }
            }
            Stmt::FuncDecl { name, params, body } => {
                let ci = self.compile_func(Some(name.clone()), params.clone(), body);
                self.emit(Op::Closure(ci));
                self.emit_setvar(name);
            }
            Stmt::Import { alias, pkg } => {
                // Resolve the module source at compile time, compile its
                // top-level statements into a module chunk, and emit LoadModule.
                let mci = match crate::module::resolve(&pkg) {
                    Ok(s) => self.compile_module(&s),
                    Err(e) => {
                        self.module_error = Some(e);
                        0
                    }
                };
                let alias_idx = self.const_idx(Value::Str(alias.clone()));
                self.emit(Op::LoadModule(alias_idx, mci));
            }
            Stmt::Match(expr, cases, default) => {
                // compile: expr value on stack; for each case, dup, compare, jump
                self.compile_expr(expr);
                // value on stack; we'll keep it and use dup/compare
                let mut end_jumps = Vec::new();
                for (pat, val) in cases {
                    self.emit(Op::Dup);
                    self.compile_expr(pat);
                    self.emit(Op::Eq);
                    let jf = self.emit_jump(Op::JumpIfFalse(0));
                    self.emit(Op::Pop); // pop the match value
                    self.compile_expr(val);
                    let jmp = self.emit_jump(Op::Jump(0));
                    end_jumps.push(jmp);
                    self.patch_jump(jf);
                }
                // default
                if let Some(d) = default {
                    self.emit(Op::Pop);
                    self.compile_expr(d);
                } else {
                    self.emit(Op::Pop);
                    self.emit_const(Value::Null);
                }
                for j in end_jumps { self.patch_jump(j); }
                // leave result as an expression value; caller may Pop (expr stmt)
            }
        }
    }

    fn compile_forin(&mut self, var: &str, iter: &Expr, body: &[Stmt]) {
        // Lower for-in to an explicit index loop over an array.
        // We compile: it = iterable; i = 0; while i < it.len() { var = it[i]; body; i += 1 }
        // Use environment-less bytecode with a hidden iterator approach:
        // We push [iterable, index] and manage via stack ops. Simpler: use a
        // temporary variable for the iterator (env-based). We'll use SetVar("_iter")
        // and SetVar("_i").
        self.compile_expr(iter);
        self.emit_setvar("_iter");
        self.emit_const(Value::Int(0));
        self.emit_setvar("_i");

        let start = self.pos();
        // condition: _i < _iter.len()
        self.emit_getvar("_i");
        self.emit_getvar("_iter");
        self.emit_const(Value::Str("len".to_string()));
        self.emit(Op::CallMethod(1)); // _iter.len()  (obj + method, 0 args)
        self.emit(Op::Lt);
        let jf = self.emit_jump(Op::JumpIfFalse(0));

        // var = _iter[_i]
        self.emit_getvar("_iter");
        self.emit_getvar("_i");
        self.emit(Op::GetIndex);
        self.emit_setvar(var);

        self.loops.push(LoopInfo { break_jumps: Vec::new(), continue_target: 0 });
        for st in body { self.compile_stmt(st); }
        // increment _i
        self.emit_getvar("_i");
        self.emit_const(Value::Int(1));
        self.emit(Op::Add);
        self.emit_setvar("_i");

        self.emit(Op::Jump((start as isize) - (self.pos() as isize) - 1));
        let breaks = self.loops.pop().unwrap();
        self.patch_jump(jf);
        for b in breaks.break_jumps { self.patch_jump(b); }
    }

    fn compile_expr(&mut self, e: &Expr) {
        match e {
            Expr::Int(i) => self.emit_const(Value::Int(*i)),
            Expr::Float(f) => self.emit_const(Value::Float(*f)),
            Expr::Str(s) => self.emit_const(Value::Str(s.clone())),
            Expr::Bool(b) => self.emit_const(Value::Bool(*b)),
            Expr::Null => self.emit_const(Value::Null),
            Expr::Ident(n) => self.emit_getvar(n),
            Expr::Infix(l, op, r) => {
                self.compile_expr(l);
                self.compile_expr(r);
                let op = op.clone();
                match op {
                    Tok::Plus => self.emit(Op::Add),
                    Tok::Minus => self.emit(Op::Sub),
                    Tok::Star => self.emit(Op::Mul),
                    Tok::Slash => self.emit(Op::Div),
                    Tok::Mod => self.emit(Op::Mod),
                    Tok::Power => self.emit(Op::Pow),
                    Tok::Eq => self.emit(Op::Eq),
                    Tok::Ne => self.emit(Op::Ne),
                    Tok::Lt => self.emit(Op::Lt),
                    Tok::Gt => self.emit(Op::Gt),
                    Tok::Le => self.emit(Op::Le),
                    Tok::Ge => self.emit(Op::Ge),
                    Tok::And => self.emit(Op::And),
                    Tok::Or => self.emit(Op::Or),
                    _ => {}
                }
            }
            Expr::Prefix(op, e) => {
                self.compile_expr(e);
                match op {
                    Tok::Minus => self.emit(Op::Neg),
                    Tok::Bang => self.emit(Op::Not),
                    _ => {}
                }
            }
            Expr::Assign(target, value) => {
                match &**target {
                    Expr::Ident(n) => { self.compile_expr(value); self.emit_setvar(n); }
                    Expr::Index(obj, idx) => {
                        self.compile_expr(obj);
                        self.compile_expr(idx);
                        self.compile_expr(value);
                        self.emit(Op::SetIndex);
                    }
                    Expr::Method(obj, field, args) if args.is_empty() => {
                        // field set: obj, value, SetField(field)
                        self.compile_expr(obj);
                        self.compile_expr(value);
                        let fi = self.const_idx(Value::Str(field.clone()));
                        self.emit(Op::SetField(fi));
                    }
                    _ => { self.compile_expr(value); self.emit(Op::Pop); }
                }
            }
            Expr::Index(obj, idx) => {
                self.compile_expr(obj);
                self.compile_expr(idx);
                self.emit(Op::GetIndex);
            }
            Expr::Call(f, args) => {
                // special: __return marker (from match arm `=> return X`)
                if let Expr::Ident(n) = &**f {
                    if n == "__return" {
                        if let Some(a) = args.first() { self.compile_expr(a); }
                        else { self.emit_const(Value::Null); }
                        self.emit(Op::Return);
                        return;
                    }
                }
                self.compile_expr(f);
                for a in args { self.compile_expr(a); }
                self.emit(Op::Call(args.len()));
            }
            Expr::Method(obj, method, args) => {
                if args.is_empty() {
                    // field access (struct/map): obj -> GetField
                    self.compile_expr(obj);
                    let fi = self.const_idx(Value::Str(method.clone()));
                    self.emit(Op::GetField(fi));
                } else {
                    self.compile_expr(obj);
                    self.emit_const(Value::Str(method.clone()));
                    for a in args { self.compile_expr(a); }
                    self.emit(Op::CallMethod(args.len() + 1));
                }
            }
            Expr::Array(items) => {
                for it in items { self.compile_expr(it); }
                self.emit(Op::Array(items.len()));
            }
            Expr::Map(kv) => {
                for (k, v) in kv {
                    self.emit_const(Value::Str(k.clone()));
                    self.compile_expr(v);
                }
                self.emit(Op::Map(kv.len()));
            }
            Expr::Fn { params, body, name } => {
                let ci = self.compile_func(name.clone(), params.clone(), body);
                self.emit(Op::Closure(ci));
            }
        }
    }

    fn compile_func(&mut self, name: Option<String>, params: Vec<String>, body: &[Stmt]) -> usize {
        let idx = self.chunks.len();
        self.chunks.push(Chunk::new());
        let saved_cur = self.cur;
        self.cur = idx;
        self.chunks[idx].name = name;
        self.chunks[idx].params = params;
        // compile body
        for st in body { self.compile_stmt(st); }
        // implicit return of top (or null)
        self.emit(Op::Return);
        self.cur = saved_cur;
        idx
    }

    // Compile a module's source into a fresh module chunk (index returned).
    fn compile_module(&mut self, source: &str) -> usize {
        // parse the module
        let mut parser = crate::parser::Parser::new(source);
        let program = match parser.parse() {
            Ok(p) => p,
            Err(_) => return 0,
        };
        let idx = self.chunks.len();
        self.chunks.push(Chunk::new());
        let saved_cur = self.cur;
        self.cur = idx;
        for st in &program.statements {
            // skip nested imports inside module for simplicity (avoid recursion)
            if !matches!(st, Stmt::Import { .. }) {
                self.compile_stmt(st);
            }
        }
        self.emit(Op::Return);
        self.cur = saved_cur;
        idx
    }

    fn emit_jump(&mut self, op: Op) -> usize {
        let p = self.pos();
        self.emit(op);
        p
    }
    fn patch_jump(&mut self, offset: usize) {
        let target = self.pos();
        // VM does `ip += 1` before executing the jump, so relative offset is
        // relative to (offset + 1). delta = target - (offset + 1).
        let delta = (target as isize) - (offset as isize) - 1;
        match self.chunks[self.cur].code[offset] {
            Op::JumpIfFalse(_) => self.chunks[self.cur].code[offset] = Op::JumpIfFalse(delta),
            Op::Jump(_) => self.chunks[self.cur].code[offset] = Op::Jump(delta),
            _ => {}
        }
    }
}
