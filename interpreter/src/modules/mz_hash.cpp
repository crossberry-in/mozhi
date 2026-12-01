/*
 * mz_hash.cpp — digests, HMAC, HKDF and secure randomness for Mozhi.
 *
 * NOTE ON CRYPTO: no cryptographic primitive is implemented here. All
 * digest/HMAC/HKDF maths come from the vendored IETF reference
 * implementation of RFC 6234 (vendor/sha-rfc6234 — SHA-1, SHA-224/256,
 * SHA-384/512, USHA, HMAC, HKDF). This file only adapts that C API to
 * Mozhi values. See vendor/sha-rfc6234/NOTICE.md for provenance.
 *
 * Byte handling: Mozhi strings are NUL-terminated and cannot carry every
 * byte value, so binary payloads are represented as arrays of byte ints
 * (0..255). Every function accepts either a string or a byte array as
 * input; `*_bytes` variants return byte arrays, plain variants return
 * lowercase hex strings.
 */
#include "mz_modules.h"
extern "C" {
#include "sha.h"
}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#endif

/* ---------- input normalization ---------- */

/* Accept a string (its UTF-8 bytes) or an array of byte ints (0..255).
 * Returns a malloc'd byte buffer, sets *out_len; on invalid input returns
 * NULL and the caller returns the error already built here. */
static unsigned char* collect_bytes(Object* args, int idx, const char* fn,
                                    int* out_len, int* ok) {
    *ok = 0;
    *out_len = 0;
    if (idx >= mz_argc(args)) {
        return NULL;
    }
    Object* v = args->as.array.elements[idx];
    if (!v) return NULL;
    if (v->type == OBJ_STRING) {
        size_t n = strlen(v->as.string_val);
        unsigned char* buf = static_cast<unsigned char*>(malloc(n ? n : 1));
        memcpy(buf, v->as.string_val, n);
        *out_len = (int)n;
        *ok = 1;
        return buf;
    }
    if (v->type == OBJ_ARRAY) {
        int n = v->as.array.count;
        unsigned char* buf = static_cast<unsigned char*>(malloc(n ? (size_t)n : 1));
        for (int i = 0; i < n; i++) {
            Object* el = v->as.array.elements[i];
            if (!el || el->type != OBJ_INT || el->as.int_val < 0 ||
                el->as.int_val > 255) {
                free(buf);
                return NULL;
            }
            buf[i] = (unsigned char)el->as.int_val;
        }
        *out_len = n;
        *ok = 1;
        return buf;
    }
    return NULL;
}

static Object* bytes_to_hex(const unsigned char* d, int n) {
    char* hex = static_cast<char*>(malloc((size_t)n * 2 + 1));
    static const char* tab = "0123456789abcdef";
    for (int i = 0; i < n; i++) {
        hex[i * 2] = tab[d[i] >> 4];
        hex[i * 2 + 1] = tab[d[i] & 0x0f];
    }
    hex[n * 2] = 0;
    Object* s = object_string_new(hex);
    free(hex);
    return s;
}

static Object* bytes_to_array(const unsigned char* d, int n) {
    Object* arr = object_array_new(n);
    for (int i = 0; i < n; i++) {
        arr->as.array.elements[i] = object_int_new(d[i]);
    }
    return arr;
}

/* ---------- digest wrappers ---------- */

/* Shared worker: hash algorithm selector + output shape selector. */
static Object* digest_run(Object* args, SHAversion which, int as_hex) {
    int dlen = 0, ok = 0;
    unsigned char* data = collect_bytes(args, 0, "hash", &dlen, &ok);
    if (!ok) {
        free(data);
        return mz_errorf("hash: input must be a string or an array of byte ints (0..255)");
    }
    unsigned char digest[USHAMaxHashSize];
    USHAContext c;
    if (USHAReset(&c, which) != shaSuccess ||
        USHAInput(&c, data, (size_t)dlen) != shaSuccess ||
        USHAResult(&c, digest) != shaSuccess) {
        free(data);
        return mz_errorf("hash: digest computation failed");
    }
    free(data);
    int size = (which == SHA1) ? SHA1HashSize : SHA256HashSize;
    return as_hex ? bytes_to_hex(digest, size) : bytes_to_array(digest, size);
}

static Object* h_sha256(Object* args)        { return digest_run(args, SHA256, 1); }
static Object* h_sha256_bytes(Object* args)  { return digest_run(args, SHA256, 0); }
static Object* h_sha1(Object* args)          { return digest_run(args, SHA1, 1); }
static Object* h_sha1_bytes(Object* args)    { return digest_run(args, SHA1, 0); }

/* ---------- HMAC wrappers ---------- */

static Object* hmac_run(Object* args, SHAversion which, int as_hex) {
    if (mz_argc(args) < 2)
        return mz_errorf("hash.hmac: expected (key, data)");
    int klen = 0, dlen = 0, ok = 0;
    unsigned char* key = collect_bytes(args, 0, "hash.hmac", &klen, &ok);
    if (!ok) {
        free(key);
        return mz_errorf("hash.hmac: key must be a string or an array of byte ints");
    }
    unsigned char* data = collect_bytes(args, 1, "hash.hmac", &dlen, &ok);
    if (!ok) {
        free(key);
        free(data);
        return mz_errorf("hash.hmac: data must be a string or an array of byte ints");
    }
    unsigned char digest[USHAMaxHashSize];
    /* RFC 6234 hmac() signature: (whichSha, text, text_len, key, key_len, digest) */
    if (hmac(which, data, (int)dlen, key, (int)klen, digest) != shaSuccess) {
        free(key);
        free(data);
        return mz_errorf("hash.hmac: computation failed");
    }
    free(key);
    free(data);
    int size = (which == SHA1) ? SHA1HashSize : SHA256HashSize;
    return as_hex ? bytes_to_hex(digest, size) : bytes_to_array(digest, size);
}

