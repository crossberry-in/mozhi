//! MZ-Safe safety verification — the normative extension to `Module::verify()`.
//!
//! Phase 1 scope: ownership-only checks (whole-local move paths, explicit
//! `Drop`, `AllocOwned` value sources). Loans/regions arrive in Phase 2, GC
//! root invariants in Phase 4, unsafe provenance in Phase 5. Scalar-only
//! modules take a fast path and behave byte-identically to the pre-MZ-Safe
//! verifier.

pub mod diagnostics;
pub mod ownership;

pub use diagnostics::Mzs;
