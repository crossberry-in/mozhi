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
#include "environment.h"

extern "C" {
#include "sha.h"
}

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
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
    if (abi > MZX_ABI_VERSION) {
        set_err(errbuf, errlen, "module ABI %u newer than runtime ABI %d — "
                                "update Mozhi to load this module", abi,
                MZX_ABI_VERSION);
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
    wr16(b, 6, MZX_ABI_VERSION);         /* module ABI */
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
            snprintf(unsupported, uslen,
                     "argument type '%s' is not supported across the MZX ABI",
                     object_type_name(o->type));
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

struct SlotCtx {
    const mz_export* ex;         /* export entry from the module desc  */
    mz_value* (*fn)(const mz_value*, size_t);
    void (*value_free)(mz_value*);
    const mz_module_desc* desc;
    char name[132];              /* "module.export" for error messages */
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
    /* convert each argument; build the ABI array root */
    mz_value* root = host_vnew(MZ_VALUE_ARRAY);
    if (!root) return object_error_new("out of memory");
    root->as.a.count = (size_t)argc;
    if (argc > 0) {
        root->as.a.items = (mz_value**)calloc((size_t)argc, sizeof(mz_value*));
        if (!root->as.a.items) { free(root); return object_error_new("out of memory"); }
    }
    for (int i = 0; i < argc; i++) {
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
    char path[1024];
};

static std::unordered_map<std::string, LoadedModule*> g_loaded;
static bool g_exit_registered = false;

static void mzx_atexit_shutdown(void) {
    for (auto& kv : g_loaded) {
        LoadedModule* m = kv.second;
        if (m->shutdown) m->shutdown();
    }
    for (auto& kv : g_loaded) {
        LoadedModule* m = kv.second;
        if (m->handle) dlclose(m->handle);
        delete m;
    }
    g_loaded.clear();
}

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
    char real[1024] = {0};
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
    if (desc->abi != MZX_ABI_VERSION) {
        snprintf(err, sizeof(err),
                 "PKG013: module '%s' reports ABI %d but this runtime "
                 "implements ABI %d — rebuild the module or update Mozhi",
                 desc->name ? desc->name : c.name, desc->abi, MZX_ABI_VERSION);
        dlclose(handle);
        mzx_container_free(&c);
        return object_error_new(err);
    }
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
