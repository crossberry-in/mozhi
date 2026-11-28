//! Only OS code-memory ownership and the generated function pointer cast live here.
//! Every mapping transitions RW -> RX exactly once. Active calls borrow Code.
use std::ffi::c_void;
#[cfg(target_os = "linux")]
unsafe extern "C" {
    fn mmap(
        addr: *mut c_void,
        len: usize,
        prot: i32,
        flags: i32,
        fd: i32,
        off: isize,
    ) -> *mut c_void;
    fn mprotect(addr: *mut c_void, len: usize, prot: i32) -> i32;
    fn munmap(addr: *mut c_void, len: usize) -> i32;
}
pub struct Code {
    pointer: *mut c_void,
    pub len: usize,
}
// SAFETY: publication occurs after RX protection and icache synchronization;
// bytes are never modified. Ownership lasts until all Engine borrows finish.
unsafe impl Send for Code {}
unsafe impl Sync for Code {}
impl Code {
    #[cfg(target_os = "linux")]
    pub fn new(bytes: &[u8]) -> Result<Self, String> {
        if bytes.is_empty() {
            return Err("JIT002: empty native code".into());
        }
        // SAFETY: fresh anonymous mapping, no user address/FD, bounded by engine quota.
        let p = unsafe { mmap(std::ptr::null_mut(), bytes.len(), 3, 0x22, -1, 0) };
        if p as isize == -1 {
            return Err(format!(
                "JIT002: mmap failed: {}",
                std::io::Error::last_os_error()
            ));
        }
        // SAFETY: p owns bytes.len() writable bytes, nonoverlapping with input.
        unsafe {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), p.cast(), bytes.len());
        }
        #[cfg(target_arch = "aarch64")]
        // SAFETY: freshly written code, exclusive ownership before publication.
        unsafe {
            flush(p.cast(), bytes.len());
        }
        // SAFETY: valid owned mapping. Fail closed under no-JIT OS policy.
        if unsafe { mprotect(p, bytes.len(), 5) } != 0 {
            let error = std::io::Error::last_os_error();
            unsafe {
                munmap(p, bytes.len());
            }
            return Err(format!("JIT002: executable memory prohibited: {error}"));
        }
        Ok(Self {
            pointer: p,
            len: bytes.len(),
        })
    }
    #[cfg(not(target_os = "linux"))]
    pub fn new(_: &[u8]) -> Result<Self, String> {
        Err("JIT002: OS unsupported".into())
    }
    pub fn address(&self) -> usize {
        self.pointer as usize
    }
    /// # Safety
    /// Must be emitted from verified MIR with matching runtime imports and Value ABI.
    /// Context/argument/output pointers must satisfy that function's ABI for the call.
    pub unsafe fn invoke(
        &self,
        ctx: *mut super::Context,
        args: *const super::Value,
        out: *mut super::Value,
    ) -> u64 {
        let f: unsafe extern "C" fn(
            *mut super::Context,
            *const super::Value,
            *mut super::Value,
        ) -> u64 = unsafe { std::mem::transmute(self.pointer) };
        unsafe { f(ctx, args, out) }
    }
}
impl Drop for Code {
    fn drop(&mut self) {
        #[cfg(target_os = "linux")]
        unsafe {
            munmap(self.pointer, self.len);
        }
    }
}
#[cfg(all(target_os = "linux", target_arch = "aarch64"))]
unsafe fn flush(start: *mut u8, len: usize) {
    use std::arch::asm;
    let ctr: u64;
    // AArch64 Linux userspace cache-maintenance sequence; no writable executable alias.
    unsafe {
        asm!("mrs {r}, ctr_el0",r=out(reg)ctr,options(nomem,nostack));
    }
    let dline = 4usize << ((ctr >> 16) & 15);
    let iline = 4usize << (ctr & 15);
    let end = start as usize + len;
    let mut p = (start as usize) & !(dline - 1);
    while p < end {
        unsafe {
            asm!("dc cvau, {p}",p=in(reg)p,options(nostack));
        }
        p += dline;
    }
    unsafe {
        asm!("dsb ish", options(nostack));
    }
    p = (start as usize) & !(iline - 1);
    while p < end {
        unsafe {
            asm!("ic ivau, {p}",p=in(reg)p,options(nostack));
        }
        p += iline;
    }
    unsafe {
        asm!("dsb ish", "isb", options(nostack));
    }
}
