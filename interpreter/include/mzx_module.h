/*
 * mzx_module.h — MZX library-module container + dynamic loader (internal).
 *
 * Container ("MZXL" library format, version 1) — distinct from the MZX 2.0
 * standalone program container (magic "MZX\0") produced by the Rust
 * compiler; the two formats never collide and either tool rejects the
 * other with a clear message.
 *
 * Layout (all integers little-endian):
 *   0   4  magic "MZXL"
 *   4   2  format version (1)
 *   6   2  module ABI version (1 = MZX_ABI_VERSION)
 *   8   4  header size (160)
 *   12  24 platform triple, NUL-padded ("linux-x86_64", "linux-aarch64",
 *          "darwin-x86_64", "darwin-arm64", "windows-x86_64")
 *   36  8  total file size
 *   44  8  metadata offset (== header size)
 *   52  4  metadata size (JSON, <= 64 KiB)
 *   56  8  payload offset (== metadata offset + metadata size)
 *   64  8  payload size (<= 64 MiB)
 *   72 32  payload SHA-256
 *  104 32  container SHA-256 over [0,104) ++ [136,total)
 *  136 24  reserved, must be zero
 *
 * Metadata JSON (UTF-8):
 *   {"name":"mz_http","version":"1.0.0","module":"mz_http",
 *    "exports":[{"name":"create_server","arity":1},...]}
 *
 * The payload is the platform shared library. The loader verifies the
 * container, writes the payload to a private module cache (0700/0600,
 * O_EXCL, name derived from checksum-verified metadata), checks the
 * platform library magic, dlopen()s it RTLD_NOW|RTLD_LOCAL and binds the
 * descriptor's exports into an OBJ_MODULE. Module code runs ONLY at
 * import time — install/build/verify/inspect never execute module code.
 */
#ifndef MZX_MODULE_H
#define MZX_MODULE_H

#ifdef __cplusplus
extern "C" {
#endif

#include "object.h"
#include <stddef.h>

/* Parsed container (owned buffers; call mzx_container_free). */
typedef struct MzxExportEntry {
    char* name;
    int arity;
} MzxExportEntry;

typedef struct {
    char* path;              /* absolute container path */
    unsigned fmt_version;
    unsigned abi_version;
    char platform[24];
    char* name;              /* from metadata (validated charset) */
    char* version;           /* from metadata */
    char* module;            /* import-facing module name from metadata */
    /* declared exports (from metadata; authoritative export table comes
     * from mz_module_init at load time — metadata is inspect-only) */
    MzxExportEntry* exports;
    int export_count;
    unsigned char payload_sha256[32];
    size_t payload_size;
    /* payload bytes (malloc'd copy of the embedded shared library) */
    unsigned char* payload;
} MzxContainer;

void mzx_container_free(MzxContainer* c);

/* Hex string of the container's verified payload SHA-256. */
void mzx_payload_sha256_hex(const MzxContainer* c, char out[65]);

/* Parse + verify a container file WITHOUT executing anything:
 * magic, sizes/offsets, reserved zeros, metadata validity, payload and
 * container SHA-256. Returns 0 and fills *c on success; on failure writes
 * a reason into errbuf and returns -1. */
int mzx_container_read(const char* path, MzxContainer* c,
                       char* errbuf, size_t errlen);

/* Encode a container from metadata JSON + payload bytes. Deterministic.
 * Returns malloc'd bytes or NULL with errbuf set. */
unsigned char* mzx_container_encode(const char* metadata_json,
                                    const char* platform,
                                    const unsigned char* payload,
                                    size_t payload_len,
                                    size_t* out_len,
                                    char* errbuf, size_t errlen);

/* Load (or return the cached) module object for a verified container.
 * Verifies platform/ABI, materializes the shared library in the module
 * cache, dlopen()s it, checks mz_module_init's descriptor (abi, name) and
 * binds exports as OBJ_BUILTIN members of a fresh OBJ_MODULE.
 * Returns OBJ_ERROR (never NULL) on failure. */
Object* mzx_module_load(const char* container_path);

/* 1 when the resolved entry path is an MZX library container. */
int mzx_is_container_path(const char* path);

/* Current platform triple used by the loader ("linux-x86_64", ...). */
const char* mzx_platform_id(void);

#ifdef __cplusplus
}
#endif

#endif /* MZX_MODULE_H */
