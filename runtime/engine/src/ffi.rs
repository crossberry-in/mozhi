//! Experimental C host API, same Engine/Value ABI as the statically embedded CLI.
//! Null/size checks cannot validate arbitrary foreign pointers. Callers must obey
//! the documented lifetime, readable/writable buffer and no-concurrent-free rules.
use super::{Engine, Limits};
use std::{
    ffi::c_char,
    panic::{catch_unwind, AssertUnwindSafe},
    sync::Arc,
};
/// Opaque native handle. Concurrent runs are permitted; free requires quiescence.
pub struct RuntimeHandle(Arc<Engine>);
unsafe fn diagnostic(out: *mut c_char, cap: usize, text: &str) {
    if out.is_null() || cap == 0 {
        return;
    }
    let mut n = text.len().min(cap - 1);
    while !text.is_char_boundary(n) {
        n -= 1;
    }
    // SAFETY: caller grants cap writable bytes, no overlap with our owned message.
    unsafe {
        std::ptr::copy_nonoverlapping(text.as_ptr(), out.cast(), n);
        *out.add(n) = 0;
    }
}
#[no_mangle]
pub extern "C" fn mz_runtime_abi_version() -> u32 {
    mozhi_mzx::RUNTIME_ABI
}
/// # Safety
/// data must be readable for len bytes, error writable for cap bytes (or NULL).
/// Buffers must not overlap. Result must be freed once using mz_runtime_free.
#[no_mangle]
pub unsafe extern "C" fn mz_runtime_new(
    data: *const u8,
    len: usize,
    error: *mut c_char,
    cap: usize,
) -> *mut RuntimeHandle {
    unsafe {
        diagnostic(error, cap, "");
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        if data.is_null() || len > mozhi_mzx::MAX_FILE {
            return Err("ABI001: invalid input pointer/size".to_string());
        }
        // SAFETY: host's documented contract, bounded above before slice construction.
        let bytes = unsafe { std::slice::from_raw_parts(data, len) };
        // decode_program accepts both the bare MIR 1.0 artifact and the
        // package 2.0 envelope the CLI ships, keeping the C host API
        // compatible with `mz build --format mzx` output.
        Engine::new(mozhi_mzx::decode_program(bytes)?)
            .map(|e| Box::into_raw(Box::new(RuntimeHandle(e))))
    }));
    match result {
        Ok(Ok(p)) => p,
        Ok(Err(e)) => {
            unsafe {
                diagnostic(error, cap, &e);
            }
            std::ptr::null_mut()
        }
        Err(_) => {
            unsafe {
                diagnostic(error, cap, "ABI001: panic while loading MZX");
            }
            std::ptr::null_mut()
        }
    }
}
/// Run with default quotas. Returns 0 success, 1 error, 2 insufficient output.
/// On 2, required reports bytes including all stdout, with NO partial copy.
/// The execution has happened; a later run is a fresh independent execution.
/// # Safety
/// handle must be live; required must be writable if non-NULL; out must be writable
/// for cap bytes when non-NULL. error must be writable for error_cap bytes. No buffers
/// may overlap each other or the handle. Free must not race this call.
#[no_mangle]
pub unsafe extern "C" fn mz_runtime_run(
    handle: *const RuntimeHandle,
    out: *mut u8,
    cap: usize,
    required: *mut usize,
    error: *mut c_char,
    error_cap: usize,
) -> i32 {
    unsafe {
        diagnostic(error, error_cap, "");
        if !required.is_null() {
            *required = 0;
        }
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        if handle.is_null() || cap > 16 << 20 {
            return Err("ABI001: invalid handle/output size".to_string());
        }
        let runtime = unsafe { &*handle };
        let r = runtime.0.run(Limits::default())?;
        if !required.is_null() {
            unsafe {
                *required = r.output.len();
            }
        }
        if r.output.len() > cap || (!r.output.is_empty() && out.is_null()) {
            return Ok(2);
        }
        if !r.output.is_empty() {
            unsafe {
                std::ptr::copy_nonoverlapping(r.output.as_ptr(), out, r.output.len());
            }
        }
        Ok(0)
    }));
    match result {
        Ok(Ok(n)) => n,
        Ok(Err(e)) => {
            unsafe {
                diagnostic(error, error_cap, &e);
            }
            1
        }
        Err(_) => {
            unsafe {
                diagnostic(error, error_cap, "ABI001: panic during execution");
            }
            1
        }
    }
}
/// # Safety
/// Must be NULL or an owned pointer returned by mz_runtime_new, freed exactly once,
/// with no concurrent or future calls using this handle.
#[no_mangle]
pub unsafe extern "C" fn mz_runtime_free(handle: *mut RuntimeHandle) {
    if !handle.is_null() {
        unsafe {
            drop(Box::from_raw(handle));
        }
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn null_inputs_fail_without_unwind() {
        // C char is unsigned on Linux AArch64, signed on Linux x64.
        // Match the public ABI rather than assuming the host's signedness.
        let mut e = [0 as c_char; 128];
        assert!(unsafe { mz_runtime_new(std::ptr::null(), 0, e.as_mut_ptr(), e.len()) }.is_null());
        assert_eq!(
            unsafe {
                mz_runtime_run(
                    std::ptr::null(),
                    std::ptr::null_mut(),
                    0,
                    std::ptr::null_mut(),
                    e.as_mut_ptr(),
                    e.len(),
                )
            },
            1
        );
        unsafe {
            mz_runtime_free(std::ptr::null_mut());
        }
    }
}
