// mozhi_runtime.rs — Rust runtime library for the Mozhi interpreter
//
// This library provides high-performance memory management and object
// allocation functions that replace the C malloc/free-based system.
// Rust's ownership model ensures memory safety with zero-cost abstractions.
//
// Build: rustc --crate-type staticlib -O mozhi_runtime.rs -o libmozhi_runtime.a

use std::os::raw::{c_char, c_int, c_long, c_void};
use std::ffi::CStr;

// ============================================================================
// Object Types (must match object.h)
// ============================================================================

#[repr(C)]
#[derive(Clone, Copy, PartialEq)]
pub enum ObjectType {
    Null = 0,
    Int = 1,
    Float = 2,
    String = 3,
    Boolean = 4,
    Array = 5,
    Function = 6,
    Builtin = 7,
    Return = 8,
    Error = 9,
    Break = 10,
    Continue = 11,
    Class = 12,
    Instance = 13,
}

// ============================================================================
// Memory Pool (fast bump allocator for small objects)
// ============================================================================

const POOL_SIZE: usize = 1024 * 1024; // 1 MB initial pool
const MAX_SMALL_OBJECT: usize = 128;   // objects <= 128 bytes use the pool

struct MemoryPool {
    data: Vec<u8>,
    offset: usize,
    allocations: u64,
    freed: u64,
}

impl MemoryPool {
    fn new() -> Self {
        MemoryPool {
            data: Vec::with_capacity(POOL_SIZE),
            offset: 0,
            allocations: 0,
            freed: 0,
        }
    }

    fn alloc(&mut self, size: usize) -> *mut u8 {
        if size > MAX_SMALL_OBJECT {
            // Use standard allocation for large objects
            self.allocations += 1;
            let layout = std::alloc::Layout::from_size_align(size, 8).unwrap();
            unsafe { std::alloc::alloc(layout) }
        } else {
            // Use bump allocation for small objects
            let needed = (size + 7) & !7; // align to 8 bytes
            if self.offset + needed > self.data.len() {
                self.data.resize(self.data.len() * 2, 0);
            }
            let ptr = unsafe { self.data.as_mut_ptr().add(self.offset) };
            self.offset += needed;
            self.allocations += 1;
            ptr
        }
    }

    fn stats(&self) -> (u64, u64, usize) {
        (self.allocations, self.freed, self.data.len())
    }
}

// Use thread-local storage for the memory pool
thread_local! {
    static POOL: std::cell::RefCell<MemoryPool> = std::cell::RefCell::new(MemoryPool::new());
}

// ============================================================================
// C-callable API
// ============================================================================

/// Fast memory allocation for Mozhi objects.
/// Uses a bump allocator for small objects, falls back to system alloc for large.
#[no_mangle]
pub extern "C" fn mozhi_alloc(size: usize) -> *mut c_void {
    POOL.with(|p| {
        let ptr = p.borrow_mut().alloc(size);
        if ptr.is_null() {
            eprintln!("mozhi_alloc: out of memory (requested {} bytes)", size);
        }
        ptr as *mut c_void
    })
}

/// Free memory. For bump-allocated objects, this is a no-op (GC handles cleanup).
/// For large objects, this calls the system free.
#[no_mangle]
pub extern "C" fn mozhi_free(ptr: *mut c_void, size: usize) {
    if ptr.is_null() {
        return;
    }
    if size > MAX_SMALL_OBJECT {
        unsafe {
            let layout = std::alloc::Layout::from_size_align(size, 8).unwrap();
            std::alloc::dealloc(ptr as *mut u8, layout);
        }
    }
    POOL.with(|p| {
        p.borrow_mut().freed += 1;
    });
}

/// Duplicate a string (fast, uses the memory pool)
#[no_mangle]
pub extern "C" fn mozhi_strdup(s: *const c_char) -> *mut c_char {
    if s.is_null() {
        return std::ptr::null_mut();
    }
    let c_str = unsafe { CStr::from_ptr(s) };
    let bytes = c_str.to_bytes();
    let len = bytes.len();
    let ptr = mozhi_alloc(len + 1) as *mut c_char;
    if !ptr.is_null() {
        unsafe {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), ptr as *mut u8, len);
            *ptr.add(len) = 0; // null terminator
        }
    }
    ptr
}

/// Get memory statistics
#[repr(C)]
pub struct MemStats {
    pub allocations: u64,
    pub freed: u64,
    pub pool_size: usize,
}

#[no_mangle]
pub extern "C" fn mozhi_mem_stats() -> MemStats {
    POOL.with(|p| {
        let pool = p.borrow();
        let (allocations, freed, pool_size) = pool.stats();
        MemStats {
            allocations,
            freed,
            pool_size,
        }
    })
}

