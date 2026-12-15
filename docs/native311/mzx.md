# Mozhi 3.11.0 — MZX 1.0 / runtime ABI 1

Status: experimental native profile; unsupported features are explicitly labeled.

MZX stores typed MIR, symbols and literal data, not original source or JavaScript.
The draft file format 1.0 remains independent of compiler version 3.11.0 and ABI 1.
Little-endian bounded header/directory/payload (file budget 1 GiB since 3.16.1,
was 16 MiB; all length fields are u32), strict reserved
fields and feature checks. Truncated, incompatible or invalid MIR fails closed.
CRC32 detects corruption; it is NOT authentication, encryption or a signature.
mz verify and inspect never execute the program. MZX is not an OS binary.
Native caches are per Engine only, no persistent machine-code cache.
