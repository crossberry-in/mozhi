//! Phase 1 ownership verification: whole-local move paths over `Owned` slots.
//!
//! Sound must-fact analysis. Three fact families, each a bitset over slot ids
//! (a fact is true only if it holds on EVERY path reaching the point):
//!
//! - `F1(s)`: slot `s` is Init right now (holds a live owned value).
//! - `F2(s)`: slot `s` was initialized on every path (survives Move/Drop;
//!   used only to pick the right diagnostic, never to accept operations).
//! - `F4(s)`: slot `s` is Dropped right now.
//!
//! Every family starts from all-true TOP and only shrinks (kills and gens are
//! monotone in the predecessor facts), so the worklist converges to the
//! greatest fixed point — the same argument as the existing must-init pass.
//! Anything not provably safe is rejected: joins that disagree collapse to
//! "fact false", which rejects the dependent operation.
//!
//! `Move`/`Drop`/`AllocOwned` are the only instructions that touch tracked
//! slots; any other read of a tracked slot is an implicit borrow, which is
//! unavailable in Phase 1 and rejected with MZS008.

use super::diagnostics::Mzs;
use crate::{Function, Inst, Scalar, Type};

type Facts = [u64; 4]; // MAX_SLOTS = 256 bits

fn set(v: &mut Facts, s: usize) {
    v[s / 64] |= 1u64 << (s % 64);
}
fn has(v: &Facts, s: usize) -> bool {
    v[s / 64] & (1u64 << (s % 64)) != 0
}
fn clear(v: &mut Facts, s: usize) {
    v[s / 64] &= !(1u64 << (s % 64));
}

#[derive(Default)]
struct Net {
    gen1: Facts,
    kill1: Facts,
    gen2: Facts,
    kill2: Facts,
    gen4: Facts,
    kill4: Facts,
}

impl Net {
    fn apply(&self, ins: &Facts, family: usize) -> Facts {
        let (gen, kill) = match family {
            0 => (&self.gen1, &self.kill1),
            1 => (&self.gen2, &self.kill2),
            _ => (&self.gen4, &self.kill4),
        };
        let mut out = *ins;
        for k in 0..4 {
            out[k] = (out[k] & !kill[k]) | gen[k];
        }
        out
    }
}

pub(crate) fn tracked_slots(f: &Function) -> Vec<bool> {
    f.slots.iter().map(Type::is_owned).collect()
}

fn has_memory(f: &Function, tracked: &[bool]) -> bool {
    tracked.iter().any(|t| *t)
        || f.blocks
            .iter()
            .any(|b| b.instructions.iter().any(Inst::is_memory_inst))
}

/// Net per-block gen/kill for all three families, computed by a forward walk:
/// a later gen supersedes an earlier kill on the same slot and vice versa.
fn net_effects(insts: &[Inst], tracked: &[bool]) -> Net {
    let mut n = Net::default();
    for i in insts {
        match i {
            Inst::AllocOwned(d, _) if tracked[*d as usize] => {
                let d = *d as usize;
                set(&mut n.gen1, d);
                clear(&mut n.kill1, d);
                set(&mut n.gen2, d);
                clear(&mut n.kill2, d);
                set(&mut n.kill4, d);
                clear(&mut n.gen4, d);
            }
            Inst::Move(d, s) if tracked[*d as usize] && tracked[*s as usize] => {
                let (d, s) = (*d as usize, *s as usize);
                set(&mut n.gen1, d);
                clear(&mut n.kill1, d);
                set(&mut n.kill1, s);
                clear(&mut n.gen1, s);
                set(&mut n.gen2, d);
                clear(&mut n.kill2, d);
                set(&mut n.kill4, d);
                clear(&mut n.gen4, d);
                set(&mut n.kill4, s);
                clear(&mut n.gen4, s);
            }
            Inst::Drop(s) if tracked[*s as usize] => {
                let s = *s as usize;
                set(&mut n.kill1, s);
                clear(&mut n.gen1, s);
                set(&mut n.gen4, s);
                clear(&mut n.kill4, s);
            }
            _ => {}
        }
    }
    n
}

/// Verify ownership of one function. Fast path: scalar-only functions return
/// `Ok` without any dataflow, keeping the pre-MZ-Safe behavior identical.
pub fn check_function(f: &Function) -> Result<(), String> {
    let tracked = tracked_slots(f);
    if !has_memory(f, &tracked) {
        return Ok(());
    }
    let (ins1, ins2, ins4) = solve(f, &tracked);
    walk_with_checks(f, &tracked, &ins1, &ins2, &ins4)
}

