/*
 * mozhi.h — C host API for the Mozhi native runtime.
 *
 * This header mirrors the ABI exported by the engine shared library
 * (cargo build -p mozhi-engine --release  ->  libmozhi_engine.so, engine ABI 1).
 * Every symbol documented here is implemented in runtime/engine/src/ffi.rs and
 * exercised by bindings/tests/run-integration.sh.
 *
 * Execution model (3.12.0 native scalar toolchain):
 *   - A runtime is created from a verified MZX package produced by the CLI:
 *         mz build app.mz --format mzx --mode portable -o app.mzx
 *   - mz_runtime_run() executes the package entrypoint and captures everything
 *     the program wrote to stdout. Results are delivered as bytes.
 *   - The entrypoint does not return a scalar value in 3.12.0 (top-level
 *     scripts are wrapped in a synthetic __entry function); stdout is the
 *     supported result channel.
 *   - Module imports and host-registered native functions are not part of the
 *     3.12.0 native toolchain. Do not call mz_runtime_new on source files.
 *
 * Ownership and safety contract:
 *   - mz_runtime_new returns an owned handle; free it exactly once with
 *     mz_runtime_free. Do not use a handle after freeing it.
 *   - Concurrent mz_runtime_run calls on the SAME handle are permitted; free
 *     requires that no other thread is using the handle.
 *   - The library never keeps pointers into caller buffers after a call
 *     returns. `error` and `out` are write-only from the host's point of view.
 *   - error/cap follow the C NUL-terminated string convention; an empty
 *     message means "no error". Passing error=NULL, cap=0 is allowed.
 */
#ifndef MOZHI_H
#define MOZHI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque runtime handle. One handle wraps one loaded MZX package. */
typedef struct mz_runtime mz_runtime;

/* Returns the runtime ABI this library implements (1 in 3.12.0).
 * Hosts should compare it with the ABI reported by `mz inspect app.mzx`
 * ("runtime ABI 1") before loading a package. */
uint32_t mz_runtime_abi_version(void);

/*
 * Decode a MZX package and prepare it for execution.
 *
 *   data/len  readable bytes of a MZX package (or bare MIR 1.0 artifact),
 *             at most 1 GiB (engine input budget since 3.16.1; was 16 MiB).
 *   error     optional buffer receiving a NUL-terminated diagnostic
 *             (examples: "MZX001: unsupported header/version/ABI/features",
 *             "ABI001: invalid input pointer/size").
 *   cap       writable size of error (0 allowed when error is NULL).
 *
 * Returns an owned handle, or NULL on failure. On failure no state is kept.
 */
mz_runtime *mz_runtime_new(const uint8_t *data, size_t len,
                           char *error, size_t cap);

/*
 * Execute the package entrypoint with the engine's default limits
 * (fuel 10,000,000, call depth 128, stdout budget 1 MiB).
 *
 *   out/cap   buffer receiving the program's stdout bytes. May be NULL with
 *             cap 0 to discard output.
 *   required  optional; receives the total stdout size actually produced.
 *             When the buffer was too small the call returns 2 and required
 *             holds the size to allocate; no partial copy is performed and
 *             the execution has already happened. Running again executes the
 *             program again (fresh, independent execution).
 *   error     optional diagnostic buffer (see mz_runtime_new).
 *   error_cap writable size of error.
 *
 * Returns 0 success, 1 runtime/decode error (diagnostic in error),
 *         2 output buffer too small (required reports the needed size).
 */
int mz_runtime_run(const mz_runtime *rt, uint8_t *out, size_t cap,
                   size_t *required, char *error, size_t error_cap);

/* Destroy a runtime created by mz_runtime_new. NULL is ignored.
 * The handle must not be used after this call. */
void mz_runtime_free(mz_runtime *rt);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* MOZHI_H */
