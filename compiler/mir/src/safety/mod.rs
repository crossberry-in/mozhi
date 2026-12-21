//! MZ-Safe safety verification — the normative extension to `Module::verify()`.
//!
//! Pipeline per function (fixed order, never reordered):
//!   1. Phase 1 ownership checks — whole-local move paths, explicit `Drop`,
//!      `AllocOwned` value sources (`ownership.rs`).
//!   2. Phase 2 loan checks — NLL-style loan liveness, shared/mutable
//!      conflicts, expiration, owner-destruction-while-borrowed, using the
//!      ownership fact sets for owner initialization (`loans.rs`).
//!
//! Loans/regions arrived in Phase 2 (`docs/SHF_STAGE6_AUDIT.md`); GC root
//! invariants arrive in Phase 4, unsafe provenance in Phase 5. Scalar-only
//! functions take a fast path and behave byte-identically to the
//! pre-MZ-Safe verifier.

pub mod diagnostics;
pub mod loans;
pub mod ownership;

pub use diagnostics::Mzs;

use crate::{Function, Inst, Type};

/// Run the full MZ-Safe pipeline over one function: ownership first, then
/// loans (which reuse the ownership fact sets). The first violation wins,
/// mirroring Rust `Result` semantics so diagnostics are deterministic.
pub fn check_function(f: &Function) -> Result<(), String> {
    let tracked = ownership::tracked_slots(f);
    let any_tracked = tracked.iter().any(|t| *t);
    let any_ref = f.slots.iter().any(Type::is_ref);
    let any_mem = f
        .blocks
        .iter()
        .any(|b| b.instructions.iter().any(Inst::is_memory_inst));
    if !any_tracked && !any_ref && !any_mem {
        return Ok(());
    }
    let (ins1, ins2, ins4) = ownership::solve(f, &tracked);
    ownership::walk_with_checks(f, &tracked, &ins1, &ins2, &ins4)?;
    loans::check_function(f, &ins1, &ins2, &ins4)
}