/// Greatest-fixed-point solve. Returns per-block input facts for F1/F2/F4.
pub(crate) fn solve(f: &Function, tracked: &[bool]) -> (Vec<Facts>, Vec<Facts>, Vec<Facts>) {
    let n = f.blocks.len();
    let nets: Vec<Net> = f
        .blocks
        .iter()
        .map(|b| net_effects(&b.instructions, tracked))
        .collect();
    let mut preds = vec![Vec::new(); n];
    for (bi, b) in f.blocks.iter().enumerate() {
        for e in b.term.edges() {
            preds[e as usize].push(bi);
        }
    }
    let mut outs1 = vec![[u64::MAX; 4]; n];
    let mut outs2 = vec![[u64::MAX; 4]; n];
    let mut outs4 = vec![[u64::MAX; 4]; n];
    let mut ins1 = vec![[u64::MAX; 4]; n];
    let mut ins2 = vec![[u64::MAX; 4]; n];
    let mut ins4 = vec![[u64::MAX; 4]; n];
    let mut queue: Vec<usize> = (0..n).collect();
    let mut queued = vec![true; n];
    while let Some(bi) = queue.pop() {
        queued[bi] = false;
        // Entry facts for tracked slots are all false: no Owned parameters
        // exist in Phase 1, so block 0 always starts with Uninit owned slots.
        // Every other block starts from all-true TOP and intersects its
        // predecessors (greatest-fixed-point descent, like the must-init pass).
        let (mut i1, mut i2, mut i4) = if bi == 0 {
            ([0u64; 4], [0u64; 4], [0u64; 4])
        } else {
            ([u64::MAX; 4], [u64::MAX; 4], [u64::MAX; 4])
        };
        if bi != 0 {
            for p in &preds[bi] {
                for k in 0..4 {
                    i1[k] &= outs1[*p][k];
                    i2[k] &= outs2[*p][k];
                    i4[k] &= outs4[*p][k];
                }
            }
        }
        let (o1, o2, o4) = (
            nets[bi].apply(&i1, 0),
            nets[bi].apply(&i2, 1),
            nets[bi].apply(&i4, 2),
        );
        ins1[bi] = i1;
        ins2[bi] = i2;
        ins4[bi] = i4;
        if outs1[bi] != o1 || outs2[bi] != o2 || outs4[bi] != o4 {
            outs1[bi] = o1;
            outs2[bi] = o2;
            outs4[bi] = o4;
            for e in f.blocks[bi].term.edges() {
                let e = e as usize;
                if !queued[e] {
                    queued[e] = true;
                    queue.push(e);
                }
            }
        }
    }
    (ins1, ins2, ins4)
}

pub(crate) fn walk_with_checks(
    f: &Function,
    tracked: &[bool],
    ins1: &[Facts],
    ins2: &[Facts],
    ins4: &[Facts],
) -> Result<(), String> {
    for (bi, b) in f.blocks.iter().enumerate() {
        let (mut f1, mut f2, mut f4) = (ins1[bi], ins2[bi], ins4[bi]);
        for (ii, i) in b.instructions.iter().enumerate() {
            let loc = |mzs: Mzs, msg: &str| mzs.at(msg, &f.name, bi, ii);
            match i {
                Inst::Move(d, s) => {
                    let (d, s) = (*d as usize, *s as usize);
                    if d == s {
                        return Err(format!(
                            "MIR001: move requires distinct destination and source slots (function '{}', block {bi}, instruction {ii})",
                            f.name
                        ));
                    }
                    if !has(&f1, s) {
                        let msg = if has(&f4, s) {
                            "move of dropped value"
                        } else if has(&f2, s) {
                            "use of moved value"
                        } else {
                            "move of uninitialized value"
                        };
                        let code = if has(&f4, s) {
                            Mzs::UseAfterDrop
                        } else if has(&f2, s) {
                            Mzs::UseOfMoved
                        } else {
                            Mzs::UseOfUninitialized
                        };
                        return Err(loc(code, msg));
                    }
                    set(&mut f1, d);
                    set(&mut f2, d);
                    clear(&mut f4, d);
                    clear(&mut f1, s);
                    clear(&mut f4, s);
                }
                Inst::Drop(s) => {
                    let s = *s as usize;
                    if !has(&f1, s) {
                        let msg = if has(&f4, s) {
                            "double drop"
                        } else if has(&f2, s) {
                            "drop of moved value"
                        } else {
                            "drop of uninitialized value"
                        };
                        let code = if has(&f2, s) || has(&f4, s) {
                            Mzs::UseAfterDrop
                        } else {
                            Mzs::UseOfUninitialized
                        };
                        return Err(loc(code, msg));
                    }
                    clear(&mut f1, s);
                    set(&mut f4, s);
                }
                Inst::AllocOwned(d, _) => {
                    let d = *d as usize;
                    set(&mut f1, d);
                    set(&mut f2, d);
                    clear(&mut f4, d);
                }
                _ => {
                    // Any other read of a tracked slot is an implicit borrow:
                    // not available in Phase 1 (loans arrive in Phase 2).
                    for r in i.reads() {
                        if tracked[r as usize] {
                            return Err(loc(
                                Mzs::InvalidDomainConversion,
                                "Owned value used without an explicit move (implicit borrows arrive in a later phase)",
                            ));
                        }
                    }
                }
            }
        }
        // Fail-closed terminator guard. The type pass already rejects Owned
        // returns/branch conditions; this defends against future regressions.
        if let Some(r) = b.term.reads() {
            if tracked[r as usize] {
                return Err(Mzs::InvalidDomainConversion.at(
                    "Owned value used without an explicit move (implicit borrows arrive in a later phase)",
                    &f.name,
                    bi,
                    b.instructions.len(),
                ));
            }
        }
    }
    Ok(())
}

