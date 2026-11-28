//! Internal Mozhi compiler library, statically linked into the public CLI.
//! This reuses the existing parser and native emitter; it is not another language.
#![allow(dead_code)]
mod ast;
mod lexer;
mod native_build;
mod parser;
mod token;

use std::ffi::CStr;
use std::os::raw::{c_char, c_int};
use std::path::Path;
use std::panic::{catch_unwind, AssertUnwindSafe};

/// Write a UTF-8 diagnostic into a caller-owned, NUL-terminated buffer.
unsafe fn diagnostic(buffer: *mut c_char, capacity: usize, message: &str) {
    if buffer.is_null() || capacity == 0 {
        return;
    }
    let mut length = message.len().min(capacity - 1);
    while !message.is_char_boundary(length) {
        length -= 1;
    }
    std::ptr::copy_nonoverlapping(message.as_ptr(), buffer.cast::<u8>(), length);
    *buffer.add(length) = 0;
}

/// Build machine code using Mozhi's existing numeric-subset native emitter.
///
/// # Safety
/// `input` and `output` must point to readable NUL-terminated strings (or NULL,
/// which returns an error). If non-NULL, `error` must be writable for `capacity`
/// bytes and must not overlap either input string. The caller owns all buffers;
/// Rust allocations never cross the C ABI. Returns zero on success.
#[no_mangle]
pub unsafe extern "C" fn mz_compile_native(
    input: *const c_char,
    output: *const c_char,
    release: c_int,
    error: *mut c_char,
    capacity: usize,
) -> c_int {
    compile_request(input, output, if release != 0 { native_build::BuildProfile::Release }
                    else { native_build::BuildProfile::Debug }, error, capacity)
}

/// Additive profile-aware ABI; the original boolean ABI above is unchanged.
/// Safety requirements are the same as mz_compile_native, with `profile`
/// additionally pointing to a readable NUL-terminated UTF-8 profile name.
#[no_mangle]
pub unsafe extern "C" fn mz_compile_native_profile(
    input: *const c_char, output: *const c_char, profile: *const c_char,
    error: *mut c_char, capacity: usize,
) -> c_int {
    let parsed = if profile.is_null() { Err("missing native profile".to_owned()) }
                 else { CStr::from_ptr(profile).to_str().map_err(|_| "profile must be UTF-8".to_owned())
                     .and_then(native_build::BuildProfile::parse) };
    match parsed {
        Ok(profile) => compile_request(input, output, profile, error, capacity),
        Err(message) => { diagnostic(error, capacity, &message); 1 }
    }
}

unsafe fn compile_request(input: *const c_char, output: *const c_char,
                          profile: native_build::BuildProfile,
                          error: *mut c_char, capacity: usize) -> c_int {
    diagnostic(error, capacity, "");
    let result = catch_unwind(AssertUnwindSafe(|| -> Result<(), String> {
        if input.is_null() || output.is_null() {
            return Err("native compilation requires input and output paths".to_owned());
        }
        let input = CStr::from_ptr(input).to_str()
            .map_err(|_| "native input path must be UTF-8".to_owned())?;
        let output = CStr::from_ptr(output).to_str()
            .map_err(|_| "native output path must be UTF-8".to_owned())?;
        if input.is_empty() || output.is_empty() {
            return Err("native compilation paths must not be empty".to_owned());
        }
        // Reject direct source overwrite even for internal callers bypassing CLI
        // validation. native_build::build also rejects symlink output targets.
        let input_path = std::fs::canonicalize(input).map_err(|e| format!("cannot read input: {e}"))?;
        if let Ok(output_path) = std::fs::canonicalize(output) {
            if output_path == input_path {
                return Err("native output must not overwrite its source".to_owned());
            }
        }
        let source = std::fs::read_to_string(&input_path)
            .map_err(|e| format!("cannot read UTF-8 input: {e}"))?;
        native_build::build_with_profile(&source, Path::new(output), profile)
    }));
    match result {
        Ok(Ok(())) => 0,
        Ok(Err(message)) => {
            diagnostic(error, capacity, &message);
            1
        }
        Err(_) => {
            diagnostic(error, capacity, "internal Mozhi compiler failure");
            1
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;

    #[test]
    fn null_paths_and_zero_capacity_are_recoverable() {
        let mut buffer = [0 as c_char; 128];
        let code = unsafe { mz_compile_native(std::ptr::null(), std::ptr::null(), 1,
                                             buffer.as_mut_ptr(), buffer.len()) };
        assert_eq!(code, 1);
        assert!(!unsafe { CStr::from_ptr(buffer.as_ptr()) }.to_bytes().is_empty());
        assert_eq!(unsafe { mz_compile_native(std::ptr::null(), std::ptr::null(), 1,
                                             std::ptr::null_mut(), 0) }, 1);
    }

    #[test]
    fn error_buffer_is_terminated_and_utf8_safe() {
        let mut buffer = [99 as c_char; 5];
        unsafe { diagnostic(buffer.as_mut_ptr(), buffer.len(), "தமிழ்") };
        let text = unsafe { CStr::from_ptr(buffer.as_ptr()) }.to_str().unwrap();
        assert_eq!(text.chars().count(), 1);
        let mut one = [99 as c_char; 1];
        unsafe { diagnostic(one.as_mut_ptr(), 1, "anything") };
        assert_eq!(one[0], 0);
    }

    #[test]
    fn invalid_profiles_are_recoverable() {
        let mut buffer = [0 as c_char; 128];
        assert_eq!(unsafe { mz_compile_native_profile(std::ptr::null(), std::ptr::null(),
            std::ptr::null(), buffer.as_mut_ptr(), buffer.len()) }, 1);
        let bad = CString::new("turbo").unwrap();
        assert_eq!(unsafe { mz_compile_native_profile(std::ptr::null(), std::ptr::null(),
            bad.as_ptr(), buffer.as_mut_ptr(), buffer.len()) }, 1);
    }

    #[test]
    fn invalid_path_encoding_and_missing_input_are_errors() {
        let invalid = [255u8, 0];
        let output = CString::new("out").unwrap();
        let mut buffer = [0 as c_char; 128];
        assert_eq!(unsafe { mz_compile_native(invalid.as_ptr().cast(), output.as_ptr(), 1,
                                             buffer.as_mut_ptr(), buffer.len()) }, 1);
        let missing = CString::new("/no/such/mozhi-embedded-input.mz").unwrap();
        assert_eq!(unsafe { mz_compile_native(missing.as_ptr(), output.as_ptr(), 1,
                                             buffer.as_mut_ptr(), buffer.len()) }, 1);
    }
}
