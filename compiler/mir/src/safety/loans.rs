//! Phase 2 loan verification: NLL-style loans over `Ref` slots.
//!
//! Two dataflows, both deterministic and fail-closed
//! (`docs/SHF_STAGE6_AUDIT.md` section 5 is the normative contract):
//!
//! 1. **Validity** — forward greatest-fixed-point, per ref slot:
//!    `V(s)` = "a loan on `s` is born and not yet ended at this point".
//!    Joins intersect (must-analysis): a loan counts as ended unless it is
//!    valid on every path. Entry facts are all-false (no loans exist before
//!    the first borrow). `borrow_*` generates, `end_borrow` kills.
//!    A use of an invalid loan is rejected (MZS005 expired/double-end).
//!
//! 2. **Conflict relevance** — backward may-liveness over ref slots:
//!    a loan is conflict-relevant from its birth to its last use
//!    (`read_ref`) or its explicit `end_borrow`, whichever comes first —
//!    the classic NLL loan interval. Joins union (may-analysis): a loan is
//!    relevant at a join if it is relevant on any incoming path, which is
//!    the sound direction for conflict detection (an unused loan dies
//!    immediately after its borrow, so `borrow_shared(b, x); borrow_mut(m, x)`
//!    with no use of `b` in between is accepted, exactly like Rust NLL).
//!
//! Conflicts checked at each point, over the static per-slot loan registry
//! (one loan per ref slot; the typing pass rejects a second borrow into the
//! same slot before this pass runs):
//!
//! - `borrow_mut` on an owner with any relevant loan on it → MZS003
//! - `borrow_shared` on an owner with a relevant *mutable* loan → MZS003
//! - `move`/`drop`/`alloc_owned` re-init of an owner with a relevant loan
//!   on it → MZS004 (the reference would outlive its owner)
//! - `read_ref` of an invalid loan → MZS005 "use of expired borrow"
//! - `end_borrow` of an invalid loan → MZS005 "double end of borrow"
//! - `borrow_*` of a dropped/moved/uninitialized owner → MZS005/MZS001/MZS002
//!
//! Owner initialization reuses the Phase 1 ownership fact sets, so the
//! two passes always agree about the state of every `Owned` slot. The loan
//! pass runs strictly after the ownership pass; the first violation of the
//! whole pipeline wins, so diagnostics are deterministic.

use super::diagnostics::Mzs;
use crate::{Function, Inst, Type};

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
fn union(a: &mut Facts, b: &Facts) {
    for k in 0..4 {
        a[k] |= b[k];
    }
}
fn intersect(a: &mut Facts, b: &Facts) {
    for k in 0..4 {
        a[k] &= b[k];
    }
}

/// Static loan registry: one loan per ref slot (typing guarantees at most
/// one `borrow_*` writes to each ref slot; the registry records its owner
/// and mutability so conflict checks never depend on walk order).
struct Loan {
    owner: usize,
    mutable: bool,
}

fn loan_ops(f: &Function) -> Vec<Option<Loan>> {
    let mut out: Vec<Option<Loan>> = (0..f.slots.len()).map(|_| None).collect();
    for b in &f.blocks {
        for i in &b.instructions {
            if let Inst::BorrowShared(d, s, _) | Inst::BorrowMut(d, s, _) = i {
                let mutable = matches!(i, Inst::BorrowMut(..));
                out[*d as usize] = Some(Loan {
                    owner: *s as usize,
                    mutable,
                });
            }
        }
    }
    out
}

fn is_loan_slot(f: &Function) -> Vec<bool> {
    f.slots.iter().map(Type::is_ref).collect()
}

