// Stack-based bytecode VM for the Mozhi language.
use crate::builtins::{call_builtin, call_method};
use crate::opcode::{Chunk, Op};
use crate::value::{Closure, Env, Value};
use std::rc::Rc;

fn is_builtin(name: &str) -> bool {
    matches!(name, "echo"|"print"|"len"|"push"|"pop"|"int"|"float"|"string"|"typeof"
        |"sqrt"|"abs"|"floor"|"ceil"|"round"|"min"|"max"|"clamp"|"pow"|"exp"|"log"|"ln"
        |"log10"|"sin"|"cos"|"tan"|"input"|"write_file"|"read_file"|"file_exists"
        |"json_encode"|"json_decode"|"http_get"|"http_post"|"run"|"exec"|"exit"
        |"now"|"timestamp"|"sleep"|"sort"|"reverse"|"contains"|"split"|"join"
        |"replace"|"starts_with"|"ends_with"|"keys"|"values"|"zip"|"map"|"filter"
        |"reduce"|"range"|"enumerate"|"format")
}

pub struct Vm {
    pub chunks: Vec<Chunk>,
    pub env: Rc<Env>,
    // control-flow depth for break/continue
    pub run_result: Option<Value>,
    // active module env (set when calling a module function) so do_call can
    // bind module members during recursion / mutual recursion
    cur_module: Option<Rc<Env>>,
    slot_frames: Vec<bool>,
}

#[derive(PartialEq)]
pub enum Flow {
    Normal,
    Return,
    Break,
    Continue,
}

impl Vm {
    pub fn new(chunks: Vec<Chunk>) -> Self {
        let env = Rc::new(Env::new(None));
        // Only amortize a slot vector for chunks that can execute a loop.
        // Tiny/recursive straight-line functions retain the allocation-free
        // frame setup they had before indexed locals were introduced.
        let slot_frames = chunks.iter().map(|chunk| chunk.code.iter().any(|op|
            matches!(op, Op::Jump(offset) | Op::JumpIfFalse(offset) if *offset < 0)
        )).collect();
        Vm { chunks, env, run_result: None, cur_module: None, slot_frames }
    }

    fn chunk(&self, i: usize) -> &Chunk { &self.chunks[i] }

    pub fn run_main(&mut self) -> Result<Option<Value>, String> {
        self.run_chunk(0, None)
    }

    fn run_chunk(&mut self, ci: usize, call_env: Option<Rc<Env>>) -> Result<Option<Value>, String> {
        let mut env = Env::new(call_env.or_else(|| Some(self.env.clone())));
        let flow = self.exec(&ci, 0, &mut env)?;
        match flow {
            Flow::Return => Ok(self.run_result.take()),
            _ => Ok(None),
        }
    }

    // Bytecode already interns variable names. Keep local values in those
    // indexed slots instead of hashing and allocating names on every loop
    // iteration. The Env remains the capture/export representation.
    fn exec(&mut self, ci: &usize, ip0: usize, env: &mut Env) -> Result<Flow, String> {
        if !self.slot_frames[*ci] {
            return self.exec_frame(ci, ip0, env, &mut []);
        }
        let mut locals: Vec<Option<Value>> = self.chunks[*ci].names.iter()
            .map(|name| env.vars.get(name).cloned()).collect();
        let result = self.exec_frame(ci, ip0, env, &mut locals);
        // Flush on normal return AND error: module loading historically exports
        // even a partially evaluated environment. Do not change that behavior.
        Self::flush_locals(&self.chunks[*ci].names, &locals, env);
        result
    }

    fn flush_locals(names: &[String], locals: &[Option<Value>], env: &mut Env) {
        for (name, value) in names.iter().zip(locals) {
            if let Some(value) = value {
                env.set_local(name, value.clone());
            }
        }
    }