/// Conservative drop elaboration: inserts `Drop(s)` immediately before every
/// `Return` terminator for each tracked slot that is definitely Init at that
/// point, so a leaking function becomes exactly-once-drop on every supported
/// exit edge. Values that flow across `Branch`/`Jump` edges stay alive: the
/// successor block handles its own exits, and inserting on both sides of a
/// branch would itself introduce double drops on joined paths.
///
/// Scope (Phase 1): return-edge granularity. Functions that already drop on
/// some paths may still fail verification after elaboration — always run the
/// verifier on the result. Returns the drop count.
pub fn elaborate_drops(f: &mut Function) -> usize {
    let tracked = tracked_slots(f);
    if !has_memory(f, &tracked) {
        return 0;
    }
    if !f.blocks
        .iter()
        .any(|b| matches!(b.term, crate::Term::Return(_)))
    {
        return 0;
    }
    let (ins1, _ins2, _ins4) = solve(f, &tracked);
    let mut inserted = 0;
    for (bi, b) in f.blocks.iter_mut().enumerate() {
        if !matches!(b.term, crate::Term::Return(_)) {
            continue;
        }
        let mut f1 = ins1[bi];
        for i in &b.instructions {
            match i {
                Inst::AllocOwned(d, _) => {
                    set(&mut f1, *d as usize);
                }
                Inst::Move(d, s) => {
                    set(&mut f1, *d as usize);
                    clear(&mut f1, *s as usize);
                }
                Inst::Drop(s) => {
                    clear(&mut f1, *s as usize);
                }
                _ => {}
            }
        }
        let owned_init: Vec<u32> = (0..f.slots.len())
            .filter(|s| tracked[*s] && has(&f1, *s))
            .map(|s| s as u32)
            .collect();
        for s in owned_init {
            b.instructions.push(Inst::Drop(s));
            inserted += 1;
        }
    }
    inserted
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{Bin, Block, Constant, Module, Term};

    /// slots: 0 = Owned:Number, 1 = Owned:Number, 2 = Bool, 3 = Number
    fn module(blocks: Vec<Block>) -> Module {
        Module {
            entry: 0,
            strings: vec![],
            functions: vec![Function {
                name: "main".into(),
                params: 0,
                slots: vec![
                    Type::Owned(Scalar::Number),
                    Type::Owned(Scalar::Number),
                    Type::Bool,
                    Type::Number,
                ],
                blocks,
            }],
        }
    }
    fn block(insts: Vec<Inst>, term: Term) -> Block {
        Block { instructions: insts, term }
    }
    fn ret() -> Block {
        block(
            vec![Inst::Const(3, Constant::Int(1))],
            Term::Return(3),
        )
    }

    #[test]
    fn accepts_alloc_move_drop() {
        let m = module(vec![block(
            vec![
                Inst::AllocOwned(0, Scalar::Number),
                Inst::Move(1, 0),
                Inst::Drop(1),
                Inst::Const(3, Constant::Int(0)),
            ],
            Term::Return(3),
        )]);
        assert!(m.verify().is_ok());
    }

    #[test]
    fn accepts_reinit_after_drop() {
        let m = module(vec![block(
            vec![
                Inst::AllocOwned(0, Scalar::Number),
                Inst::Drop(0),
                Inst::AllocOwned(0, Scalar::Number),
                Inst::Drop(0),
                Inst::Const(3, Constant::Int(0)),
            ],
            Term::Return(3),
        )]);
        assert!(m.verify().is_ok());
    }

    #[test]
    fn accepts_join_when_both_paths_keep_init() {
        // Both branch arms leave slot 0 untouched and Init -> the join is Init.
        let m = module(vec![
            block(
                vec![
                    Inst::AllocOwned(0, Scalar::Number),
                    Inst::Const(2, Constant::Bool(true)),
                ],
                Term::Branch { cond: 2, yes: 1, no: 2 },
            ),
            block(vec![], Term::Jump(3)),
            block(vec![], Term::Jump(3)),
            block(vec![Inst::Drop(0), Inst::Const(3, Constant::Int(0))], Term::Return(3)),
        ]);
        assert!(m.verify().is_ok());
    }

    #[test]
    fn rejects_use_after_move() {
        let m = module(vec![block(
            vec![
                Inst::AllocOwned(0, Scalar::Number),
                Inst::Move(1, 0),
                Inst::Move(1, 0),
                Inst::Drop(1),
                Inst::Const(3, Constant::Int(0)),
            ],
            Term::Return(3),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS001"), "{e}");
        assert!(e.contains("use of moved value"), "{e}");
    }

    #[test]
    fn rejects_use_after_drop() {
        let m = module(vec![block(
            vec![
                Inst::AllocOwned(0, Scalar::Number),
                Inst::Drop(0),
                Inst::Move(1, 0),
                Inst::Drop(1),
                Inst::Const(3, Constant::Int(0)),
            ],
            Term::Return(3),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS005"), "{e}");
    }

    #[test]
    fn rejects_double_drop() {
        let m = module(vec![block(
            vec![
                Inst::AllocOwned(0, Scalar::Number),
                Inst::Drop(0),
                Inst::Drop(0),
                Inst::Const(3, Constant::Int(0)),
            ],
            Term::Return(3),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS005"), "{e}");
        assert!(e.contains("double drop"), "{e}");
    }

    #[test]
    fn rejects_drop_after_move() {
        let m = module(vec![block(
            vec![
                Inst::AllocOwned(0, Scalar::Number),
                Inst::Move(1, 0),
                Inst::Drop(0),
                Inst::Const(3, Constant::Int(0)),
            ],
            Term::Return(3),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS005"), "{e}");
        assert!(e.contains("drop of moved value"), "{e}");
    }

    #[test]
    fn rejects_drop_of_uninitialized() {
        let m = module(vec![ret()]);
        let mut m = m;
        m.functions[0].blocks[0]
            .instructions
            .insert(0, Inst::Drop(0));
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS002"), "{e}");
    }

    #[test]
    fn rejects_move_of_uninitialized_via_must_init() {
        // Move reads its source, so the existing must-init pass fires first
        // with the established MIR001 wording. Deterministic and documented.
        let m = module(vec![block(
            vec![Inst::Move(1, 0), Inst::Const(3, Constant::Int(0))],
            Term::Return(3),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("read before initialization"), "{e}");
    }

    #[test]
    fn rejects_copy_of_owned_value() {
        let m = module(vec![block(
            vec![
                Inst::AllocOwned(0, Scalar::Number),
                Inst::Copy(1, 0),
                Inst::Drop(1),
                Inst::Const(3, Constant::Int(0)),
            ],
            Term::Return(3),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS008"), "{e}");
    }

    #[test]
    fn rejects_implicit_borrow_via_print_and_truthy() {
        let mut m = module(vec![block(
            vec![
                Inst::AllocOwned(0, Scalar::Number),
                Inst::Print(0),
                Inst::Const(3, Constant::Int(0)),
            ],
            Term::Return(3),
        )]);
        assert!(m.verify().unwrap_err().contains("MZS008"));
        m.functions[0].blocks[0].instructions[1] = Inst::Truthy(2, 0);
        assert!(m.verify().unwrap_err().contains("MZS008"));
    }

    #[test]
    fn rejects_move_onto_itself() {
        let m = module(vec![block(
            vec![
                Inst::AllocOwned(0, Scalar::Number),
                Inst::Move(0, 0),
                Inst::Const(3, Constant::Int(0)),
            ],
            Term::Return(3),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("distinct destination and source"), "{e}");
    }

    #[test]
    fn rejects_path_dependent_drop_at_join() {
        // One arm moves slot 0, the other keeps it -> the join is not Init.
        let m = module(vec![
            block(
                vec![
                    Inst::AllocOwned(0, Scalar::Number),
                    Inst::Const(2, Constant::Bool(true)),
                ],
                Term::Branch { cond: 2, yes: 1, no: 2 },
            ),
            block(vec![Inst::Move(1, 0)], Term::Jump(3)),
            block(vec![], Term::Jump(3)),
            block(vec![Inst::Drop(0), Inst::Const(3, Constant::Int(0))], Term::Return(3)),
        ]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS005"), "{e}");
    }

    #[test]
    fn rejects_move_in_self_loop() {
        // Second loop iteration moves an already-moved value; the greatest
        // fixed point must reject it.
        let m = module(vec![
            block(
                vec![
                    Inst::AllocOwned(0, Scalar::Number),
                    Inst::Const(2, Constant::Bool(true)),
                ],
                Term::Branch { cond: 2, yes: 1, no: 2 },
            ),
            block(vec![Inst::Move(1, 0)], Term::Jump(1)),
            ret(),
        ]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS001"), "{e}");
    }

    #[test]
    fn owned_values_cannot_cross_function_boundaries() {
        // Owned parameter on a non-entry function (the entry function may not
        // take parameters at all, which fires first for entry functions).
        let mut m = module(vec![ret()]);
        m.functions.push(Function {
            name: "callee".into(),
            params: 1,
            slots: vec![Type::Owned(Scalar::Number), Type::Number],
            blocks: vec![block(
                vec![Inst::Const(1, Constant::Int(1))],
                Term::Return(1),
            )],
        });
        assert!(m.verify().unwrap_err().contains("parameters must be Number"));
        // Owned return.
        let m = module(vec![block(vec![], Term::Return(0))]);
        assert!(m.verify().unwrap_err().contains("return must be Number"));
        // Owned call argument: build a callee and call it with slot 0.
        let mut m = module(vec![ret()]);
        m.functions.push(Function {
            name: "callee".into(),
            params: 1,
            slots: vec![Type::Number, Type::Number],
            blocks: vec![block(
                vec![Inst::Binary(1, Bin::Add, 0, 0)],
                Term::Return(1),
            )],
        });
        m.functions[0].blocks[0] = block(
            vec![
                Inst::AllocOwned(0, Scalar::Number),
                Inst::Const(3, Constant::Int(0)),
                Inst::Call {
                    dst: 3,
                    function: 1,
                    args: vec![0],
                },
            ],
            Term::Return(3),
        );
        let e = m.verify().unwrap_err();
        assert!(e.contains("type/signature mismatch"), "{e}");
    }

    #[test]
    fn scalar_module_takes_fast_path() {
        // A scalar module must verify identically with the safety layer armed.
        let m = Module {
            entry: 0,
            strings: vec![],
            functions: vec![Function {
                name: "main".into(),
                params: 0,
                slots: vec![Type::Number],
                blocks: vec![block(
                    vec![Inst::Const(0, Constant::Int(42))],
                    Term::Return(0),
                )],
            }],
        };
        assert!(m.verify().is_ok());
        assert!(!m.is_memory_bearing());
    }

    #[test]
    fn elaboration_inserts_exactly_one_drop_per_leaking_exit() {
        let mut m = module(vec![
            block(
                vec![
                    Inst::AllocOwned(0, Scalar::Number),
                    Inst::Const(2, Constant::Bool(true)),
                ],
                Term::Branch { cond: 2, yes: 1, no: 2 },
            ),
            block(vec![Inst::Const(3, Constant::Int(1))], Term::Return(3)),
            block(vec![Inst::Const(3, Constant::Int(2))], Term::Return(3)),
        ]);
        // Before elaboration the function verifies (leaks are not unsafe), but
        // the owned value is never dropped on either exit.
        assert!(m.verify().is_ok());
        let inserted = elaborate_drops(&mut m.functions[0]);
        assert_eq!(inserted, 2);
        let kinds: Vec<&str> = m.functions[0].blocks[1]
            .instructions
            .iter()
            .filter_map(|i| match i {
                Inst::Drop(_) => Some("drop"),
                _ => None,
            })
            .collect();
        assert_eq!(kinds, ["drop"]);
        // The elaborated function must still verify (no double drop anywhere).
        assert!(m.verify().is_ok());
        // Elaboration is idempotent: a second pass inserts nothing.
        assert_eq!(elaborate_drops(&mut m.functions[0]), 0);
    }
}
