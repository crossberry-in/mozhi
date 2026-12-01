# Mozhi 3.11.0 — Security boundaries

Status: experimental native profile; unsupported features are explicitly labeled.

Source, MZX and MIR are untrusted: parsing, verification and runtime quotas are
bounded. Native JIT is NOT an OS sandbox. Isolate hostile inputs externally.
Only bounded stdout is currently exposed; quotas do not replace OS confinement.
CRC is not signing. No binary secrecy guarantee, signed provenance or complete
SBOM/security audit exists. FFI pointers require host contracts. TSan is not clean;
ASan does not instrument generated instructions. No 3.11 release readiness claim.
