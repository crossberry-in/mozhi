/*
 * mzx_module.cpp — MZX library-module container + dynamic loader.
 *
 * Implements the "MZXL" library container (see include/mzx_module.h) and
 * the dynamic binding of compiled modules into the Mozhi runtime:
 *
 *   mzx_container_read   parse + integrity-verify (no execution)
 *   mzx_container_encode deterministic container writer (pkg build)
 *   mzx_module_load      cache-materialize + dlopen + bind OBJ_MODULE
 *
 * Trust boundaries:
 *   - install/build/verify/inspect never run module code;
 *   - module code runs only at `import`, after the container passed
 *     checksum, platform and ABI validation;
 *   - the runtime never frees module memory and modules never free
 *     runtime memory (separate allocators, explicit mz_value_free).
 */
#define _POSIX_C_SOURCE 200809L
#include "mzx_module.h"
#include "mzx_abi.h"
#include "mz_modules.h"
#include "interpreter.h"
#include "environment.h"

extern "C" {
#include "sha.h"
}

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <new>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <string>
#include <unordered_map>
#include <vector>

/* ------------------------------------------------------------------ */
/* limits                                                              */
/* ------------------------------------------------------------------ */

#define MZX_HEADER_SIZE 160
#define MZX_MAX_TOTAL   (64ull * 1024 * 1024)   /* container size cap  */
#define MZX_MAX_META    (64u * 1024)            /* metadata JSON cap   */
#define MZX_MAX_STR     (32ull * 1024 * 1024)   /* string value cap    */
#define MZX_MAX_DEPTH   64
#define MZX_MAX_NODES   1000000
#define MZX_MAX_EXPORTS 128
#define MZX_SLOTS       256                     /* global export slots */
#define MZX_MAX_ARITY   64

/* ------------------------------------------------------------------ */
/* sha256 (vendored RFC 6234)                                          */
/* ------------------------------------------------------------------ */

static void mz_sha256_parts(const unsigned char* d1, size_t n1,
                            const unsigned char* d2, size_t n2,
                            const unsigned char* d3, size_t n3,
                            unsigned char out[32]) {
    SHA256Context ctx;
    SHA256Reset(&ctx);
    if (n1) SHA256Input(&ctx, d1, (unsigned int)n1);
    if (n2) SHA256Input(&ctx, d2, (unsigned int)n2);
    if (n3) SHA256Input(&ctx, d3, (unsigned int)n3);
    uint8_t digest[SHA256HashSize];
    SHA256Result(&ctx, digest);
    memcpy(out, digest, 32);
}

static void sha256_hex(const unsigned char in[32], char out[65]) {
    static const char* hx = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hx[in[i] >> 4];
        out[i * 2 + 1] = hx[in[i] & 15];
    }
    out[64] = 0;
}

/* ------------------------------------------------------------------ */
/* platform id                                                         */
/* ------------------------------------------------------------------ */

/* ASCII case-insensitive equality — portable replacement for
 * strcasecmp, which is not declared on all release targets (macOS
 * strict headers / Windows) and broke cross-compilation in CI. */
static int mzx_case_eq(const char* a, const char* b) {
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

const char* mzx_platform_id(void) {
    static char id[24] = {0};
    if (!id[0]) {
        struct utsname u;
        const char* sys = "unknown";
        const char* mach = "unknown";
        if (uname(&u) == 0) {
            sys = u.sysname;
            mach = u.machine;
        }
        const char* sysl = "unknown";
        if (mzx_case_eq(sys, "Linux")) sysl = "linux";
        else if (mzx_case_eq(sys, "Darwin")) sysl = "darwin";
        else if (mzx_case_eq(sys, "Windows") ||
                 mzx_case_eq(sys, "MINGW64_NT") ||
                 mzx_case_eq(sys, "CYGWIN_NT")) sysl = "windows";
        const char* machl = mach;
        if (strcmp(mach, "amd64") == 0) machl = "x86_64";
        else if (strcmp(mach, "arm64") == 0) machl = "arm64";
        snprintf(id, sizeof(id), "%s-%s", sysl, machl);
    }
    return id;
}

/* ------------------------------------------------------------------ */
/* charset helpers                                                     */
/* ------------------------------------------------------------------ */

static int ident_ok(const char* s, size_t maxlen) {
    if (!s || !s[0] || strlen(s) > maxlen) return 0;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' ||
              *p == '.')) return 0;
    }
    return 1;
}

static int version_ok(const char* s, size_t maxlen) {
    if (!s || !s[0] || strlen(s) > maxlen) return 0;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' ||
              *p == '.' || *p == '+')) return 0;
    }
    return 1;
}

