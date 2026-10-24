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

    /// Serialize Value to JSON string.
    pub fn to_json(&self) -> String {
        match self {
            Value::Int(i) => i.to_string(),
            Value::Float(f) => {
                if f.fract() == 0.0 { format!("{:.1}", f) } else { f.to_string() }
            }
            Value::Str(s) => format!("\"{}\"", s.replace('\\', "\\\\").replace('"', "\\\"").replace('\n', "\\n").replace('\t', "\\t")),
            Value::Bool(b) => b.to_string(),
            Value::Null => "null".to_string(),
            Value::Array(a) => {
                let items: Vec<String> = a.borrow().iter().map(|v| v.to_json()).collect();
                format!("[{}]", items.join(","))
            }
            Value::Map(m) => {
                let items: Vec<String> = m.borrow().iter()
                    .map(|(k, v)| format!("\"{}\":{}", k.replace('"', "\\\""), v.to_json()))
                    .collect();
                format!("{{{}}}", items.join(","))
            }
            _ => "null".to_string(),
        }
    }

    /// Parse JSON string into Value. Simple recursive descent parser.
    pub fn from_json(s: &str) -> Option<Value> {
        let s = s.trim();
        if s.is_empty() { return None; }
        if s == "null" { return Some(Value::Null); }
        if s == "true" { return Some(Value::Bool(true)); }
        if s == "false" { return Some(Value::Bool(false)); }
        if s.starts_with('"') && s.ends_with('"') {
            return Some(Value::Str(s[1..s.len()-1].replace("\\\"", "\"").replace("\\n", "\n").replace("\\\\", "\\")));
        }
        if s.starts_with('[') && s.ends_with(']') {
            let inner = &s[1..s.len()-1].trim();
            if inner.is_empty() { return Some(Value::Array(Rc::new(RefCell::new(vec![])))); }
            let items = split_json_array(inner);
            let vals: Vec<Value> = items.iter().filter_map(|item| Value::from_json(item.trim())).collect();
            return Some(Value::Array(Rc::new(RefCell::new(vals))));
        }
        if s.starts_with('{') && s.ends_with('}') {
            let inner = &s[1..s.len()-1].trim();
            if inner.is_empty() { return Some(Value::Map(Rc::new(RefCell::new(HashMap::new())))); }
            let mut map = HashMap::new();
            let pairs = split_json_array(inner);
            for pair in pairs {
                let pair = pair.trim();
                if let Some(colon) = pair.find(':') {
                    let key = pair[..colon].trim().trim_matches('"').to_string();
                    let val = Value::from_json(pair[colon+1..].trim());
                    if let Some(v) = val { map.insert(key, v); }
                }
            }
            return Some(Value::Map(Rc::new(RefCell::new(map))));
        }
        // Number
        if let Ok(i) = s.parse::<i64>() { return Some(Value::Int(i)); }
        if let Ok(f) = s.parse::<f64>() { return Some(Value::Float(f)); }
        None
    }
}

/// Split a JSON array/object body by commas, respecting nesting.
fn split_json_array(s: &str) -> Vec<String> {
    let mut result = Vec::new();
    let mut current = String::new();
    let mut depth = 0;
    let mut in_str = false;
    let mut escape = false;

    for ch in s.chars() {
        if escape { current.push(ch); escape = false; continue; }
        if ch == '\\' { current.push(ch); escape = true; continue; }
        if ch == '"' { in_str = !in_str; current.push(ch); continue; }
        if in_str { current.push(ch); continue; }
        match ch {
            '[' | '{' => { depth += 1; current.push(ch); }
            ']' | '}' => { depth -= 1; current.push(ch); }
            ',' if depth == 0 => {
                result.push(current.clone());
                current.clear();
            }
            _ => current.push(ch),
        }
    }
    if !current.trim().is_empty() { result.push(current); }
    result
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
