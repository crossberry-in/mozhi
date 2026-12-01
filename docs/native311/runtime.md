# Mozhi 3.11.0 — Runtime and quotas

Status: experimental native profile; unsupported features are explicitly labeled.

Rust runtime, bounded scalar intrinsics and isolated per-run output/error/fuel.
Default 10M basic blocks, depth 128, output 1 MiB, Engine executable quota 32 MiB.
Hard caps: 1B blocks, depth 128, output 16 MiB, code quota 256 MiB. There is no GC
or mutable heap in this profile. OS allocation failure can abort the process.
Experimental C shared API uses the same engine ABI as statically embedded CLI;
hosts must obey pointer/lifetime/disjoint-buffer and no-concurrent-free contracts.
No fs/network/process/environment access is exposed to language programs yet.
