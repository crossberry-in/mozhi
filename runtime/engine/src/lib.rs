//! Native lazy execution of verified scalar MIR. No VM/source fallback or shellouts.
pub mod ffi;
mod format;
mod memory;
use memory::Code;
use mozhi_backend_native::{emit, Imports, Target};
use mozhi_mir::{Bin, Module};
use std::sync::{
    atomic::{AtomicU64, AtomicUsize, Ordering},
    Arc, OnceLock,
};
use std::time::Instant;
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Value {
    pub bits: u64,
    pub tag: u64,
}
impl Value {
    pub fn int(v: i64) -> Self {
        Self {
            bits: v as u64,
            tag: 0,
        }
    }
    pub fn float(v: f64) -> Self {
        Self {
            bits: v.to_bits(),
            tag: 1,
        }
    }
    pub fn boolean(v: bool) -> Self {
        Self {
            bits: v as u64,
            tag: 2,
        }
    }
    fn as_float(self) -> f64 {
        if self.tag == 0 {
            self.bits as i64 as f64
        } else {
            f64::from_bits(self.bits)
        }
    }
}
#[derive(Debug, Clone)]
pub struct Limits {
    pub fuel: u64,
    pub depth: usize,
    pub output: usize,
    pub allow_output: bool,
}
impl Default for Limits {
    fn default() -> Self {
        Self {
            fuel: 10_000_000,
            depth: 128,
            output: 1 << 20,
            allow_output: true,
        }
    }
}
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum State {
    Uncompiled,
    Compiling,
    Ready,
    Failed,
}
#[derive(Debug)]
pub struct FunctionStats {
    pub state: State,
    pub compilations: usize,
    pub compile_ns: u64,
    pub code_bytes: usize,
    pub address: Option<usize>,
}
#[derive(Default)]
struct Lazy {
    code: OnceLock<Result<Code, String>>,
    compilations: AtomicUsize,
    nanos: AtomicU64,
}
pub struct Engine {
    module: Module,
    functions: Vec<Lazy>,
    code_used: AtomicUsize,
    code_limit: usize,
}
pub struct Run {
    pub value: Value,
    pub output: Vec<u8>,
    pub blocks: u64,
}
struct Context {
    engine: Arc<Engine>,
    limits: Limits,
    fuel: u64,
    depth: usize,
    error: Option<String>,
    output: Vec<u8>,
}
impl Context {
    fn fail(&mut self, msg: impl Into<String>) -> u64 {
        if self.error.is_none() {
            self.error = Some(msg.into());
        }
        0
    }
}
impl Engine {
    pub fn new(module: Module) -> Result<Arc<Self>, String> {
        Self::with_code_limit(module, 32 << 20)
    }
    pub fn with_code_limit(module: Module, code_limit: usize) -> Result<Arc<Self>, String> {
        module.verify()?;
        if module.is_memory_bearing() {
            return Err(mozhi_mir::safety::Mzs::UnsupportedForBackend.plain(
                "memory-bearing MIR is not executable by this engine yet; the owned runtime arrives in a later phase",
            ));
        }
        if code_limit > 256 << 20 {
            return Err("JIT003: code quota exceeds hard limit".into());
        }
        let functions = (0..module.functions.len())
            .map(|_| Lazy::default())
            .collect();
        Ok(Arc::new(Self {
            module,
            functions,
            code_used: AtomicUsize::new(0),
            code_limit,
        }))
    }
    pub fn module(&self) -> &Module {
        &self.module
    }
    pub fn stats(&self) -> Vec<FunctionStats> {
        self.functions
            .iter()
            .map(|s| {
                // Derive Ready/Failed from the published OnceLock itself, never
                // from a flag set just before the initializer returns its value.
                let code = s.code.get();
                let compilations = s.compilations.load(Ordering::Relaxed);
                FunctionStats {
                    state: match code {
                        Some(Ok(_)) => State::Ready,
                        Some(Err(_)) => State::Failed,
                        None if compilations == 0 => State::Uncompiled,
                        None => State::Compiling,
                    },
                    compilations,
                    compile_ns: s.nanos.load(Ordering::Relaxed),
                    code_bytes: code.and_then(|c| c.as_ref().ok()).map_or(0, |c| c.len),
                    address: code.and_then(|c| c.as_ref().ok()).map(|c| c.address()),
                }
            })
            .collect()
    }
    fn compile(&self, id: usize) -> Result<&Code, String> {
        let slot = &self.functions[id];
        let code = slot.code.get_or_init(|| {
            slot.compilations.fetch_add(1, Ordering::Relaxed);
            let start = Instant::now();
            let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                let target = if cfg!(all(target_os = "linux", target_arch = "x86_64")) {
                    Target::LinuxX64
                } else if cfg!(all(target_os = "linux", target_arch = "aarch64")) {
                    Target::LinuxArm64
                } else {
                    return Err("JIT003: native execution supports Linux x64/AArch64 only".into());
                };
                let bytes = emit(&self.module.functions[id], &imports(), target)?;
                // Conservative 64-KiB page charge covers Linux x64/ARM64 page-size variants.
                let charge = bytes
                    .len()
                    .checked_add(65535)
                    .map(|n| n & !65535)
                    .ok_or("JIT003: code size overflow")?;
                self.code_used
                    .fetch_update(Ordering::AcqRel, Ordering::Acquire, |v| {
                        v.checked_add(charge).filter(|n| *n <= self.code_limit)
                    })
                    .map_err(|_| "JIT003: code quota exhausted")?;
                match Code::new(&bytes) {
                    Ok(c) => Ok(c),
                    Err(e) => {
                        self.code_used.fetch_sub(charge, Ordering::AcqRel);
                        Err(e)
                    }
                }
            }))
            .unwrap_or_else(|_| Err("JIT003: native compiler panic (cached failure)".into()));
            slot.nanos.store(
                start.elapsed().as_nanos().min(u64::MAX as u128) as u64,
                Ordering::Relaxed,
            );
            result
        });
        code.as_ref().map_err(Clone::clone)
    }
    fn invoke(&self, ctx: &mut Context, id: usize, args: &[Value], out: &mut Value) -> u64 {
        if id >= self.module.functions.len()
            || args.len() != self.module.functions[id].params as usize
        {
            return ctx.fail("RT001: invalid native call");
        }
        if ctx.depth >= ctx.limits.depth {
            return ctx.fail("RT002: call depth exhausted");
        }
        let code = match self.compile(id) {
            Ok(c) => c,
            Err(e) => return ctx.fail(e),
        };
        ctx.depth += 1;
        // SAFETY: verified MIR, trusted emitter/imports; args arity validated above;
        // out and Context remain alive; Arc Engine owns immutable RX code throughout.
        let ok = unsafe { code.invoke(ctx, args.as_ptr(), out) };
        ctx.depth -= 1;
        ok
    }
    pub fn run(self: &Arc<Self>, limits: Limits) -> Result<Run, String> {
        if limits.depth == 0
            || limits.depth > 128
            || limits.output > 16 << 20
            || limits.fuel > 1_000_000_000
        {
            return Err("RT002: execution limits outside hard bounds".into());
        }
        let fuel = limits.fuel;
        let mut ctx = Context {
            engine: Arc::clone(self),
            limits,
            fuel,
            depth: 0,
            error: None,
            output: vec![],
        };
        let mut value = Value::int(0);
        let ok = self.invoke(&mut ctx, self.module.entry as usize, &[], &mut value);
        if ok == 0 {
            return Err(ctx
                .error
                .unwrap_or_else(|| "RT001: native execution failed".into()));
        }
        Ok(Run {
            value,
            output: ctx.output,
            blocks: fuel - ctx.fuel,
        })
    }
}
/// Shared checked numeric semantics used by distinct native intrinsic entry points.
pub fn arithmetic(op: Bin, a: Value, b: Value) -> Result<Value, String> {
    if a.tag > 1 || b.tag > 1 {
        return Err("RT001: numeric operands required".into());
    }
    let ints = a.tag == 0 && b.tag == 0;
    let x = a.bits as i64;
    let y = b.bits as i64;
    if matches!(
        op,
        Bin::Eq | Bin::Ne | Bin::Lt | Bin::Le | Bin::Gt | Bin::Ge
    ) {
        let v = if ints {
            match op {
                Bin::Eq => x == y,
                Bin::Ne => x != y,
                Bin::Lt => x < y,
                Bin::Le => x <= y,
                Bin::Gt => x > y,
                _ => x >= y,
            }
        } else {
            let (x, y) = (a.as_float(), b.as_float());
            match op {
                Bin::Eq => x == y,
                Bin::Ne => x != y,
                Bin::Lt => x < y,
                Bin::Le => x <= y,
                Bin::Gt => x > y,
                _ => x >= y,
            }
        };
        return Ok(Value::boolean(v));
    }
    if matches!(op, Bin::Div | Bin::Rem) && b.as_float() == 0.0 {
        return Err("RUNTIME002: Division by zero".into());
    }
    if ints {
        let exact = match op {
            Bin::Add => x.checked_add(y),
            Bin::Sub => x.checked_sub(y),
            Bin::Mul => x.checked_mul(y),
            Bin::Div => x.checked_div(y),
            Bin::Rem => return Ok(Value::int(if x == i64::MIN && y == -1 { 0 } else { x % y })),
            _ => unreachable!(),
        };
        if let Some(n) = exact {
            return Ok(Value::int(n));
        }
    }
    if op == Bin::Rem {
        return Err("RT001: floating remainder unsupported in native scalar profile".into());
    }
    let (x, y) = (a.as_float(), b.as_float());
    Ok(Value::float(match op {
        Bin::Add => x + y,
        Bin::Sub => x - y,
        Bin::Mul => x * y,
        Bin::Div => x / y,
        _ => unreachable!(),
    }))
}
// These functions are reached only from verified, emitter-owned machine code.
// Copies are read before writing dst, permitting an explicit destination alias.
// Every boundary catches panics: no unwind may cross a generated stack frame.
fn boundary(ctx: *mut Context, f: impl FnOnce(&mut Context) -> Result<(), String>) -> u64 {
    // SAFETY: private ABI only emits the current live Context pointer.
    let c = unsafe { &mut *ctx };
    match std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| f(c))) {
        Ok(Ok(())) => 1,
        Ok(Err(e)) => c.fail(e),
        Err(_) => c.fail("RT001: runtime intrinsic panic"),
    }
}
macro_rules! binary {
    ($name:ident,$op:ident) => {
        extern "C" fn $name(
            ctx: *mut Context,
            a: *const Value,
            b: *const Value,
            d: *mut Value,
        ) -> u64 {
            boundary(ctx, |_| {
                unsafe {
                    let (a, b) = (*a, *b);
                    *d = arithmetic(Bin::$op, a, b)?;
                }
                Ok(())
            })
        }
    };
}
binary!(add, Add);
binary!(sub, Sub);
binary!(mul, Mul);
binary!(div, Div);
binary!(rem, Rem);
binary!(eq, Eq);
binary!(ne, Ne);
binary!(lt, Lt);
binary!(le, Le);
binary!(gt, Gt);
binary!(ge, Ge);
extern "C" fn truthy(ctx: *mut Context, a: *const Value, _: *const Value, d: *mut Value) -> u64 {
    boundary(ctx, |c| {
        let a = unsafe { *a };
        let v = match a.tag {
            0 => a.bits != 0,
            1 => f64::from_bits(a.bits) != 0.0,
            2 => a.bits != 0,
            3 => !c
                .engine
                .module
                .strings
                .get(a.bits as usize)
                .ok_or("RT001: bad string handle")?
                .is_empty(),
            _ => return Err("RT001: invalid value tag".into()),
        };
        unsafe {
            *d = Value::boolean(v);
        }
        Ok(())
    })
}
extern "C" fn not(ctx: *mut Context, a: *const Value, _: *const Value, d: *mut Value) -> u64 {
    boundary(ctx, |_| {
        let a = unsafe { *a };
        unsafe {
            *d = Value::boolean(a.bits == 0);
        }
        Ok(())
    })
}
extern "C" fn neg(ctx: *mut Context, a: *const Value, _: *const Value, d: *mut Value) -> u64 {
    boundary(ctx, |_| {
        let a = unsafe { *a };
        let v = if a.tag == 0 {
            match (a.bits as i64).checked_neg() {
                Some(n) => Value::int(n),
                None => Value::float(-(a.bits as i64 as f64)),
            }
        } else if a.tag == 1 {
            Value::float(-a.as_float())
        } else {
            return Err("RT001: numeric negation required".into());
        };
        unsafe {
            *d = v;
        }
        Ok(())
    })
}
extern "C" fn print(ctx: *mut Context, a: *const Value, _: *const Value, _: *mut Value) -> u64 {
    boundary(ctx, |c| {
        if !c.limits.allow_output {
            return Err("RT004: stdout capability denied".into());
        }
        let a = unsafe { *a };
        let text = match a.tag {
            0 => (a.bits as i64).to_string(),
            1 => format::float(a.as_float())?,
            2 => (a.bits != 0).to_string(),
            3 => c
                .engine
                .module
                .strings
                .get(a.bits as usize)
                .ok_or("RT001: bad string handle")?
                .clone(),
            _ => return Err("RT001: invalid value tag".into()),
        };
        if text.len() + 1 > c.limits.output.saturating_sub(c.output.len()) {
            return Err("RT002: output quota exhausted".into());
        }
        c.output.extend(text.as_bytes());
        c.output.push(b'\n');
        Ok(())
    })
}
extern "C" fn tick(ctx: *mut Context) -> u64 {
    boundary(ctx, |c| {
        if c.fuel == 0 {
            return Err("RT002: block fuel exhausted".into());
        }
        c.fuel -= 1;
        Ok(())
    })
}
extern "C" fn call(
    ctx: *mut Context,
    id: usize,
    args: *const Value,
    n: usize,
    out: *mut Value,
) -> u64 {
    boundary(ctx, |c| {
        if n > mozhi_mir::MAX_PARAMS {
            return Err("RT001: argument budget".into());
        }
        // SAFETY: generated outgoing area contains n initialized Value copies, verified
        // arity/types, and lives until this helper returns. No escaping pointers.
        let args = unsafe { std::slice::from_raw_parts(args, n) };
        let engine = Arc::clone(&c.engine);
        let ok = unsafe { engine.invoke(c, id, args, &mut *out) };
        if ok == 0 {
            Err(c
                .error
                .clone()
                .unwrap_or_else(|| "RT001: call failed".into()))
        } else {
            Ok(())
        }
    })
}
fn imports() -> Imports {
    Imports {
        binary: [
            add as usize,
            sub as usize,
            mul as usize,
            div as usize,
            rem as usize,
            eq as usize,
            ne as usize,
            lt as usize,
            le as usize,
            gt as usize,
            ge as usize,
        ],
        truthy: truthy as usize,
        not: not as usize,
        neg: neg as usize,
        print: print as usize,
        call: call as usize,
        tick: tick as usize,
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    use mozhi_mir::*;
    fn module() -> Module {
        Module {
            entry: 0,
            strings: vec![],
            functions: vec![Function {
                name: "main".into(),
                params: 0,
                slots: vec![Type::Number],
                blocks: vec![Block {
                    instructions: vec![Inst::Const(0, Constant::Int(42)), Inst::Print(0)],
                    term: Term::Return(0),
                }],
            }],
        }
    }
    #[test]
    fn engine_rejects_memory_bearing_modules() {
        let mut m = module();
        m.functions[0].slots.push(Type::Owned(Scalar::Number));
        m.functions[0].blocks[0].instructions = vec![
            Inst::AllocOwned(1, Scalar::Number),
            Inst::Drop(1),
            Inst::Const(0, Constant::Int(1)),
        ];
        let e = Engine::new(m)
            .err()
            .expect("engine must reject memory-bearing modules");
        assert!(e.contains("MZS010"), "{e}");
    }
    #[test]
    fn numeric_contract() {
        assert_eq!(
            arithmetic(Bin::Div, Value::int(-7), Value::int(3)).unwrap(),
            Value::int(-2)
        );
        assert_eq!(
            arithmetic(Bin::Rem, Value::int(-7), Value::int(3)).unwrap(),
            Value::int(-1)
        );
        assert_eq!(
            arithmetic(Bin::Sub, Value::int(9007199254740993), Value::int(0)).unwrap(),
            Value::int(9007199254740993)
        );
        assert_eq!(
            arithmetic(Bin::Add, Value::int(i64::MAX), Value::int(1))
                .unwrap()
                .tag,
            1
        );
        assert!(arithmetic(Bin::Div, Value::int(1), Value::int(0)).is_err());
        assert_eq!(
            arithmetic(Bin::Rem, Value::int(i64::MIN), Value::int(-1)).unwrap(),
            Value::int(0)
        );
    }
    #[test]
    fn lazy_native_call_and_rx_only() {
        let e = Engine::new(module()).unwrap();
        assert_eq!(e.stats()[0].state, State::Uncompiled);
        let r = e.run(Limits::default()).unwrap();
        assert_eq!(r.value, Value::int(42));
        assert_eq!(r.output, b"42\n");
        let s = &e.stats()[0];
        assert_eq!(s.state, State::Ready);
        assert_eq!(s.compilations, 1);
        let a = s.address.unwrap();
        let maps = std::fs::read_to_string("/proc/self/maps").unwrap();
        let line = maps
            .lines()
            .find(|l| {
                let range = l.split_whitespace().next().unwrap();
                let (a0, b) = range.split_once('-').unwrap();
                let (lo, hi) = (
                    usize::from_str_radix(a0, 16).unwrap(),
                    usize::from_str_radix(b, 16).unwrap(),
                );
                lo <= a && a < hi
            })
            .unwrap();
        assert!(line.contains("r-xp"), "{line}");
    }
    #[test]
    fn concurrent_first_calls_compile_once() {
        let e = Engine::new(module()).unwrap();
        let barrier = Arc::new(std::sync::Barrier::new(16));
        let threads: Vec<_> = (0..16)
            .map(|_| {
                let e = e.clone();
                let b = barrier.clone();
                std::thread::spawn(move || {
                    b.wait();
                    for _ in 0..20 {
                        assert_eq!(e.run(Limits::default()).unwrap().value, Value::int(42));
                    }
                })
            })
            .collect();
        for t in threads {
            t.join().unwrap();
        }
        assert_eq!(e.stats()[0].compilations, 1);
    }
    #[test]
    fn failure_is_cached() {
        let e = Engine::with_code_limit(module(), 1).unwrap();
        for _ in 0..2 {
            assert!(e
                .run(Limits::default())
                .unwrap_err_string()
                .contains("quota"));
        }
        assert_eq!(e.stats()[0].state, State::Failed);
        assert_eq!(e.stats()[0].compilations, 1);
    }
    #[test]
    fn output_denial_and_budgets() {
        let e = Engine::new(module()).unwrap();
        assert!(e
            .run(Limits {
                allow_output: false,
                ..Limits::default()
            })
            .is_err());
        assert!(e
            .run(Limits {
                fuel: 0,
                ..Limits::default()
            })
            .is_err());
        assert!(e
            .run(Limits {
                output: 1,
                ..Limits::default()
            })
            .is_err());
    }
    trait ResultError {
        fn unwrap_err_string(self) -> String;
    }
    impl ResultError for Result<Run, String> {
        fn unwrap_err_string(self) -> String {
            match self {
                Err(e) => e,
                Ok(_) => panic!("expected error"),
            }
        }
    }
}
