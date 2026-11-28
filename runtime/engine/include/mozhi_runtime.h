/* Experimental ABI 1; not a stable public plugin/extension API. MIT license.
 * All error buffers are UTF-8, NUL terminated when non-NULL and capacity > 0.
 * All input/output buffers must be disjoint. Host owns buffers. No allocation
 * crosses ownership boundaries except the opaque handle, freed via this API.
 * Concurrent runs may share a handle; freeing requires all calls to finish.
 */
#ifndef MOZHI_RUNTIME_H
#define MOZHI_RUNTIME_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct RuntimeHandle MzRuntime;
uint32_t mz_runtime_abi_version(void);
MzRuntime *mz_runtime_new(const uint8_t *data, size_t len, char *error, size_t error_cap);
/* 0 success, 1 error, 2 output capacity insufficient; required is bytes, not NUL.
 * Run is bounded and isolated. On 2 no partial output is copied. Re-running is
 * a new execution, not a continuation. */
int32_t mz_runtime_run(const MzRuntime *, uint8_t *out, size_t cap, size_t *required,
                       char *error, size_t error_cap);
void mz_runtime_free(MzRuntime *);
#ifdef __cplusplus
}
#endif
#endif