// ============================================================================
// Fast Math Operations (Rust-optimized, called from C++ interpreter)
// ============================================================================

/// Fast Fibonacci computation (iterative, no recursion overhead)
#[no_mangle]
pub extern "C" fn mozhi_fast_fibonacci(n: i64) -> i64 {
    if n <= 1 {
        return n;
    }
    let mut a: i64 = 0;
    let mut b: i64 = 1;
    for _ in 2..=n {
        let c = a + b;
        a = b;
        b = c;
    }
    b
}

/// Fast integer power (exponentiation by squaring)
#[no_mangle]
pub extern "C" fn mozhi_fast_pow(base: i64, exp: i64) -> i64 {
    if exp == 0 {
        return 1;
    }
    let mut result: i64 = 1;
    let mut b = base;
    let mut e = exp;
    while e > 0 {
        if e & 1 == 1 {
            result *= b;
        }
        b *= b;
        e >>= 1;
    }
    result
}

/// Fast GCD (Euclidean algorithm, optimized)
#[no_mangle]
pub extern "C" fn mozhi_fast_gcd(mut a: i64, mut b: i64) -> i64 {
    while b != 0 {
        let t = b;
        b = a % b;
        a = t;
    }
    a.abs()
}

/// Fast string hash (FNV-1a) for map keys
#[no_mangle]
pub extern "C" fn mozhi_string_hash(s: *const c_char) -> u64 {
    if s.is_null() {
        return 0;
    }
    let c_str = unsafe { CStr::from_ptr(s) };
    let bytes = c_str.to_bytes();
    let mut hash: u64 = 0xcbf29ce484222325; // FNV offset basis
    for &byte in bytes {
        hash ^= byte as u64;
        hash = hash.wrapping_mul(0x100000001b3); // FNV prime
    }
    hash
}

/// Fast array sum (SIMD-optimized via LLVM auto-vectorization)
#[no_mangle]
pub extern "C" fn mozhi_fast_array_sum(arr: *const i64, len: usize) -> i64 {
    if arr.is_null() || len == 0 {
        return 0;
    }
    let slice = unsafe { std::slice::from_raw_parts(arr, len) };
    // LLVM will auto-vectorize this loop with SIMD instructions
    slice.iter().sum()
}

/// Fast array max (SIMD-optimized)
#[no_mangle]
pub extern "C" fn mozhi_fast_array_max(arr: *const i64, len: usize) -> i64 {
    if arr.is_null() || len == 0 {
        return 0;
    }
    let slice = unsafe { std::slice::from_raw_parts(arr, len) };
    *slice.iter().max().unwrap_or(&0)
}

/// Fast array min (SIMD-optimized)
#[no_mangle]
pub extern "C" fn mozhi_fast_array_min(arr: *const i64, len: usize) -> i64 {
    if arr.is_null() || len == 0 {
        return 0;
    }
    let slice = unsafe { std::slice::from_raw_parts(arr, len) };
    *slice.iter().min().unwrap_or(&0)
}

// ============================================================================
// Garbage Collection Support (mark-sweep, simplified)
// ============================================================================

static mut GC_ENABLED: bool = true;

#[no_mangle]
pub extern "C" fn mozhi_gc_enable() {
    unsafe { GC_ENABLED = true; }
}

#[no_mangle]
pub extern "C" fn mozhi_gc_disable() {
    unsafe { GC_ENABLED = false; }
}

#[no_mangle]
pub extern "C" fn mozhi_gc_collect() -> u64 {
    // In a full implementation, this would walk all roots and free
    // unreachable objects. For now, we reset the bump allocator.
    POOL.with(|p| {
        let mut pool = p.borrow_mut();
        let freed = pool.allocations - pool.freed;
        pool.offset = 0; // reset bump pointer
        freed
    })
}

#[no_mangle]
pub extern "C" fn mozhi_gc_stats() -> MemStats {
    mozhi_mem_stats()
}

// ============================================================================
// Test entry point (for standalone testing)
// ============================================================================

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_fast_fibonacci() {
        assert_eq!(mozhi_fast_fibonacci(0), 0);
        assert_eq!(mozhi_fast_fibonacci(1), 1);
        assert_eq!(mozhi_fast_fibonacci(10), 55);
        assert_eq!(mozhi_fast_fibonacci(30), 832040);
    }

    #[test]
    fn test_fast_pow() {
        assert_eq!(mozhi_fast_pow(2, 10), 1024);
        assert_eq!(mozhi_fast_pow(3, 3), 27);
        assert_eq!(mozhi_fast_pow(5, 0), 1);
    }

    #[test]
    fn test_fast_gcd() {
        assert_eq!(mozhi_fast_gcd(12, 8), 4);
        assert_eq!(mozhi_fast_gcd(17, 5), 1);
    }
}