static void set_err(char* errbuf, size_t errlen, const char* fmt, ...) {
    if (!errbuf || !errlen) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(errbuf, errlen, fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------ */
/* metadata JSON (parsed with the in-tree JSON parser)                 */
/* ------------------------------------------------------------------ */

static char* json_map_string(Object* map, const char* key) {
    Object* v = map_get(map, key);
    if (!v || v->type != OBJ_STRING) return NULL;
    return strdup(v->as.string_val);
}

static int metadata_parse(const char* json, size_t json_len, MzxContainer* c,
                          char* errbuf, size_t errlen) {
    (void)json_len;
    Object* root = mz_json_parse(json);
    if (!root || root->type != OBJ_MAP) {
        set_err(errbuf, errlen, "metadata JSON is not an object");
        if (root) object_free(root);
        return -1;
    }
    char* name = json_map_string(root, "name");
    char* version = json_map_string(root, "version");
    char* module = json_map_string(root, "module");
    Object* exports = map_get(root, "exports");
    std::vector<std::pair<char*, int>> out;
    int rc = -1;

    if (!ident_ok(name, 128)) {
        set_err(errbuf, errlen, "metadata 'name' missing or invalid "
                                "[A-Za-z0-9_.-], max 128 chars");
        goto cleanup;
    }
    if (!version_ok(version, 64)) {
        set_err(errbuf, errlen, "metadata 'version' missing or invalid");
        goto cleanup;
    }
    if (!module || !module[0]) { free(module); module = strdup(name); }
    if (!ident_ok(module, 128)) {
        set_err(errbuf, errlen, "metadata 'module' invalid");
        goto cleanup;
    }
    if (exports && exports->type != OBJ_ARRAY) {
        set_err(errbuf, errlen, "metadata 'exports' must be an array");
        goto cleanup;
    }
    if (exports && exports->type == OBJ_ARRAY) {
        if (exports->as.array.count > MZX_MAX_EXPORTS) {
            set_err(errbuf, errlen, "metadata declares more than %d exports",
                    MZX_MAX_EXPORTS);
            goto cleanup;
        }
        for (int i = 0; i < exports->as.array.count; i++) {
            Object* e = exports->as.array.elements[i];
            char* en = NULL;
            int arity = -1;
            if (!e || e->type != OBJ_MAP) {
                set_err(errbuf, errlen, "metadata export #%d is not an object", i);
                goto cleanup;
            }
            en = json_map_string(e, "name");
            Object* ar = map_get(e, "arity");
            if (ar) {
                if (ar->type == OBJ_INT) arity = (int)ar->as.int_val;
                else if (ar->type != OBJ_NULL) {
                    set_err(errbuf, errlen, "metadata export '%s' arity invalid",
                            en ? en : "?");
                    free(en);
                    goto cleanup;
                }
            }
            if (!ident_ok(en, 128)) {
                set_err(errbuf, errlen, "metadata export #%d name invalid", i);
                free(en);
                goto cleanup;
            }
            if (arity < -1 || arity > MZX_MAX_ARITY) {
                set_err(errbuf, errlen, "metadata export '%s' arity out of range",
                        en);
                free(en);
                goto cleanup;
            }
            out.push_back({en, arity});
        }
    }

    if (!out.empty()) {
        c->exports = (MzxExportEntry*)malloc(sizeof(MzxExportEntry) * out.size());
        if (!c->exports) { set_err(errbuf, errlen, "out of memory"); goto cleanup; }
        for (size_t i = 0; i < out.size(); i++) {
            c->exports[i].name = out[i].first;
            c->exports[i].arity = out[i].second;
        }
        c->export_count = (int)out.size();
        out.clear();
    }
    c->name = name; c->version = version; c->module = module;
    name = version = module = NULL;
    rc = 0;

cleanup:
    for (auto& p : out) free(p.first);
    free(name); free(version); free(module);
    object_free(root);
    return rc;
}

/* ------------------------------------------------------------------ */
/* container read                                                      */
/* ------------------------------------------------------------------ */

static unsigned rd16(const unsigned char* b, size_t at) {
    return (unsigned)b[at] | ((unsigned)b[at + 1] << 8);
}
static unsigned rd32(const unsigned char* b, size_t at) {
    return (unsigned)b[at] | ((unsigned)b[at + 1] << 8) |
           ((unsigned)b[at + 2] << 16) | ((unsigned)b[at + 3] << 24);
}
static unsigned long long rd64(const unsigned char* b, size_t at) {
    unsigned long long v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | b[at + i];
    return v;
}

void mzx_container_free(MzxContainer* c) {
    if (!c) return;
    free(c->path);
    free(c->name);
    free(c->version);
    free(c->module);
    for (int i = 0; i < c->export_count; i++) free(c->exports[i].name);
    free(c->exports);
    free(c->payload);
    memset(c, 0, sizeof(*c));
}

void mzx_payload_sha256_hex(const MzxContainer* c, char out[65]) {
    if (!c || !out) return;
    sha256_hex(c->payload_sha256, out);
}

static int payload_matches_platform(const unsigned char* p, size_t plen,
                                    const char* platform, char* reason,
                                    size_t rlen);

int mzx_container_read(const char* path, MzxContainer* c,
                       char* errbuf, size_t errlen) {
    memset(c, 0, sizeof(*c));
    FILE* f = fopen(path, "rb");
    if (!f) {
        set_err(errbuf, errlen, "cannot open container '%s'", path);
        return -1;
    }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); set_err(errbuf, errlen, "seek failed"); return -1; }
    long fsz = ftell(f);
    if (fsz < 0 || (unsigned long long)fsz > MZX_MAX_TOTAL) {
        fclose(f);
        set_err(errbuf, errlen, "container size invalid or exceeds 64 MiB cap");
        return -1;
    }
    fseek(f, 0, SEEK_SET);
    std::vector<unsigned char> buf((size_t)fsz);
    if (fsz > 0 && fread(buf.data(), 1, (size_t)fsz, f) != (size_t)fsz) {
        fclose(f);
        set_err(errbuf, errlen, "container read failed");
        return -1;
    }
    fclose(f);
    const unsigned char* b = buf.data();
    size_t n = buf.size();

    if (n < MZX_HEADER_SIZE) {
        set_err(errbuf, errlen, "container smaller than its 160-byte header");
        return -1;
    }
    if (memcmp(b, "MZXL", 4) != 0) {
        if (memcmp(b, "MZX\0", 4) == 0) {
            set_err(errbuf, errlen, "'%s' is an MZX 2.0 program artifact "
                    "(standalone executable), not an importable MZX library "
                    "module (MZXL)", path);
        } else {
            set_err(errbuf, errlen, "bad magic: not an MZX library container");
        }
        return -1;
    }
    unsigned fmt = rd16(b, 4);
    unsigned abi = rd16(b, 6);
    if (fmt != 1) {
        set_err(errbuf, errlen, "unsupported MZX library format version %u "
                                "(this runtime supports format 1)", fmt);
        return -1;
    }
    if (abi > MZX_ABI_LATEST) {
        /* header stamp = build tool's ABI level; this runtime knows up
         * to MZX_ABI_LATEST. Old runtimes (compiled with the v1 header)
         * keep their own `abi > 1` gate and reject v2-stamped
         * containers with the same actionable message. */
        set_err(errbuf, errlen, "module ABI %u newer than runtime ABI %d — "
                                "update Mozhi to load this module", abi,
                MZX_ABI_LATEST);
        return -1;
    }
    if (rd32(b, 8) != MZX_HEADER_SIZE) {
        set_err(errbuf, errlen, "header size field invalid");
        return -1;
    }
    char platform[25];
    memcpy(platform, b + 12, 24);
    platform[24] = 0;
    for (int i = 0; i < 24; i++) {
        if (b[12 + i] == 0) break;
        if ((b[12 + i] < 0x20) || (b[12 + i] & 0x80)) {
            set_err(errbuf, errlen, "platform field invalid");
            return -1;
        }
    }
    unsigned long long total = rd64(b, 36);
    unsigned long long meta_off = rd64(b, 44);
    unsigned meta_size = rd32(b, 52);
    unsigned long long payload_off = rd64(b, 56);
    unsigned long long payload_size = rd64(b, 64);

    if (total != (unsigned long long)n) {
        set_err(errbuf, errlen, "size field mismatch (header says %llu, file is %zu)",
                total, n);
        return -1;
    }
    if (meta_off != MZX_HEADER_SIZE || meta_size == 0 || meta_size > MZX_MAX_META) {
        set_err(errbuf, errlen, "metadata offset/size invalid");
        return -1;
    }
    if (payload_off != meta_off + meta_size ||
        payload_off + payload_size != total || payload_size == 0) {
        set_err(errbuf, errlen, "payload offset/size invalid or non-canonical");
        return -1;
    }
    for (size_t i = 136; i < MZX_HEADER_SIZE; i++) {
        if (b[i] != 0) {
            set_err(errbuf, errlen, "reserved header bytes must be zero");
            return -1;
        }
    }

    /* payload digest */
    unsigned char payload_sha[32];
    mz_sha256_parts(b + payload_off, (size_t)payload_size, NULL, 0, NULL, 0,
                    payload_sha);
    if (memcmp(payload_sha, b + 72, 32) != 0) {
        set_err(errbuf, errlen, "payload SHA-256 mismatch — container is "
                                "corrupted or was tampered with (PKG012)");
        return -1;
    }
    /* container digest: everything except the checksum field [104,136) */
    unsigned char cont_sha[32];
    mz_sha256_parts(b, 104, b + 136, n - 136, NULL, 0, cont_sha);
    if (memcmp(cont_sha, b + 104, 32) != 0) {
        set_err(errbuf, errlen, "container SHA-256 mismatch (PKG012)");
        return -1;
    }

    /* self-consistency: the declared platform triple must match the
     * payload binary format and machine architecture (PKG012) */
    {
        char reason[160];
        if (!payload_matches_platform(b + payload_off, (size_t)payload_size,
                                      platform, reason, sizeof(reason))) {
            set_err(errbuf, errlen,
                    "payload/platform mismatch: %s (PKG012)", reason);
            return -1;
        }
    }

    std::vector<char> meta((size_t)meta_size + 1);
    memcpy(meta.data(), b + meta_off, (size_t)meta_size);
    meta[meta_size] = 0;

    MzxContainer parsed;
    if (metadata_parse(meta.data(), (size_t)meta_size, &parsed, errbuf, errlen) != 0) {
        return -1;
    }
    parsed.fmt_version = fmt;
    parsed.abi_version = abi;
    snprintf(parsed.platform, sizeof(parsed.platform), "%s", platform);
    parsed.payload_size = (size_t)payload_size;
    memcpy(parsed.payload_sha256, payload_sha, 32);
    parsed.payload = (unsigned char*)malloc((size_t)payload_size);
    if (!parsed.payload) {
        mzx_container_free(&parsed);
        set_err(errbuf, errlen, "out of memory");
        return -1;
    }
    memcpy(parsed.payload, b + payload_off, (size_t)payload_size);
    parsed.path = strdup(path);
    if (!parsed.path) {
        mzx_container_free(&parsed);
        set_err(errbuf, errlen, "out of memory");
        return -1;
    }
    *c = parsed;
    return 0;
}

/* ------------------------------------------------------------------ */
/* container encode (deterministic writer)                             */
/* ------------------------------------------------------------------ */

static void wr16(unsigned char* b, size_t at, unsigned v) {
    b[at] = v & 255; b[at + 1] = (v >> 8) & 255;
}
static void wr32(unsigned char* b, size_t at, unsigned long v) {
    for (int i = 0; i < 4; i++) b[at + i] = (unsigned char)((v >> (8 * i)) & 255);
}
static void wr64(unsigned char* b, size_t at, unsigned long long v) {
    for (int i = 0; i < 8; i++) b[at + i] = (unsigned char)((v >> (8 * i)) & 255);
}

