#ifndef MZ_CONFIG_H
#define MZ_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

typedef struct {
    char project_name[256];
    char project_version[64];
    char project_entry[512];
    char build_mode[32];       /* interpreter (bundle) or native (machine code) */
    char build_output[512];    /* project-relative output file */
    int build_release;
    char build_profile[32];    /* empty: legacy release boolean; otherwise explicit profile */
    char server_host[128];
    int server_port;
    int server_read_timeout;
    long server_body_limit;
    int server_log;
    char paths_public[512];
    char paths_views[512];
    char paths_data[512];
} MzConfig;

void mz_config_init(MzConfig* cfg);
/* Returns 1 on success. On failure writes errbuf and returns 0. */
int mz_config_load(MzConfig* cfg, const char* path, char* errbuf, size_t errlen);
void mz_config_apply(const MzConfig* cfg);

#ifdef __cplusplus
}
#endif

#endif