    fn exec_frame(&mut self, ci: &usize, ip0: usize, env: &mut Env,
                  locals: &mut [Option<Value>]) -> Result<Flow, String> {
        let mut stack: Vec<Value> = Vec::new();
        let mut ip = ip0;
        let chunk_len = self.chunks[*ci].code.len();
        let mut flow = Flow::Normal;

        'vm: loop {
            if ip >= chunk_len { break; }
            // Op is Copy — no allocation
            let op = self.chunks[*ci].code[ip];
            ip += 1;
            match op {
                Op::Halt => break,
                Op::Const(c) => {
                    let v = self.chunks[*ci].consts[c].clone();
                    stack.push(v);
                }
                Op::GetVar(ni) => {
                    let n = &self.chunks[*ci].names[ni];
                    let v = match locals.get(ni).and_then(Option::as_ref) {
                        Some(value) => value.clone(),
                        None => match env.get(n) {
                            Some(value) => value,
                            None if is_builtin(n) => Value::Builtin(n.clone()),
                            None => Value::Null,
                        },
                    };
                    stack.push(v);
                }
                Op::SetVar(ni) => {
                    let v = stack.pop().unwrap_or(Value::Null);
                    if let Some(slot) = locals.get_mut(ni) {
                        *slot = Some(v.clone());
                    } else {
                        env.set_local(&self.chunks[*ci].names[ni], v.clone());
                    }
                    stack.push(v);
                }
                Op::GetIndex => {
                    let idx = stack.pop().unwrap_or(Value::Null);
                    let obj = stack.pop().unwrap_or(Value::Null);
                    let v = index_get(&obj, &idx)?;
                    stack.push(v);
                }
                Op::SetIndex => {
                    let val = stack.pop().unwrap_or(Value::Null);
                    let idx = stack.pop().unwrap_or(Value::Null);
                    let obj = stack.pop().unwrap_or(Value::Null);
                    index_set(&obj, &idx, val)?;
                }
                Op::GetField(fi) => {
                    let field = match &self.chunks[*ci].consts[fi] {
                        Value::Str(s) => s.clone(),
                        _ => String::new(),
                    };
                    let obj = stack.pop().unwrap_or(Value::Null);
                    let v = field_get(&obj, &field);
                    stack.push(v);
                }
                Op::SetField(fi) => {
                    let field = match &self.chunks[*ci].consts[fi] {
                        Value::Str(s) => s.clone(),
                        _ => String::new(),
                    };
                    let val = stack.pop().unwrap_or(Value::Null);
                    let obj = stack.pop().unwrap_or(Value::Null);
                    field_set(&obj, &field, val)?;
                }
                Op::Add => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(bin_add(l, r)?); }
                Op::Sub => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(bin_arith(l, r, |a, b| a - b)?); }
                Op::Mul => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(bin_arith(l, r, |a, b| a * b)?); }
                Op::Div => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(bin_arith(l, r, |a, b| a / b)?); }
                Op::Mod => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(bin_mod(l, r)?); }
                Op::Pow => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(Value::Float(l.as_float().powf(r.as_float()))); }
                Op::Neg => { let v = stack.pop().unwrap_or(Value::Null); stack.push(neg(v)); }
                Op::Not => { let v = stack.pop().unwrap_or(Value::Null); stack.push(Value::Bool(!v.truthy())); }
                Op::Eq => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(Value::Bool(values_eq(&l, &r))); }
                Op::Ne => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(Value::Bool(!values_eq(&l, &r))); }
                Op::Lt => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(Value::Bool(l.as_float() < r.as_float())); }
                Op::Gt => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(Value::Bool(l.as_float() > r.as_float())); }
                Op::Le => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(Value::Bool(l.as_float() <= r.as_float())); }
                Op::Ge => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(Value::Bool(l.as_float() >= r.as_float())); }
                Op::And => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(Value::Bool(l.truthy() && r.truthy())); }
                Op::Or => { let r = stack.pop().unwrap_or(Value::Null); let l = stack.pop().unwrap_or(Value::Null); stack.push(Value::Bool(l.truthy() || r.truthy())); }
                Op::Jump(offset) => {
                    let ni = ip as i64 + offset as i64;
                    ip = if ni < 0 { 0 } else { ni as usize };
                }
                Op::JumpIfFalse(offset) => {
                    let v = stack.pop().unwrap_or(Value::Null);
                    if !v.truthy() {
                        let ni = ip as i64 + offset as i64;
                        ip = if ni < 0 { 0 } else { ni as usize };
                    }
                }
                Op::Call(nargs) => {
                    if stack.len() < nargs + 1 {
                        return Err("call: stack underflow".into());
                    }
                    let f = stack[stack.len() - 1 - nargs].clone();
                    let args: Vec<Value> = stack.split_off(stack.len() - nargs);
                    stack.pop(); // pop function value
                    let result = self.do_call(&mut stack, f, args)?;
                    stack.push(result);
                }
                Op::CallMethod(nargs) => {
                    // stack: [obj, method, args...]; nargs includes method + args
                    let args: Vec<Value> = stack.split_off(stack.len() - (nargs - 1));
                    let method = stack.pop().unwrap_or(Value::Null);
                    let obj = stack.pop().unwrap_or(Value::Null);
                    let m = match method {
                        Value::Str(s) => s,
                        _ => return Err("method name must be string".into()),
                    };
                    // method dispatch: builtin methods (string/array) OR user methods
                    let result = self.dispatch_method(&obj, &m, &args)?;
                    stack.push(result);
                }
                Op::Return => {
                    let v = stack.pop().unwrap_or(Value::Null);
                    self.run_result = Some(v);
                    flow = Flow::Return;
                    break 'vm;
                }
                Op::Pop => { stack.pop(); }
                Op::Array(n) => {
                    let items = stack.split_off(stack.len() - n);
                    stack.push(Value::Array(std::rc::Rc::new(std::cell::RefCell::new(items))));
                }
                Op::Map(n) => {
                    // entries: k,v,k,v...
                    let mut map = std::collections::HashMap::new();
                    for _ in 0..n {
                        let v = stack.pop().unwrap_or(Value::Null);
                        let k = stack.pop().unwrap_or(Value::Null);
                        if let Value::Str(ks) = k { map.insert(ks, v); }
                    }
                    stack.push(Value::Map(std::rc::Rc::new(std::cell::RefCell::new(map))));
                }
                Op::Closure(cidx) => {
                    // Captures are snapshots in this VM; synchronize immediately
                    // before taking the snapshot, not on every assignment.
                    Self::flush_locals(&self.chunks[*ci].names, locals, env);
                    let c = Closure {
                        name: self.chunks[cidx].name.clone(),
                        params: self.chunks[cidx].params.clone(),
                        body: vec![], // not used in bytecode VM
                        env: Rc::new(env.clone()),
                    };
                    stack.push(Value::Func(c));
                }
                Op::LoadModule(alias_idx, module_chunk) => {
                    Self::flush_locals(&self.chunks[*ci].names, locals, env);
                    let alias = match &self.chunks[*ci].consts[alias_idx] {
                        Value::Str(s) => s.clone(),
                        _ => String::new(),
                    };
                    // create a module env (child of current) and run the module
                    // chunk inside it so its functions bind there
                    let mut menv = Env::new(Some(Rc::new(env.clone())));
                    let _ = self.exec(&module_chunk, 0, &mut menv);
                    // Move menv into a single shared Rc and re-point every
                    // module function's closure to that SAME live env, so
                    // self- and mutual recursion resolve all module members.
                    let live = Rc::new(menv);
                    // Build a module env whose functions all reference the shared
                    // live env, so self- and mutual recursion resolve all members
                    // (closures captured a snapshot during module execution).
                    let mut modenv = Env::new(Some(Rc::new(env.clone())));
                    for (k, v) in live.vars.iter() {
                        match v {
                            Value::Func(c) => {
                                let mut c2 = c.clone();
                                c2.env = live.clone();
                                modenv.set_local(k, Value::Func(c2));
                            }
                            other => modenv.set_local(k, other.clone()),
                        }
                    }
                    // bind alias to a Module value wrapping the module env
                    env.set_local(&alias, Value::Module(Rc::new(modenv)));
                    // An import can overwrite a previously assigned alias.
                    // Rebuild slots so no stale cached binding survives it.
                    for (slot, name) in locals.iter_mut().zip(&self.chunks[*ci].names) {
                        *slot = env.vars.get(name).cloned();
                    }
                }
                Op::Dup => {
                    let v = stack.last().unwrap_or(&Value::Null).clone();
                    stack.push(v);
                }
                Op::GetLen => {
                    let v = stack.pop().unwrap_or(Value::Null);
                    let len = match &v {
                        Value::Array(a) => a.borrow().len() as i64,
                        Value::Str(s) => s.chars().count() as i64,
                        _ => 0,
                    };
                    stack.push(Value::Int(len));
                }
                Op::Swap => {
                    let a = stack.pop().unwrap_or(Value::Null);
                    let b = stack.pop().unwrap_or(Value::Null);
                    stack.push(a);
                    stack.push(b);
                }
            }
        }

        // leftover top value -> not used for statements (popped)
        if flow == Flow::Normal {
            Ok(Flow::Normal)
        } else {
            Ok(flow)
        }
    }

    fn dispatch_method(&mut self, obj: &Value, method: &str, args: &[Value]) -> Result<Value, String> {
        // string/array/map builtin methods
        match obj {
            Value::Str(_) | Value::Array(_) => {
                return call_method(obj, method, args);
            }
            Value::Module(menv) => {
                // look up a function/constant in the module's environment
                let v = menv.get(method).unwrap_or(Value::Null);
                match v {
                    Value::Func(c) => {
                        // remember the active module env so nested calls (do_call)
                        // can resolve sibling functions (mutual recursion)
                        let saved_module = self.cur_module.clone();
                        self.cur_module = Some(menv.clone());
                        // call the module function with its closure env
                        let mut env = Env::new(Some(c.env.clone()));
                        // bind ALL module members into the call env
                        for (k, v) in menv.vars.iter() {
                            env.set_local(k, v.clone());
                        }
                        for (i, p) in c.params.iter().enumerate() {
                            env.set_local(p, args.get(i).cloned().unwrap_or(Value::Null));
                        }
                        let ci = self.find_chunk(&c);
                        let flow = self.exec(&ci, 0, &mut env)?;
                        let ret = self.run_result.take().unwrap_or(Value::Null);
                        self.cur_module = saved_module;
                        return match flow { Flow::Return => Ok(ret), _ => Ok(Value::Null) };
                    }
                    Value::Builtin(b) => return call_builtin(&b, args),
                    other => {
                        // constant / value in module
                        if args.is_empty() { return Ok(other); }
                        return Err(format!("module '{}' member '{}' is not a function", "_", method));
                    }
                }
            }
            _ => {}
        }
        // user-defined methods: not implemented in core yet
        Err(format!("object has no method '{}'", method))
    }

    fn do_call(&mut self, stack: &mut Vec<Value>, f: Value, args: Vec<Value>) -> Result<Value, String> {
        match f {
            Value::Func(c) => {
                // build call env
                let mut env = Env::new(Some(c.env.clone()));
                if let Some(n) = &c.name {
                    env.set_local(n, Value::Func(c.clone()));
                }
                // bind all vars visible in the closure's env so module functions
                // can see their siblings (mutual recursion)
                for (k, v) in c.env.vars.iter() {
                    env.set_local(k, v.clone());
                }
                // if this call is inside a module, also bind the live module env's
                // members (fixes mutual recursion between module functions)
                if let Some(m) = &self.cur_module {
                    for (k, v) in m.vars.iter() {
                        env.set_local(k, v.clone());
                    }
                }
                for (i, p) in c.params.iter().enumerate() {
                    env.set_local(p, args.get(i).cloned().unwrap_or(Value::Null));
                }
                // find chunk by matching name + params
                let ci = self.find_chunk(&c);
                // run the function body with its own env (per-call frame)
                let flow = self.exec(&ci, 0, &mut env)?;
                let ret = self.run_result.take().unwrap_or(Value::Null);
                match flow {
                    Flow::Return => Ok(ret),
                    _ => Ok(Value::Null),
                }
            }
            Value::Builtin(name) => call_builtin(&name, &args),
            _ => Err("not a function".into()),
        }
    }

    fn find_chunk(&self, c: &Closure) -> usize {
        // find chunk whose name+params match (and is not the main)
        for i in 1..self.chunks.len() {
            if self.chunks[i].params == c.params
                && (c.name.is_none() || self.chunks[i].name == c.name) {
                return i;
            }
        }
        for i in 1..self.chunks.len() {
            if self.chunks[i].params == c.params {
                return i;
            }
        }
        0
    }
}