unsigned char* mzx_container_encode(const char* metadata_json,
                                    const char* platform,
                                    const unsigned char* payload,
                                    size_t payload_len,
                                    size_t* out_len,
                                    char* errbuf, size_t errlen) {
    if (!metadata_json || !metadata_json[0]) {
        set_err(errbuf, errlen, "empty metadata"); return NULL;
    }
    size_t meta_len = strlen(metadata_json);
    if (meta_len > MZX_MAX_META) {
        set_err(errbuf, errlen, "metadata exceeds 64 KiB"); return NULL;
    }
    if (!platform || !platform[0] || strlen(platform) > 23) {
        set_err(errbuf, errlen, "platform id missing or too long (max 23 chars)");
        return NULL;
    }
    for (const char* p = platform; *p; p++) {
        if ((unsigned char)*p < 0x20 || (unsigned char)*p > 0x7e) {
            set_err(errbuf, errlen, "platform id must be printable ASCII");
            return NULL;
        }
    }
    if (!payload || payload_len == 0 || payload_len > MZX_MAX_TOTAL) {
        set_err(errbuf, errlen, "payload empty or exceeds size cap"); return NULL;
    }
    unsigned long long total =
        (unsigned long long)MZX_HEADER_SIZE + meta_len + payload_len;
    if (total > MZX_MAX_TOTAL) {
        set_err(errbuf, errlen, "container exceeds 64 MiB cap"); return NULL;
    }
    unsigned char* b = (unsigned char*)calloc(1, (size_t)total);
    if (!b) { set_err(errbuf, errlen, "out of memory"); return NULL; }
    memcpy(b, "MZXL", 4);
    wr16(b, 4, 1);                       /* format version */
    /* module ABI stamp: the BUILD TOOL's ABI level (informational —
     * the loader binds by the descriptor's abi, never by this field,
     * so v1 containers built by newer toolchains stay loadable). */
    wr16(b, 6, MZX_ABI_LATEST);
    wr32(b, 8, MZX_HEADER_SIZE);
    snprintf((char*)b + 12, 24, "%s", platform);
    wr64(b, 36, total);
    wr64(b, 44, MZX_HEADER_SIZE);
    wr32(b, 52, (unsigned long)meta_len);
    wr64(b, 56, (unsigned long long)(MZX_HEADER_SIZE + meta_len));
    wr64(b, 64, (unsigned long long)payload_len);
    unsigned char payload_sha[32];
    mz_sha256_parts(payload, payload_len, NULL, 0, NULL, 0, payload_sha);
    memcpy(b + 72, payload_sha, 32);
    memcpy(b + MZX_HEADER_SIZE, metadata_json, meta_len);
    memcpy(b + MZX_HEADER_SIZE + meta_len, payload, payload_len);
    unsigned char cont_sha[32];
    mz_sha256_parts(b, 104, b + 136, (size_t)total - 136, NULL, 0, cont_sha);
    memcpy(b + 104, cont_sha, 32);
    if (out_len) *out_len = (size_t)total;
    return b;
}

/* ------------------------------------------------------------------ */
/* value marshaling                                                    */
/* ------------------------------------------------------------------ */

static mz_value* host_vnew(mz_type t) {
    mz_value* v = (mz_value*)calloc(1, sizeof(mz_value));
    if (v) v->type = t;
    return v;
}

/* Host-side free for the converted ARGUMENT tree (host allocator). */
static void host_vfree(mz_value* v) {
    if (!v) return;
    switch (v->type) {
        case MZ_VALUE_ARRAY:
            for (size_t i = 0; i < v->as.a.count; i++) host_vfree(v->as.a.items[i]);
            free(v->as.a.items);
            break;
        case MZ_VALUE_MAP:
            for (size_t i = 0; i < v->as.m.count; i++) {
                free((void*)v->as.m.keys[i]);
                host_vfree(v->as.m.values[i]);
            }
            free((void*)v->as.m.keys);
            free((void*)v->as.m.values);
            break;
        default:
            break;
    }
    free(v);
}

/* Convert interpreter objects (arguments) into the ABI value tree.
 * Strings are borrowed; the tree is host-allocated. Returns NULL and
 * writes an unsupported-type reason when the value is outside the v1
 * ABI surface. */
static mz_value* obj_to_mzx(Object* o, int depth, size_t* nodes,
                            char* unsupported, size_t uslen) {
    if (!o || ++(*nodes) > MZX_MAX_NODES) {
        snprintf(unsupported, uslen, "argument tree exceeds %d node limit",
                 MZX_MAX_NODES);
        return NULL;
    }
    if (depth > MZX_MAX_DEPTH) {
        snprintf(unsupported, uslen, "argument nesting deeper than %d levels",
                 MZX_MAX_DEPTH);
        return NULL;
    }
    switch (o->type) {
        case OBJ_NULL: return host_vnew(MZ_VALUE_NULL);
        case OBJ_INT: {
            mz_value* v = host_vnew(MZ_VALUE_INT);
            if (v) v->as.i = o->as.int_val;
            return v;
        }
        case OBJ_FLOAT: {
            mz_value* v = host_vnew(MZ_VALUE_FLOAT);
            if (v) v->as.f = o->as.float_val;
            return v;
        }
        case OBJ_BOOLEAN: {
            mz_value* v = host_vnew(MZ_VALUE_BOOL);
            if (v) v->as.b = o->as.bool_val ? 1 : 0;
            return v;
        }
        case OBJ_STRING: {
            mz_value* v = host_vnew(MZ_VALUE_STRING);
            if (!v) return NULL;
            v->as.s.ptr = o->as.string_val;
            v->as.s.len = strlen(o->as.string_val);
            return v;
        }
        case OBJ_ARRAY: {
            mz_value* v = host_vnew(MZ_VALUE_ARRAY);
            if (!v) return NULL;
            v->as.a.count = (size_t)o->as.array.count;
            if (v->as.a.count) {
                v->as.a.items = (mz_value**)
                    calloc(v->as.a.count, sizeof(mz_value*));
                if (!v->as.a.items) { free(v); return NULL; }
            }
            for (int i = 0; i < o->as.array.count; i++) {
                mz_value* e = obj_to_mzx(o->as.array.elements[i], depth + 1,
                                         nodes, unsupported, uslen);
                if (!e) { host_vfree(v); return NULL; }
                v->as.a.items[i] = e;
            }
            return v;
        }
        case OBJ_MAP: {
            mz_value* v = host_vnew(MZ_VALUE_MAP);
            if (!v) return NULL;
            v->as.m.count = (size_t)o->as.map.count;
            if (v->as.m.count) {
                v->as.m.keys = (const char**)
                    calloc(v->as.m.count, sizeof(char*));
                v->as.m.values = (mz_value**)
                    calloc(v->as.m.count, sizeof(mz_value*));
                if (!v->as.m.keys || !v->as.m.values) {
                    free((void*)v->as.m.keys); free((void*)v->as.m.values);
                    free(v); return NULL;
                }
            }
            for (int i = 0; i < o->as.map.count; i++) {
                mz_value* e = obj_to_mzx(o->as.map.values[i], depth + 1,
                                         nodes, unsupported, uslen);
                if (!e) { host_vfree(v); return NULL; }
                ((char**)v->as.m.keys)[i] = strdup(o->as.map.keys[i]);
                if (!((char**)v->as.m.keys)[i]) { host_vfree(e); host_vfree(v); return NULL; }
                v->as.m.values[i] = e;
            }
            return v;
        }
        default:
            if (o->type == OBJ_FUNCTION || o->type == OBJ_BUILTIN) {
                snprintf(unsupported, uslen,
                         "callback functions must be passed as direct export "
                         "arguments, not nested inside arrays/maps");
            } else {
                snprintf(unsupported, uslen,
                         "argument type '%s' is not supported across the MZX ABI",
                         object_type_name(o->type));
            }
            return NULL;
    }
}

/* Convert a module-returned ABI value into an owned Object.
 * Returns OBJ_ERROR on invalid input (never NULL). */
