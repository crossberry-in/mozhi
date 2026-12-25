//! mozhi-wasm — the Mozhi language WebAssembly runtime.
//!
//! This crate compiles the mozhi-fast bytecode VM (lexer → parser → compiler
//! → bytecode → VM) to a freestanding `wasm32-unknown-unknown` cdylib with a
//! small, stable C-style ABI. There are NO wasm imports: every export is
//! synchronous, allocation is explicit, and all results are returned as
//! UTF-8 JSON in linear memory. The hand-written JS glue in `wasm/glue/`
//! (`mozhi.mjs`, `mozhi.js`, `mozhi.worker.js`) is the only supported host.
//!
//! ## ABI
//!
//! | Export | Signature | Purpose |
//! |---|---|---|
//! | `mz_alloc` | `(len: usize) -> ptr` | allocate an input buffer the host writes into |
//! | `mz_free` | `(ptr, len)` | free a buffer from `mz_alloc` |
//! | `mz_run` | `(ptr, len) -> i32` | compile + execute a Mozhi source string; result JSON is staged |
//! | `mz_result` | `() -> ptr` | pointer to the staged result JSON |
//! | `mz_result_len` | `() -> usize` | length of the staged result JSON |
//! | `mz_add_module` | `(name_ptr, name_len, src_ptr, src_len) -> i32` | register a virtual module (SDK `loadPackage`) |
//! | `mz_reset` | `() -> i32` | drop virtual modules + captured output |
//! | `mz_version` | `() -> ptr` / `mz_version_len: () -> usize` | runtime version string |
//!
//! Result JSON schema:
//! `{"ok":true,"stdout":"...","error":null,"value":"<JSON text or null>"}`
//! and on failure `{"ok":false,"stdout":"...","error":"..."}`.
//!
//! Build: `MOZHI_WASM_VERSION=x.y.z cargo build --release --target wasm32-unknown-unknown`
//! (or just `./build.sh`, which sets everything and assembles `dist/`).

// ---------------------------------------------------------------------------
// VM sources (shared with the native CLI — single source of truth)
// ---------------------------------------------------------------------------
#[path = "../../mozhi-fast/src/token.rs"]
pub mod token;
#[path = "../../mozhi-fast/src/ast.rs"]
pub mod ast;
#[path = "../../mozhi-fast/src/lexer.rs"]
pub mod lexer;
#[path = "../../mozhi-fast/src/parser.rs"]
pub mod parser;
#[path = "../../mozhi-fast/src/opcode.rs"]
pub mod opcode;
#[path = "../../mozhi-fast/src/value.rs"]
pub mod value;
#[path = "../../mozhi-fast/src/builtins.rs"]
pub mod builtins;
#[path = "../../mozhi-fast/src/bytecode.rs"]
pub mod bytecode;
#[path = "../../mozhi-fast/src/compiler.rs"]
pub mod compiler;
#[path = "../../mozhi-fast/src/module.rs"]
pub mod module;
#[path = "../../mozhi-fast/src/vm.rs"]
pub mod vm;

use std::cell::RefCell;
use std::sync::Once;

use compiler::Compiler;
use parser::Parser;
use vm::Vm;

/// Runtime version. Overridden at build time via `MOZHI_WASM_VERSION=x.y.z`.
pub const VERSION: &str = match option_env!("MOZHI_WASM_VERSION") {
    Some(v) => v,
    None => "3.18.2",
};

thread_local! {
    /// Staged result of the last mz_run (JSON bytes).
    static RESULT: RefCell<Vec<u8>> = RefCell::new(Vec::with_capacity(1024));
    /// Runtime version string staged for the host.
    static VERSION_BUF: RefCell<Vec<u8>> = RefCell::new(Vec::new());
    /// Live mz_alloc allocations: (ptr, len, capacity) for exact reclamation.
    static ALLOCS: RefCell<Vec<(*mut u8, usize, usize)>> = RefCell::new(Vec::new());
}

/// Panics on wasm print to a nonexistent stderr; silence the default hook so
/// diagnostics travel through the result JSON instead.
fn install_quiet_panic_hook() {
    static ONCE: Once = Once::new();
    ONCE.call_once(|| {
        std::panic::set_hook(Box::new(|_info| {}));
    });
}

fn json_escape(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 8);
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            '\u{08}' => out.push_str("\\b"),
            '\u{0C}' => out.push_str("\\f"),
            c if (c as u32) < 0x20 => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out
}

fn err_json(message: &str) -> String {
    format!(
        "{{\"ok\":false,\"stdout\":\"\",\"error\":\"{}\"}}",
        json_escape(message)
    )
}

fn store_result(bytes: &[u8]) {
    RESULT.with(|r| {
        let mut buf = r.borrow_mut();
        buf.clear();
        buf.extend_from_slice(bytes);
    });
}

unsafe fn str_from<'a>(ptr: *const u8, len: usize) -> Result<&'a str, String> {
    if ptr.is_null() {
        return Ok("");
    }
    let bytes = std::slice::from_raw_parts(ptr, len);
    std::str::from_utf8(bytes).map_err(|e| format!("source is not valid UTF-8: {}", e))
}