/// Verify loans of one function. `ins1`/`ins2`/`ins4` are the Phase 1
/// ownership fact sets (Init / moved-history / Dropped) for the same
/// function; they must come from `ownership::solve` on the same input.
pub(super) fn check_function(
    f: &Function,
    ins1: &[Facts],
    ins2: &[Facts],
    ins4: &[Facts],
) -> Result<(), String> {
    let refs = is_loan_slot(f);
    let has_ops = f.blocks.iter().any(|b| {
        b.instructions
            .iter()
            .any(|i| matches!(i, Inst::BorrowShared(..) | Inst::BorrowMut(..) | Inst::ReadRef(..) | Inst::EndBorrow(_)))
    });
    if !refs.iter().any(|r| *r) && !has_ops {
        return Ok(());
    }
    let n = f.blocks.len();
    let ns = f.slots.len();
    let loans = loan_ops(f);

    // ---- validity: forward GFP, entry = empty, joins intersect ------------
    let mut v_outs: Vec<Facts> = vec![[u64::MAX; 4]; n];
    let mut v_ins: Vec<Facts> = vec![[0u64; 4]; n];
    v_ins[0] = [0u64; 4];
    {
        let mut preds: Vec<Vec<usize>> = vec![Vec::new(); n];
        for (bi, b) in f.blocks.iter().enumerate() {
            for e in b.term.edges() {
                preds[e as usize].push(bi);
            }
        }
        let mut queue: Vec<usize> = (0..n).collect();
        let mut queued = vec![true; n];
        while let Some(bi) = queue.pop() {
            queued[bi] = false;
            let mut input = if bi == 0 || preds[bi].is_empty() {
                [0u64; 4]
            } else {
                let mut acc = [u64::MAX; 4];
                for p in &preds[bi] {
                    intersect(&mut acc, &v_outs[*p]);
                }
                acc
            };
            // capture the pre-transfer entry facts before the block's
            // instructions mutate `input` (Facts is Copy, so this is a value)
            let entry_facts = input;
            for i in &f.blocks[bi].instructions {
                match i {
                    Inst::BorrowShared(d, ..) | Inst::BorrowMut(d, ..) => set(&mut input, *d as usize),
                    Inst::EndBorrow(b) => clear(&mut input, *b as usize),
                    _ => {}
                }
            }
            v_ins[bi] = entry_facts;
            if v_outs[bi] != input {
                v_outs[bi] = input;
                for e in f.blocks[bi].term.edges() {
                    let e = e as usize;
                    if !queued[e] {
                        queued[e] = true;
                        queue.push(e);
                    }
                }
            }
        }
    }

    // ---- conflict relevance: backward may-liveness, joins union -----------
    let mut l_ins: Vec<Facts> = vec![[0u64; 4]; n];
    let mut l_outs: Vec<Facts> = vec![[0u64; 4]; n];
    {
        let mut succs: Vec<Vec<usize>> = vec![Vec::new(); n];
        for (bi, b) in f.blocks.iter().enumerate() {
            for e in b.term.edges() {
                succs[bi].push(e as usize);
            }
        }
        let mut queue: Vec<usize> = (0..n).collect();
        let mut queued = vec![true; n];
        while let Some(bi) = queue.pop() {
            queued[bi] = false;
            let mut out = [0u64; 4];
            for s in &succs[bi] {
                union(&mut out, &l_ins[*s]);
            }
            l_outs[bi] = out;
            // backward transfer through the block
            let mut input = out;
            for i in f.blocks[bi].instructions.iter().rev() {
                match i {
                    Inst::ReadRef(_, b) | Inst::EndBorrow(b) => set(&mut input, *b as usize),
                    Inst::BorrowShared(d, ..) | Inst::BorrowMut(d, ..) => {
                        clear(&mut input, *d as usize)
                    }
                    _ => {}
                }
            }
            if l_ins[bi] != input {
                l_ins[bi] = input;
                for p in 0..n {
                    if succs[p].contains(&bi) && !queued[p] {
                        queued[p] = true;
                        queue.push(p);
                    }
                }
            }
        }
    }

    // ---- walk with checks ---------------------------------------------------
    for bi in 0..n {
        let insts = &f.blocks[bi].instructions;
        // per-instruction relevance snapshots: snaps[k] = loans relevant
        // BEFORE instruction k; snaps[insts.len()] = after the block.
        let mut snaps: Vec<Facts> = vec![[0u64; 4]; insts.len() + 1];
        snaps[insts.len()] = l_outs[bi];
        let mut cur = l_outs[bi];
        for k in (0..insts.len()).rev() {
            match &insts[k] {
                Inst::ReadRef(_, b) | Inst::EndBorrow(b) => set(&mut cur, *b as usize),
                Inst::BorrowShared(d, ..) | Inst::BorrowMut(d, ..) => clear(&mut cur, *d as usize),
                _ => {}
            }
            snaps[k] = cur;
        }
        let mut v = v_ins[bi];
        let mut f1 = ins1[bi];
        let mut f2 = ins2[bi];
        let mut f4 = ins4[bi];
        for (ii, i) in insts.iter().enumerate() {
            let loc = |mzs: Mzs, msg: &str| mzs.at(msg, &f.name, bi, ii);
            match i {
                Inst::BorrowShared(d, s, _) | Inst::BorrowMut(d, s, _) => {
                    let (d, s) = (*d as usize, *s as usize);
                    let mutable = matches!(i, Inst::BorrowMut(..));
                    // owner initialization (Phase 1 fact sets)
                    if has(&f4, s) {
                        return Err(loc(Mzs::UseAfterDrop, "borrow of dropped value"));
                    }
                    if !has(&f1, s) {
                        if has(&f2, s) {
                            return Err(loc(Mzs::UseOfMoved, "borrow of moved value"));
                        }
                        return Err(loc(
                            Mzs::UseOfUninitialized,
                            "borrow of uninitialized value",
                        ));
                    }
                    // conflicts with loans relevant at this point
                    for t in 0..ns {
                        if !has(&snaps[ii], t) {
                            continue;
                        }
                        if let Some(l) = &loans[t] {
                            if l.owner != s {
                                continue;
                            }
                            // the new loan itself is born after this point
                            if t == d {
                                continue;
                            }
                            if mutable || l.mutable {
                                return Err(loc(
                                    Mzs::ConflictingBorrow,
                                    "conflicting mutable/shared borrow",
                                ));
                            }
                        }
                    }
                    set(&mut v, d);
                }
                Inst::ReadRef(_, b) => {
                    let b = *b as usize;
                    if !has(&v, b) {
                        return Err(loc(Mzs::UseAfterDrop, "use of expired borrow"));
                    }
                }
                Inst::EndBorrow(b) => {
                    let b = *b as usize;
                    if !has(&v, b) {
                        return Err(loc(Mzs::UseAfterDrop, "double end of borrow"));
                    }
                    clear(&mut v, b);
                }
                Inst::Move(d, s) => {
                    let s = *s as usize;
                    if live_loan_on(&snaps[ii], &loans, s) {
                        return Err(loc(Mzs::ReferenceOutlives, "reference outlives owner"));
                    }
                    // keep the ownership facts in step for later borrows
                    let d = *d as usize;
                    set(&mut f1, d);
                    set(&mut f2, d);
                    clear(&mut f4, d);
                    clear(&mut f1, s);
                    clear(&mut f4, s);
                }
                Inst::Drop(s) => {
                    let s = *s as usize;
                    if live_loan_on(&snaps[ii], &loans, s) {
                        return Err(loc(Mzs::ReferenceOutlives, "reference outlives owner"));
                    }
                    clear(&mut f1, s);
                    set(&mut f4, s);
                }
                Inst::AllocOwned(d, _) => {
                    let d = *d as usize;
                    if live_loan_on(&snaps[ii], &loans, d) {
                        return Err(loc(Mzs::ReferenceOutlives, "reference outlives owner"));
                    }
                    set(&mut f1, d);
                    set(&mut f2, d);
                    clear(&mut f4, d);
                }
                _ => {}
            }
        }
    }
    Ok(())
}

