//! Safe Rust bindings for the Mozhi native runtime C ABI (engine ABI 1).
//!
//! The binding wraps the tested C API exported by libmozhi_engine.so:
//! `mz_runtime_abi_version`, `mz_runtime_new`, `mz_runtime_run`,
//! `mz_runtime_free` (see bindings/include/mozhi.h). A [`Runtime`] owns one
//! loaded MZX package; [`Runtime::run`] executes the entrypoint and returns
//! the captured stdout. Results are program stdout — the 3.12.0 native
//! entrypoint does not return a scalar value, and module imports or
//! host-registered native functions are not part of this toolchain.
//!
//! Ownership: the FFI handle is freed exactly once in Drop. Error text lives
//! in a caller buffer copied into a Rust String before it is returned, so no
//! borrowed C memory escapes a call.
//!
//! ```no_run
//! use mozhi::Runtime;
//!
//! # fn main() -> Result<(), Box<dyn std::error::Error>> {
//! let runtime = Runtime::load_file("app.mzx")?;
//! let result = runtime.run()?;
//! println!("{}", result.output());
//! # Ok(())
//! # }
//! ```
use std::ffi::{c_char, c_int, c_uint, c_void};
use std::os::raw::c_uchar;
use std::path::Path;

/// Runtime ABI implemented by the linked engine (1 in 3.12.0).
pub const RUNTIME_ABI: u32 = 1;

const MAX_INPUT: usize = 1 << 30; // 1 GiB since 3.16.1 (was 16 MiB); mirrors mzx MAX_FILE

extern "C" {
    fn mz_runtime_abi_version() -> c_uint;
    fn mz_runtime_new(
        data: *const c_uchar,
        len: usize,
        error: *mut c_char,
        cap: usize,
    ) -> *mut c_void;
    fn mz_runtime_run(
        rt: *const c_void,
        out: *mut c_uchar,
        cap: usize,
        required: *mut usize,
        error: *mut c_char,
        error_cap: usize,
    ) -> c_int;
    fn mz_runtime_free(rt: *mut c_void);
}

/// Error raised for load or execution failures. `message` is the engine's
/// diagnostic (for example `MZX001: unsupported header/version/ABI/features`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MozhiError {
    pub message: String,
}

impl std::fmt::Display for MozhiError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.message)
    }
}

impl std::error::Error for MozhiError {}

fn take_error(buf: &[c_char]) -> MozhiError {
    let text: String = buf
        .iter()
        .take_while(|&&c| c != 0)
        .map(|&c| c as u8)
        .collect::<Vec<u8>>()
        .iter()
        .map(|&b| b as char)
        .collect();
    MozhiError {
        message: if text.is_empty() {
            "unspecified engine error".to_string()
        } else {
            text
        },
    }
}

/// A loaded MZX package ready for execution.
pub struct Runtime {
    handle: *mut c_void,
    abi: u32,
}

// The engine permits concurrent runs on one handle; ownership stays on one
// thread here, and Drop guarantees exactly one mz_runtime_free.
unsafe impl Send for Runtime {}

impl Runtime {
    /// Runtime ABI implemented by the linked engine.
    pub fn abi_version() -> u32 {
        unsafe { mz_runtime_abi_version() }
    }

    fn from_bytes(data: &[u8]) -> Result<Self, MozhiError> {
        if data.len() > MAX_INPUT {
            return Err(MozhiError {
                message: "package exceeds the 1 GiB engine limit".to_string(),
            });
        }
        let mut err = [0 as c_char; 256];
        let handle = unsafe {
            mz_runtime_new(data.as_ptr(), data.len(), err.as_mut_ptr(), err.len())
        };
        if handle.is_null() {
            return Err(take_error(&err));
        }
        Ok(Runtime {
            handle,
            abi: Self::abi_version(),
        })
    }

    /// Load a MZX package from bytes.
    pub fn load_bytes(data: Vec<u8>) -> Result<Self, MozhiError> {
        Self::from_bytes(&data)
    }

    /// Load a MZX package from a file.
    pub fn load_file(path: impl AsRef<Path>) -> Result<Self, MozhiError> {
        let data = std::fs::read(path.as_ref()).map_err(|e| MozhiError {
            message: format!("cannot read {}: {e}", path.as_ref().display()),
        })?;
        Self::from_bytes(&data)
    }

    /// Runtime ABI reported by the engine this handle was created with.
    pub fn engine_abi(&self) -> u32 {
        self.abi
    }

    /// Execute the package entrypoint once. Returns all captured stdout.
    pub fn run(&self) -> Result<RunResult, MozhiError> {
        let mut err = [0 as c_char; 256];
        let mut required: usize = 0;
        let mut rc = unsafe {
            mz_runtime_run(
                self.handle,
                std::ptr::null_mut(),
                0,
                &mut required,
                err.as_mut_ptr(),
                err.len(),
            )
        };
        if rc == 2 && required > 0 {
            let mut out = vec![0u8; required];
            rc = unsafe {
                mz_runtime_run(
                    self.handle,
                    out.as_mut_ptr(),
                    out.len(),
                    std::ptr::null_mut(),
                    err.as_mut_ptr(),
                    err.len(),
                )
            };
            if rc == 0 {
                return Ok(RunResult { output: out });
            }
        }
        if rc != 0 {
            return Err(take_error(&err));
        }
        Ok(RunResult { output: Vec::new() })
    }
}

impl Drop for Runtime {
    fn drop(&mut self) {
        if !self.handle.is_null() {
            unsafe { mz_runtime_free(self.handle) };
            self.handle = std::ptr::null_mut();
        }
    }
}

/// Captured stdout of one execution.
pub struct RunResult {
    output: Vec<u8>,
}

impl RunResult {
    pub fn output_bytes(&self) -> &[u8] {
        &self.output
    }

    pub fn output(&self) -> String {
        String::from_utf8_lossy(&self.output).into_owned()
    }
}

impl std::fmt::Display for RunResult {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.output())
    }
}
