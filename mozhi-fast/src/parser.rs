// Pratt parser for the Mozhi bytecode VM.
use crate::ast::{Expr, Program, Stmt};
use crate::lexer::Lexer;
use crate::token::Tok;

type PResult<T> = Result<T, String>;

pub struct Parser {
    tokens: Vec<Tok>,
    pos: usize,
    // names declared with `struct Name { ... }`
    struct_types: std::collections::HashSet<String>,
}

impl Parser {
    pub fn new(input: &str) -> Self {
        let mut lexer = Lexer::new(input);
        let mut tokens = Vec::new();
        loop {
            let t = lexer.next_token();
            let end = t == Tok::Eof;
            tokens.push(t);
            if end { break; }
        }
        Parser { tokens, pos: 0, struct_types: std::collections::HashSet::new() }
    }

    fn cur(&self) -> &Tok { &self.tokens[self.pos] }
    fn peek(&self) -> &Tok { &self.tokens[(self.pos + 1).min(self.tokens.len() - 1)] }
    fn advance(&mut self) { if self.pos + 1 < self.tokens.len() { self.pos += 1; } }
    fn expect(&mut self, t: Tok) -> PResult<()> {
        if *self.cur() == t { self.advance(); Ok(()) }
        else { Err(format!("expected {:?}, got {:?}", t, self.cur())) }
    }

    pub fn parse(&mut self) -> PResult<Program> {
        let mut statements = Vec::new();
        while *self.cur() != Tok::Eof {
            let s = self.parse_stmt()?;
            statements.push(s);
        }
        Ok(Program { statements })
    }

    fn parse_stmt(&mut self) -> PResult<Stmt> {
        let t = self.cur().clone();
        match t {
            Tok::Let => { self.advance(); let name = self.expect_ident()?; self.expect(Tok::Assign)?; let e = self.parse_expr()?; Ok(Stmt::Let(name, e)) }
            Tok::Const => { self.advance(); let name = self.expect_ident()?; self.expect(Tok::Assign)?; let e = self.parse_expr()?; Ok(Stmt::Const(name, e)) }
            Tok::Return => { self.advance(); if *self.cur() == Tok::Eof || *self.cur() == Tok::RBrace || *self.cur() == Tok::Semicolon {
                Ok(Stmt::Return(Expr::Null))
            } else { let e = self.parse_expr()?; Ok(Stmt::Return(e)) } }
            Tok::If => self.parse_if(),
            Tok::While => self.parse_while(),
            Tok::For => self.parse_for(),
            Tok::Match => self.parse_match(),
            Tok::Fn => self.parse_fn_decl(),
            Tok::Break => { self.advance(); Ok(Stmt::Break) }
            Tok::Continue => { self.advance(); Ok(Stmt::Continue) }
            Tok::LBrace => { self.advance(); let b = self.parse_block()?; Ok(Stmt::Block(b)) }
            Tok::Import => self.parse_import(),
            Tok::Struct => self.parse_struct_decl(),
            Tok::Enum | Tok::Trait | Tok::Impl => {
                // skip unsupported declarations (parse as no-op)
                self.skip_decl()?;
                Ok(Stmt::Expr(Expr::Null))
            }
            _ => {
                                let e = self.parse_expr()?;
                Ok(Stmt::Expr(e))
            }
        }
    }

    fn parse_import(&mut self) -> PResult<Stmt> {
        // import alias from "pkg"  OR  import "pkg"
        self.advance(); // import
        if matches!(self.cur(), Tok::Str(_)) {
            // import "pkg" (no alias) — use basename as alias
            let pkg = if let Tok::Str(s) = self.cur() { s.clone() } else { String::new() };
            self.advance();
            let alias = pkg.split('/').last().unwrap_or(&pkg)
                .trim_end_matches(".mz").to_string();
            return Ok(Stmt::Import { alias, pkg });
        }
        let alias = self.expect_ident()?;
        if *self.cur() == Tok::From {
            self.advance();
        }
        // from "pkg"
        if let Tok::Str(s) = self.cur() {
            let pkg = s.clone();
            self.advance();
            return Ok(Stmt::Import { alias, pkg });
        }
        // bare: import alias  (pkg = alias)
        Ok(Stmt::Import { alias: alias.clone(), pkg: alias })
    }