static Object* mzx_to_obj(const mz_value* v, int depth, size_t* nodes,
                          const char* modname, const char* fnname) {
    char err[512];
    if (!v || ++(*nodes) > MZX_MAX_NODES) {
        snprintf(err, sizeof(err), "%s.%s: return value exceeds %d node limit",
                 modname, fnname, MZX_MAX_NODES);
        return object_error_new(err);
    }
    if (depth > MZX_MAX_DEPTH) {
        snprintf(err, sizeof(err), "%s.%s: return value nested deeper than "
                 "%d levels", modname, fnname, MZX_MAX_DEPTH);
        return object_error_new(err);
    }
    switch (v->type) {
        case MZ_VALUE_NULL: return object_null_new();
        case MZ_VALUE_INT: return object_int_new(v->as.i);
        case MZ_VALUE_FLOAT: return object_float_new(v->as.f);
        case MZ_VALUE_BOOL: return object_boolean_new(v->as.b ? 1 : 0);
        case MZ_VALUE_ERROR:
            return object_error_new(v->as.e.message ? v->as.e.message
                                                    : "module error");
        case MZ_VALUE_STRING: {
            if (!v->as.s.ptr) {
                snprintf(err, sizeof(err), "%s.%s: returned NULL string",
                         modname, fnname);
                return object_error_new(err);
            }
            size_t len = v->as.s.len;
            if (len > MZX_MAX_STR || strnlen(v->as.s.ptr, len + 1) != len ||
                v->as.s.ptr[len] != '\0' ||
                memchr(v->as.s.ptr, 0, len) != NULL) {
                snprintf(err, sizeof(err),
                         "%s.%s: returned string is not NUL-terminated or "
                         "contains an embedded NUL / exceeds the size cap",
                         modname, fnname);
                return object_error_new(err);
            }
            return object_string_new(v->as.s.ptr);
        }
        case MZ_VALUE_ARRAY: {
            Object* arr = object_array_new((int)v->as.a.count);
            for (size_t i = 0; i < v->as.a.count; i++) {
                Object* e = mzx_to_obj(v->as.a.items[i], depth + 1, nodes,
                                       modname, fnname);
                if (!e || e->type == OBJ_ERROR) {
                    if (e) object_free(e);
                    object_free(arr);
                    snprintf(err, sizeof(err), "%s.%s: array element invalid",
                             modname, fnname);
                    return object_error_new(err);
                }
                arr->as.array.elements[i] = e;
            }
            return arr;
        }
        case MZ_VALUE_MAP: {
            Object* map = object_map_new();
            for (size_t i = 0; i < v->as.m.count; i++) {
                const char* k = v->as.m.keys[i];
                if (!k || strnlen(k, 4096) >= 4096) {
                    object_free(map);
                    snprintf(err, sizeof(err),
                             "%s.%s: map key is missing or not NUL-terminated",
                             modname, fnname);
                    return object_error_new(err);
                }
                Object* e = mzx_to_obj(v->as.m.values[i], depth + 1, nodes,
                                       modname, fnname);
                if (!e || e->type == OBJ_ERROR) {
                    char kmsg[256];
                    snprintf(kmsg, sizeof(kmsg), "%s", k);
                    if (e) object_free(e);
                    object_free(map);
                    snprintf(err, sizeof(err),
                             "%s.%s: map value for key '%s' invalid",
                             modname, fnname, kmsg);
                    return object_error_new(err);
                }
                if (map_has(map, k)) {
                    object_free(e); object_free(map);
                    snprintf(err, sizeof(err),
                             "%s.%s: returned map has duplicate key '%s'",
                             modname, fnname, k);
                    return object_error_new(err);
                }
                map_set(map, k, e);
            }
            return map;
        }
        default:
            snprintf(err, sizeof(err), "%s.%s: returned unsupported value "
                     "type %d", modname, fnname, (int)v->type);
            return object_error_new(err);
    }
}

/* ------------------------------------------------------------------ */
/* export slots: distinct static thunks (no core interpreter changes)  */
/* ------------------------------------------------------------------ */

/* ABI v2 registry entries (defined in the v2 section below). */
static unsigned long long mzx_callback_register(Object* fn, const char* who);
static int host_callback_release(unsigned long long handle);

struct SlotCtx {
    const mz_export* ex;         /* export entry from the module desc  */
    mz_value* (*fn)(const mz_value*, size_t);
    void (*value_free)(mz_value*);
    const mz_module_desc* desc;
    char name[132];              /* "module.export" for error messages */
    int abi;                     /* 1 = v1 binding, 2 = v2 host API    */
    int used;
};

static SlotCtx g_slots[MZX_SLOTS];

/* Distinct static thunk per slot: the OBJ_BUILTIN fn pointer carries no
 * context, so each slot gets its own entry point that dispatches through
 * the global slot table. No interpreter-core changes required. */
static Object* mzx_slot_dispatch(unsigned slot, Object* args);

#define MZX_ENTRY(n) \
    static Object* mzx_thunk_##n(Object* args) { \
        return mzx_slot_dispatch((unsigned)n, args); \
    }
#include "mzx_thunks.inc"
#undef MZX_ENTRY

typedef Object* (*ThunkFn)(Object*);
static const ThunkFn g_thunks[MZX_SLOTS] = {
#define MZX_ENTRY(n) mzx_thunk_##n,
#include "mzx_thunks.inc"
#undef MZX_ENTRY
};

static Object* mzx_slot_dispatch(unsigned slot, Object* args) {
    SlotCtx& s = g_slots[slot];
    if (!s.used || !s.fn) {
        char msg[256];
        snprintf(msg, sizeof(msg), "MZX internal: export slot %u not bound",
                 slot);
        return object_error_new(msg);
    }
    int argc = 0;
    Object** aelems = NULL;
    if (args && args->type == OBJ_ARRAY) {
        argc = args->as.array.count;
        aelems = args->as.array.elements;
    }
    if (s.ex->arity >= 0 && argc < s.ex->arity) {
        char msg[300];
        snprintf(msg, sizeof(msg), "%s: expected at least %d argument(s), got %d",
                 s.name, s.ex->arity, argc);
        return object_error_new(msg);
    }
    size_t nodes = 0;
    char unsupported[256] = {0};
    /* convert each argument; build the ABI array root. ABI-2 bindings
     * additionally accept Mozhi functions as DIRECT arguments: they are
     * registered as host callbacks and passed as MZ_VALUE_CALLBACK
     * handles (as.i). Functions nested inside arrays/maps stay rejected. */
    mz_value* root = host_vnew(MZ_VALUE_ARRAY);
    if (!root) return object_error_new("out of memory");
    root->as.a.count = (size_t)argc;
    if (argc > 0) {
        root->as.a.items = (mz_value**)calloc((size_t)argc, sizeof(mz_value*));
        if (!root->as.a.items) { free(root); return object_error_new("out of memory"); }
    }
    for (int i = 0; i < argc; i++) {
        Object* a = aelems ? aelems[i] : NULL;
        if (s.abi >= 2 && a && (a->type == OBJ_FUNCTION || a->type == OBJ_BUILTIN)) {
            unsigned long long h = mzx_callback_register(a, s.name);
            if (!h) {
                char msg[256];
                snprintf(msg, sizeof(msg), "%s: cannot register callback", s.name);
                host_vfree(root);
                return object_error_new(msg);
            }
            mz_value* cb = host_vnew(MZ_VALUE_CALLBACK);
            if (!cb) {
                host_callback_release(h);
                host_vfree(root);
                return object_error_new("out of memory");
            }
            cb->as.i = (long long)h;
            root->as.a.items[i] = cb;
            continue;
        }
        mz_value* e = obj_to_mzx(aelems[i], 0, &nodes, unsupported,
                                 sizeof(unsupported));
        if (!e) {
            char msg[512];
            snprintf(msg, sizeof(msg), "%s: %s", s.name,
                     unsupported[0] ? unsupported : "unsupported argument");
            host_vfree(root);
            return object_error_new(msg);
        }
        root->as.a.items[i] = e;
    }
    mz_value* ret = s.fn(root, (size_t)argc);
    host_vfree(root);
    if (!ret) {
        char msg[300];
        snprintf(msg, sizeof(msg), "%s: module returned NULL", s.name);
        return object_error_new(msg);
    }
    size_t rnodes = 0;
    Object* out = mzx_to_obj(ret, 0, &rnodes, s.desc ? s.desc->name : "?",
                             s.ex->name ? s.ex->name : "?");
    s.value_free(ret);
    return out;
}

/* ------------------------------------------------------------------ */
/* loaded-module registry                                              */
/* ------------------------------------------------------------------ */

struct LoadedModule {
    void* handle;
    const mz_module_desc* desc;
    void (*value_free)(mz_value*);
    void (*shutdown)(void);
    unsigned first_slot;
    int export_count;
    int abi;                  /* bound ABI: 1 (v1) or 2 (v2 host API)  */
    unsigned capabilities;    /* mz_module_capabilities() when present  */
    char path[1024];
};

static std::unordered_map<std::string, LoadedModule*> g_loaded;
static bool g_exit_registered = false;

/* ABI v2 sweep (defined in the v2 section below). */
static void mzx_callbacks_sweep(void);

static void mzx_atexit_shutdown(void) {
    for (auto& kv : g_loaded) {
        LoadedModule* m = kv.second;
        if (m->shutdown) m->shutdown();
    }
    /* sweep callbacks the modules never released (after shutdown so
     * modules still see their handles while shutting down) */
    mzx_callbacks_sweep();
    for (auto& kv : g_loaded) {
        LoadedModule* m = kv.second;
        if (m->handle) dlclose(m->handle);
        delete m;
    }
    g_loaded.clear();
}

