// Built-in functions for the Mozhi VM.
use crate::value::Value;

pub type BuiltinFn = fn(&[Value]) -> Result<Value, String>;

// ---------------------------------------------------------------------------
// Output capture
//
// Native targets write built-in output straight to stdout. The WebAssembly
// runtime has no stdout, so print/echo append to an in-module buffer that the
// JS host drains through the mozhi-wasm ABI after each run.
// ---------------------------------------------------------------------------
#[cfg(target_arch = "wasm32")]
thread_local! {
    static OUTPUT: std::cell::RefCell<String> = std::cell::RefCell::new(String::new());
}

/// Emit one line of built-in output (print/echo).
#[cfg(target_arch = "wasm32")]
pub fn emit_line(s: &str) {
    OUTPUT.with(|out| {
        let mut buf = out.borrow_mut();
        buf.push_str(s);
        buf.push('\n');
    });
}

/// Emit one line of built-in output (print/echo).
#[cfg(not(target_arch = "wasm32"))]
pub fn emit_line(s: &str) {
    println!("{}", s);
}

/// Drain captured output. Native builds already printed to stdout, so this
/// only returns captured bytes on WebAssembly.
#[cfg(target_arch = "wasm32")]
pub fn take_output() -> String {
    OUTPUT.with(|out| std::mem::take(&mut *out.borrow_mut()))
}

#[cfg(not(target_arch = "wasm32"))]
pub fn take_output() -> String {
    String::new()
}

/// Clear captured output without returning it.
#[cfg(target_arch = "wasm32")]
pub fn clear_output() {
    OUTPUT.with(|out| out.borrow_mut().clear());
}

#[cfg(not(target_arch = "wasm32"))]
pub fn clear_output() {}

fn num(v: &Value) -> f64 {
    match v {
        Value::Int(i) => *i as f64,
        Value::Float(f) => *f,
        _ => 0.0,
    }
}