/// True when any loan relevant at this point borrows owner slot `s`.
fn live_loan_on(relevant: &Facts, loans: &[Option<Loan>], owner: usize) -> bool {
    for t in 0..loans.len() {
        if has(relevant, t) {
            if let Some(l) = &loans[t] {
                if l.owner == owner {
                    return true;
                }
            }
        }
    }
    false
}

#[cfg(test)]
mod tests {
    use crate::{Bin, Block, Constant, Module, Term};

    // slots: 0/6 Owned:Number owners; 1/5 Number; 2 Bool;
    // 3/7 Ref:Shared:Number; 4/8 Ref:Mut:Number
    fn module(blocks: Vec<Block>) -> Module {
        Module {
            entry: 0,
            strings: vec![],
            functions: vec![crate::Function {
                name: "main".into(),
                params: 0,
                slots: vec![
                    crate::Type::Owned(crate::Scalar::Number),
                    crate::Type::Number,
                    crate::Type::Bool,
                    crate::Type::Ref(crate::Scalar::Number, crate::RefKind::Shared),
                    crate::Type::Ref(crate::Scalar::Number, crate::RefKind::Mutable),
                    crate::Type::Number,
                    crate::Type::Owned(crate::Scalar::Number),
                    crate::Type::Ref(crate::Scalar::Number, crate::RefKind::Shared),
                    crate::Type::Ref(crate::Scalar::Number, crate::RefKind::Mutable),
                ],
                blocks,
            }],
        }
    }
    fn block(insts: Vec<crate::Inst>, term: Term) -> Block {
        Block { instructions: insts, term }
    }
    fn alloc_x() -> crate::Inst {
        crate::Inst::AllocOwned(0, crate::Scalar::Number)
    }
    fn ret5() -> Block {
        block(
            vec![crate::Inst::Const(5, Constant::Int(0))],
            Term::Return(5),
        )
    }

