/*
 * mz_version.h — single source of truth for the interpreter version.
 *
 * Every user-visible version string (CLI banner, --version output,
 * AI Diagnosis User-Agent and AI context payload) derives from the
 * MOZHI_VERSION macro so release bumps can never leave stale copies
 * behind (3.2.0-era strings were found lingering in mz_diag_ai.cpp
 * after the 3.3.0 release for exactly this reason).
 */
#ifndef MZ_VERSION_H
#define MZ_VERSION_H

#ifdef __cplusplus
extern "C" {
#endif

#define MOZHI_VERSION "3.14.0-alpha.1"

#ifdef __cplusplus
}
#endif

#endif /* MZ_VERSION_H */