/* ------------------------------------------------------------------ */
/* ABI v2: host API, callback registry, request scopes                 */
/* ------------------------------------------------------------------ */

/* Registry of Mozhi functions handed to ABI-2 module exports. Entries
 * are created when the export thunk converts a function argument
 * (MZ_VALUE_CALLBACK) and released explicitly via
 * host->callback_release or swept at process exit. Function objects are
 * registry-owned clones; the stored reference stays valid across calls
 * (interpreter_call_function clones shallowly again per call). */
struct CbEntry {
    Object* fn;                 /* cloned function, registry-owned      */
    unsigned long long id;
    char owner[160];            /* "module.export" that received it     */
    int in_flight;              /* invocations currently running        */
    int released;               /* release deferred while in_flight > 0 */
};

static pthread_mutex_t g_cb_mutex = PTHREAD_MUTEX_INITIALIZER;
static std::unordered_map<unsigned long long, CbEntry*> g_callbacks;
static unsigned long long g_cb_next_id = 1;

/* Active request scopes (stack; ids are monotonic and never reused). */
struct RequestScope {
    unsigned long long id;
    char source[128];
};
static pthread_mutex_t g_req_mutex = PTHREAD_MUTEX_INITIALIZER;
static std::vector<RequestScope> g_requests;
static unsigned long long g_req_next_id = 1;

/* Register an interpreter-side function for an ABI-2 module export.
 * Called on the interpreter thread inside the export thunk. Returns 0
 * on failure (registry allocation). */
static unsigned long long mzx_callback_register(Object* fn, const char* who) {
    Object* clone = object_clone(fn);
    if (!clone) return 0;
    CbEntry* e = new (std::nothrow) CbEntry();
    if (!e) { object_free(clone); return 0; }
    e->fn = clone;
    pthread_mutex_lock(&g_cb_mutex);
    unsigned long long id = g_cb_next_id++;
    e->id = id;
    snprintf(e->owner, sizeof(e->owner), "%s", who ? who : "?");
    g_callbacks[id] = e;
    pthread_mutex_unlock(&g_cb_mutex);
    return id;
}

/* Sweep every remaining entry (process exit; interpreter thread). */
static void mzx_callbacks_sweep(void) {
    pthread_mutex_lock(&g_cb_mutex);
    for (auto& kv : g_callbacks) {
        CbEntry* e = kv.second;
        if (e->fn) object_free(e->fn);
        delete e;
    }
    g_callbacks.clear();
    pthread_mutex_unlock(&g_cb_mutex);
}

/* ---------------- host-allocated value helpers ---------------- */
/* Everything built here is owned by the HOST and must be released with
 * host->value_free (host_vfree_owned below): string buffers are copied
 * into host memory so a module with its own allocator (e.g. Rust) can
 * never free host memory and vice versa. */

static mz_value* host_value_new(mz_type type) {
    if (type != MZ_VALUE_NULL && type != MZ_VALUE_INT && type != MZ_VALUE_FLOAT &&
        type != MZ_VALUE_STRING && type != MZ_VALUE_BOOL &&
        type != MZ_VALUE_ARRAY && type != MZ_VALUE_MAP &&
        type != MZ_VALUE_ERROR) {
        return NULL;    /* CALLBACK handles are host-issued only */
    }
    return host_vnew(type);
}

static mz_value* host_value_int_new(long long v) {
    mz_value* r = host_vnew(MZ_VALUE_INT);
    if (r) r->as.i = v;
    return r;
}

static mz_value* host_value_float_new(double v) {
    mz_value* r = host_vnew(MZ_VALUE_FLOAT);
    if (r) r->as.f = v;
    return r;
}

static mz_value* host_value_string_len_new(const char* s, size_t len) {
    if (!s) return NULL;
    if (len > MZX_MAX_STR || memchr(s, 0, len) != NULL) return NULL;
    mz_value* r = host_vnew(MZ_VALUE_STRING);
    if (!r) return NULL;
    char* buf = (char*)malloc(len + 1);
    if (!buf) { free(r); return NULL; }
    memcpy(buf, s, len);
    buf[len] = 0;
    r->as.s.ptr = buf;
    r->as.s.len = len;
    return r;
}

static mz_value* host_value_string_new(const char* s) {
    return s ? host_value_string_len_new(s, strlen(s)) : NULL;
}

static mz_value* host_value_bool_new(int v) {
    mz_value* r = host_vnew(MZ_VALUE_BOOL);
    if (r) r->as.b = v ? 1 : 0;
    return r;
}

static mz_value* host_value_error_new(const char* message) {
    if (!message) return NULL;
    mz_value* r = host_vnew(MZ_VALUE_ERROR);
    if (!r) return NULL;
    size_t n = strlen(message);
    char* buf = (char*)malloc(n + 1);
    if (!buf) { free(r); return NULL; }
    memcpy(buf, message, n + 1);
    r->as.e.message = buf;
    return r;
}

static mz_value* host_value_array_new(size_t reserved) {
    /* mz_value has no capacity field: `reserved` only bounds the first
     * push allocation; pushes grow the item array by one slot each. */
    if (reserved > MZX_MAX_NODES) return NULL;
    return host_vnew(MZ_VALUE_ARRAY);
}

/* Push: takes ownership of item. Grows the item array by one slot
 * (mz_value carries no capacity field; export-sized arrays are small). */
static int host_value_array_push(mz_value* arr, mz_value* item) {
    if (!arr || arr->type != MZ_VALUE_ARRAY || !item) return 0;
    size_t n = arr->as.a.count;
    if (n >= MZX_MAX_NODES) return 0;
    mz_value** grown = (mz_value**)realloc(arr->as.a.items,
                                           (n + 1) * sizeof(mz_value*));
    if (!grown) return 0;
    arr->as.a.items = grown;
    arr->as.a.items[n] = item;
    arr->as.a.count = n + 1;
    return 1;
}

static mz_value* host_value_map_new(size_t reserved) {
    /* mz_value has no capacity field: `reserved` bounds the total size,
     * keys/values grow by one slot per set (fine for request maps). */
    if (reserved > MZX_MAX_NODES) return NULL;
    return host_vnew(MZ_VALUE_MAP);
}

static int host_value_map_set(mz_value* map, const char* key, mz_value* v) {
    if (!map || map->type != MZ_VALUE_MAP || !key || !v) return 0;
    size_t n = map->as.m.count;
    if (n >= MZX_MAX_NODES) return 0;
    if (strnlen(key, 4096) >= 4096) return 0;
    char* kcopy = strdup(key);
    if (!kcopy) return 0;
    const char** kgrow = (const char**)realloc(map->as.m.keys,
                                               (n + 1) * sizeof(char*));
    if (!kgrow) { free(kcopy); return 0; }
    map->as.m.keys = kgrow;
    mz_value** vgrow = (mz_value**)realloc(map->as.m.values,
                                           (n + 1) * sizeof(mz_value*));
    if (!vgrow) { free(kcopy); return 0; }
    map->as.m.values = vgrow;
    map->as.m.keys[n] = kcopy;
    map->as.m.values[n] = v;
    map->as.m.count = n + 1;
    return 1;
}

/* Free a host-owned tree INCLUDING copied string/error buffers. This is
 * the host->value_free exposed to modules. (The borrowed-string
 * argument trees of the v1 export path are freed with host_vfree, which
 * never touches string pointers — the two free functions must never be
 * mixed, and host-built values are always owned.) */
static void host_vfree_owned(mz_value* v) {
    if (!v) return;
    switch (v->type) {
        case MZ_VALUE_ARRAY:
            for (size_t i = 0; i < v->as.a.count; i++)
                host_vfree_owned(v->as.a.items[i]);
            free(v->as.a.items);
            break;
        case MZ_VALUE_MAP:
            for (size_t i = 0; i < v->as.m.count; i++) {
                free((void*)v->as.m.keys[i]);
                host_vfree_owned(v->as.m.values[i]);
            }
            free((void*)v->as.m.keys);
            free((void*)v->as.m.values);
            break;
        case MZ_VALUE_STRING:
            free((void*)v->as.s.ptr);
            break;
        case MZ_VALUE_ERROR:
            free((void*)v->as.e.message);
            break;
        default:
            break;
    }
    free(v);
}

