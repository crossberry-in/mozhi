#ifndef MZ_CONFIG_H
#define MZ_CONFIG_H

#include <stddef.h>

typedef struct {
    char project_name[256];
    char project_version[64];
    char project_entry[512];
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

#endif