    fn skip_decl(&mut self) -> PResult<()> {
        // Skip a declaration until matching close brace or semicolon.
        let mut depth = 0;
        loop {
            match self.cur() {
                Tok::Eof => break,
                Tok::LBrace => { depth += 1; self.advance(); }
                Tok::RBrace => { depth -= 1; self.advance(); if depth <= 0 { break; } }
                Tok::Semicolon if depth == 0 => { self.advance(); break; }
                _ => self.advance(),
            }
        }
        Ok(())
    }

    fn expect_ident(&mut self) -> PResult<String> {
        if let Tok::Ident(s) = self.cur() { let s = s.clone(); self.advance(); Ok(s) }
        else { Err(format!("expected identifier, got {:?}", self.cur())) }
    }

    fn parse_block(&mut self) -> PResult<Vec<Stmt>> {
        let mut stmts = Vec::new();
        while *self.cur() != Tok::RBrace && *self.cur() != Tok::Eof {
            stmts.push(self.parse_stmt()?);
        }
        if *self.cur() == Tok::RBrace { self.advance(); }
        Ok(stmts)
    }

    fn parse_if(&mut self) -> PResult<Stmt> {
        self.advance(); // if
        let cond = self.parse_expr()?;
        self.expect(Tok::LBrace)?;
        let then_b = self.parse_block()?;
        let mut alt: Option<Box<Stmt>> = None;
        if *self.cur() == Tok::Else {
            self.advance();
            if *self.cur() == Tok::If {
                alt = Some(Box::new(self.parse_if()?));
            } else {
                self.expect(Tok::LBrace)?;
                let b = self.parse_block()?;
                alt = Some(Box::new(Stmt::Block(b)));
            }
        }
        Ok(Stmt::If(cond, then_b, alt))
    }

    fn parse_while(&mut self) -> PResult<Stmt> {
        self.advance(); // while
        let cond = self.parse_expr()?;
        self.expect(Tok::LBrace)?;
        let body = self.parse_block()?;
        Ok(Stmt::While(cond, body))
    }

    fn parse_for(&mut self) -> PResult<Stmt> {
        self.advance(); // for
        // for-in: for x in iterable
        if matches!(self.cur(), Tok::Ident(_)) && *self.peek() == Tok::In {
            let var = self.expect_ident()?;
            self.advance(); // in
            let iter = self.parse_expr()?;
            self.expect(Tok::LBrace)?;
            let body = self.parse_block()?;
            return Ok(Stmt::ForIn(var, iter, body));
        }
        // c-style for(init; cond; post) — parens optional
        let has_paren = *self.cur() == Tok::LParen;
        if has_paren { self.advance(); }
        let init = if *self.cur() == Tok::Semicolon { None }
            else { Some(Box::new(self.parse_stmt()?)) };
        self.expect(Tok::Semicolon)?;
        let cond = if *self.cur() == Tok::Semicolon { None } else { Some(self.parse_expr()?) };
        self.expect(Tok::Semicolon)?;
        let post = if has_paren && *self.cur() == Tok::RParen { None }
                   else if !has_paren && *self.cur() == Tok::LBrace { None }
                   else { Some(self.parse_expr()?) };
        if has_paren { self.expect(Tok::RParen)?; }
        self.expect(Tok::LBrace)?;
        let body = self.parse_block()?;
        Ok(Stmt::For { init, cond, post, body })
    }

    fn parse_match_value(&mut self) -> PResult<Expr> {
        // a match arm value can be an expression, or a return statement (common
        // in the enums example: `0 => return "Red"`)
        if *self.cur() == Tok::Return {
            self.advance();
            let e = if *self.cur() == Tok::RBrace || *self.cur() == Tok::Semicolon {
                Expr::Null
            } else { self.parse_expr()? };
            // represent `return X` as a call-like wrapper handled by compiler
            return Ok(Expr::Call(Box::new(Expr::Ident("__return".into())), vec![e]));
        }
        self.parse_expr()
    }

    fn parse_match(&mut self) -> PResult<Stmt> {
        self.advance(); // match
        let expr = self.parse_expr()?;
        self.expect(Tok::LBrace)?;
        let mut cases: Vec<(Expr, Expr)> = Vec::new();
        let mut default: Option<Expr> = None;
        while *self.cur() != Tok::RBrace && *self.cur() != Tok::Eof {
            if matches!(self.cur(), Tok::Ident(s) if s == "_") {
                // wildcard default
                self.advance();
                self.expect(Tok::FatArrow)?;
                default = Some(self.parse_expr()?);
            } else {
                let pat = self.parse_expr()?;
                self.expect(Tok::FatArrow)?;
                let val = self.parse_match_value()?;
                cases.push((pat, val));
            }
        }
        if *self.cur() == Tok::RBrace { self.advance(); }
        Ok(Stmt::Match(expr, cases, default))
    }