static Object* h_hmac_sha256(Object* args)       { return hmac_run(args, SHA256, 1); }
static Object* h_hmac_sha256_bytes(Object* args) { return hmac_run(args, SHA256, 0); }
static Object* h_hmac_sha1(Object* args)         { return hmac_run(args, SHA1, 1); }
static Object* h_hmac_sha1_bytes(Object* args)   { return hmac_run(args, SHA1, 0); }

/* ---------- HKDF (RFC 5869) ---------- */

/* hkdf_sha256(ikm, salt, info, length) -> byte array */
static Object* h_hkdf_sha256(Object* args) {
    if (mz_argc(args) < 4)
        return mz_errorf("hash.hkdf_sha256: expected (ikm, salt, info, length)");
    int ilen = 0, slen = 0, nlen = 0, ok = 0;
    unsigned char* ikm = collect_bytes(args, 0, "hash.hkdf_sha256", &ilen, &ok);
    if (!ok) { free(ikm); return mz_errorf("hash.hkdf_sha256: ikm must be a string or byte array"); }
    unsigned char* salt = collect_bytes(args, 1, "hash.hkdf_sha256", &slen, &ok);
    if (!ok) { free(ikm); free(salt); return mz_errorf("hash.hkdf_sha256: salt must be a string or byte array"); }
    unsigned char* info = collect_bytes(args, 2, "hash.hkdf_sha256", &nlen, &ok);
    if (!ok) { free(ikm); free(salt); free(info); return mz_errorf("hash.hkdf_sha256: info must be a string or byte array"); }
    int ok_flag = 0;
    long long want = mz_argc(args) >= 4 ? mz_arg_int(args, 3, &ok_flag) : 0;
    if (!ok_flag || want < 1 || want > 8160) {
        free(ikm); free(salt); free(info);
        return mz_errorf("hash.hkdf_sha256: length must be an integer in 1..8160");
    }
    unsigned char* okm = static_cast<unsigned char*>(malloc((size_t)want));
    /* RFC 6234 hkdf() signature: (whichSha, salt, salt_len, ikm, ikm_len, info, info_len, okm, okm_len) */
    if (hkdf(SHA256, salt, slen, ikm, ilen, info, nlen, okm, (int)want) != shaSuccess) {
        free(ikm); free(salt); free(info); free(okm);
        return mz_errorf("hash.hkdf_sha256: derivation failed");
    }
    free(ikm); free(salt); free(info);
    Object* arr = bytes_to_array(okm, (int)want);
    free(okm);
    return arr;
}

/* ---------- secure randomness ---------- */

/* random_bytes(n) -> array of n byte ints read from the OS CSPRNG
 * (/dev/urandom). Fails loudly rather than degrading to a weak source. */
#ifdef _WIN32
static Object* h_random_bytes(Object* args) {
    (void)args;
    return mz_errorf("hash.random_bytes: not supported on this platform");
}
#else
static Object* h_random_bytes(Object* args) {
    int ok_flag = 0;
    long long n = mz_argc(args) >= 1 ? mz_arg_int(args, 0, &ok_flag) : 0;
    if (!ok_flag || n < 1 || n > 65536)
        return mz_errorf("hash.random_bytes: n must be an integer in 1..65536");
    unsigned char* buf = static_cast<unsigned char*>(malloc((size_t)n));
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) {
        free(buf);
        return mz_errorf("hash.random_bytes: cannot open /dev/urandom: %s", strerror(errno));
    }
    size_t got = 0;
    while (got < (size_t)n) {
        ssize_t r = read(fd, buf + got, (size_t)n - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            free(buf);
            return mz_errorf("hash.random_bytes: read failed: %s", strerror(errno));
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (got != (size_t)n) {
        free(buf);
        return mz_errorf("hash.random_bytes: short read from /dev/urandom");
    }
    Object* arr = bytes_to_array(buf, (int)n);
    free(buf);
    return arr;
}
#endif /* !_WIN32 */

/* ---------- module assembly ---------- */

Object* mz_hash_module(void) {
    Environment* menv = env_new(NULL);
    static const struct { const char* name; Object* (*fn)(Object*); } fns[] = {
        { "sha256", h_sha256 },               { "sha256_bytes", h_sha256_bytes },
        { "sha1", h_sha1 },                   { "sha1_bytes", h_sha1_bytes },
        { "hmac_sha256", h_hmac_sha256 },     { "hmac_sha256_bytes", h_hmac_sha256_bytes },
        { "hmac_sha1", h_hmac_sha1 },         { "hmac_sha1_bytes", h_hmac_sha1_bytes },
        { "hkdf_sha256", h_hkdf_sha256 },
        { "random_bytes", h_random_bytes },
    };
    for (size_t i = 0; i < sizeof(fns) / sizeof(fns[0]); i++) {
        env_set(menv, fns[i].name, object_builtin_new_fn(fns[i].name, fns[i].fn));
    }
    return object_module_new("hash", menv);
}