#[inline(always)]
fn field_get(obj: &Value, field: &str) -> Value {
    match obj {
        Value::Map(m) => m.borrow().get(field).cloned().unwrap_or(Value::Null),
        _ => Value::Null,
    }
}

fn field_set(obj: &Value, field: &str, val: Value) -> Result<(), String> {
    match obj {
        Value::Map(m) => { m.borrow_mut().insert(field.to_string(), val); Ok(()) }
        _ => Err(format!("cannot set field '{}' on {}", field, obj.type_name())),
    }
}

fn index_get(obj: &Value, idx: &Value) -> Result<Value, String> {
    match obj {
        Value::Array(a) => {
            let arr = a.borrow();
            let i = idx.as_float() as i64;
            if i < 0 || i >= arr.len() as i64 { return Err("index out of bounds".into()); }
            Ok(arr[i as usize].clone())
        }
        Value::Map(m) => {
            if let Value::Str(k) = idx {
                Ok(m.borrow().get(k).cloned().unwrap_or(Value::Null))
            } else { Err("map index must be string".into()) }
        }
        Value::Str(s) => {
            let i = idx.as_float() as i64;
            if i < 0 || i >= s.chars().count() as i64 { return Err("index out of bounds".into()); }
            Ok(Value::Str(s.chars().nth(i as usize).unwrap().to_string()))
        }
        _ => Err("index not supported".into()),
    }
}