    #[test]
    fn accepts_single_shared_borrow() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::ReadRef(1, 3),
                crate::Inst::EndBorrow(3),
                crate::Inst::Const(5, Constant::Int(0)),
            ],
            Term::Return(5),
        )]);
        assert!(m.verify().is_ok());
    }

    #[test]
    fn accepts_multiple_shared_borrows() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::BorrowShared(7, 0, 1), // second shared loan
                crate::Inst::ReadRef(1, 3),
                crate::Inst::ReadRef(5, 7),
                crate::Inst::EndBorrow(3),
                crate::Inst::EndBorrow(7),
                crate::Inst::Const(1, Constant::Int(0)),
            ],
            Term::Return(1),
        )]);
        assert!(m.verify().is_ok());
    }

    #[test]
    fn accepts_mut_borrow_with_read_and_end() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowMut(4, 0, 0),
                crate::Inst::ReadRef(1, 4),
                crate::Inst::EndBorrow(4),
                crate::Inst::Const(5, Constant::Int(0)),
            ],
            Term::Return(5),
        )]);
        assert!(m.verify().is_ok());
    }

    #[test]
    fn accepts_sequential_mut_borrows() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowMut(4, 0, 0),
                crate::Inst::ReadRef(1, 4),
                crate::Inst::EndBorrow(4),
                crate::Inst::BorrowMut(8, 0, 1), // fresh slot after the end
                crate::Inst::ReadRef(5, 8),
                crate::Inst::EndBorrow(8),
                crate::Inst::Const(1, Constant::Int(0)),
            ],
            Term::Return(1),
        )]);
        assert!(m.verify().is_ok());
    }

    #[test]
    fn accepts_nll_death_after_last_use() {
        // b's loan dies at its last use (read_ref); the later borrow_mut on
        // the same owner does not conflict — the NLL acceptance.
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::ReadRef(1, 3),
                crate::Inst::BorrowMut(4, 0, 1),
                crate::Inst::ReadRef(5, 4),
                crate::Inst::EndBorrow(4),
                crate::Inst::Const(1, Constant::Int(0)),
            ],
            Term::Return(1),
        )]);
        assert!(m.verify().is_ok());
    }

    #[test]
    fn rejects_conflicting_mut_over_live_shared() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::ReadRef(1, 3),
                crate::Inst::BorrowMut(4, 0, 1),
                crate::Inst::ReadRef(5, 3), // b used again AFTER the mut borrow
                crate::Inst::EndBorrow(4),
                crate::Inst::EndBorrow(3),
                crate::Inst::Const(1, Constant::Int(0)),
            ],
            Term::Return(1),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS003"), "{e}");
        assert!(e.contains("conflicting mutable/shared borrow"), "{e}");
        assert!(e.contains("block 0, instruction 3"), "{e}");
    }

    #[test]
    fn rejects_two_conflicting_mut_borrows() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowMut(4, 0, 0),
                crate::Inst::ReadRef(1, 4),
                crate::Inst::BorrowMut(8, 0, 1), // m2 over a live m
                crate::Inst::EndBorrow(8),
                crate::Inst::EndBorrow(4),
                crate::Inst::Const(5, Constant::Int(0)),
            ],
            Term::Return(5),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS003"), "{e}");
    }

    #[test]
    fn rejects_move_while_borrowed() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::ReadRef(1, 3),
                crate::Inst::Move(6, 0), // owner moved while b live
                crate::Inst::EndBorrow(3),
                crate::Inst::Const(1, Constant::Int(0)),
            ],
            Term::Return(1),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS004"), "{e}");
        assert!(e.contains("reference outlives owner"), "{e}");
    }

    #[test]
    fn rejects_drop_while_borrowed() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::Drop(0), // owner dropped, b used later
                crate::Inst::ReadRef(1, 3),
                crate::Inst::EndBorrow(3),
                crate::Inst::Const(5, Constant::Int(0)),
            ],
            Term::Return(5),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS004"), "{e}");
        assert!(e.contains("reference outlives owner"), "{e}");
    }

    #[test]
    fn rejects_use_of_expired_borrow() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::EndBorrow(3),
                crate::Inst::ReadRef(1, 3), // after the explicit end
                crate::Inst::Const(5, Constant::Int(0)),
            ],
            Term::Return(5),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS005"), "{e}");
        assert!(e.contains("use of expired borrow"), "{e}");
    }

    #[test]
    fn rejects_double_end_of_borrow() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::EndBorrow(3),
                crate::Inst::EndBorrow(3),
                crate::Inst::Const(1, Constant::Int(0)),
            ],
            Term::Return(1),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS005"), "{e}");
        assert!(e.contains("double end of borrow"), "{e}");
    }

    #[test]
    fn rejects_borrow_of_uninitialized_owner() {
        let m = module(vec![block(
            vec![
                crate::Inst::BorrowShared(3, 0, 0), // slot 0 never allocated
                crate::Inst::Const(1, Constant::Int(0)),
            ],
            Term::Return(1),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS002"), "{e}");
        assert!(e.contains("borrow of uninitialized value"), "{e}");
    }

    #[test]
    fn rejects_borrow_of_dropped_owner() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::Drop(0),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::Const(1, Constant::Int(0)),
            ],
            Term::Return(1),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS005"), "{e}");
        assert!(e.contains("borrow of dropped value"), "{e}");
    }

    #[test]
    fn rejects_borrow_of_moved_owner() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::Move(6, 0),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::Const(1, Constant::Int(0)),
            ],
            Term::Return(1),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS001"), "{e}");
        assert!(e.contains("borrow of moved value"), "{e}");
    }

    #[test]
    fn rejects_return_of_reference() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::EndBorrow(3),
            ],
            Term::Return(3),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS004"), "{e}");
        assert!(e.contains("reference escapes the function via return"), "{e}");
    }

    #[test]
    fn rejects_copy_of_reference() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::Copy(7, 3), // Ref -> Ref copy
            ],
            Term::Return(1),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS003"), "{e}");
        assert!(e.contains("copy of a reference is not allowed"), "{e}");
    }

    #[test]
    fn rejects_reborrow_into_same_slot() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::EndBorrow(3),
                crate::Inst::BorrowShared(3, 0, 1), // second borrow into slot 3
                crate::Inst::Const(1, Constant::Int(0)),
            ],
            Term::Return(1),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS003"), "{e}");
        assert!(e.contains("at most one borrow"), "{e}");
    }

    #[test]
    fn rejects_region_out_of_range() {
        let m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, crate::MAX_REGIONS as u32),
                crate::Inst::Const(1, Constant::Int(0)),
            ],
            Term::Return(1),
        )]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MIR001"), "{e}");
        assert!(e.contains("region id out of range"), "{e}");
    }

    #[test]
    fn accepts_join_where_loan_ended_on_both_paths() {
        let m = module(vec![
            block(
                vec![alloc_x(), crate::Inst::BorrowShared(3, 0, 0),
                     crate::Inst::Const(2, Constant::Bool(true))],
                Term::Branch { cond: 2, yes: 1, no: 2 },
            ),
            block(
                vec![crate::Inst::ReadRef(1, 3), crate::Inst::EndBorrow(3)],
                Term::Jump(3),
            ),
            block(vec![crate::Inst::EndBorrow(3)], Term::Jump(3)),
            block(
                vec![
                    crate::Inst::BorrowMut(4, 0, 1), // no live loans at the join
                    crate::Inst::ReadRef(5, 4),
                    crate::Inst::EndBorrow(4),
                    crate::Inst::Const(1, Constant::Int(0)),
                ],
                Term::Return(1),
            ),
        ]);
        assert!(m.verify().is_ok());
    }

    #[test]
    fn rejects_join_where_loan_stays_live_on_one_path() {
        let m = module(vec![
            block(
                vec![alloc_x(), crate::Inst::BorrowShared(3, 0, 0),
                     crate::Inst::Const(2, Constant::Bool(true))],
                Term::Branch { cond: 2, yes: 1, no: 2 },
            ),
            block(vec![], Term::Jump(3)),                       // loan stays live
            block(vec![crate::Inst::EndBorrow(3)], Term::Jump(3)),
            block(
                vec![
                    crate::Inst::BorrowMut(4, 0, 1), // conflicts after the join
                    crate::Inst::ReadRef(1, 3),
                    crate::Inst::EndBorrow(4),
                    crate::Inst::EndBorrow(3),
                    crate::Inst::Const(5, Constant::Int(0)),
                ],
                Term::Return(5),
            ),
        ]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS003"), "{e}");
    }

    #[test]
    fn accepts_loan_alive_across_call() {
        let mut m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::Const(1, Constant::Int(0)),
                crate::Inst::Const(5, Constant::Int(0)),
                crate::Inst::Call { dst: 5, function: 1, args: vec![1] },
                crate::Inst::ReadRef(1, 3),
                crate::Inst::EndBorrow(3),
                crate::Inst::Const(5, Constant::Int(0)),
            ],
            Term::Return(5),
        )]);
        m.functions.push(crate::Function {
            name: "callee".into(),
            params: 1,
            slots: vec![crate::Type::Number, crate::Type::Number],
            blocks: vec![block(
                vec![crate::Inst::Binary(1, Bin::Add, 0, 0)],
                Term::Return(1),
            )],
        });
        assert!(m.verify().is_ok());
    }

    #[test]
    fn rejects_call_argument_reference() {
        let mut m = module(vec![ret5()]);
        m.functions.push(crate::Function {
            name: "callee".into(),
            params: 1,
            slots: vec![crate::Type::Number, crate::Type::Number],
            blocks: vec![block(
                vec![crate::Inst::Binary(1, Bin::Add, 0, 0)],
                Term::Return(1),
            )],
        });
        m.functions[0].blocks[0] = block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::Call { dst: 5, function: 1, args: vec![3] },
                crate::Inst::EndBorrow(3),
                crate::Inst::Const(5, Constant::Int(0)),
            ],
            Term::Return(5),
        );
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS004"), "{e}");
        assert!(e.contains("reference escapes into a call argument"), "{e}");
    }

    #[test]
    fn elaborate_drops_then_loans_still_verify() {
        let mut m = module(vec![block(
            vec![
                alloc_x(),
                crate::Inst::BorrowShared(3, 0, 0),
                crate::Inst::ReadRef(1, 3),
                crate::Inst::EndBorrow(3),
                crate::Inst::Const(5, Constant::Int(0)),
            ],
            Term::Return(5),
        )]);
        assert!(m.verify().is_ok());
        let inserted = super::super::ownership::elaborate_drops(&mut m.functions[0]);
        assert_eq!(inserted, 1);
        assert!(m.verify().is_ok(), "elaborated module must still verify");
    }

    #[test]
    fn ref_module_is_memory_bearing() {
        let m = module(vec![block(
            vec![alloc_x(), crate::Inst::BorrowShared(3, 0, 0),
                 crate::Inst::EndBorrow(3),
                 crate::Inst::Const(5, Constant::Int(0))],
            Term::Return(5),
        )]);
        assert!(m.verify().is_ok());
        assert!(m.is_memory_bearing());
    }

    // ---- stage 7: loop-precision shapes (frozen corpus s35-s41) ------------

    #[test]
    fn accepts_reborrow_per_iteration_in_loop() {
        // fresh loan per iteration: the borrow re-establishes validity
        // before the use on every path (s35)
        let m = module(vec![
            block(vec![alloc_x()], Term::Jump(1)),
            block(
                vec![crate::Inst::Const(2, Constant::Bool(false))],
                Term::Branch { cond: 2, yes: 2, no: 3 },
            ),
            block(
                vec![
                    crate::Inst::BorrowMut(4, 0, 0),
                    crate::Inst::ReadRef(1, 4),
                    crate::Inst::EndBorrow(4),
                ],
                Term::Jump(1),
            ),
            ret5(),
        ]);
        assert!(m.verify().is_ok());
    }

    #[test]
    fn accepts_loop_carried_loan_ended_after_exit() {
        // loan born before the loop, used in the body, ended after exit (s36)
        let m = module(vec![
            block(
                vec![alloc_x(), crate::Inst::BorrowShared(3, 0, 0)],
                Term::Jump(1),
            ),
            block(
                vec![crate::Inst::Const(2, Constant::Bool(false))],
                Term::Branch { cond: 2, yes: 2, no: 3 },
            ),
            block(vec![crate::Inst::ReadRef(1, 3)], Term::Jump(1)),
            block(
                vec![crate::Inst::EndBorrow(3), crate::Inst::Const(5, Constant::Int(0))],
                Term::Return(5),
            ),
        ]);
        assert!(m.verify().is_ok());
    }

    #[test]
    fn accepts_nested_loops_inner_reborrow_outer_carried() {
        // inner loop re-borrows slot 4 each iteration; the outer loop
        // carries loan 3 across the whole nest (s37)
        let m = module(vec![
            block(
                vec![
                    alloc_x(),
                    crate::Inst::AllocOwned(6, crate::Scalar::Number),
                    crate::Inst::BorrowShared(3, 0, 0),
                ],
                Term::Jump(1),
            ),
            block(
                vec![crate::Inst::Const(2, Constant::Bool(false))],
                Term::Branch { cond: 2, yes: 2, no: 6 },
            ),
            block(
                vec![crate::Inst::Const(2, Constant::Bool(false))],
                Term::Branch { cond: 2, yes: 3, no: 5 },
            ),
            block(
                vec![
                    crate::Inst::BorrowMut(4, 6, 1),
                    crate::Inst::ReadRef(1, 4),
                    crate::Inst::EndBorrow(4),
                ],
                Term::Jump(4),
            ),
            block(vec![crate::Inst::ReadRef(1, 3)], Term::Jump(1)),
            block(vec![crate::Inst::Const(1, Constant::Int(0))], Term::Jump(1)),
            block(
                vec![crate::Inst::EndBorrow(3), crate::Inst::Const(5, Constant::Int(0))],
                Term::Return(5),
            ),
        ]);
        assert!(m.verify().is_ok());
    }

    #[test]
    fn accepts_multi_exit_loop_uses_before_both_exits() {
        // loan used before both exits, ended only after (s38)
        let m = module(vec![
            block(
                vec![alloc_x(), crate::Inst::BorrowShared(3, 0, 0)],
                Term::Jump(1),
            ),
            block(
                vec![crate::Inst::Const(2, Constant::Bool(false))],
                Term::Branch { cond: 2, yes: 2, no: 3 },
            ),
            block(
                vec![crate::Inst::ReadRef(1, 3), crate::Inst::Const(5, Constant::Int(0))],
                Term::Return(5),
            ),
            block(
                vec![
                    crate::Inst::ReadRef(1, 3),
                    crate::Inst::EndBorrow(3),
                    crate::Inst::Const(5, Constant::Int(0)),
                ],
                Term::Return(5),
            ),
        ]);
        assert!(m.verify().is_ok());
    }

    #[test]
    fn rejects_end_on_one_backedge_use_in_body() {
        // the loan is ended on one back-edge path, so the body use is
        // expired from the second iteration on (s39, fail-closed)
        let m = module(vec![
            block(
                vec![alloc_x(), crate::Inst::BorrowShared(3, 0, 0)],
                Term::Jump(1),
            ),
            block(
                vec![crate::Inst::Const(2, Constant::Bool(false))],
                Term::Branch { cond: 2, yes: 2, no: 3 },
            ),
            block(vec![crate::Inst::ReadRef(1, 3)], Term::Jump(1)),
            block(vec![crate::Inst::EndBorrow(3)], Term::Jump(1)),
        ]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS005"), "{e}");
    }

    #[test]
    fn rejects_end_in_loop_use_after_loop() {
        // the loan ends inside the loop; a use after the loop is expired
        // (s40, fail-closed)
        let m = module(vec![
            block(
                vec![alloc_x(), crate::Inst::BorrowShared(3, 0, 0)],
                Term::Jump(1),
            ),
            block(
                vec![crate::Inst::Const(2, Constant::Bool(false))],
                Term::Branch { cond: 2, yes: 2, no: 3 },
            ),
            block(vec![crate::Inst::EndBorrow(3)], Term::Jump(1)),
            block(
                vec![crate::Inst::ReadRef(1, 3), crate::Inst::Const(5, Constant::Int(0))],
                Term::Return(5),
            ),
        ]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS005"), "{e}");
    }

    #[test]
    fn rejects_mut_borrow_at_loop_merge_while_loan_used_on_other_path() {
        // the shared loan is used on one in-loop path and the mutable
        // borrow sits at the join (s41)
        let m = module(vec![
            block(
                vec![alloc_x(), crate::Inst::BorrowShared(3, 0, 0)],
                Term::Jump(1),
            ),
            block(
                vec![crate::Inst::Const(2, Constant::Bool(false))],
                Term::Branch { cond: 2, yes: 2, no: 3 },
            ),
            block(vec![crate::Inst::ReadRef(1, 3)], Term::Jump(4)),
            block(vec![crate::Inst::Const(1, Constant::Int(0))], Term::Jump(4)),
            block(
                vec![
                    crate::Inst::BorrowMut(4, 0, 1),
                    crate::Inst::EndBorrow(3),
                    crate::Inst::Const(5, Constant::Int(0)),
                ],
                Term::Return(5),
            ),
        ]);
        let e = m.verify().unwrap_err();
        assert!(e.contains("MZS003"), "{e}");
        assert!(e.contains("conflicting mutable/shared borrow"), "{e}");
    }

    #[test]
    fn scalar_module_takes_loan_fast_path() {
        let m = Module {
            entry: 0,
            strings: vec![],
            functions: vec![crate::Function {
                name: "main".into(),
                params: 0,
                slots: vec![crate::Type::Number],
                blocks: vec![block(
                    vec![crate::Inst::Const(0, Constant::Int(42))],
                    Term::Return(0),
                )],
            }],
        };
        assert!(m.verify().is_ok());
        assert!(!m.is_memory_bearing());
    }
}