/* Convert a handler RESULT object into a host-owned value tree.
 * Strings are copied (the Object dies after conversion). An OBJ_ERROR
 * result converts to a MZ_VALUE_ERROR value (callback failure signal
 * for the module); structural problems (depth/nodes/unsupported types)
 * fail the conversion with NULL + msg. */
static mz_value* obj_to_mzx_owned(Object* o, int depth, size_t* nodes,
                                  char* msg, size_t msglen) {
    if (!o || ++(*nodes) > MZX_MAX_NODES) {
        snprintf(msg, msglen, "callback result exceeds %d node limit",
                 MZX_MAX_NODES);
        return NULL;
    }
    if (depth > MZX_MAX_DEPTH) {
        snprintf(msg, msglen, "callback result nested deeper than %d levels",
                 MZX_MAX_DEPTH);
        return NULL;
    }
    switch (o->type) {
        case OBJ_NULL: return host_value_new(MZ_VALUE_NULL);
        case OBJ_INT: return host_value_int_new(o->as.int_val);
        case OBJ_FLOAT: return host_value_float_new(o->as.float_val);
        case OBJ_BOOLEAN: return host_value_bool_new(o->as.bool_val ? 1 : 0);
        case OBJ_ERROR: {
            mz_value* e = host_value_error_new(o->as.error.message
                                               ? o->as.error.message
                                               : "callback error");
            return e;   /* error results are converted, not failed */
        }
        case OBJ_STRING:
            return host_value_string_len_new(o->as.string_val,
                                             strlen(o->as.string_val));
        case OBJ_ARRAY: {
            mz_value* arr = host_value_array_new((size_t)o->as.array.count);
            if (!arr) { snprintf(msg, msglen, "out of memory"); return NULL; }
            for (int i = 0; i < o->as.array.count; i++) {
                mz_value* e = obj_to_mzx_owned(o->as.array.elements[i],
                                               depth + 1, nodes, msg, msglen);
                if (!e) { host_vfree_owned(arr); return NULL; }
                if (!host_value_array_push(arr, e)) {
                    host_vfree_owned(e); host_vfree_owned(arr);
                    snprintf(msg, msglen, "out of memory");
                    return NULL;
                }
            }
            return arr;
        }
        case OBJ_MAP: {
            mz_value* map = host_value_map_new((size_t)o->as.map.count);
            if (!map) { snprintf(msg, msglen, "out of memory"); return NULL; }
            for (int i = 0; i < o->as.map.count; i++) {
                const char* k = o->as.map.keys[i];
                mz_value* e = obj_to_mzx_owned(o->as.map.values[i],
                                               depth + 1, nodes, msg, msglen);
                if (!e) { host_vfree_owned(map); return NULL; }
                if (!host_value_map_set(map, k, e)) {
                    host_vfree_owned(e); host_vfree_owned(map);
                    snprintf(msg, msglen, "out of memory");
                    return NULL;
                }
            }
            return map;
        }
        default:
            snprintf(msg, msglen,
                     "callback returned unsupported type '%s'",
                     object_type_name(o->type));
            return NULL;
    }
}

/* ---------------- request scopes ---------------- */

static unsigned long long host_request_begin(const char* source) {
    pthread_mutex_lock(&g_req_mutex);
    unsigned long long id = g_req_next_id++;
    RequestScope rs;
    rs.id = id;
    snprintf(rs.source, sizeof(rs.source), "%s",
             source ? source : "request");
    g_requests.push_back(rs);
    pthread_mutex_unlock(&g_req_mutex);
    return id;
}

static void host_request_end(unsigned long long request_id) {
    pthread_mutex_lock(&g_req_mutex);
    for (size_t i = g_requests.size(); i > 0; i--) {
        if (g_requests[i - 1].id == request_id) {
            g_requests.erase(g_requests.begin() + (i - 1));
            break;
        }
    }
    pthread_mutex_unlock(&g_req_mutex);
}

/* ---------------- callback release + invoke ---------------- */

static int host_callback_release(unsigned long long handle) {
    pthread_mutex_lock(&g_cb_mutex);
    auto it = g_callbacks.find(handle);
    if (it == g_callbacks.end()) {
        pthread_mutex_unlock(&g_cb_mutex);
        return 0;
    }
    CbEntry* e = it->second;
    e->released = 1;
    if (e->in_flight == 0) {
        object_free(e->fn);
        delete e;
        g_callbacks.erase(it);
    }
    pthread_mutex_unlock(&g_cb_mutex);
    return 1;
}

/* Invoke a registered Mozhi callback. Runs entirely under the runtime
 * lock (recursive, owner-thread): safe from module worker threads and
 * from nested export re-entry on the interpreter thread. Takes
 * ownership of args and ctx in every path. Returns a host-owned value
 * (the handler result converted, or MZ_VALUE_ERROR on handler failure);
 * NULL only for host-side misuse, with errbuf set. */
static mz_value* host_callback_invoke(unsigned long long handle,
                                      mz_value* args, mz_value* ctx,
                                      char* errbuf, size_t errlen) {
    char fail[512] = {0};
    mz_value* out = NULL;
    Object* result = NULL;
    Object** arr = NULL;
    int argc = 0;
    Interpreter* interp = interpreter_current();
    if (!interp) {
        snprintf(fail, sizeof(fail),
                 "callback invoke: no active interpreter (callbacks can "
                 "only run while Mozhi code is executing)");
        host_vfree_owned(args); host_vfree_owned(ctx);
        snprintf(errbuf, errlen, "%s", fail);
        return NULL;
    }
    if (args && args->type != MZ_VALUE_ARRAY) {
        snprintf(fail, sizeof(fail),
                 "callback invoke: args must be a MZ_VALUE_ARRAY (or NULL)");
        host_vfree_owned(args); host_vfree_owned(ctx);
        snprintf(errbuf, errlen, "%s", fail);
        return NULL;
    }

    mz_runtime_lock();
    do {
        CbEntry* e = NULL;
        pthread_mutex_lock(&g_cb_mutex);
        auto it = g_callbacks.find(handle);
        if (it == g_callbacks.end() || it->second->released) {
            pthread_mutex_unlock(&g_cb_mutex);
            snprintf(fail, sizeof(fail),
                     "callback invoke: unknown or released handle %llu "
                     "(registered via %s)", handle,
                     it != g_callbacks.end() ? it->second->owner : "?");
            break;
        }
        e = it->second;
        e->in_flight++;
        pthread_mutex_unlock(&g_cb_mutex);

        /* convert the args tree into an owned Object** array */
        argc = args ? (int)args->as.a.count : 0;
        arr = (Object**)calloc(argc ? (size_t)argc : 1, sizeof(Object*));
        if (!arr) { snprintf(fail, sizeof(fail), "out of memory"); break; }
        size_t nodes = 0;
        for (int i = 0; i < argc; i++) {
            Object* conv = mzx_to_obj(args ? args->as.a.items[i] : NULL, 0,
                                      &nodes, "callback", "args");
            if (!conv || conv->type == OBJ_ERROR) {
                if (conv) object_free(conv);
                snprintf(fail, sizeof(fail),
                         "callback invoke: argument %d is not representable "
                         "in Mozhi (convert failed)", i);
                break;
            }
            arr[i] = conv;
        }
        if (fail[0]) break;

        Object* fn = e->fn;
        result = interpreter_call_function(interp, fn, arr, argc);
        arr = NULL;    /* consumed by interpreter_call_function */
        if (!result) { snprintf(fail, sizeof(fail),
                                "callback invoke: handler returned null");
                       break; }

        /* convert the result into a host-owned value tree */
        size_t rnodes = 0;
        char convmsg[256] = {0};
        out = obj_to_mzx_owned(result, 0, &rnodes, convmsg, sizeof(convmsg));
        if (!out) snprintf(fail, sizeof(fail), "callback invoke: %s", convmsg);
    } while (0);
    mz_runtime_unlock();

    /* release the in-flight pin; free now if released during flight */
    pthread_mutex_lock(&g_cb_mutex);
    auto it2 = g_callbacks.find(handle);
    if (it2 != g_callbacks.end()) {
        CbEntry* e2 = it2->second;
        if (e2->in_flight > 0) e2->in_flight--;
        if (e2->released && e2->in_flight == 0) {
            object_free(e2->fn);
            delete e2;
            g_callbacks.erase(it2);
        }
    }
    pthread_mutex_unlock(&g_cb_mutex);

    if (result) object_free(result);
    if (arr) {
        for (int i = 0; i < argc; i++) if (arr[i]) object_free(arr[i]);
        free(arr);
    }
    host_vfree_owned(args);
    host_vfree_owned(ctx);
    if (!out && fail[0]) snprintf(errbuf, errlen, "%s", fail);
    return out;
}