#[inline(always)]
fn index_set(obj: &Value, idx: &Value, val: Value) -> Result<(), String> {
    match obj {
        Value::Array(a) => {
            let i = idx.as_float() as i64;
            let mut arr = a.borrow_mut();
            if i < 0 || i >= arr.len() as i64 { return Err("index out of bounds".into()); }
            arr[i as usize] = val;
            Ok(())
        }
        Value::Map(m) => {
            if let Value::Str(k) = idx {
                m.borrow_mut().insert(k.clone(), val);
                Ok(())
            } else { Err("map index must be string".into()) }
        }
        _ => Err("index set not supported".into()),
    }
}

#[inline(always)]
fn bin_add(l: Value, r: Value) -> Result<Value, String> {
    match (&l, &r) {
        (Value::Str(a), b) => Ok(Value::Str(format!("{}{}", a, b))),
        (a, Value::Str(b)) => Ok(Value::Str(format!("{}{}", a, b))),
        (Value::Int(a), Value::Int(b)) => Ok(Value::Int(a + b)),
        _ => Ok(Value::Float(l.as_float() + r.as_float())),
    }
}

#[inline(always)]
fn bin_arith(l: Value, r: Value, f: fn(f64, f64) -> f64) -> Result<Value, String> {
    if let (Value::Int(a), Value::Int(b)) = (&l, &r) {
        // preserve int when both int
        if let Some(v) = int_op(*a, *b, f) { return Ok(Value::Int(v)); }
    }
    Ok(Value::Float(f(l.as_float(), r.as_float())))
}

