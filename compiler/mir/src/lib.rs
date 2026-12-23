//! Typed, bounded, non-SSA MIR. No host addresses or executable source payloads.
use std::collections::VecDeque;
pub mod interchange;
pub mod safety;
use safety::Mzs;
pub const MAX_FUNCTIONS: usize = 256;
pub const MAX_SLOTS: usize = 256;
pub const MAX_PARAMS: usize = 32;
pub const MAX_BLOCKS: usize = 4096;
pub const MAX_INSTS: usize = 100_000;
pub const MAX_STRINGS: usize = 1024;
pub const MAX_STRING: usize = 65536;
pub const MAX_STRING_BYTES: usize = 1 << 20;
/// MZ-Safe Phase 2: upper bound for explicit region tags on borrow
/// instructions (`docs/SHF_STAGE6_AUDIT.md` section 5, rule 8).
pub const MAX_REGIONS: usize = 1024;
pub type Slot = u32;
/// Mutability of a `Ref` slot (MZ-Safe Phase 2). `Shared` loans coexist;
/// `Mutable` loans are exclusive.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RefKind {
    Shared,
    Mutable,
}
impl RefKind {
    pub fn name(self) -> &'static str {
        match self {
            Self::Shared => "Shared",
            Self::Mutable => "Mut",
        }
    }
}
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Type {
    Number,
    Bool,
    String,
    /// Owned value of a scalar inner type (MZ-Safe Phase 1, `docs/MZ_SAFE.md`).
    /// Non-Copy: it transfers with `Move`, never with `Copy`.
    Owned(Scalar),
    /// Reference to an `Owned` slot of a scalar inner type (MZ-Safe Phase 2).
    /// A function-local loan handle: it can only be created by `borrow_shared`
    /// / `borrow_mut` from the owner, read via `read_ref`, and closed via
    /// `end_borrow`. It never crosses a function boundary and never aliases
    /// through `copy`/`move`.
    Ref(Scalar, RefKind),
}
/// Scalar inner type of an `Owned` slot. A separate enum keeps `Type: Copy`
/// and makes nested `Owned(Owned(..))` unrepresentable by construction.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Scalar {
    Number,
    Bool,
    String,
}
impl Type {
    pub fn is_owned(&self) -> bool {
        matches!(self, Self::Owned(_))
    }
    pub fn is_ref(&self) -> bool {
        matches!(self, Self::Ref(..))
    }
    /// The scalar type behind a `Number`/`Bool`/`String` slot, if any.
    /// `Owned`/`Ref` slots are not scalar positions.
    pub fn scalar(self) -> Option<Scalar> {
        match self {
            Self::Number => Some(Scalar::Number),
            Self::Bool => Some(Scalar::Bool),
            Self::String => Some(Scalar::String),
            _ => None,
        }
    }
}
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Bin {
    Add,
    Sub,
    Mul,
    Div,
    Rem,
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,
}
#[derive(Debug, Clone, PartialEq)]
pub enum Constant {
    Int(i64),
    Float(u64),
    Bool(bool),
    String(u32),
}
impl Constant {
    pub fn ty(&self) -> Type {
        match self {
            Self::Int(_) | Self::Float(_) => Type::Number,
            Self::Bool(_) => Type::Bool,
            Self::String(_) => Type::String,
        }
    }
}
#[derive(Debug, Clone, PartialEq)]
pub enum Inst {
    Const(Slot, Constant),
    Copy(Slot, Slot),
    Binary(Slot, Bin, Slot, Slot),
    Truthy(Slot, Slot),
    Not(Slot, Slot),
    Neg(Slot, Slot),
    Call {
        dst: Slot,
        function: u32,
        args: Vec<Slot>,
    },
    Print(Slot),
    /// MZ-Safe Phase 1: transfer ownership from `src` to `dst`; `src` becomes
    /// Moved. Rejected if `src` is not definitely Init on every path.
    Move(Slot, Slot),
    /// MZ-Safe Phase 1: drop an owned value in place (deterministic cleanup).
    /// Rejected on moved, dropped, or never-initialized slots.
    Drop(Slot),
    /// MZ-Safe Phase 1: logical owned-value source for an `Owned` slot. The
    /// checked allocator arrives in Phase 3; engine/MZX/native backends reject
    /// this opcode with MZS010 until then (feature gate, never a silent accept).
    AllocOwned(Slot, Scalar),
    /// MZ-Safe Phase 2: create a shared loan of the `Owned` owner `src` into
    /// the `Ref` slot `dst`, tagged with an explicit region id. Shared loans
    /// coexist; they conflict with any mutable loan on the same owner.
    BorrowShared(Slot, Slot, u32),
    /// MZ-Safe Phase 2: create an exclusive mutable loan. It conflicts with
    /// any other live loan on the same owner.
    BorrowMut(Slot, Slot, u32),
    /// MZ-Safe Phase 2: read through a live loan into a fresh scalar copy.
    /// This is the loan's use point (NLL last-use kills the loan here).
    ReadRef(Slot, Slot),
    /// MZ-Safe Phase 2: explicitly end the loan held by a `Ref` slot.
    EndBorrow(Slot),
}
#[derive(Debug, Clone, PartialEq)]
pub enum Term {
    Return(Slot),
    Jump(u32),
    Branch { cond: Slot, yes: u32, no: u32 },
}
#[derive(Debug, Clone, PartialEq)]
pub struct Block {
    pub instructions: Vec<Inst>,
    pub term: Term,
}
#[derive(Debug, Clone, PartialEq)]
pub struct Function {
    pub name: String,
    pub params: u32,
    pub slots: Vec<Type>,
    pub blocks: Vec<Block>,
}
#[derive(Debug, Clone, PartialEq)]
pub struct Module {
    pub entry: u32,
    pub strings: Vec<String>,
    pub functions: Vec<Function>,
}
fn err<T>(s: &str) -> Result<T, String> {
    Err(format!("MIR001: {s}"))
}
impl Inst {
    pub fn is_memory_inst(&self) -> bool {
        matches!(
            self,
            Self::Move(..)
                | Self::Drop(_)
                | Self::AllocOwned(..)
                | Self::BorrowShared(..)
                | Self::BorrowMut(..)
                | Self::ReadRef(..)
                | Self::EndBorrow(_)
        )
    }
    pub fn reads(&self) -> Vec<Slot> {
        match self {
            Self::Const(..) => vec![],
            Self::Copy(_, s)
            | Self::Truthy(_, s)
            | Self::Not(_, s)
            | Self::Neg(_, s)
            | Self::Print(s) => vec![*s],
            Self::Binary(_, _, a, b) => vec![*a, *b],
            Self::Call { args, .. } => args.clone(),
            // Move reads its source (must-init catches moves from never-
            // initialized slots). Drop consumes rather than reads, so the
            // ownership pass owns its diagnostics (MZS002/MZS005). Borrow
            // ops consume the owner the same way: the loan pass owns the
            // owner-initialization diagnostics (MZS001/002/005 borrow forms).
            Self::Move(_, s) => vec![*s],
            Self::Drop(_) => vec![],
            Self::AllocOwned(..) => vec![],
            Self::BorrowShared(..) | Self::BorrowMut(..) => vec![],
            Self::ReadRef(_, b) => vec![*b],
            Self::EndBorrow(b) => vec![*b],
        }
    }
    pub fn dst(&self) -> Option<Slot> {
        match self {
            Self::Print(_) | Self::Drop(_) => None,
            Self::Const(d, _)
            | Self::Copy(d, _)
            | Self::Binary(d, ..)
            | Self::Truthy(d, _)
            | Self::Not(d, _)
            | Self::Neg(d, _)
            | Self::Move(d, _)
            | Self::AllocOwned(d, _)
            | Self::BorrowShared(d, ..)
            | Self::BorrowMut(d, ..)
            | Self::ReadRef(d, _)
            | Self::Call { dst: d, .. } => Some(*d),
            Self::EndBorrow(_) => None,
        }
    }
}
impl Term {
    pub fn edges(&self) -> Vec<u32> {
        match self {
            Self::Return(_) => vec![],
            Self::Jump(b) => vec![*b],
            Self::Branch { yes, no, .. } => vec![*yes, *no],
        }
    }
    pub fn reads(&self) -> Option<Slot> {
        match self {
            Self::Return(s) => Some(*s),
            Self::Branch { cond, .. } => Some(*cond),
            _ => None,
        }
    }
}
impl Module {
    /// True when any function declares an `Owned` or `Ref` slot or uses a
    /// memory opcode. Feature gates (engine, MZX, native backends) reject
    /// such modules with MZS010 instead of silently mishandling them.
    pub fn is_memory_bearing(&self) -> bool {
        self.functions.iter().any(|f| {
            f.slots
                .iter()
                .any(|t| t.is_owned() || t.is_ref())
                || f.blocks
                    .iter()
                    .any(|b| b.instructions.iter().any(Inst::is_memory_inst))
        })
    }
    pub fn verify(&self) -> Result<(), String> {
        if self.functions.is_empty()
            || self.functions.len() > MAX_FUNCTIONS
            || self.entry as usize >= self.functions.len()
        {
            return err("invalid function count/entry");
        }
        if self.functions[self.entry as usize].params != 0 {
            return err("entry must take no parameters");
        }
        let mut string_bytes = 0usize;
        if self.strings.len() > MAX_STRINGS {
            return err("too many strings");
        }
        for s in &self.strings {
            string_bytes = string_bytes
                .checked_add(s.len())
                .ok_or("MIR001: string overflow")?;
            if s.len() > MAX_STRING || string_bytes > MAX_STRING_BYTES {
                return err("string budget exceeded");
            }
        }
        let mut blocks = 0;
        let mut insts = 0;
        let mut names = std::collections::HashSet::new();
        for f in &self.functions {
            string_bytes = string_bytes
                .checked_add(f.name.len())
                .ok_or("MIR001: name overflow")?;
            if string_bytes > MAX_STRING_BYTES {
                return err("string/name budget exceeded");
            }
            if f.name.is_empty() || f.name.len() > MAX_STRING || !names.insert(&f.name) {
                return err("empty, duplicate or oversized function name");
            }
            if f.slots.is_empty()
                || f.slots.len() > MAX_SLOTS
                || f.params as usize > MAX_PARAMS
                || f.params as usize > f.slots.len()
                || f.blocks.is_empty()
            {
                return err("invalid slots/parameters/blocks");
            }
            if f.slots[..f.params as usize]
                .iter()
                .any(|t| *t != Type::Number)
            {
                return err("parameters must be Number");
            }
            blocks += f.blocks.len();
            if blocks > MAX_BLOCKS {
                return err("block budget exceeded");
            }
            let ty = |s: Slot| {
                f.slots
                    .get(s as usize)
                    .copied()
                    .ok_or_else(|| "MIR001: slot out of bounds".to_string())
            };
            // Phase 2: a ref slot receives at most one loan for its whole
            // lifetime (re-borrow into the same slot would make the loan
            // registry path-dependent; a fresh slot is the Phase 2 form).
            let mut borrowed: std::collections::HashSet<u32> = std::collections::HashSet::new();
            for (bi, b) in f.blocks.iter().enumerate() {
                insts += b.instructions.len();
                if insts > MAX_INSTS {
                    return err("instruction budget exceeded");
                }
                for (ii, i) in b.instructions.iter().enumerate() {
                    if let Some(d) = i.dst() {
                        ty(d)?;
                    }
                    for r in i.reads() {
                        ty(r)?;
                    }
                    if let Inst::Move(d, s) = i {
                        if d == s {
                            return Err(format!(
                                "MIR001: move requires distinct destination and source slots (function '{}', block {bi}, instruction {ii})",
                                f.name
                            ));
                        }
                    }
                    // MZ-Safe Phase 2: explicit reference-handle diagnostics,
                    // emitted before the generic signature check so misuse of
                    // a Ref slot never degrades to MIR001 boilerplate.
                    match i {
                        Inst::Copy(_, s) => {
                            if ty(*s)?.is_ref() {
                                return Err(Mzs::ConflictingBorrow.at(
                                    "copy of a reference is not allowed",
                                    &f.name,
                                    bi,
                                    ii,
                                ));
                            }
                        }
                        Inst::Move(d, s) => {
                            if ty(*d)?.is_ref() || ty(*s)?.is_ref() {
                                return Err(Mzs::ConflictingBorrow.at(
                                    "move of a reference is not allowed",
                                    &f.name,
                                    bi,
                                    ii,
                                ));
                            }
                        }
                        Inst::Drop(s) => {
                            if ty(*s)?.is_ref() {
                                return Err(Mzs::ConflictingBorrow.at(
                                    "drop of a reference is not allowed; use end_borrow",
                                    &f.name,
                                    bi,
                                    ii,
                                ));
                            }
                        }
                        Inst::Print(s)
                        | Inst::Truthy(_, s)
                        | Inst::Not(_, s)
                        | Inst::Neg(_, s) => {
                            if ty(*s)?.is_ref() {
                                return Err(Mzs::ConflictingBorrow.at(
                                    "reference used as a scalar operand",
                                    &f.name,
                                    bi,
                                    ii,
                                ));
                            }
                        }
                        Inst::Binary(_, _, a, b2) => {
                            if ty(*a)?.is_ref() || ty(*b2)?.is_ref() {
                                return Err(Mzs::ConflictingBorrow.at(
                                    "reference used as a scalar operand",
                                    &f.name,
                                    bi,
                                    ii,
                                ));
                            }
                        }
                        Inst::Call { args, .. } => {
                            for a in args {
                                if ty(*a)?.is_ref() {
                                    return Err(Mzs::ReferenceOutlives.at(
                                        "reference escapes into a call argument",
                                        &f.name,
                                        bi,
                                        ii,
                                    ));
                                }
                            }
                        }
                        _ => {}
                    }
                    let valid = match i {
                        Inst::Const(d, c) => {
                            if let Constant::String(s) = c {
                                if *s as usize >= self.strings.len() {
                                    return err("bad string index");
                                }
                            }
                            ty(*d)? == c.ty()
                        }
                        Inst::Copy(d, s) => {
                            if ty(*d)? == ty(*s)? && ty(*s)?.is_owned() {
                                return Err(Mzs::InvalidDomainConversion.at(
                                    "copy of non-Copy (Owned) value; ownership transfers with Move",
                                    &f.name,
                                    bi,
                                    ii,
                                ));
                            }
                            ty(*d)? == ty(*s)?
                        }
                        Inst::Move(d, s) => ty(*d)? == ty(*s)? && ty(*s)?.is_owned(),
                        Inst::Drop(s) => ty(*s)?.is_owned(),
                        Inst::AllocOwned(d, inner) => ty(*d)? == Type::Owned(*inner),
                        Inst::BorrowShared(d, s, r) | Inst::BorrowMut(d, s, r) => {
                            if *r as usize >= MAX_REGIONS {
                                return err("region id out of range");
                            }
                            if !borrowed.insert(*d) {
                                return Err(Mzs::ConflictingBorrow.at(
                                    "a reference slot holds at most one borrow (use a fresh slot)",
                                    &f.name,
                                    bi,
                                    ii,
                                ));
                            }
                            let want_kind = match i {
                                Inst::BorrowShared(..) => RefKind::Shared,
                                _ => RefKind::Mutable,
                            };
                            match (ty(*d)?, ty(*s)?) {
                                (Type::Ref(inner, kind), Type::Owned(owner)) => {
                                    kind == want_kind && inner == owner
                                }
                                _ => false,
                            }
                        }
                        Inst::ReadRef(d, b) => match (ty(*d)?, ty(*b)?) {
                            (Type::Number, Type::Ref(Scalar::Number, _))
                            | (Type::Bool, Type::Ref(Scalar::Bool, _))
                            | (Type::String, Type::Ref(Scalar::String, _)) => true,
                            _ => false,
                        },
                        Inst::EndBorrow(b) => ty(*b)?.is_ref(),
                        Inst::Binary(d, op, a, b) => {
                            let comparison = matches!(
                                op,
                                Bin::Eq | Bin::Ne | Bin::Lt | Bin::Le | Bin::Gt | Bin::Ge
                            );
                            ty(*a)? == Type::Number
                                && ty(*b)? == Type::Number
                                && ty(*d)? == if comparison { Type::Bool } else { Type::Number }
                        }
                        Inst::Truthy(d, _) => ty(*d)? == Type::Bool,
                        Inst::Not(d, s) => ty(*d)? == Type::Bool && ty(*s)? == Type::Bool,
                        Inst::Neg(d, s) => ty(*d)? == Type::Number && ty(*s)? == Type::Number,
                        Inst::Print(_) => true,
                        Inst::Call {
                            dst,
                            function,
                            args,
                        } => {
                            let callee = self
                                .functions
                                .get(*function as usize)
                                .ok_or("MIR001: bad function ID")?;
                            ty(*dst)? == Type::Number
                                && args.len() == callee.params as usize
                                && args.iter().all(|s| ty(*s) == Ok(Type::Number))
                        }
                    };
                    if !valid {
                        return err("instruction type/signature mismatch");
                    }
                }
                for edge in b.term.edges() {
                    if edge as usize >= f.blocks.len() {
                        return err("branch outside function");
                    }
                }
                match b.term {
                    Term::Return(s) => {
                        if ty(s)?.is_ref() {
                            return Err(Mzs::ReferenceOutlives.at(
                                "reference escapes the function via return",
                                &f.name,
                                bi,
                                b.instructions.len(),
                            ));
                        }
                        if ty(s)? != Type::Number {
                            return err("return must be Number");
                        }
                    }
                    Term::Branch { cond, .. } => {
                        if ty(cond)?.is_ref() {
                            return Err(Mzs::ConflictingBorrow.at(
                                "reference used as a scalar operand",
                                &f.name,
                                bi,
                                b.instructions.len(),
                            ));
                        }
                        if ty(cond)? != Type::Bool {
                            return err("branch must be Bool");
                        }
                    }
                    _ => {}
                }
            }
            // Bounded worklist reachability, then greatest fixed point for forward must-init.
            let n = f.blocks.len();
            let mut reach = vec![false; n];
            let mut q = VecDeque::from([0]);
            while let Some(b) = q.pop_front() {
                if reach[b] {
                    continue;
                }
                reach[b] = true;
                for e in f.blocks[b].term.edges() {
                    q.push_back(e as usize);
                }
            }
            if reach.iter().any(|r| !r) {
                return err("unreachable block");
            }
            // Four machine words per fact set. Worklist updates are monotone;
            // each block can lose at most MAX_SLOTS facts, avoiding quadratic
            // full-graph scans on malicious reverse-ordered CFGs.
            type Facts = [u64; 4];
            let set = |v: &mut Facts, s: usize| v[s / 64] |= 1u64 << (s % 64);
            let has = |v: &Facts, s: usize| v[s / 64] & (1u64 << (s % 64)) != 0;
            let mut entry = [0u64; 4];
            for p in 0..f.params as usize {
                set(&mut entry, p);
            }
            let mut ins = vec![[u64::MAX; 4]; n];
            let mut outs = ins.clone();
            let mut gens = vec![[0u64; 4]; n];
            let mut predecessors = vec![Vec::new(); n];
            for (bi, b) in f.blocks.iter().enumerate() {
                for e in b.term.edges() {
                    predecessors[e as usize].push(bi);
                }
                for i in &b.instructions {
                    if let Some(d) = i.dst() {
                        set(&mut gens[bi], d as usize);
                    }
                }
            }
            let mut queue: VecDeque<_> = (0..n).collect();
            let mut queued = vec![true; n];
            while let Some(bi) = queue.pop_front() {
                queued[bi] = false;
                let mut input = if bi == 0 { entry } else { [u64::MAX; 4] };
                for p in &predecessors[bi] {
                    for k in 0..4 {
                        input[k] &= outs[*p][k];
                    }
                }
                let mut output = input;
                for k in 0..4 {
                    output[k] |= gens[bi][k];
                }
                ins[bi] = input;
                if outs[bi] != output {
                    outs[bi] = output;
                    for next in f.blocks[bi].term.edges() {
                        let next = next as usize;
                        if !queued[next] {
                            queued[next] = true;
                            queue.push_back(next);
                        }
                    }
                }
            }
            for (bi, b) in f.blocks.iter().enumerate() {
                let mut defined = ins[bi];
                for i in &b.instructions {
                    if i.reads().iter().any(|r| !has(&defined, *r as usize)) {
                        return err("read before initialization");
                    }
                    if let Some(d) = i.dst() {
                        set(&mut defined, d as usize);
                    }
                }
                if b.term.reads().is_some_and(|r| !has(&defined, r as usize)) {
                    return err("uninitialized terminator value");
                }
            }
            // MZ-Safe: ownership verification (Phase 1, whole-local move
            // paths) followed by loan verification (Phase 2, NLL-style
            // conflicts, expiration, escapes). Scalar-only functions return
            // Ok on a fast path, keeping pre-MZ-Safe behavior identical.
            crate::safety::check_function(f)?;
        }
        Ok(())
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    fn module() -> Module {
        Module {
            entry: 0,
            strings: vec![],
            functions: vec![Function {
                name: "main".into(),
                params: 0,
                slots: vec![Type::Number],
                blocks: vec![Block {
                    instructions: vec![Inst::Const(0, Constant::Int(42))],
                    term: Term::Return(0),
                }],
            }],
        }
    }
    #[test]
    fn verifies() {
        assert!(module().verify().is_ok());
    }
    #[test]
    fn rejects_undefined() {
        let mut m = module();
        m.functions[0].blocks[0].instructions.clear();
        assert!(m.verify().unwrap_err().contains("uninitialized"));
    }
    #[test]
    fn rejects_type() {
        let mut m = module();
        m.functions[0].slots[0] = Type::Bool;
        assert!(m.verify().is_err());
    }
    #[test]
    fn rejects_bad_edge() {
        let mut m = module();
        m.functions[0].blocks[0].term = Term::Jump(999);
        assert!(m.verify().is_err());
    }
    #[test]
    fn loop_does_not_initialize_its_own_input() {
        let mut m = module();
        m.functions[0].blocks[0] = Block {
            instructions: vec![Inst::Copy(0, 0)],
            term: Term::Jump(0),
        };
        assert!(m.verify().is_err());
    }
    #[test]
    fn join_requires_both_paths() {
        let mut m = module();
        let f = &mut m.functions[0];
        f.slots.push(Type::Bool);
        f.blocks = vec![
            Block {
                instructions: vec![Inst::Const(1, Constant::Bool(true))],
                term: Term::Branch {
                    cond: 1,
                    yes: 1,
                    no: 2,
                },
            },
            Block {
                instructions: vec![Inst::Const(0, Constant::Int(1))],
                term: Term::Jump(3),
            },
            Block {
                instructions: vec![],
                term: Term::Jump(3),
            },
            Block {
                instructions: vec![],
                term: Term::Return(0),
            },
        ];
        assert!(m.verify().is_err());
    }
}
