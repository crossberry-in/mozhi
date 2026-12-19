//! Stable MZ-Safe diagnostic codes (`docs/MZ_SAFE.md`, section 7).
//!
//! Codes are part of the public contract: tests and tooling match on the
//! `MZS0xx` prefix, so codes are never renumbered or repurposed. Phases only
//! emit the codes they can justify; reserved codes stay reserved.

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Mzs {
    /// MZS001 — use of moved value.
    UseOfMoved,
    /// MZS002 — use of uninitialized value (including drop of never-initialized).
    UseOfUninitialized,
    /// MZS003 — conflicting mutable/shared borrow (reserved, Phase 2).
    ConflictingBorrow,
    /// MZS004 — reference outlives owner (reserved, Phase 2).
    ReferenceOutlives,
    /// MZS005 — use after drop / double drop.
    UseAfterDrop,
    /// MZS006 — unsafe operation outside unsafe block (reserved, Phase 5).
    UnsafeOutsideUnsafe,
    /// MZS007 — invalid GC root/handle (reserved, Phase 4).
    InvalidGcRoot,
    /// MZS008 — invalid ownership-domain conversion.
    InvalidDomainConversion,
    /// MZS009 — invalid FFI ownership contract (reserved, Phase 5).
    InvalidFfiContract,
    /// MZS010 — unsupported memory operation for target/backend.
    UnsupportedForBackend,
}

impl Mzs {
    pub fn code(self) -> &'static str {
        match self {
            Self::UseOfMoved => "MZS001",
            Self::UseOfUninitialized => "MZS002",
            Self::ConflictingBorrow => "MZS003",
            Self::ReferenceOutlives => "MZS004",
            Self::UseAfterDrop => "MZS005",
            Self::UnsafeOutsideUnsafe => "MZS006",
            Self::InvalidGcRoot => "MZS007",
            Self::InvalidDomainConversion => "MZS008",
            Self::InvalidFfiContract => "MZS009",
            Self::UnsupportedForBackend => "MZS010",
        }
    }

    /// Diagnostic with source location (block/instruction granularity in Phase 1).
    pub fn at(self, msg: &str, function: &str, block: usize, inst: usize) -> String {
        format!(
            "{}: {msg} (function '{function}', block {block}, instruction {inst})",
            self.code()
        )
    }

    /// Diagnostic without a location, for component-level gates (engine, MZX).
    pub fn plain(self, msg: &str) -> String {
        format!("{}: {msg}", self.code())
    }
}

#[cfg(test)]
mod tests {
    use super::Mzs;

    #[test]
    fn codes_are_stable() {
        assert_eq!(Mzs::UseOfMoved.code(), "MZS001");
        assert_eq!(Mzs::UseOfUninitialized.code(), "MZS002");
        assert_eq!(Mzs::UseAfterDrop.code(), "MZS005");
        assert_eq!(Mzs::InvalidDomainConversion.code(), "MZS008");
        assert_eq!(Mzs::UnsupportedForBackend.code(), "MZS010");
    }

    #[test]
    fn messages_carry_code_and_location() {
        let m = Mzs::UseOfMoved.at("use of moved value", "main", 1, 2);
        assert!(m.starts_with("MZS001: "));
        assert!(m.contains("function 'main'"));
    }
}