#[inline(always)]
fn int_op(a: i64, b: i64, f: fn(f64, f64) -> f64) -> Option<i64> {
    let r = f(a as f64, b as f64);
    if r.fract() == 0.0 && r.is_finite() { Some(r as i64) } else { None }
}

#[inline(always)]
fn bin_mod(l: Value, r: Value) -> Result<Value, String> {
    match (&l, &r) {
        (Value::Int(a), Value::Int(b)) => Ok(Value::Int(a % b)),
        _ => Ok(Value::Float(l.as_float() % r.as_float())),
    }
}

#[inline(always)]
fn neg(v: Value) -> Value {
    match v {
        Value::Int(i) => Value::Int(-i),
        Value::Float(f) => Value::Float(-f),
        _ => Value::Null,
    }
}

#[inline(always)]
fn values_eq(l: &Value, r: &Value) -> bool {
    match (l, r) {
        (Value::Int(a), Value::Int(b)) => a == b,
        (Value::Float(a), Value::Float(b)) => a == b,
        (Value::Int(a), Value::Float(b)) => (*a as f64) == *b,
        (Value::Float(a), Value::Int(b)) => *a == (*b as f64),
        (Value::Str(a), Value::Str(b)) => a == b,
        (Value::Bool(a), Value::Bool(b)) => a == b,
        (Value::Null, Value::Null) => true,
        (Value::Array(a), Value::Array(b)) => {
            let (x, y) = (a.borrow(), b.borrow());
            x.len() == y.len() && x.iter().zip(y.iter()).all(|(u, w)| values_eq(u, w))
        }
        _ => false,
    }
}

