# Mozhi 3.11.0 — MIR and verification

Status: experimental native profile; unsupported features are explicitly labeled.

MIR is typed Number/Bool/String mutable slots and explicit blocks, calls and
terminators. Forward must-initialization verifies reads across joins/loops.
Limits: 256 functions, 256 slots/function, 32 parameters, 4096 blocks and 100000
instructions/module. Types, IDs, arity and string references are checked both
before serialization and after decoding. No host addresses in serialized MIR.
Closures, heap memory, exceptions and full stdlib MIR operations are not defined.