    fn parse_struct_decl(&mut self) -> PResult<Stmt> {
        // `struct Name { field: type, ... }` — fields are dynamic via Maps
        self.advance(); // struct
        let name = self.expect_ident()?; // Name
        self.struct_types.insert(name);
        self.expect(Tok::LBrace)?;
        // skip fields until matching RBrace
        while *self.cur() != Tok::RBrace && *self.cur() != Tok::Eof {
            self.advance();
        }
        if *self.cur() == Tok::RBrace { self.advance(); }
        Ok(Stmt::Expr(Expr::Null))
    }

    fn parse_struct_literal(&mut self) -> PResult<Expr> {
        // cur is `{`. Parse `{ field: value, ... }` into a Map expression.
        self.advance(); // {
        let mut kv = Vec::new();
        while *self.cur() != Tok::RBrace && *self.cur() != Tok::Eof {
            let key = self.field_name()?;
            self.advance();
            self.expect(Tok::Colon)?;
            let value = self.parse_expr()?;
            kv.push((key, value));
            if *self.cur() == Tok::Comma { self.advance(); } else { break; }
        }
        self.expect(Tok::RBrace)?;
        self.parse_postfix(Expr::Map(kv))
    }

    // A struct field name can be an identifier OR a keyword used as a field
    // name (e.g. `in`, `out`, `type`) — map known keywords to their strings.
    fn field_name(&mut self) -> PResult<String> {
        if let Tok::Ident(s) = self.cur() { return Ok(s.clone()); }
        if let Tok::Str(s) = self.cur() { return Ok(s.clone()); }
        let name = match self.cur() {
            Tok::In => "in".into(),
            Tok::For => "for".into(),
            Tok::If => "if".into(),
            Tok::Else => "else".into(),
            Tok::While => "while".into(),
            Tok::Match => "match".into(),
            Tok::Return => "return".into(),
            Tok::Trait => "trait".into(),
            Tok::Impl => "impl".into(),
            Tok::Const => "const".into(),
            Tok::Fn => "fn".into(),
            _ => return Err(format!("expected field name, got {:?}", self.cur())),
        };
        Ok(name)
    }

    fn parse_fn_decl(&mut self) -> PResult<Stmt> {
        self.advance(); // fn
        let name = self.expect_ident()?;
        self.expect(Tok::LParen)?;
        let mut params = Vec::new();
        if *self.cur() != Tok::RParen {
            loop {
                params.push(self.expect_ident()?);
                if *self.cur() == Tok::Comma { self.advance(); } else { break; }
            }
        }
        self.expect(Tok::RParen)?;
        // optional return-type annotation: `-> type`
        if *self.cur() == Tok::Arrow {
            self.advance();
            // skip one or more type tokens (type name, optional [] for array)
            while matches!(self.cur(), Tok::Ident(_) | Tok::LBracket | Tok::RBracket) {
                self.advance();
            }
        }
        self.expect(Tok::LBrace)?;
        let body = self.parse_block()?;
        Ok(Stmt::FuncDecl { name, params, body })
    }

    // ---- expressions (Pratt) ----
    pub fn parse_expr(&mut self) -> PResult<Expr> {
        self.parse_expr_prec(0)
    }

    fn parse_expr_prec(&mut self, min_prec: u8) -> PResult<Expr> {
        let mut left = self.parse_prefix()?;
                loop {
            let prec = infix_prec(self.cur());
            if prec == 0 || prec < min_prec { break; }
            let op = self.cur().clone();
            self.advance();
            let right = self.parse_expr_prec(prec + 1)?;
            left = Expr::Infix(Box::new(left), op, Box::new(right));
        }
        Ok(left)
    }

