/*
 * mz_zip.h — minimal, dependency-free ZIP extraction for package installs.
 *
 * Unpacks the release packages the Mozhi toolchain produces
 * (<name>.mz.pkg.zip): stored (method 0) and deflate (method 8, RFC 1951)
 * entries, central-directory driven, CRC-32 verified. Security and size
 * budgets mirror the npm launcher's zip.js reader:
 *
 *   max 4096 entries, 64 MiB per file, 128 MiB total uncompressed
 *   entry names: no absolute paths, no drive letters, no "..", no NUL
 *
 * Fail-closed: any malformed structure, checksum mismatch or budget
 * violation aborts the whole extraction (the caller removes the
 * destination directory).
 */
#ifndef MZ_ZIP_H
#define MZ_ZIP_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Extract zip_path into dest_dir (created as needed, may already exist).
 * Returns 0 on success, -1 on failure with errbuf filled (NUL-terminated). */
int mz_zip_extract(const char* zip_path, const char* dest_dir,
                   char* errbuf, size_t errcap);

#ifdef __cplusplus
}
#endif
#endif /* MZ_ZIP_H */