/* Host API singleton handed to mz_module_init2. Field order MUST match
 * struct mz_host_api in mzx_abi.h exactly. */
static const mz_host_api g_host_api = {
    /* .version */ (unsigned)MZX_ABI_LATEST,
    /* .size    */ sizeof(mz_host_api),
    /* values   */ host_value_new,
                   host_value_int_new,
                   host_value_float_new,
                   host_value_string_new,
                   host_value_string_len_new,
                   host_value_bool_new,
                   host_value_error_new,
                   host_value_array_new,
                   host_value_array_push,
                   host_value_map_new,
                   host_value_map_set,
    /* free     */ host_vfree_owned,
    /* invoke   */ host_callback_invoke,
    /* release  */ host_callback_release,
    /* requests */ host_request_begin,
                   host_request_end,
};

/* ------------------------------------------------------------------ */
/* module cache (payload materialization)                              */
/* ------------------------------------------------------------------ */

static std::string mozhi_home_dir(void) {
    const char* mh = getenv("MOZHI_HOME");
    if (mh && mh[0]) return std::string(mh);
    const char* home = getenv("HOME");
    if (home && home[0]) return std::string(home) + "/.mozhi";
    return ".mozhi";
}

/* Write the payload into the module cache with O_EXCL (0700 dir, 0600
 * file). An existing file of the wrong size is replaced. */
static int mkdirs_if_missing(const std::string& dir);

static int materialize_payload(const MzxContainer& c, std::string* out_path,
                               char* errbuf, size_t errlen) {
    std::string base = getenv("MOZHI_MODULE_CACHE") && getenv("MOZHI_MODULE_CACHE")[0]
        ? std::string(getenv("MOZHI_MODULE_CACHE"))
        : mozhi_home_dir() + "/module-cache";
    char hex[65];
    sha256_hex(c.payload_sha256, hex);
    std::string dir = base + "/" + std::string(hex).substr(0, 16) +
                      "-" + c.name + "-" + c.version;
    std::string file = dir + "/" + c.name + ".so";

    /* mkdir base (0755 ok — contains only hashed subdirs), subdir 0700 */
    mkdirs_if_missing(base);
    if (mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) {
        set_err(errbuf, errlen, "cannot create module cache dir %s", dir.c_str());
        return -1;
    }
    chmod(dir.c_str(), 0700);

    struct stat st;
    if (stat(file.c_str(), &st) == 0) {
        if (S_ISREG(st.st_mode) && (unsigned long long)st.st_size == c.payload_size) {
            *out_path = file;
            return 0;
        }
        unlink(file.c_str());
    }
    int fd = open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        set_err(errbuf, errlen, "cannot write module payload %s", file.c_str());
        return -1;
    }
    size_t off = 0;
    while (off < c.payload_size) {
        ssize_t w = write(fd, c.payload + off, c.payload_size - off);
        if (w <= 0) {
            close(fd);
            unlink(file.c_str());
            set_err(errbuf, errlen, "module payload write failed");
            return -1;
        }
        off += (size_t)w;
    }
    close(fd);
    *out_path = file;
    return 0;
}

