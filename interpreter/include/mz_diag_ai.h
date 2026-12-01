/*
 * mz_diag_ai.h — Free "AI Diagnosis" for Mozhi error reports.
 *
 * User-visible name: exactly "AI Diagnosis". No provider, model, or
 * tool names are ever shown to users, and no API key, account, or
 * payment is involved: the default endpoint is an anonymous,
 * keyless HTTPS service verified at release time.
 *
 * Guarantees:
 *   - transport is HTTPS (plain HTTP only for loopback test endpoints)
 *   - bounded timeout and response size; never blocks forever
 *   - only a minimal, secret-scrubbed context leaves the machine
 *   - suggestions are advisory text; nothing is ever executed or
 *     written to disk without explicit user action
 *   - any failure degrades to "AI Diagnosis unavailable" + docs link,
 *     leaving the local diagnosis untouched (same exit code)
 *
 * Configuration (environment variables; see docs/CLI.md):
 *   MOZHI_NO_AI=1         disable AI Diagnosis entirely
 *   MOZHI_AI=1            force-enable (even in JSON mode / non-TTY)
 *   MOZHI_AI_TIMEOUT_MS   request timeout (default 20000)
 *   MOZHI_AI_ENDPOINT     override endpoint (maintenance/testing)
 *   MOZHI_AI_MODEL        override model id (default nvidia/gpt-oss-20b)
 *   MOZHI_AI_MAX_CONTEXT  max source-context bytes sent (default 1200)
 */
#ifndef MZ_DIAG_AI_H
#define MZ_DIAG_AI_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>
#include <stddef.h>
#include "mz_diag.h"

typedef struct {
    int  enabled;            /* resolved from env + flags        */
    int  timeout_ms;         /* default 20000                    */
    size_t max_response;     /* response cap (default 262144)    */
    size_t max_context;      /* source context bytes (def 1200)  */
    char endpoint[512];
    char endpoint_from_env;  /* 1 when user-provided             */
    char model[128];
    char model_from_env;     /* 1 when user-provided             */
} MZAiConfig;

typedef enum {
    MZ_AI_OK = 0,
    MZ_AI_DISABLED,      /* turned off by config — print nothing     */
    MZ_AI_NO_TLS,        /* binary built without TLS support         */
    MZ_AI_NETWORK,       /* DNS / connect / TLS failure              */
    MZ_AI_TIMEOUT,
    MZ_AI_RATE_LIMITED,  /* HTTP 429                                 */
    MZ_AI_BAD_RESPONSE,  /* non-200, unparseable, or empty content   */
    MZ_AI_TOO_LARGE      /* response exceeded the size cap           */
} MZAiStatus;

/* Resolve configuration from environment + explicit overrides.
 * flags: 1=--no-ai, 2=--ai (both may be 0). */
void mz_ai_config_init(MZAiConfig* cfg, int flag_no_ai, int flag_ai);

const char* mz_ai_default_endpoint(void);

const char* mz_ai_default_model(void);

/* Short human explanation for a failure status (errbuf sized >= 128). */
const char* mz_ai_status_reason(MZAiStatus st);

/* Replace anything that looks like a credential with [REDACTED].
 * Returns a malloc'd string. */
char* mz_ai_scrub_secrets(const char* text);

/* Build the minimal AI context from the rendered diagnostics + source.
 * Caller frees. Keeps at most cfg->max_context bytes of source. */
char* mz_ai_build_context(const MZAiConfig* cfg, const MZDiagnostics* d);

/* Run an AI Diagnosis request. On MZ_AI_OK, *out_suggestion is a
 * malloc'd plain-text explanation the caller must free. errbuf (if
 * non-NULL) receives a short failure reason. */
MZAiStatus mz_ai_diagnose(const MZAiConfig* cfg, const char* context_json,
                          char** out_suggestion, char* errbuf, size_t errbuf_len);

/* Render the user-facing "AI Diagnosis" block to `out` (stderr).
 * On failure prints the unavailable notice + docs link. Never prints
 * provider/model names. */
void mz_ai_render_block(FILE* out, const MZAiConfig* cfg, MZAiStatus st,
                        const char* suggestion, const char* errbuf, int color);

#ifdef __cplusplus
}
#endif

#endif /* MZ_DIAG_AI_H */