/// Compile and run one Mozhi program; returns the staged result JSON.
fn execute(source: &str) -> String {
    install_quiet_panic_hook();
    builtins::clear_output();

    let result: Result<Option<value::Value>, String> = std::panic::catch_unwind(
        std::panic::AssertUnwindSafe(|| {
            let mut parser = Parser::new(source);
            let program = parser.parse()?;
            let mut compiler = Compiler::new();
            compiler.compile(&program.statements);
            if let Some(e) = &compiler.module_error {
                return Err(e.clone());
            }
            let chunks = compiler.finish_main();
            let mut machine = Vm::new(chunks);
            machine.run_main()
        }),
    )
    .unwrap_or_else(|payload| {
        let msg = payload
            .downcast_ref::<&str>()
            .map(|s| s.to_string())
            .or_else(|| payload.downcast_ref::<String>().cloned())
            .unwrap_or_else(|| "unknown panic".to_string());
        Err(format!("internal runtime panic: {}", msg))
    });

    let stdout = builtins::take_output();
    match result {
        Ok(Some(v)) => {
            // The value is embedded as a JSON *string* (of JSON) so the
            // envelope is always valid regardless of Value::to_json quoting.
            let rendered = v.to_json();
            format!(
                "{{\"ok\":true,\"stdout\":\"{}\",\"error\":null,\"value\":\"{}\"}}",
                json_escape(&stdout),
                json_escape(&rendered)
            )
        }
        Ok(None) => format!(
            "{{\"ok\":true,\"stdout\":\"{}\",\"error\":null,\"value\":null}}",
            json_escape(&stdout)
        ),
        Err(e) => format!(
            "{{\"ok\":false,\"stdout\":\"{}\",\"error\":\"{}\"}}",
            json_escape(&stdout),
            json_escape(&e)
        ),
    }
}

// ---------------------------------------------------------------------------
// Exports
// ---------------------------------------------------------------------------

/// Allocate a zero-initialised input buffer of `len` bytes for the host.
#[no_mangle]
pub extern "C" fn mz_alloc(len: usize) -> *mut u8 {
    if len == 0 {
        return std::ptr::null_mut();
    }
    let mut buf: Vec<u8> = Vec::with_capacity(len);
    let ptr = buf.as_mut_ptr();
    let cap = buf.capacity();
    unsafe {
        // Zero the buffer so stale memory never leaks between runs.
        std::ptr::write_bytes(ptr, 0, len);
    }
    std::mem::forget(buf);
    ALLOCS.with(|a| a.borrow_mut().push((ptr, len, cap)));
    ptr
}

/// Free a buffer previously returned by `mz_alloc`.
#[no_mangle]
pub unsafe extern "C" fn mz_free(ptr: *mut u8, len: usize) {
    let entry = ALLOCS.with(|a| {
        let mut list = a.borrow_mut();
        if let Some(pos) = list.iter().position(|(p, l, _)| *p == ptr && *l == len) {
            Some(list.remove(pos))
        } else {
            None
        }
    });
    if let Some((_, _, cap)) = entry {
        drop(Vec::from_raw_parts(ptr, len, cap));
    }
}

/// Compile + execute a Mozhi source string.
/// Returns 0 on a completed run (check the JSON for ok/error), 2 on bad UTF-8.
#[no_mangle]
pub unsafe extern "C" fn mz_run(ptr: *const u8, len: usize) -> i32 {
    let source = match str_from(ptr, len) {
        Ok(s) => s,
        Err(e) => {
            store_result(err_json(&e).as_bytes());
            return 2;
        }
    };
    let json = execute(source);
    store_result(json.as_bytes());
    0
}

/// Pointer to the staged result JSON (valid until the next mz_* call).
#[no_mangle]
pub extern "C" fn mz_result() -> *const u8 {
    RESULT.with(|r| r.borrow().as_ptr())
}

/// Length of the staged result JSON.
#[no_mangle]
pub extern "C" fn mz_result_len() -> usize {
    RESULT.with(|r| r.borrow().len())
}

/// Register a virtual module: `import x from "name"` resolves to `source`.
#[no_mangle]
pub unsafe extern "C" fn mz_add_module(
    name_ptr: *const u8,
    name_len: usize,
    src_ptr: *const u8,
    src_len: usize,
) -> i32 {
    let name = match str_from(name_ptr, name_len) {
        Ok(s) if !s.trim().is_empty() => s.to_string(),
        _ => return 1,
    };
    let source = match str_from(src_ptr, src_len) {
        Ok(s) => s.to_string(),
        Err(_) => return 2,
    };
    module::register_virtual_module(&name, &source);
    0
}

/// Drop all virtual modules and captured output. Runs are stateless anyway.
#[no_mangle]
pub extern "C" fn mz_reset() -> i32 {
    module::clear_virtual_modules();
    builtins::clear_output();
    0
}

/// Pointer to the runtime version string ("mozhi-wasm x.y.z").
#[no_mangle]
pub extern "C" fn mz_version() -> *const u8 {
    VERSION_BUF.with(|v| {
        let mut buf = v.borrow_mut();
        buf.clear();
        buf.extend_from_slice(
            format!("mozhi-wasm {} (mozhi-fast VM)", VERSION).as_bytes(),
        );
        buf.as_ptr()
    })
}

/// Length of the runtime version string.
#[no_mangle]
pub extern "C" fn mz_version_len() -> usize {
    VERSION_BUF.with(|v| v.borrow().len())
}
