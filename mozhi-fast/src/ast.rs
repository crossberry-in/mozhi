// AST for the Mozhi bytecode VM.
use crate::token::Tok;

#[derive(Debug, Clone)]
pub enum Expr {
    Int(i64),
    Float(f64),
    Str(String),
    Bool(bool),
    Null,
    Ident(String),
    // Infix: (left, op, right)
    Infix(Box<Expr>, Tok, Box<Expr>),
    Prefix(Tok, Box<Expr>),
    // assignment: (target, value) — target is Ident or Index
    Assign(Box<Expr>, Box<Expr>),
    // index: (object, index)
    Index(Box<Expr>, Box<Expr>),
    // call: (function, args)
    Call(Box<Expr>, Vec<Expr>),
    // method call: (object, method, args)
    Method(Box<Expr>, String, Vec<Expr>),
    Array(Vec<Expr>),
    Map(Vec<(String, Expr)>),
    // closure
    Fn { params: Vec<String>, body: Vec<Stmt>, name: Option<String> },
    // index to an identifier for compound assignment; handled via Assign
}

#[derive(Debug, Clone)]
pub enum Stmt {
    Expr(Expr),
    // let/assign statement: (name, value)
    Let(String, Expr),
    // const: (name, value)
    Const(String, Expr),
    // return value
    Return(Expr),
    // block
    Block(Vec<Stmt>),
    // if: (cond, then_block, else_block_or_none)
    If(Expr, Vec<Stmt>, Option<Box<Stmt>>),
    // while: (cond, body)
    While(Expr, Vec<Stmt>),
    // for-in: (var, iterable_expr, body)
    ForIn(String, Expr, Vec<Stmt>),
    // c-style for: (init, cond, post, body)
    For { init: Option<Box<Stmt>>, cond: Option<Expr>, post: Option<Expr>, body: Vec<Stmt> },
    Break,
    Continue,
    // function declaration
    FuncDecl { name: String, params: Vec<String>, body: Vec<Stmt> },
    // import: `import alias from "pkg"`
    Import { alias: String, pkg: String },
    // match: (expr, [(pattern, value), ...], default)
    Match(Expr, Vec<(Expr, Expr)>, Option<Expr>),
    // expression then implicit result
}

#[derive(Debug, Clone)]
pub struct Program {
    pub statements: Vec<Stmt>,
}