static int mkdirs_if_missing(const std::string& dir) {
    if (dir.empty()) return 0;
    std::string cur;
    size_t i = 0;
    if (dir[0] == '/') { cur = "/"; i = 1; }
    while (i <= dir.size()) {
        size_t j = dir.find('/', i);
        if (j == std::string::npos) j = dir.size();
        if (j > i) {
            if (cur.empty() || cur == "/") cur += dir.substr(i, j - i);
            else cur += "/" + dir.substr(i, j - i);
            mkdir(cur.c_str(), 0755);
        }
        if (j == dir.size()) break;
        i = j + 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* module loading                                                      */
/* ------------------------------------------------------------------ */

int mzx_is_container_path(const char* path) {
    if (!path) return 0;
    size_t n = strlen(path);
    return n > 4 && strcmp(path + n - 4, ".mzx") == 0;
}

/* Verify the payload looks like a shared library for this platform
 * before it is ever written to disk or dlopen()ed. */
/* Platform <-> payload consistency: the container's own platform triple
 * must agree with the binary format AND the machine architecture of its
 * payload. A x86_64 payload stamped 'linux-aarch64' must fail closed at
 * verify/inspect/install time, not only when dlopen finally chokes.
 * Returns 1 = consistent, 0 = contradicts (reason filled). Unknown
 * formats (e.g. FAT Mach-O bundles) pass — dlopen stays the authority. */
static int payload_matches_platform(const unsigned char* p, size_t plen,
                                    const char* platform, char* reason,
                                    size_t rlen) {
    if (plen < 4) {
        snprintf(reason, rlen, "payload smaller than any binary format");
        return 0;
    }
    const char* dash = platform ? strrchr(platform, '-') : NULL;
    const char* arch = dash ? dash + 1 : "";
    unsigned long em = 0, mh_cpu = 0;
    int is_elf = p[0] == 0x7f && p[1] == 'E' && p[2] == 'L' && p[3] == 'F';
    unsigned long magic = ((unsigned long)p[0] << 24) |
                          ((unsigned long)p[1] << 16) |
                          ((unsigned long)p[2] << 8) | (unsigned long)p[3];
    int is_macho = (magic == 0xfeedfacf || magic == 0xcffaedfe ||
                    magic == 0xfeedface || magic == 0xcefaedfe);
    int is_fat   = (magic == 0xcafebabe || magic == 0xbebafeca);
    if (!is_elf && !is_macho && !is_fat) {
        snprintf(reason, rlen, "payload is not an ELF, Mach-O or FAT binary");
        return 0;
    }
    if (is_fat) return 1; /* multi-arch bundle: arch cannot be cheaply read */
    if (is_elf) {
        if (plen < 20) {
            snprintf(reason, rlen, "ELF payload truncated before e_machine");
            return 0;
        }
        em = (unsigned long)p[18] | ((unsigned long)p[19] << 8);
        if (strncmp(platform, "darwin-", 7) == 0) {
            snprintf(reason, rlen, "ELF payload in a darwin container");
            return 0;
        }
        if (em == 62) {
            if (strcmp(arch, "x86_64") != 0 && strcmp(arch, "amd64") != 0) {
                snprintf(reason, rlen, "x86_64 payload does not match "
                                        "platform '%s'", platform);
                return 0;
            }
            return 1;
        }
        if (em == 183) {
            if (strcmp(arch, "aarch64") != 0 && strcmp(arch, "arm64") != 0) {
                snprintf(reason, rlen, "aarch64 payload does not match "
                                        "platform '%s'", platform);
                return 0;
            }
            return 1;
        }
        return 1; /* other machines: rely on dlopen failure */
    }
    /* 64-bit Mach-O: cputype at offset 4 (host byte order = magic order) */
    if (plen < 8) {
        snprintf(reason, rlen, "Mach-O payload truncated before cputype");
        return 0;
    }
    mh_cpu = ((unsigned long)p[4] << 24) | ((unsigned long)p[5] << 16) |
             ((unsigned long)p[6] << 8) | (unsigned long)p[7];
    int little = (magic == 0xcffaedfe || magic == 0xcefaedfe);
    if (little) mh_cpu = __builtin_bswap32((unsigned)mh_cpu);
    if (strncmp(platform, "darwin-", 7) != 0) {
        snprintf(reason, rlen, "Mach-O payload in a non-darwin container");
        return 0;
    }
    if (mh_cpu == 0x01000007) {
        if (strcmp(arch, "x86_64") != 0 && strcmp(arch, "amd64") != 0) {
            snprintf(reason, rlen, "x86_64 payload does not match "
                                    "platform '%s'", platform);
            return 0;
        }
        return 1;
    }
    if (mh_cpu == 0x0100000C) {
        if (strcmp(arch, "arm64") != 0 && strcmp(arch, "aarch64") != 0) {
            snprintf(reason, rlen, "arm64 payload does not match "
                                    "platform '%s'", platform);
            return 0;
        }
        return 1;
    }
    return 1; /* other cputypes: rely on dlopen failure */
}

static int payload_magic_ok(const MzxContainer& c, const char* platform) {
    char reason[160];
    return payload_matches_platform(c.payload, c.payload_size, platform,
                                    reason, sizeof(reason));
}

/* Build a fresh OBJ_MODULE wrapper from an already-initialized instance.
 * Module init runs once per process; each import gets its own wrapper
 * object whose builtin members share the same underlying exports. */
static Object* build_wrapper(LoadedModule* m) {
    Environment* menv = env_new(NULL);
    Object* mod = object_module_new(m->desc->name, menv);
    for (int i = 0; i < m->export_count; i++) {
        unsigned slot = m->first_slot + (unsigned)i;
        const mz_export* ex = &m->desc->exports[i];
        Object* b = object_builtin_new_fn(ex->name, g_thunks[slot]);
        if (!b || !ex->name || !env_set(menv, ex->name, b)) {
            if (b) object_free(b);
            object_free(mod);
            char msg[512];
            snprintf(msg, sizeof(msg), "module '%s': cannot bind export #%d",
                     m->desc->name, i);
            return object_error_new(msg);
        }
    }
    return mod;
}

Object* mzx_module_load(const char* container_path) {
    char err[640] = {0};
    /* realpath() output buffer MUST be at least PATH_MAX: with
     * _FORTIFY_SOURCE=2/3 (Ubuntu's default g++) the fortified
     * __realpath_chk aborts the process unconditionally when the
     * resolved-path buffer is smaller than PATH_MAX, even for short
     * paths — every native-module import died at startup (CI bug,
     * glibc fortify). */
    char real[PATH_MAX] = {0};
    if (!realpath(container_path, real)) {
        snprintf(err, sizeof(err), "cannot resolve container path '%s'",
                 container_path);
        return object_error_new(err);
    }

    auto it = g_loaded.find(std::string(real));
    if (it != g_loaded.end()) {
        return build_wrapper(it->second);
    }

    MzxContainer c;
    if (mzx_container_read(real, &c, err, sizeof(err)) != 0) {
        return object_error_new(err);
    }

    /* platform compatibility */
    const char* self = mzx_platform_id();
    if (strcmp(c.platform, self) != 0) {
        snprintf(err, sizeof(err),
                 "PKG013: module '%s' %s was built for platform '%s' but this "
                 "runtime runs on '%s' — install a module built for your "
                 "platform", c.name, c.version, c.platform, self);
        mzx_container_free(&c);
        return object_error_new(err);
    }

    /* payload magic (cheap pre-dlopen check) */
    if (!payload_magic_ok(c, self)) {
        snprintf(err, sizeof(err),
                 "PKG012: module '%s' payload is not a valid shared library "
                 "for platform '%s'", c.name, self);
        mzx_container_free(&c);
        return object_error_new(err);
    }

    /* materialize payload into the private module cache */
    std::string so_path;
    if (materialize_payload(c, &so_path, err, sizeof(err)) != 0) {
        mzx_container_free(&c);
        return object_error_new(err);
    }

    /* load the shared library */
    void* handle = dlopen(so_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        const char* dlerr = dlerror();
        snprintf(err, sizeof(err),
                 "PKG014: cannot load module '%s' (%s): %s", c.name,
                 so_path.c_str(), dlerr ? dlerr : "dlopen failed");
        mzx_container_free(&c);
        return object_error_new(err);
    }

    /* required exports */
    typedef const mz_module_desc* (*MzxInitFn)(void);
    typedef void (*MzxFreeFn)(mz_value*);
    typedef void (*MzxShutdownFn)(void);
    MzxInitFn init = (MzxInitFn)dlsym(handle, "mz_module_init");
    if (!init) {
        snprintf(err, sizeof(err),
                 "PKG014: shared library in '%s' is not an MZX module: "
                 "required symbol mz_module_init is missing", real);
        dlclose(handle);
        mzx_container_free(&c);
        return object_error_new(err);
    }
    const mz_module_desc* desc = init ? init() : NULL;
    if (!desc) {
        snprintf(err, sizeof(err),
                 "PKG014: mz_module_init of '%s' returned NULL", real);
        dlclose(handle);
        mzx_container_free(&c);
        return object_error_new(err);
    }

    /* ABI v2 negotiation: when the module exports mz_module_init2, call
     * it with the host API; its descriptor wins when non-NULL. A v2
     * module reports abi = MZX_ABI_LATEST; a module that still reports
     * 1 downgrades to the plain v1 binding (no callbacks). A v1-only
     * module has no init2 and the v1 path above is unchanged. The
     * accepted range is {1, 2}; anything newer means the runtime is too
     * old for the module (PKG013, actionable message). */
    typedef const mz_module_desc* (*MzxInit2Fn)(const mz_host_api*);
    typedef unsigned (*MzxCapsFn)(void);
    MzxInit2Fn init2 = (MzxInit2Fn)dlsym(handle, "mz_module_init2");
    int bound_abi = 0;
    if (init2) {
        const mz_module_desc* desc2 = init2(&g_host_api);
        if (desc2) desc = desc2;   /* init2's descriptor is authoritative */
        bound_abi = desc->abi == MZX_ABI_LATEST ? MZX_ABI_LATEST : 0;
    }
    if (desc->abi != MZX_ABI_VERSION && desc->abi != MZX_ABI_LATEST) {
        snprintf(err, sizeof(err),
                 "PKG013: module '%s' reports ABI %d but this runtime "
                 "implements up to ABI %d — update Mozhi to load this "
                 "module, or rebuild it against an older mzx_abi.h",
                 desc->name ? desc->name : c.name, desc->abi,
                 MZX_ABI_LATEST);
        dlclose(handle);
        mzx_container_free(&c);
        return object_error_new(err);
    }
    if (desc->abi == MZX_ABI_VERSION) bound_abi = MZX_ABI_VERSION;
    unsigned caps = 0;
    MzxCapsFn caps_fn = (MzxCapsFn)dlsym(handle, "mz_module_capabilities");
    if (caps_fn) caps = caps_fn();
    if (!desc->name || strcmp(desc->name, c.name) != 0) {
        snprintf(err, sizeof(err),
                 "PKG014: module identity mismatch: container metadata says "
                 "'%s' but mz_module_init reports '%s'",
                 c.name, desc->name ? desc->name : "(null)");
        dlclose(handle);
        mzx_container_free(&c);
        return object_error_new(err);
    }
    if (desc->export_count > MZX_MAX_EXPORTS ||
        (desc->export_count > 0 && !desc->exports)) {
        snprintf(err, sizeof(err),
                 "PKG014: module '%s' export table invalid (%zu exports)",
                 c.name, desc->export_count);
        dlclose(handle);
        mzx_container_free(&c);
        return object_error_new(err);
    }
    MzxFreeFn value_free = (MzxFreeFn)dlsym(handle, "mz_value_free");
    if (!value_free) {
        snprintf(err, sizeof(err),
                 "PKG014: module '%s' does not export the required "
                 "mz_value_free symbol", c.name);
        dlclose(handle);
        mzx_container_free(&c);
        return object_error_new(err);
    }
    MzxShutdownFn shutdown = (MzxShutdownFn)dlsym(handle, "mz_module_shutdown");

    /* allocate export slots (process-lifetime; wrapper-level binding) */
    int need = (int)desc->export_count;
    int first = -1;
    for (int i = 0; i + need <= MZX_SLOTS; i++) {
        int okrun = 1;
        for (int j = 0; j < need; j++) {
            if (g_slots[i + j].used) { okrun = 0; break; }
        }
        if (okrun) { first = i; break; }
    }
    if (first < 0) {
        snprintf(err, sizeof(err),
                 "PKG014: MZX export slot limit reached (%d slots, need %d) — "
                 "too many binary modules loaded in this process",
                 MZX_SLOTS, need);
        dlclose(handle);
        mzx_container_free(&c);
        return object_error_new(err);
    }
    for (int j = 0; j < need; j++) {
        SlotCtx& s = g_slots[first + j];
        memset(&s, 0, sizeof(s));
        s.ex = &desc->exports[j];
        s.fn = s.ex->fn;
        s.value_free = value_free;
        s.desc = desc;
        s.abi = bound_abi;
        snprintf(s.name, sizeof(s.name), "%s.%s", desc->name,
                 s.ex->name ? s.ex->name : "?");
        s.used = 1;
    }

    LoadedModule* m = new LoadedModule();
    m->handle = handle;
    m->desc = desc;
    m->value_free = value_free;
    m->shutdown = shutdown;
    m->first_slot = (unsigned)first;
    m->export_count = need;
    m->abi = bound_abi;
    m->capabilities = caps;
    snprintf(m->path, sizeof(m->path), "%s", real);

    if (!g_exit_registered) {
        atexit(mzx_atexit_shutdown);
        g_exit_registered = true;
    }
    g_loaded[std::string(real)] = m;

    Object* wrapper = build_wrapper(m);
    mzx_container_free(&c);
    return wrapper;
}