#[cfg(test)]
mod slot_frame_tests {
    use super::*;

    #[test]
    fn locals_flush_after_errors_as_well_as_returns() {
        let mut chunk = Chunk::new();
        chunk.names = vec!["x".to_owned()];
        chunk.consts = vec![Value::Int(42),
            Value::Array(Rc::new(std::cell::RefCell::new(vec![Value::Int(1)]))),
            Value::Int(99)];
        chunk.code = vec![Op::Const(0), Op::SetVar(0), Op::Pop, Op::Const(1),
            Op::Const(2), Op::GetIndex, Op::Halt, Op::Jump(-1)];
        let mut vm = Vm::new(vec![chunk]);
        let mut env = Env::new(None);
        assert!(vm.exec(&0, 0, &mut env).is_err());
        assert!(matches!(env.get("x"), Some(Value::Int(42))));
    }

    #[test]
    fn imports_invalidate_existing_alias_slots() {
        let mut main = Chunk::new();
        main.names = vec!["lib".to_owned()];
        main.consts = vec![Value::Int(7), Value::Str("lib".to_owned())];
        main.code = vec![Op::Const(0), Op::SetVar(0), Op::Pop,
            Op::LoadModule(1, 1), Op::GetVar(0), Op::Return, Op::Jump(-1)];
        let module = Chunk::new();
        let mut vm = Vm::new(vec![main, module]);
        assert!(matches!(vm.run_main().unwrap(), Some(Value::Module(_))));
    }

    #[test]
    fn closures_capture_synchronized_slots() {
        let mut main = Chunk::new();
        main.names = vec!["x".to_owned(), "f".to_owned()];
        main.consts = vec![Value::Int(17)];
        main.code = vec![Op::Const(0), Op::SetVar(0), Op::Pop,
            Op::Closure(1), Op::Return, Op::Jump(-1)];
        let mut function = Chunk::new();
        function.names = vec!["x".to_owned()];
        function.code = vec![Op::GetVar(0), Op::Return];
        let mut vm = Vm::new(vec![main, function]);
        let value = vm.run_main().unwrap().unwrap();
        match value {
            Value::Func(closure) => assert!(matches!(closure.env.get("x"), Some(Value::Int(17)))),
            _ => panic!("expected a closure"),
        }
    }
}
