/* mz_tls.h — lazy TLS support for the Mozhi CLI.
 *
 * v3.20.0 performance: profiling showed that linking libssl/libcrypto
 * directly made the dynamic loader load and initialize both libraries on
 * EVERY CLI invocation (mz --version, mz run, mz pkg ...), costing more
 * than half of total process startup (~2.3 ms -> ~1.1 ms on the profiling
 * machine). The libraries are only actually needed when an HTTPS request
 * runs (http client, AI diagnosis).
 *
 * This header mirrors the tiny OpenSSL surface the CLI uses (14 libssl
 * entry points + 2 libcrypto error-queue functions) as mz_tls_* functions
 * implemented in src/mz_tls.cpp with dlopen("libssl.so.3")/dlopen(
 * "libcrypto.so.3") on first use. Nothing else about a build changes:
 *  - MZ_HAVE_OPENSSL still compiles the HTTPS code paths,
 *  - MZ_NO_TLS=1 still builds a no-TLS binary,
 *  - when the shared libraries are missing at runtime, mz_tls_available()
 *    returns 0 and HTTPS behaves exactly like a MOZHI_NO_TLS build
 *    (clear recoverable error, no crash).
 *
 * Call sites: src/modules/mz_http.cpp, src/mz_diag_ai.cpp. */
#ifndef MZ_TLS_H
#define MZ_TLS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque handles (name-compatible with OpenSSL's forward declarations). */
typedef struct ssl_method_st SSL_METHOD;
typedef struct ssl_ctx_st    SSL_CTX;
typedef struct ssl_st        SSL;

/* Stable OpenSSL ABI values used by the CLI (identical across OpenSSL
 * 1.1.x and 3.x; verified against <openssl/ssl.h>). */
#define MZ_TLS_VERIFY_NONE      0
#define MZ_TLS_VERIFY_PEER      1
#define MZ_TLS_ERR_WANT_READ    2
#define MZ_TLS_ERR_WANT_WRITE   3

/* Load libssl/libcrypto on first call (idempotent, thread-safe).
 * Returns 0 when TLS calls are usable, -1 when the libraries cannot be
 * loaded (caller falls back to the documented no-TLS behavior). */
int mz_tls_init(void);

/* 1 when mz_tls_init() succeeded, 0 otherwise (never loads on its own). */
int mz_tls_available(void);

/* ---- libssl entry points (signatures mirror OpenSSL 3.x) ---- */
const SSL_METHOD* mz_tls_client_method(void);
SSL_CTX*  mz_tls_CTX_new(const SSL_METHOD* method);
void      mz_tls_CTX_free(SSL_CTX* ctx);
void      mz_tls_CTX_set_verify(SSL_CTX* ctx, int mode, void* verify_callback);
int       mz_tls_CTX_set_default_verify_paths(SSL_CTX* ctx);
SSL*      mz_tls_new(SSL_CTX* ctx);
void      mz_tls_free(SSL* ssl);
int       mz_tls_set_fd(SSL* ssl, int fd);
int       mz_tls_set1_host(SSL* ssl, const char* host);
int       mz_tls_connect(SSL* ssl);
int       mz_tls_read(SSL* ssl, void* buf, int num);
int       mz_tls_write(SSL* ssl, const void* buf, int num);
int       mz_tls_get_error(const SSL* ssl, int ret_code);
/* SNI: the historical SSL_set_tlsext_host_name(ssl, name) macro expands
 * to SSL_ctrl with SSL_CTRL_SET_TLSEXT_HOSTNAME (numeric value 55) and
 * TLSEXT_NAMETYPE_host_name (numeric value 0). */
int       mz_tls_set_tlsext_host_name(SSL* ssl, const char* name);

/* ---- libcrypto error queue ---- */
unsigned long mz_tls_ERR_get_error(void);
void          mz_tls_ERR_error_string_n(unsigned long e, char* buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* MZ_TLS_H */
