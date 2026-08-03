// Runtime values for the Mozhi bytecode VM.
use std::cell::RefCell;
use std::collections::HashMap;
use std::fmt;
use std::rc::Rc;

use crate::ast::Stmt;

pub type Arr = Rc<RefCell<Vec<Value>>>;
pub type MapT = Rc<RefCell<HashMap<String, Value>>>;

#[derive(Clone)]
pub enum Value {
    Int(i64),
    Float(f64),
    Str(String),
    Bool(bool),
    Null,
    Array(Arr),
    Map(MapT),
    // user function / closure
    Func(Closure),
    // a module namespace (imported library): holds its own environment
    Module(Rc<Env>),
    // builtin
    Builtin(String),
    // wrapped return signal
    Ret(Box<Value>),
    // break / continue signals
    Break,
    Continue,
}

impl std::fmt::Debug for Value {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{}", self)
    }
}

#[derive(Clone)]
pub struct Closure {
    pub name: Option<String>,
    pub params: Vec<String>,
    pub body: Vec<Stmt>,
    pub env: Rc<Env>,
}

// Environment: linked scopes. Parents are shared via Rc so that creating a
// child scope (function call) is cheap (refcount bump) instead of a deep clone.
#[derive(Clone)]
pub struct Env {
    pub vars: HashMap<String, Value>,
    pub parent: Option<Rc<Env>>,
}

impl Env {
    pub fn new(parent: Option<Rc<Env>>) -> Self {
        Env { vars: HashMap::new(), parent }
    }
    pub fn get(&self, name: &str) -> Option<Value> {
        if let Some(v) = self.vars.get(name) { return Some(v.clone()); }
        if let Some(p) = &self.parent { return p.get(name); }
        None
    }
    // set in current scope or nearest enclosing; else create in current
    pub fn assign(&mut self, name: &str, value: Value) {
        self.vars.insert(name.to_string(), value);
    }
    pub fn set_local(&mut self, name: &str, value: Value) {
        self.vars.insert(name.to_string(), value);
    }
}

impl Value {
    pub fn type_name(&self) -> &'static str {
        match self {
            Value::Int(_) => "int",
            Value::Float(_) => "float",
            Value::Str(_) => "string",
            Value::Bool(_) => "boolean",
            Value::Null => "null",
            Value::Array(_) => "array",
            Value::Map(_) => "map",
            Value::Func(_) => "function",
            Value::Module(_) => "module",
            Value::Builtin(_) => "builtin",
            Value::Ret(_) => "return",
            Value::Break => "break",
            Value::Continue => "continue",
        }
    }
    #[inline(always)]
    pub fn truthy(&self) -> bool {
        match self {
            Value::Bool(b) => *b,
            Value::Null => false,
            Value::Int(i) => *i != 0,
            Value::Float(f) => *f != 0.0,
            Value::Str(s) => !s.is_empty(),
            Value::Array(a) => !a.borrow().is_empty(),
            _ => true,
        }
    }
    #[inline(always)]
    pub fn as_float(&self) -> f64 {
        match self {
            Value::Int(i) => *i as f64,
            Value::Float(f) => *f,
            Value::Bool(b) => if *b { 1.0 } else { 0.0 },
            _ => 0.0,
        }
    }
}

impl fmt::Display for Value {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Value::Int(i) => write!(f, "{}", i),
            Value::Float(v) => write!(f, "{}", v),
            Value::Str(s) => write!(f, "{}", s),
            Value::Bool(b) => write!(f, "{}", b),
            Value::Null => write!(f, "null"),
            Value::Array(a) => {
                let items: Vec<String> = a.borrow().iter().map(|v| v.to_string()).collect();
                write!(f, "[{}]", items.join(", "))
            }
            Value::Map(m) => {
                let items: Vec<String> = m.borrow().iter().map(|(k, v)| format!("{}: {}", k, v)).collect();
                write!(f, "{{ {} }}", items.join(", "))
            }
            Value::Func(c) => write!(f, "fn({})", c.params.join(", ")),
            Value::Builtin(b) => write!(f, "builtin {}", b),
            Value::Module(_) => write!(f, "module"),
            Value::Ret(v) => write!(f, "{}", v),
            Value::Break => write!(f, "break"),
            Value::Continue => write!(f, "continue"),
        }
    }
}