pub fn call_builtin(name: &str, args: &[Value]) -> Result<Value, String> {
    match name {
        "echo" | "print" => {
            let s: Vec<String> = args.iter().map(|a| a.to_string()).collect();
            emit_line(&s.join(" "));
            Ok(Value::Null)
        }
        "len" => {
            match &args[0] {
                Value::Str(s) => Ok(Value::Int(s.chars().count() as i64)),
                Value::Array(a) => Ok(Value::Int(a.borrow().len() as i64)),
                _ => Err("len: argument must be array or string".into()),
            }
        }
        "push" => {
            if let Value::Array(a) = &args[0] {
                a.borrow_mut().push(args[1].clone());
                Ok(Value::Null)
            } else { Err("push: first arg must be array".into()) }
        }
        "pop" => {
            if let Value::Array(a) = &args[0] {
                a.borrow_mut().pop().ok_or_else(|| "pop: empty array".into())
            } else { Err("pop: arg must be array".into()) }
        }
        "int" => Ok(Value::Int(num(&args[0]) as i64)),
        "float" => Ok(Value::Float(num(&args[0]))),
        "string" => Ok(Value::Str(args[0].to_string())),
        "typeof" => Ok(Value::Str(args[0].type_name().to_string())),
        "sqrt" => Ok(Value::Float(num(&args[0]).sqrt())),
        "abs" => {
            match &args[0] {
                Value::Int(i) => Ok(Value::Int(i.abs())),
                Value::Float(f) => Ok(Value::Float(f.abs())),
                _ => Err("abs: need number".into()),
            }
        }
        "floor" => Ok(Value::Int(num(&args[0]).floor() as i64)),
        "ceil" => Ok(Value::Int(num(&args[0]).ceil() as i64)),
        "round" => Ok(Value::Int(num(&args[0]).round() as i64)),
        "min" => Ok(Value::Float(num(&args[0]).min(num(&args[1])))),
        "max" => Ok(Value::Float(num(&args[0]).max(num(&args[1])))),
        "clamp" => {
            let v = num(&args[0]).max(num(&args[1])).min(num(&args[2]));
            Ok(Value::Float(v))
        }
        "pow" => Ok(Value::Float(num(&args[0]).powf(num(&args[1])))),
        "exp" => Ok(Value::Float(num(&args[0]).exp())),
        "log" | "ln" => Ok(Value::Float(num(&args[0]).ln())),
        "log10" => Ok(Value::Float(num(&args[0]).log10())),
        "sin" => Ok(Value::Float(num(&args[0]).sin())),
        "cos" => Ok(Value::Float(num(&args[0]).cos())),
        "tan" => Ok(Value::Float(num(&args[0]).tan())),
        "input" => {
            #[cfg(target_arch = "wasm32")]
            {
                let _ = &args;
                return Err("input: stdin is not available in the browser runtime".into());
            }
            #[cfg(not(target_arch = "wasm32"))]
            {
                let mut line = String::new();
                use std::io::{stdin, Read};
                stdin().read_line(&mut line).ok();
                Ok(Value::Str(line.trim_end().to_string()))
            }
        }
        "write_file" => {
            #[cfg(target_arch = "wasm32")]
            {
                let _ = &args;
                return Err("write_file: the file system is not available in the browser runtime".into());
            }
            #[cfg(not(target_arch = "wasm32"))]
            {
            if args.len() < 2 { return Err("write_file: need path and content".into()); }
            let path = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("write_file: path must be string".into()) };
            let content = match &args[1] { Value::Str(s) => s.clone(), _ => return Err("write_file: content must be string".into()) };
            std::fs::write(&path, &content).map_err(|e| format!("write_file: {}", e))?;
            Ok(Value::Null)
            }
        }
        "read_file" => {
            #[cfg(target_arch = "wasm32")]
            {
                let _ = &args;
                return Err("read_file: the file system is not available in the browser runtime".into());
            }
            #[cfg(not(target_arch = "wasm32"))]
            {
            let path = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("read_file: path must be string".into()) };
            let content = std::fs::read_to_string(&path).map_err(|e| format!("read_file: {}", e))?;
            Ok(Value::Str(content))
            }
        }
        "file_exists" => {
            #[cfg(target_arch = "wasm32")]
            {
                let _ = &args;
                return Err("file_exists: the file system is not available in the browser runtime".into());
            }
            #[cfg(not(target_arch = "wasm32"))]
            {
            let path = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("file_exists: path must be string".into()) };
            Ok(Value::Bool(std::path::Path::new(&path).exists()))
            }
        }
        // JSON
        "json_encode" => {
            Ok(Value::Str(args[0].to_json()))
        }
        "json_decode" => {
            let s = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("json_decode: need string".into()) };
            Value::from_json(&s).ok_or_else(|| "json_decode: invalid JSON".into())
        }
        // HTTP
        "http_get" => {
            #[cfg(target_arch = "wasm32")]
            {
                let _ = &args;
                return Err("http_get: network access is not available in the browser runtime".into());
            }
            #[cfg(not(target_arch = "wasm32"))]
            {
            let url = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("http_get: need URL".into()) };
            if let Ok(out) = std::process::Command::new("curl").args(["-fsSL", "--max-time", "30", &url]).output() {
                Ok(Value::Str(String::from_utf8_lossy(&out.stdout).to_string()))
            } else {
                Err("http_get: curl not available".into())
            }
            }
        }
        "http_post" => {
            #[cfg(target_arch = "wasm32")]
            {
                let _ = &args;
                return Err("http_post: network access is not available in the browser runtime".into());
            }
            #[cfg(not(target_arch = "wasm32"))]
            {
            let url = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("http_post: need URL".into()) };
            let body = match &args[1] { Value::Str(s) => s.clone(), _ => return Err("http_post: need body".into()) };
            if let Ok(out) = std::process::Command::new("curl").args(["-fsSL", "--max-time", "30", "-X", "POST", "-H", "Content-Type: application/json", "-d", &body, &url]).output() {
                Ok(Value::Str(String::from_utf8_lossy(&out.stdout).to_string()))
            } else {
                Err("http_post: curl not available".into())
            }
            }
        }
        // Process
        "run" | "exec" => {
            #[cfg(target_arch = "wasm32")]
            {
                let _ = &args;
                return Err("run: process execution is not available in the browser runtime".into());
            }
            #[cfg(not(target_arch = "wasm32"))]
            {
            let cmd = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("run: need command string".into()) };
            if let Ok(out) = std::process::Command::new("sh").args(["-c", &cmd]).output() {
                Ok(Value::Str(String::from_utf8_lossy(&out.stdout).to_string()))
            } else {
                Err("run: failed".into())
            }
            }
        }
        "exit" => {
            #[cfg(target_arch = "wasm32")]
            {
                let _ = &args;
                return Err("exit: process exit is not available in the browser runtime".into());
            }
            #[cfg(not(target_arch = "wasm32"))]
            {
            let code = if args.is_empty() { 0 } else { num(&args[0]) as i32 };
            std::process::exit(code);
            }
        }
        // Time
        "now" => {
            #[cfg(target_arch = "wasm32")]
            {
                let _ = &args;
                return Err("now: wall-clock time is not exposed by the browser runtime ABI".into());
            }
            #[cfg(not(target_arch = "wasm32"))]
            {
            use std::time::{SystemTime, UNIX_EPOCH};
            let d = SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default();
            Ok(Value::Float(d.as_secs_f64()))
            }
        }
        "timestamp" => {
            #[cfg(target_arch = "wasm32")]
            {
                let _ = &args;
                return Err("timestamp: wall-clock time is not exposed by the browser runtime ABI".into());
            }
            #[cfg(not(target_arch = "wasm32"))]
            {
            use std::time::{SystemTime, UNIX_EPOCH};
            let d = SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default();
            Ok(Value::Int(d.as_secs() as i64))
            }
        }
        "sleep" => {
            #[cfg(target_arch = "wasm32")]
            {
                let _ = &args;
                return Err("sleep: blocking sleeps are not supported in the browser runtime".into());
            }
            #[cfg(not(target_arch = "wasm32"))]
            {
            let secs = num(&args[0]);
            std::thread::sleep(std::time::Duration::from_secs_f64(secs));
            Ok(Value::Null)
            }
        }
        // Array/String operations
        "sort" => {
            if let Value::Array(a) = &args[0] {
                let mut v = a.borrow().clone();
                v.sort_by(|a, b| a.to_string().cmp(&b.to_string()));
                Ok(Value::Array(std::rc::Rc::new(std::cell::RefCell::new(v))))
            } else { Err("sort: need array".into()) }
        }
        "reverse" => {
            match &args[0] {
                Value::Array(a) => {
                    let mut v = a.borrow().clone();
                    v.reverse();
                    Ok(Value::Array(std::rc::Rc::new(std::cell::RefCell::new(v))))
                }
                Value::Str(s) => Ok(Value::Str(s.chars().rev().collect())),
                _ => Err("reverse: need array or string".into()),
            }
        }
        "contains" => {
            match &args[0] {
                Value::Str(s) => {
                    let needle = match &args[1] { Value::Str(n) => n.clone(), _ => return Err("contains: needle must be string".into()) };
                    Ok(Value::Bool(s.contains(&needle)))
                }
                Value::Array(a) => {
                    Ok(Value::Bool(a.borrow().iter().any(|v| v.to_string() == args[1].to_string())))
                }
                _ => Err("contains: need string or array".into()),
            }
        }
        "split" => {
            let s = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("split: need string".into()) };
            let sep = match &args[1] { Value::Str(s) => s.clone(), _ => return Err("split: need separator".into()) };
            let parts: Vec<Value> = s.split(&sep).map(|p| Value::Str(p.to_string())).collect();
            Ok(Value::Array(std::rc::Rc::new(std::cell::RefCell::new(parts))))
        }
        "join" => {
            if let Value::Array(a) = &args[0] {
                let sep = if args.len() > 1 { match &args[1] { Value::Str(s) => s.clone(), _ => "".into() } } else { "".into() };
                let parts: Vec<String> = a.borrow().iter().map(|v| v.to_string()).collect();
                Ok(Value::Str(parts.join(&sep)))
            } else { Err("join: need array".into()) }
        }
        "replace" => {
            let s = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("replace: need string".into()) };
            let from = match &args[1] { Value::Str(s) => s.clone(), _ => return Err("replace: need from string".into()) };
            let to = match &args[2] { Value::Str(s) => s.clone(), _ => return Err("replace: need to string".into()) };
            Ok(Value::Str(s.replace(&from, &to)))
        }
        "starts_with" => {
            let s = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("starts_with: need string".into()) };
            let prefix = match &args[1] { Value::Str(s) => s.clone(), _ => return Err("starts_with: need prefix".into()) };
            Ok(Value::Bool(s.starts_with(&prefix)))
        }
        "ends_with" => {
            let s = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("ends_with: need string".into()) };
            let suffix = match &args[1] { Value::Str(s) => s.clone(), _ => return Err("ends_with: need suffix".into()) };
            Ok(Value::Bool(s.ends_with(&suffix)))
        }
        "range" => {
            let start = num(&args[0]) as i64;
            let end = if args.len() > 1 { num(&args[1]) as i64 } else { 0 };
            let (s, e) = if args.len() > 1 { (start, end) } else { (0, start) };
            let vals: Vec<Value> = (s..e).map(Value::Int).collect();
            Ok(Value::Array(std::rc::Rc::new(std::cell::RefCell::new(vals))))
        }
        "keys" | "values" => {
            // placeholder — returns empty array for now (maps not yet in Value)
            Ok(Value::Array(std::rc::Rc::new(std::cell::RefCell::new(vec![]))))
        }
        "format" => {
            // format("Hello {}", "world") -> "Hello world"
            if args.len() < 2 { return Err("format: need format string and args".into()); }
            let fmt = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("format: need string".into()) };
            let mut result = fmt.clone();
            for (i, arg) in args[1..].iter().enumerate() {
                result = result.replace(&format!("{{{}}}", i), &arg.to_string());
                result = result.replace("{}", &arg.to_string());
            }
            Ok(Value::Str(result))
        }
        _ => Err(format!("unknown builtin: {}", name)),
    }
}

