//! Preserve legacy C-interpreter float display, not Rust's different shortest format.
//! This calls the host C ABI, not a C compiler/process. Format strings are constants.
use std::ffi::{c_char, c_int};
unsafe extern "C" {
    fn snprintf(out: *mut c_char, cap: usize, format: *const c_char, ...) -> c_int;
}
pub fn float(v: f64) -> Result<String, String> {
    let mut bytes = [0u8; 64];
    let format = if v == v.floor() && v.abs() < 1e15 {
        b"%.1f\0".as_slice()
    } else {
        b"%g\0".as_slice()
    };
    // SAFETY: fixed format with exactly one promoted double argument; destination
    // owns 64 writable bytes, snprintf bounds and return length checked below.
    let n = unsafe {
        snprintf(
            bytes.as_mut_ptr().cast(),
            bytes.len(),
            format.as_ptr().cast(),
            v,
        )
    };
    if n < 0 || n as usize >= bytes.len() {
        return Err("RT001: float display failed".into());
    }
    String::from_utf8(bytes[..n as usize].to_vec())
        .map_err(|_| "RT001: non-UTF8 numeric locale".into())
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn legacy_floats() {
        assert_eq!(float(1.0).unwrap(), "1.0");
        assert_eq!(float(-0.0).unwrap(), "-0.0");
        assert_eq!(float(1.23456789012345).unwrap(), "1.23457");
        assert_eq!(float(1e30).unwrap(), "1e+30");
    }
}
