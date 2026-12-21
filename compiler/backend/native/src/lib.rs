//! Experimental stack-slot native emitter, no assembler/compiler process.
//! x64/ARM64 have guarded integer fast paths, NOT global register allocation.
//! ABI and proof obligations: docs/NATIVE_311_DESIGN.md. Arithmetic helpers are
//! distinct native intrinsics; no instruction-fetch/bytecode-dispatch runtime.
use mozhi_mir::*;

/// MZ-Safe feature gate: the native backend has no lowering for memory
/// operations yet (Phase 6). Reject instead of miscompiling.
fn mzs010_gate() -> String {
    mozhi_mir::safety::Mzs::UnsupportedForBackend
        .plain("memory-bearing MIR is not supported by the native backend yet")
}
#[derive(Clone)]
pub struct Imports {
    pub binary: [usize; 11],
    pub truthy: usize,
    pub not: usize,
    pub neg: usize,
    pub print: usize,
    pub call: usize,
    pub tick: usize,
}
#[derive(Clone, Copy)]
pub enum Target {
    LinuxX64,
    LinuxArm64,
}
fn bits(c: &Constant) -> (u64, u64) {
    match c {
        Constant::Int(v) => (*v as u64, 0),
        Constant::Float(v) => (*v, 1),
        Constant::Bool(v) => (*v as u64, 2),
        Constant::String(v) => (*v as u64, 3),
    }
}
pub fn emit(f: &Function, imports: &Imports, target: Target) -> Result<Vec<u8>, String> {
    if f.slots.len() > MAX_SLOTS || f.params as usize > MAX_PARAMS || f.blocks.len() > MAX_BLOCKS {
        return Err("JIT001: function budget exceeded".into());
    }
    match target {
        Target::LinuxX64 => x64::emit(f, imports),
        Target::LinuxArm64 => arm64::emit(f, imports),
    }
}
mod x64 {
    use super::*;
    struct E {
        b: Vec<u8>,
        fix: Vec<(usize, Option<usize>)>,
    }
    impl E {
        fn bytes(&mut self, b: &[u8]) {
            self.b.extend(b)
        }
        fn imm32(&mut self, n: usize) {
            self.b.extend((n as u32).to_le_bytes());
        }
        fn movabs(&mut self, n: u64) {
            self.bytes(&[0x48, 0xb8]);
            self.b.extend(n.to_le_bytes());
        }
        fn load(&mut self, off: usize) {
            self.bytes(&[0x49, 0x8b, 0x85]);
            self.imm32(off);
        }
        fn store(&mut self, off: usize) {
            self.bytes(&[0x49, 0x89, 0x85]);
            self.imm32(off);
        }
        fn copy(&mut self, d: usize, s: usize) {
            self.load(s);
            self.store(d);
            self.load(s + 8);
            self.store(d + 8);
        }
        fn arg(&mut self, reg: u8, off: usize) {
            self.bytes(&[0x49, 0x8d, 0x85 | (reg << 3)]);
            self.imm32(off);
        }
        fn ctx(&mut self) {
            self.bytes(&[0x4c, 0x89, 0xe7]);
        }
        fn jmp(&mut self, target: Option<usize>) {
            self.bytes(&[0xe9]);
            let p = self.b.len();
            self.imm32(0);
            self.fix.push((p, target));
        }
        fn local_jump(&mut self, condition: Option<u8>) -> usize {
            if let Some(c) = condition {
                self.bytes(&[0x0f, c]);
            } else {
                self.bytes(&[0xe9]);
            }
            let at = self.b.len();
            self.imm32(0);
            at
        }
        fn local_patch(&mut self, at: usize, target: usize) {
            // Each local diamond is <256 bytes; never a whole-function relocation.
            let delta = i32::try_from(target as i64 - at as i64 - 4).expect("local branch range");
            self.b[at..at + 4].copy_from_slice(&delta.to_le_bytes());
        }
        fn binary(&mut self, d: Slot, op: Bin, a: Slot, b: Slot, imports: &Imports) {
            let native = !matches!(op, Bin::Div | Bin::Rem);
            let mut slow = Vec::new();
            let mut done = None;
            if native {
                // Guard both Number tags before reading bits as signed integers.
                // All inputs are read before any destination write, including aliases.
                self.load(a as usize * 16 + 8);
                self.bytes(&[0x49, 0x0b, 0x85]);
                self.imm32(b as usize * 16 + 8);
                self.bytes(&[0x48, 0x85, 0xc0]);
                slow.push(self.local_jump(Some(0x85)));
                self.load(a as usize * 16);
                let comparison = match op {
                    Bin::Add => {
                        self.bytes(&[0x49, 0x03, 0x85]);
                        None
                    }
                    Bin::Sub => {
                        self.bytes(&[0x49, 0x2b, 0x85]);
                        None
                    }
                    Bin::Mul => {
                        self.bytes(&[0x49, 0x0f, 0xaf, 0x85]);
                        None
                    }
                    Bin::Eq => Some(0x94),
                    Bin::Ne => Some(0x95),
                    Bin::Lt => Some(0x9c),
                    Bin::Le => Some(0x9e),
                    Bin::Gt => Some(0x9f),
                    Bin::Ge => Some(0x9d),
                    _ => unreachable!(),
                };
                if comparison.is_some() {
                    self.bytes(&[0x49, 0x3b, 0x85]);
                }
                self.imm32(b as usize * 16);
                if let Some(condition) = comparison {
                    self.bytes(&[0x0f, condition, 0xc0, 0x0f, 0xb6, 0xc0]);
                } else {
                    // OF promotes to binary64 through the existing checked helper.
                    // Do not overwrite aliased operands until after this branch.
                    slow.push(self.local_jump(Some(0x80)));
                }
                self.store(d as usize * 16);
                self.movabs(if comparison.is_some() { 2 } else { 0 });
                self.store(d as usize * 16 + 8);
                done = Some(self.local_jump(None));
                let target = self.b.len();
                for at in slow {
                    self.local_patch(at, target);
                }
            }
            self.ctx();
            self.arg(6, a as usize * 16);
            self.arg(2, b as usize * 16);
            self.arg(1, d as usize * 16);
            self.call(imports.binary[op as usize]);
            if let Some(at) = done {
                self.local_patch(at, self.b.len());
            }
        }
        fn call(&mut self, p: usize) {
            self.movabs(p as u64);
            self.bytes(&[0xff, 0xd0, 0x85, 0xc0, 0x0f, 0x84]);
            let at = self.b.len();
            self.imm32(0);
            self.fix.push((at, None));
        }
    }
    pub fn emit(f: &Function, i: &Imports) -> Result<Vec<u8>, String> {
        let mut e = E {
            b: vec![],
            fix: vec![],
        };
        let scratch = f.slots.len() * 16;
        let frame = (scratch + MAX_PARAMS * 16 + 15) / 16 * 16 + 8;
        // SysV: entry rsp%16=8; rbp/r12/r13/r14 are preserved; calls use rsp%16=0.
        e.bytes(&[
            0xf3, 0x0f, 0x1e, 0xfa, 0x55, 0x48, 0x89, 0xe5, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56,
        ]);
        let mut remain = frame;
        while remain > 0 {
            let n = remain.min(4096);
            e.bytes(&[0x48, 0x81, 0xec]);
            e.imm32(n);
            e.bytes(&[0xc6, 0x04, 0x24, 0]);
            remain -= n;
        }
        e.bytes(&[0x49, 0x89, 0xfc, 0x49, 0x89, 0xd6, 0x49, 0x89, 0xe5]);
        for p in 0..f.params as usize {
            for off in [p * 16, p * 16 + 8] {
                e.bytes(&[0x48, 0x8b, 0x86]);
                e.imm32(off);
                e.store(off);
            }
        }
        let mut labels = Vec::new();
        for block in &f.blocks {
            labels.push(e.b.len());
            e.ctx();
            e.call(i.tick);
            for ins in &block.instructions {
                match ins {
                    Inst::Const(d, c) => {
                        let (b, t) = bits(c);
                        e.movabs(b);
                        e.store(*d as usize * 16);
                        e.movabs(t);
                        e.store(*d as usize * 16 + 8);
                    }
                    Inst::Copy(d, s) => e.copy(*d as usize * 16, *s as usize * 16),
                    Inst::Binary(d, op, a, b) => {
                        e.binary(*d, *op, *a, *b, i);
                    }
                    Inst::Truthy(d, s) if f.slots.get(*s as usize) == Some(&Type::Bool) => {
                        // Verified Bool values are canonical (bits 0/1, tag 2).
                        // Truthiness cannot fail or change them. Copy both words
                        // without crossing the checked host-helper boundary.
                        // The same-slot case is a no-op; fuel ticks stay intact.
                        if d != s {
                            e.copy(*d as usize * 16, *s as usize * 16);
                        }
                    }
                    Inst::Truthy(d, s) | Inst::Not(d, s) | Inst::Neg(d, s) => {
                        e.ctx();
                        e.arg(6, *s as usize * 16);
                        e.arg(2, *s as usize * 16);
                        e.arg(1, *d as usize * 16);
                        e.call(match ins {
                            Inst::Truthy(..) => i.truthy,
                            Inst::Not(..) => i.not,
                            _ => i.neg,
                        });
                    }
                    Inst::Print(s) => {
                        e.ctx();
                        e.arg(6, *s as usize * 16);
                        e.arg(2, *s as usize * 16);
                        e.arg(1, *s as usize * 16);
                        e.call(i.print);
                    }
                    Inst::Call {
                        dst,
                        function,
                        args,
                    } => {
                        for (n, s) in args.iter().enumerate() {
                            e.copy(scratch + n * 16, *s as usize * 16);
                        }
                        e.ctx();
                        e.bytes(&[0xbe]);
                        e.imm32(*function as usize);
                        e.arg(2, scratch);
                        e.bytes(&[0xb9]);
                        e.imm32(args.len());
                        e.bytes(&[0x4d, 0x8d, 0x85]);
                        e.imm32(*dst as usize * 16);
                        e.call(i.call);
                    }
                    Inst::Move(..) | Inst::Drop(_) | Inst::AllocOwned(..) => {
                        return Err(mzs010_gate());
                    }
                    Inst::BorrowShared(..)
                    | Inst::BorrowMut(..)
                    | Inst::ReadRef(..)
                    | Inst::EndBorrow(_) => return Err(mzs010_gate()),
                }
            }
            match block.term {
                Term::Jump(t) => e.jmp(Some(t as usize)),
                Term::Branch { cond, yes, no } => {
                    e.load(cond as usize * 16);
                    e.bytes(&[0x48, 0x85, 0xc0, 0x0f, 0x85]);
                    let p = e.b.len();
                    e.imm32(0);
                    e.fix.push((p, Some(yes as usize)));
                    e.jmp(Some(no as usize));
                }
                Term::Return(s) => {
                    for off in [0, 8] {
                        e.load(s as usize * 16 + off);
                        e.bytes(&[0x49, 0x89, 0x86]);
                        e.imm32(off);
                    }
                    e.bytes(&[0xb8, 1, 0, 0, 0]);
                    e.jmp(None);
                }
            }
        }
        let end = e.b.len();
        e.bytes(&[0x48, 0x81, 0xc4]);
        e.imm32(frame);
        e.bytes(&[0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c, 0x5d, 0xc3]);
        for (at, t) in e.fix {
            let to = match t {
                Some(t) => *labels.get(t).ok_or("JIT001: bad branch")?,
                None => end,
            };
            let delta =
                i32::try_from(to as i64 - at as i64 - 4).map_err(|_| "JIT001: relocation range")?;
            e.b[at..at + 4].copy_from_slice(&delta.to_le_bytes());
        }
        Ok(e.b)
    }
}
mod arm64 {
    use super::*;
    struct E {
        w: Vec<u32>,
        fix: Vec<(usize, Option<usize>)>,
    }
    impl E {
        fn word(&mut self, w: u32) {
            self.w.push(w)
        }
        fn imm(&mut self, r: u32, v: u64) {
            self.word(0xd2800000 | ((v as u32 & 0xffff) << 5) | r);
            for h in 1..4 {
                self.word(0xf2800000 | (h << 21) | ((((v >> (h * 16)) & 0xffff) as u32) << 5) | r);
            }
        }
        fn load(&mut self, r: u32, base: u32, off: usize) {
            self.word(0xf9400000 | ((off as u32 / 8) << 10) | (base << 5) | r)
        }
        fn store(&mut self, r: u32, base: u32, off: usize) {
            self.word(0xf9000000 | ((off as u32 / 8) << 10) | (base << 5) | r)
        }
        fn copy(&mut self, d: usize, s: usize) {
            for x in [0, 8] {
                self.load(9, 20, s + x);
                self.store(9, 20, d + x);
            }
        }
        fn arg(&mut self, r: u32, off: usize) {
            self.imm(9, off as u64);
            self.word(0x8b000000 | (9 << 16) | (20 << 5) | r);
        }
        fn ctx(&mut self) {
            self.word(0xaa1303e0);
        }
        fn jump(&mut self, t: Option<usize>) {
            let p = self.w.len();
            self.word(0x14000000);
            self.fix.push((p, t));
        }
        fn call(&mut self, p: usize) {
            self.imm(16, p as u64);
            self.word(0xd63f0200);
            self.word(0xb5000040);
            self.jump(None);
        }
        // Local fast/slow diamonds are small and independent of CFG relocations.
        // `word` is B, B.cond, or CBNZ Xn with a zero immediate.
        fn local_branch(&mut self, word: u32) -> usize {
            let at = self.w.len();
            self.word(word);
            at
        }
        fn local_patch(&mut self, at: usize, target: usize) {
            let delta = target as i64 - at as i64; // A64 branches are relative to PC
            if self.w[at] & 0xfc000000 == 0x14000000 {
                assert!((-(1 << 25)..1 << 25).contains(&delta));
                self.w[at] |= delta as u32 & 0x03ffffff;
            } else {
                assert!((-(1 << 18)..1 << 18).contains(&delta));
                self.w[at] |= (delta as u32 & 0x7ffff) << 5;
            }
        }
        fn binary(&mut self, d: Slot, op: Bin, a: Slot, b: Slot, imports: &Imports) {
            let mut done = None;
            if !matches!(op, Bin::Div | Bin::Rem) {
                // x9..x12 are AAPCS64 caller-saved scratch. Never change x19..x21
                // (Context/slots/result), SP, or any operand slot before guards.
                self.load(9, 20, a as usize * 16 + 8);
                self.load(10, 20, b as usize * 16 + 8);
                self.word(0xaa0a0129); // orr x9, x9, x10: both tags must be Int=0
                let tag_slow = self.local_branch(0xb5000009); // cbnz x9, slow
                self.load(9, 20, a as usize * 16);
                self.load(10, 20, b as usize * 16);
                let mut overflow_slow = None;
                let condition = match op {
                    Bin::Add | Bin::Sub => {
                        self.word(if op == Bin::Add {
                            0xab0a012b
                        } else {
                            0xeb0a012b
                        });
                        // adds/subs x11, x9, x10; V means signed i64 overflow.
                        overflow_slow = Some(self.local_branch(0x54000006)); // b.vs
                        None
                    }
                    Bin::Mul => {
                        self.word(0x9b0a7d2b); // mul x11, x9, x10 (low half)
                        self.word(0x9b4a7d2c); // smulh x12, x9, x10 (signed high half)
                        self.word(0xeb8bfd9f); // cmp x12, x11, asr #63
                                               // Product fits iff high half is sign extension of low.
                        overflow_slow = Some(self.local_branch(0x54000001)); // b.ne
                        None
                    }
                    Bin::Eq => Some(0),
                    Bin::Ne => Some(1),
                    Bin::Lt => Some(11),
                    Bin::Le => Some(13),
                    Bin::Gt => Some(12),
                    Bin::Ge => Some(10),
                    _ => unreachable!(),
                };
                if let Some(cond) = condition {
                    self.word(0xeb0a013f); // cmp x9, x10 (signed conditions below)
                    self.word(0x9a9f07eb | ((cond ^ 1) << 12)); // cset x11, cond
                }
                // Both inputs and all slow-path decisions precede any write:
                // d may alias a, b, or both for arithmetic.
                self.store(11, 20, d as usize * 16);
                if condition.is_some() {
                    self.imm(9, 2); // Bool tag
                    self.store(9, 20, d as usize * 16 + 8);
                } else {
                    self.store(31, 20, d as usize * 16 + 8); // Int tag from XZR
                }
                done = Some(self.local_branch(0x14000000));
                let slow = self.w.len();
                self.local_patch(tag_slow, slow);
                if let Some(at) = overflow_slow {
                    self.local_patch(at, slow);
                }
            }
            // Identical checked helper ABI for floats, mixed numbers, overflow,
            // division and remainder. It sees the original, unmodified inputs.
            self.ctx();
            self.arg(1, a as usize * 16);
            self.arg(2, b as usize * 16);
            self.arg(3, d as usize * 16);
            self.call(imports.binary[op as usize]);
            if let Some(at) = done {
                self.local_patch(at, self.w.len());
            }
        }
        fn stack(&mut self, n: usize, sub: bool) {
            let mut rem = n;
            while rem > 0 {
                let x = rem.min(4080);
                self.word((if sub { 0xd10003ff } else { 0x910003ff }) | ((x as u32) << 10));
                if sub {
                    self.store(31, 31, 0);
                }
                rem -= x;
            }
        }
    }
    pub fn emit(f: &Function, i: &Imports) -> Result<Vec<u8>, String> {
        let mut e = E {
            w: vec![],
            fix: vec![],
        };
        let scratch = f.slots.len() * 16;
        let frame = (scratch + MAX_PARAMS * 16 + 15) / 16 * 16;
        // AAPCS64 x19/x20/x21 + fp/lr preserved; stack always aligned to 16.
        for w in [
            0xd503245f, 0xa9bf7bfd, 0x910003fd, 0xa9bf53f3, 0xa9bf7ff5, 0xaa0003f3, 0xaa0203f5,
        ] {
            e.word(w);
        }
        e.stack(frame, true);
        e.word(0x910003f4);
        for p in 0..f.params as usize {
            for x in [p * 16, p * 16 + 8] {
                e.load(9, 1, x);
                e.store(9, 20, x);
            }
        }
        let mut labels = Vec::new();
        for block in &f.blocks {
            labels.push(e.w.len());
            e.ctx();
            e.call(i.tick);
            for ins in &block.instructions {
                match ins {
                    Inst::Const(d, c) => {
                        let (b, t) = bits(c);
                        e.imm(9, b);
                        e.store(9, 20, *d as usize * 16);
                        e.imm(9, t);
                        e.store(9, 20, *d as usize * 16 + 8);
                    }
                    Inst::Copy(d, s) => e.copy(*d as usize * 16, *s as usize * 16),
                    Inst::Binary(d, op, a, b) => e.binary(*d, *op, *a, *b, i),
                    Inst::Truthy(d, s) if f.slots.get(*s as usize) == Some(&Type::Bool) => {
                        // Verified Bool values are canonical (bits 0/1, tag 2).
                        // Truthiness cannot fail or change them. Copy both words
                        // without crossing the checked host-helper boundary.
                        // The same-slot case is a no-op; fuel ticks stay intact.
                        if d != s {
                            e.copy(*d as usize * 16, *s as usize * 16);
                        }
                    }
                    Inst::Truthy(d, s) | Inst::Not(d, s) | Inst::Neg(d, s) => {
                        e.ctx();
                        e.arg(1, *s as usize * 16);
                        e.arg(2, *s as usize * 16);
                        e.arg(3, *d as usize * 16);
                        e.call(match ins {
                            Inst::Truthy(..) => i.truthy,
                            Inst::Not(..) => i.not,
                            _ => i.neg,
                        });
                    }
                    Inst::Print(s) => {
                        e.ctx();
                        e.arg(1, *s as usize * 16);
                        e.arg(2, *s as usize * 16);
                        e.arg(3, *s as usize * 16);
                        e.call(i.print);
                    }
                    Inst::Call {
                        dst,
                        function,
                        args,
                    } => {
                        for (n, s) in args.iter().enumerate() {
                            e.copy(scratch + n * 16, *s as usize * 16);
                        }
                        e.ctx();
                        e.imm(1, *function as u64);
                        e.arg(2, scratch);
                        e.imm(3, args.len() as u64);
                        e.arg(4, *dst as usize * 16);
                        e.call(i.call);
                    }
                    Inst::Move(..) | Inst::Drop(_) | Inst::AllocOwned(..) => {
                        return Err(mzs010_gate());
                    }
                    Inst::BorrowShared(..)
                    | Inst::BorrowMut(..)
                    | Inst::ReadRef(..)
                    | Inst::EndBorrow(_) => return Err(mzs010_gate()),
                }
            }
            match block.term {
                Term::Jump(t) => e.jump(Some(t as usize)),
                Term::Branch { cond, yes, no } => {
                    e.load(9, 20, cond as usize * 16);
                    e.word(0xb4000049);
                    e.jump(Some(yes as usize));
                    e.jump(Some(no as usize));
                }
                Term::Return(s) => {
                    for x in [0, 8] {
                        e.load(9, 20, s as usize * 16 + x);
                        e.store(9, 21, x);
                    }
                    e.imm(0, 1);
                    e.jump(None);
                }
            }
        }
        let end = e.w.len();
        e.stack(frame, false);
        for w in [0xa8c17ff5, 0xa8c153f3, 0xa8c17bfd, 0xd65f03c0] {
            e.word(w);
        }
        for (at, t) in e.fix {
            let to = match t {
                Some(t) => *labels.get(t).ok_or("JIT001: bad branch")?,
                None => end,
            };
            let delta = to as i64 - at as i64;
            if !(-(1 << 25)..1 << 25).contains(&delta) {
                return Err("JIT001: relocation range".into());
            }
            e.w[at] = 0x14000000 | ((delta as u32) & 0x03ffffff);
        }
        Ok(e.w.into_iter().flat_map(u32::to_le_bytes).collect())
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    fn imports() -> Imports {
        Imports {
            binary: [0; 11],
            truthy: 0,
            not: 0,
            neg: 0,
            print: 0,
            call: 0,
            tick: 0,
        }
    }
    #[test]
    fn both_targets_emit_real_prologue_and_return() {
        let f = Function {
            name: "f".into(),
            params: 0,
            slots: vec![Type::Number],
            blocks: vec![Block {
                instructions: vec![Inst::Const(0, Constant::Int(42))],
                term: Term::Return(0),
            }],
        };
        let x = emit(&f, &imports(), Target::LinuxX64).unwrap();
        assert_eq!(&x[..4], &[0xf3, 0x0f, 0x1e, 0xfa]);
        assert_eq!(x.last(), Some(&0xc3));
        let a = emit(&f, &imports(), Target::LinuxArm64).unwrap();
        assert_eq!(&a[..4], &0xd503245fu32.to_le_bytes());
        assert_eq!(&a[a.len() - 4..], &0xd65f03c0u32.to_le_bytes());
    }
    #[test]
    fn emit_rejects_memory_instructions_on_both_targets() {
        let f = Function {
            name: "f".into(),
            params: 0,
            slots: vec![Type::Owned(Scalar::Number), Type::Number],
            blocks: vec![Block {
                instructions: vec![
                    Inst::AllocOwned(0, Scalar::Number),
                    Inst::Drop(0),
                    Inst::Const(1, Constant::Int(1)),
                ],
                term: Term::Return(1),
            }],
        };
        let e = emit(&f, &imports(), Target::LinuxX64).unwrap_err();
        assert!(e.contains("MZS010"), "{e}");
        let e = emit(&f, &imports(), Target::LinuxArm64).unwrap_err();
        assert!(e.contains("MZS010"), "{e}");
    }
}

#[cfg(test)]
mod arm64_integer_tests {
    use super::*;
    fn words(op: Bin) -> Vec<u32> {
        let imports = Imports {
            binary: [0; 11],
            truthy: 0,
            not: 0,
            neg: 0,
            print: 0,
            call: 0,
            tick: 0,
        };
        let comparison = op as usize >= Bin::Eq as usize;
        let f = Function {
            name: "binary".into(),
            params: 2,
            slots: vec![Type::Number, Type::Number, Type::Bool],
            blocks: vec![Block {
                instructions: vec![Inst::Binary(if comparison { 2 } else { 0 }, op, 0, 1)],
                term: Term::Return(0),
            }],
        };
        emit(&f, &imports, Target::LinuxArm64)
            .unwrap()
            .chunks_exact(4)
            .map(|b| u32::from_le_bytes(b.try_into().unwrap()))
            .collect()
    }
    #[test]
    fn arm64_guards_signed_operations_and_keeps_helper_paths() {
        for (op, instruction) in [
            (Bin::Add, 0xab0a012b),
            (Bin::Sub, 0xeb0a012b),
            (Bin::Mul, 0x9b0a7d2b),
        ] {
            let w = words(op);
            let guard = w.iter().position(|w| w & 0xff00001f == 0xb5000009).unwrap();
            let operation = w.iter().position(|w| *w == instruction).unwrap();
            assert!(guard < operation);
            // One unchanged fuel helper and one checked binary slow path.
            assert_eq!(w.iter().filter(|w| **w == 0xd63f0200).count(), 2);
            if op == Bin::Mul {
                assert_eq!(
                    &w[operation..operation + 3],
                    &[0x9b0a7d2b, 0x9b4a7d2c, 0xeb8bfd9f]
                );
                assert_eq!(w[operation + 3] & 0xff00001f, 0x54000001); // b.ne
            } else {
                assert_eq!(w[operation + 1] & 0xff00001f, 0x54000006); // b.vs
            }
            let slow = guard + ((w[guard] >> 5) & 0x7ffff) as usize;
            assert_eq!(w[slow], 0xaa1303e0); // begins unchanged helper Context setup
        }
    }
    #[test]
    fn arm64_comparisons_use_signed_conditions_and_bool_tag() {
        for (op, condition) in [
            (Bin::Eq, 0),
            (Bin::Ne, 1),
            (Bin::Lt, 11),
            (Bin::Le, 13),
            (Bin::Gt, 12),
            (Bin::Ge, 10),
        ] {
            let w = words(op);
            let cmp = w.iter().position(|w| *w == 0xeb0a013f).unwrap();
            assert_eq!(w[cmp + 1], 0x9a9f07eb | ((condition ^ 1) << 12));
            assert!(w[cmp + 2..].contains(&0xd2800049)); // movz x9, #2
        }
    }
    #[test]
    fn arm64_division_and_remainder_are_unchanged_helper_only_paths() {
        for op in [Bin::Div, Bin::Rem] {
            let w = words(op);
            assert!(!w.contains(&0xaa0a0129)); // no new integer guard
            assert_eq!(w.iter().filter(|w| **w == 0xd63f0200).count(), 2);
        }
    }
}

#[cfg(test)]
mod bool_truthiness_tests {
    use super::*;

