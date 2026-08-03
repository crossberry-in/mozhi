// Built-in functions for the Mozhi VM.
use crate::value::Value;

pub type BuiltinFn = fn(&[Value]) -> Result<Value, String>;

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
            println!("{}", s.join(" "));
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
            let mut line = String::new();
            use std::io::{stdin, Read};
            stdin().read_line(&mut line).ok();
            Ok(Value::Str(line.trim_end().to_string()))
        }
        "write_file" => {
            if args.len() < 2 { return Err("write_file: need path and content".into()); }
            let path = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("write_file: path must be string".into()) };
            let content = match &args[1] { Value::Str(s) => s.clone(), _ => return Err("write_file: content must be string".into()) };
            std::fs::write(&path, &content).map_err(|e| format!("write_file: {}", e))?;
            Ok(Value::Null)
        }
        "read_file" => {
            let path = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("read_file: path must be string".into()) };
            let content = std::fs::read_to_string(&path).map_err(|e| format!("read_file: {}", e))?;
            Ok(Value::Str(content))
        }
        "file_exists" => {
            let path = match &args[0] { Value::Str(s) => s.clone(), _ => return Err("file_exists: path must be string".into()) };
            Ok(Value::Bool(std::path::Path::new(&path).exists()))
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