    fn parse_prefix(&mut self) -> PResult<Expr> {
        let t = self.cur().clone();
        match t {
            Tok::Int(i) => { self.advance(); Ok(Expr::Int(i)) }
            Tok::Float(f) => { self.advance(); Ok(Expr::Float(f)) }
            Tok::Str(s) => { self.advance(); Ok(Expr::Str(s)) }
            Tok::True => { self.advance(); Ok(Expr::Bool(true)) }
            Tok::False => { self.advance(); Ok(Expr::Bool(false)) }
            Tok::Null => { self.advance(); Ok(Expr::Null) }
            Tok::Ident(s) => {
                self.advance();
                // could be assignment target
                self.parse_ident_suffix(Expr::Ident(s))
            }
            Tok::Bang | Tok::Minus | Tok::Plus => {
                self.advance();
                let e = self.parse_expr_prec(7)?;
                Ok(Expr::Prefix(t, Box::new(e)))
            }
            Tok::LParen => {
                self.advance();
                let e = self.parse_expr()?;
                self.expect(Tok::RParen)?;
                self.parse_postfix(e)
            }
            Tok::LBracket => {
                self.advance();
                let mut items = Vec::new();
                if *self.cur() != Tok::RBracket {
                    loop {
                        items.push(self.parse_expr()?);
                        if *self.cur() == Tok::Comma { self.advance(); if *self.cur() == Tok::RBracket { break; } }
                        else { break; }
                    }
                }
                self.expect(Tok::RBracket)?;
                self.parse_postfix(Expr::Array(items))
            }
            Tok::LBrace => {
                // anonymous map/object literal: `{ key: value, ... }`
                self.parse_struct_literal()
            }
            Tok::Fn => {
                // anonymous function
                self.advance();
                self.expect(Tok::LParen)?;
                let mut params = Vec::new();
                if *self.cur() != Tok::RParen {
                    loop {
                        params.push(self.expect_ident()?);
                        if *self.cur() == Tok::Comma { self.advance(); } else { break; }
                    }
                }
                self.expect(Tok::RParen)?;
                if *self.cur() == Tok::Arrow {
                    self.advance();
                    while matches!(self.cur(), Tok::Ident(_) | Tok::LBracket | Tok::RBracket) {
                        self.advance();
                    }
                }
                self.expect(Tok::LBrace)?;
                let body = self.parse_block()?;
                Ok(Expr::Fn { params, body, name: None })
            }
            _ => Err(format!("unexpected token {:?}", t)),
        }
    }

