// Bytecode opcodes for the Mozhi VM.
use crate::value::Value;

#[derive(Debug, Clone, Copy)]
pub enum Op {
    // push constant from chunk's const pool
    Const(usize),
    // variable access (env-based for closures)
    GetVar(usize),
    SetVar(usize),
    // index read/write (array or map)
    GetIndex,
    SetIndex,
    // field read/write (map/struct): obj, field(const idx)  ->  value
    GetField(usize),
    SetField(usize),
    // arithmetic / logical
    Add, Sub, Mul, Div, Mod, Pow, Neg, Not, And, Or,
    // comparison
    Eq, Ne, Lt, Gt, Le, Ge,
    // control flow
    Jump(isize),
    JumpIfFalse(isize),
    // helpers (currently unused but referenced)
    GetLen,
    Swap,
    // calls
    Call(usize),      // number of args
    CallMethod(usize),// method: stack = [obj, method, args...]; arg count = method+args
    Return,
    Pop,
    // collections
    Array(usize),     // pop n values -> push Array
    Map(usize),       // pop 2n values (k,v) -> push Map
    // closure creation: uses chunk at index (function body)
    Closure(usize),
    // load a module: bind `alias` (const idx) to a Module built from module-chunk idx
    LoadModule(usize, usize),
    // duplicate top (for index stores / method dispatch)
    Dup,
    // push a specific constant
    // end
    Halt,
}

#[derive(Debug, Clone)]
pub struct Chunk {
    pub code: Vec<Op>,
    pub consts: Vec<Value>,
    pub names: Vec<String>,
    pub params: Vec<String>,
    pub name: Option<String>,
}

impl Chunk {
    pub fn new() -> Self {
        Chunk { code: Vec::new(), consts: Vec::new(), names: Vec::new(), params: Vec::new(), name: None }
    }
    pub fn add_const(&mut self, v: Value) -> usize {
        self.consts.push(v);
        self.consts.len() - 1
    }
    pub fn intern(&mut self, s: &str) -> usize {
        if let Some(i) = self.names.iter().position(|x| x == s) {
            return i;
        }
        self.names.push(s.to_string());
        self.names.len() - 1
    }
}
