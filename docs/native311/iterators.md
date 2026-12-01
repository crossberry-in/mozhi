# Mozhi 3.11.0 — Iterators and ranges

Status: experimental native profile; unsupported features are explicitly labeled.

For-in, iterator protocols and range objects are unsupported in the native 3.11.0
profile. C-style for loops ARE implemented; see mz help control-flow. Iterators and ranges must not be treated as
implemented merely because the legacy C interpreter or a scaffold supports syntax.
The native parser/type checker/MIR/runtime must be extended together before these
features are documented as executable. No package download or legacy fallback.
See mz help language for the actual executable profile and mz help examples for
working programs. Scalar type inference is available; generic instantiation is not.