// String/array methods: (object, method, args)
pub fn call_method(obj: &Value, method: &str, args: &[Value]) -> Result<Value, String> {
    match obj {
        Value::Str(s) => match method {
            "len" => Ok(Value::Int(s.chars().count() as i64)),
            "upper" => Ok(Value::Str(s.to_uppercase())),
            "lower" => Ok(Value::Str(s.to_lowercase())),
            "trim" => Ok(Value::Str(s.trim().to_string())),
            "replace" => {
                let from = str_arg(&args[0])?;
                let to = str_arg(&args[1])?;
                Ok(Value::Str(s.replace(&from, &to)))
            }
            "contains" => Ok(Value::Bool(s.contains(&str_arg(&args[0])?))),
            "starts_with" => Ok(Value::Bool(s.starts_with(&str_arg(&args[0])?))),
            "ends_with" => Ok(Value::Bool(s.ends_with(&str_arg(&args[0])?))),
            "split" => {
                let sep = str_arg(&args[0])?;
                let v: Vec<Value> = s.split(&sep).map(|x| Value::Str(x.to_string())).collect();
                Ok(Value::Array(std::rc::Rc::new(std::cell::RefCell::new(v))))
            }
            "char_at" => {
                let i = num(&args[0]) as usize;
                Ok(Value::Str(s.chars().nth(i).map(|c| c.to_string()).unwrap_or_default()))
            }
            _ => Err(format!("string has no method '{}'", method)),
        },
        Value::Array(a) => {
            let mut arr = a.borrow_mut();
            match method {
                "len" => Ok(Value::Int(arr.len() as i64)),
                "push" => { arr.push(args[0].clone()); Ok(Value::Null) }
                "pop" => arr.pop().ok_or_else(|| "pop: empty array".into()),
                "join" => {
                    let sep = str_arg(&args[0])?;
                    let parts: Vec<String> = arr.iter().map(|v| v.to_string()).collect();
                    Ok(Value::Str(parts.join(&sep)))
                }
                "contains" => Ok(Value::Bool(arr.iter().any(|x| value_eq(x, &args[0])))),
                _ => Err(format!("array has no method '{}'", method)),
            }
        }
        _ => Err("method call on non-object".into()),
    }
}

fn value_eq(l: &Value, r: &Value) -> bool {
    match (l, r) {
        (Value::Int(a), Value::Int(b)) => a == b,
        (Value::Float(a), Value::Float(b)) => a == b,
        (Value::Int(a), Value::Float(b)) => (*a as f64) == *b,
        (Value::Float(a), Value::Int(b)) => *a == (*b as f64),
        (Value::Str(a), Value::Str(b)) => a == b,
        (Value::Bool(a), Value::Bool(b)) => a == b,
        (Value::Null, Value::Null) => true,
        _ => false,
    }
}

fn str_arg(v: &Value) -> Result<String, String> {
    match v {
        Value::Str(s) => Ok(s.clone()),
        _ => Err("expected string".into()),
    }
}
