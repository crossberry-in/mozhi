/* mz_tls.cpp — lazy OpenSSL loader (see include/mz_tls.h).
 *
 * Loads libssl.so.3 + libcrypto.so.3 (with a .so fallback for distros
 * that do not ship the versioned soname) on the first HTTPS request.
 * Every mz_tls_* function resolves its OpenSSL counterpart through
 * dlsym once, stores it in a function pointer, and forwards. If the
 * libraries are missing, mz_tls_available() returns 0 and callers fall
 * back to the documented no-TLS behavior — identical to a MOZHI_NO_TLS
 * build. */
#define _POSIX_C_SOURCE 200809L
#include "mz_tls.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

extern "C" {

/* ---- resolved entry points (real OpenSSL signatures) ---- */
typedef const SSL_METHOD* (*tls_client_method_fn)(void);
typedef SSL_CTX*  (*ssl_ctx_new_fn)(const SSL_METHOD*);
typedef void      (*ssl_ctx_free_fn)(SSL_CTX*);
typedef void      (*ssl_ctx_set_verify_fn)(SSL_CTX*, int, void*);
typedef int       (*ssl_ctx_set_default_verify_paths_fn)(SSL_CTX*);
typedef SSL*      (*ssl_new_fn)(SSL_CTX*);
typedef void      (*ssl_free_fn)(SSL*);
typedef int       (*ssl_set_fd_fn)(SSL*, int);
typedef int       (*ssl_set1_host_fn)(SSL*, const char*);
typedef int       (*ssl_connect_fn)(SSL*);
typedef int       (*ssl_read_fn)(SSL*, void*, int);
typedef int       (*ssl_write_fn)(SSL*, const void*, int);
typedef int       (*ssl_get_error_fn)(const SSL*, int);
typedef int       (*ssl_ctrl_fn)(SSL*, int, long, void*);
typedef unsigned long (*err_get_error_fn)(void);
typedef void      (*err_error_string_n_fn)(unsigned long, char*, size_t);

static tls_client_method_fn                fp_TLS_client_method;
static ssl_ctx_new_fn                      fp_SSL_CTX_new;
static ssl_ctx_free_fn                     fp_SSL_CTX_free;
static ssl_ctx_set_verify_fn               fp_SSL_CTX_set_verify;
static ssl_ctx_set_default_verify_paths_fn fp_SSL_CTX_set_default_verify_paths;
static ssl_new_fn                          fp_SSL_new;
static ssl_free_fn                         fp_SSL_free;
static ssl_set_fd_fn                       fp_SSL_set_fd;
static ssl_set1_host_fn                    fp_SSL_set1_host;
static ssl_connect_fn                      fp_SSL_connect;
static ssl_read_fn                         fp_SSL_read;
static ssl_write_fn                        fp_SSL_write;
static ssl_get_error_fn                    fp_SSL_get_error;
static ssl_ctrl_fn                         fp_SSL_ctrl;
static err_get_error_fn                    fp_ERR_get_error;
static err_error_string_n_fn               fp_ERR_error_string_n;

static int  g_tls_ready = 0;
static pthread_once_t g_tls_once = PTHREAD_ONCE_INIT;

static void* tls_dlopen_any(const char* soname3, const char* soname_plain) {
    void* h = dlopen(soname3, RTLD_NOW | RTLD_LOCAL);
    if (!h) h = dlopen(soname_plain, RTLD_NOW | RTLD_LOCAL);
    return h;
}

static void* tls_dlsym_required(void* handle, const char* name, int* ok) {
    void* sym = dlsym(handle, name);
    if (!sym) *ok = 0;
    return sym;
}

static void mz_tls_once(void) {
    void* hssl = tls_dlopen_any("libssl.so.3", "libssl.so");
    void* hcrypto = tls_dlopen_any("libcrypto.so.3", "libcrypto.so");
    if (!hssl || !hcrypto) {
        if (hssl) dlclose(hssl);
        if (hcrypto) dlclose(hcrypto);
        g_tls_ready = 0;
        return;
    }
    int ok = 1;
    fp_TLS_client_method = (tls_client_method_fn)
        tls_dlsym_required(hssl, "TLS_client_method", &ok);
    fp_SSL_CTX_new = (ssl_ctx_new_fn) tls_dlsym_required(hssl, "SSL_CTX_new", &ok);
    fp_SSL_CTX_free = (ssl_ctx_free_fn) tls_dlsym_required(hssl, "SSL_CTX_free", &ok);
    fp_SSL_CTX_set_verify = (ssl_ctx_set_verify_fn)
        tls_dlsym_required(hssl, "SSL_CTX_set_verify", &ok);
    fp_SSL_CTX_set_default_verify_paths = (ssl_ctx_set_default_verify_paths_fn)
        tls_dlsym_required(hssl, "SSL_CTX_set_default_verify_paths", &ok);
    fp_SSL_new = (ssl_new_fn) tls_dlsym_required(hssl, "SSL_new", &ok);
    fp_SSL_free = (ssl_free_fn) tls_dlsym_required(hssl, "SSL_free", &ok);
    fp_SSL_set_fd = (ssl_set_fd_fn) tls_dlsym_required(hssl, "SSL_set_fd", &ok);
    fp_SSL_set1_host = (ssl_set1_host_fn) tls_dlsym_required(hssl, "SSL_set1_host", &ok);
    fp_SSL_connect = (ssl_connect_fn) tls_dlsym_required(hssl, "SSL_connect", &ok);
    fp_SSL_read = (ssl_read_fn) tls_dlsym_required(hssl, "SSL_read", &ok);
    fp_SSL_write = (ssl_write_fn) tls_dlsym_required(hssl, "SSL_write", &ok);
    fp_SSL_get_error = (ssl_get_error_fn) tls_dlsym_required(hssl, "SSL_get_error", &ok);
    fp_SSL_ctrl = (ssl_ctrl_fn) tls_dlsym_required(hssl, "SSL_ctrl", &ok);
    fp_ERR_get_error = (err_get_error_fn)
        tls_dlsym_required(hcrypto, "ERR_get_error", &ok);
    fp_ERR_error_string_n = (err_error_string_n_fn)
        tls_dlsym_required(hcrypto, "ERR_error_string_n", &ok);
    g_tls_ready = ok;
    /* The handles stay open for the process lifetime (they back the
     * resolved function pointers), so no dlclose here. */
}

int mz_tls_init(void) {
    pthread_once(&g_tls_once, mz_tls_once);
    return g_tls_ready ? 0 : -1;
}

int mz_tls_available(void) {
    return g_tls_ready;
}

/* ---- forwarding implementations ---- */

const SSL_METHOD* mz_tls_client_method(void) {
    return fp_TLS_client_method ? fp_TLS_client_method() : NULL;
}

SSL_CTX* mz_tls_CTX_new(const SSL_METHOD* method) {
    return fp_SSL_CTX_new ? fp_SSL_CTX_new(method) : NULL;
}

void mz_tls_CTX_free(SSL_CTX* ctx) {
    if (fp_SSL_CTX_free) fp_SSL_CTX_free(ctx);
}

void mz_tls_CTX_set_verify(SSL_CTX* ctx, int mode, void* verify_callback) {
    if (fp_SSL_CTX_set_verify) fp_SSL_CTX_set_verify(ctx, mode, verify_callback);
}

int mz_tls_CTX_set_default_verify_paths(SSL_CTX* ctx) {
    return fp_SSL_CTX_set_default_verify_paths
               ? fp_SSL_CTX_set_default_verify_paths(ctx) : 0;
}

SSL* mz_tls_new(SSL_CTX* ctx) {
    return fp_SSL_new ? fp_SSL_new(ctx) : NULL;
}

void mz_tls_free(SSL* ssl) {
    if (fp_SSL_free) fp_SSL_free(ssl);
}

int mz_tls_set_fd(SSL* ssl, int fd) {
    return fp_SSL_set_fd ? fp_SSL_set_fd(ssl, fd) : 0;
}

int mz_tls_set1_host(SSL* ssl, const char* host) {
    return fp_SSL_set1_host ? fp_SSL_set1_host(ssl, host) : 0;
}

int mz_tls_connect(SSL* ssl) {
    return fp_SSL_connect ? fp_SSL_connect(ssl) : 0;
}

int mz_tls_read(SSL* ssl, void* buf, int num) {
    return fp_SSL_read ? fp_SSL_read(ssl, buf, num) : -1;
}

int mz_tls_write(SSL* ssl, const void* buf, int num) {
    return fp_SSL_write ? fp_SSL_write(ssl, buf, num) : -1;
}

int mz_tls_get_error(const SSL* ssl, int ret_code) {
    return fp_SSL_get_error ? fp_SSL_get_error(ssl, ret_code) : 0;
}

int mz_tls_set_tlsext_host_name(SSL* ssl, const char* name) {
    /* SSL_ctrl(ssl, SSL_CTRL_SET_TLSEXT_HOSTNAME, TLSEXT_NAMETYPE_host_name,
     * (void*)name) — values verified against OpenSSL 1.1/3.x headers. */
    return fp_SSL_ctrl ? fp_SSL_ctrl(ssl, 55, 0, (void*)name) : 0;
}

unsigned long mz_tls_ERR_get_error(void) {
    return fp_ERR_get_error ? fp_ERR_get_error() : 0;
}

void mz_tls_ERR_error_string_n(unsigned long e, char* buf, size_t len) {
    if (fp_ERR_error_string_n) fp_ERR_error_string_n(e, buf, len);
}

} /* extern "C" */