    fn imports(truthy: usize) -> Imports {
        Imports {
            binary: [0; 11],
            truthy,
            not: 0,
            neg: 0,
            print: 0,
            call: 0,
            tick: 0,
        }
    }

    #[test]
    fn only_verified_bool_truthiness_elides_the_helper_on_both_targets() {
        for target in [Target::LinuxX64, Target::LinuxArm64] {
            for constant in [
                Constant::Bool(false),
                Constant::Bool(true),
                Constant::Int(0),
                Constant::Float((-0.0f64).to_bits()),
                Constant::String(0),
            ] {
                let boolean = constant.ty() == Type::Bool;
                let f = Function {
                    name: "truthiness".into(),
                    params: 0,
                    slots: vec![constant.ty(), Type::Bool, Type::Number],
                    blocks: vec![Block {
                        instructions: vec![
                            Inst::Const(0, constant),
                            Inst::Truthy(1, 0),
                            Inst::Const(2, Constant::Int(0)),
                        ],
                        term: Term::Return(2),
                    }],
                };
                Module { entry: 0, strings: vec!["text".into()], functions: vec![f.clone()] }
                    .verify().unwrap();
                let first = emit(&f, &imports(0x12345678), target).unwrap();
                let second = emit(&f, &imports(0x87654321), target).unwrap();
                assert_eq!(first == second, boolean,
                    "Only Bool can be independent of the truthiness helper address");
            }
        }
    }

    #[test]
    fn bool_self_truthiness_emits_no_instructions_on_both_targets() {
        for target in [Target::LinuxX64, Target::LinuxArm64] {
            let mut f = Function {
                name: "self_truthiness".into(), params: 0,
                slots: vec![Type::Bool, Type::Number],
                blocks: vec![Block {
                    instructions: vec![Inst::Const(0, Constant::Bool(true)),
                                       Inst::Const(1, Constant::Int(0))],
                    term: Term::Return(1),
                }],
            };
            let before = emit(&f, &imports(1234), target).unwrap();
            f.blocks[0].instructions.push(Inst::Truthy(0, 0));
            Module { entry: 0, strings: vec![], functions: vec![f.clone()] }.verify().unwrap();
            assert_eq!(before, emit(&f, &imports(1234), target).unwrap());
        }
    }
}