    fn parse_ident_suffix(&mut self, e: Expr) -> PResult<Expr> {
        // Handle `ident = value`, `ident[..] = ..`, calls, method calls, indexing
        match self.cur() {
            Tok::Assign | Tok::PlusAssign | Tok::MinusAssign | Tok::StarAssign | Tok::SlashAssign | Tok::ModAssign => {
                let op = self.cur().clone();
                self.advance();
                let value = self.parse_expr_prec(0)?;
                // convert compound to Infix-assign
                if op == Tok::Assign {
                    Ok(Expr::Assign(Box::new(e), Box::new(value)))
                } else {
                    let binop = match op {
                        Tok::PlusAssign => Tok::Plus,
                        Tok::MinusAssign => Tok::Minus,
                        Tok::StarAssign => Tok::Star,
                        Tok::SlashAssign => Tok::Slash,
                        Tok::ModAssign => Tok::Mod,
                        _ => unreachable!(),
                    };
                    let rhs = Expr::Infix(Box::new(e.clone()), binop, Box::new(value));
                    Ok(Expr::Assign(Box::new(e), Box::new(rhs)))
                }
            }
            Tok::LParen => {
                self.advance();
                let args = self.parse_args()?;
                self.parse_postfix(Expr::Call(Box::new(e), args))
            }
            Tok::LBracket => {
                // build index chain via parse_postfix, then check for assignment
                self.advance();
                let idx = self.parse_expr()?;
                self.expect(Tok::RBracket)?;
                let target = self.parse_postfix(Expr::Index(Box::new(e), Box::new(idx)))?;
                // if followed by assign, it's an index assignment
                if matches!(self.cur(), Tok::Assign | Tok::PlusAssign | Tok::MinusAssign | Tok::StarAssign | Tok::SlashAssign | Tok::ModAssign) {
                    let op = self.cur().clone();
                    self.advance();
                    let value = self.parse_expr_prec(0)?;
                    if op == Tok::Assign {
                        return Ok(Expr::Assign(Box::new(target), Box::new(value)));
                    } else {
                        let binop = match op {
                            Tok::PlusAssign => Tok::Plus,
                            Tok::MinusAssign => Tok::Minus,
                            Tok::StarAssign => Tok::Star,
                            Tok::SlashAssign => Tok::Slash,
                            Tok::ModAssign => Tok::Mod,
                            _ => unreachable!(),
                        };
                        let rhs = Expr::Infix(Box::new(target.clone()), binop, Box::new(value));
                        return Ok(Expr::Assign(Box::new(target), Box::new(rhs)));
                    }
                }
                Ok(target)
            }
            Tok::Dot => {
                self.advance();
                let method = self.field_name()?;
                self.advance();
                if *self.cur() == Tok::LParen {
                    self.advance();
                    let args = self.parse_args()?;
                    self.parse_postfix(Expr::Method(Box::new(e), method, args))
                } else {
                    // property/field access: `obj.field`
                    let target = Expr::Method(Box::new(e), method, Vec::new());
                    // if followed by assignment, `obj.field = v` (field set)
                    if matches!(self.cur(), Tok::Assign | Tok::PlusAssign | Tok::MinusAssign | Tok::StarAssign | Tok::SlashAssign | Tok::ModAssign) {
                        let op = self.cur().clone();
                        self.advance();
                        let value = self.parse_expr_prec(0)?;
                        if op == Tok::Assign {
                            return Ok(Expr::Assign(Box::new(target), Box::new(value)));
                        }
                        let binop = match op {
                            Tok::PlusAssign => Tok::Plus, Tok::MinusAssign => Tok::Minus,
                            Tok::StarAssign => Tok::Star, Tok::SlashAssign => Tok::Slash,
                            Tok::ModAssign => Tok::Mod, _ => unreachable!(),
                        };
                        let rhs = Expr::Infix(Box::new(target.clone()), binop, Box::new(value));
                        return Ok(Expr::Assign(Box::new(target), Box::new(rhs)));
                    }
                    let full = self.parse_postfix(target)?;
                    // field access then indices, then possible assignment: obj.f[i] = v
                    if matches!(self.cur(), Tok::Assign | Tok::PlusAssign | Tok::MinusAssign | Tok::StarAssign | Tok::SlashAssign | Tok::ModAssign) {
                        let op = self.cur().clone();
                        self.advance();
                        let value = self.parse_expr_prec(0)?;
                        if op == Tok::Assign {
                            return Ok(Expr::Assign(Box::new(full), Box::new(value)));
                        }
                        let binop = match op {
                            Tok::PlusAssign => Tok::Plus, Tok::MinusAssign => Tok::Minus,
                            Tok::StarAssign => Tok::Star, Tok::SlashAssign => Tok::Slash,
                            Tok::ModAssign => Tok::Mod, _ => unreachable!(),
                        };
                        let rhs = Expr::Infix(Box::new(full.clone()), binop, Box::new(value));
                        return Ok(Expr::Assign(Box::new(full), Box::new(rhs)));
                    }
                    Ok(full)
                }
            }
            Tok::LBrace => {
                // struct literal only when `e` is a declared struct type name
                if let Expr::Ident(n) = &e {
                    if self.struct_types.contains(n) {
                        return self.parse_struct_literal();
                    }
                }
                // otherwise, `{` starts a block — not handled as expr suffix
                self.parse_postfix(e)
            }
            _ => self.parse_postfix(e),
        }
    }

    fn parse_args(&mut self) -> PResult<Vec<Expr>> {
        let mut args = Vec::new();
                if *self.cur() != Tok::RParen {
            loop {
                args.push(self.parse_expr()?);
                if *self.cur() == Tok::Comma { self.advance(); } else { break; }
            }
        }
        self.expect(Tok::RParen)?;
                Ok(args)
    }

    fn parse_postfix(&mut self, mut e: Expr) -> PResult<Expr> {
        loop {
            match self.cur() {
                Tok::LBracket => {
                    self.advance();
                    let idx = self.parse_expr()?;
                    self.expect(Tok::RBracket)?;
                    e = Expr::Index(Box::new(e), Box::new(idx));
                }
                Tok::LParen => {
                    self.advance();
                    let args = self.parse_args()?;
                    e = Expr::Call(Box::new(e), args);
                }
                Tok::Dot => {
                    self.advance();
                    let method = self.field_name()?;
                    self.advance();
                    if *self.cur() == Tok::LParen {
                        self.advance();
                        let args = self.parse_args()?;
                        e = Expr::Method(Box::new(e), method, args);
                    } else {
                        e = Expr::Method(Box::new(e), method, Vec::new());
                    }
                }
                _ => break,
            }
        }
        Ok(e)
    }
}

fn infix_prec(t: &Tok) -> u8 {
    match t {
        Tok::Or => 1,
        Tok::And => 2,
        Tok::Eq | Tok::Ne => 3,
        Tok::Lt | Tok::Gt | Tok::Le | Tok::Ge => 4,
        Tok::Plus | Tok::Minus => 5,
        Tok::Star | Tok::Slash | Tok::Mod => 6,
        Tok::Power => 7,
        _ => 0,
    }
}
