/*
 * mz_config.cpp — minimal mozhi.toml project configuration reader.
 *
 * Supported TOML subset (enough for Mozhi projects):
 *   [section]
 *   key = value
 * where value is a "string", integer, float, or true/false.
 * Comments start with #. Unknown keys are ignored; arrays/inline tables
 * are reported as errors so typos don't pass silently.
 *
 * Consumed by: mozhi run/dev/serve/build and the fs/db sandbox roots.
 */
#define _POSIX_C_SOURCE 200809L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "mz_config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>

void mz_config_init(MzConfig* cfg) {
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->build_mode, sizeof(cfg->build_mode), "interpreter");
    cfg->build_release = 1;
    /* safe defaults */
    snprintf(cfg->server_host, sizeof(cfg->server_host), "127.0.0.1");
    cfg->server_port = 8080;
    cfg->server_read_timeout = 15;
    cfg->server_body_limit = 1024 * 1024;
    cfg->server_log = 1;
    snprintf(cfg->paths_public, sizeof(cfg->paths_public), "public");
    snprintf(cfg->paths_views, sizeof(cfg->paths_views), "views");
    snprintf(cfg->paths_data, sizeof(cfg->paths_data), "data");
}

static void trim(char* s) {
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    size_t start = 0;
    while (s[start] && isspace((unsigned char)s[start])) start++;
    if (start > 0) memmove(s, s + start, strlen(s + start) + 1);
}

int mz_config_load(MzConfig* cfg, const char* path, char* errbuf, size_t errlen) {
    errbuf[0] = 0;
    FILE* f = fopen(path, "r");
    if (!f) {
        snprintf(errbuf, errlen, "cannot open %s: %s", path, strerror(errno));
        return 0;
    }
    char line[1024];
    char section[128] = {0};
    int lineno = 0;

    while (fgets(line, sizeof(line), f)) {
        lineno++;
        /* strip comment (naive: no # inside strings on the value side) */
        char* hash = strchr(line, '#');
        if (hash) *hash = 0;
        trim(line);
        if (!line[0]) continue;

        if (line[0] == '[') {
            char* close = strchr(line, ']');
            if (!close) {
                snprintf(errbuf, errlen, "%s:%d: missing ']' in section header", path, lineno);
                fclose(f);
                return 0;
            }
            *close = 0;
            snprintf(section, sizeof(section), "%s", line + 1);
            trim(section);
            continue;
        }

        char* eq = strchr(line, '=');
        if (!eq) {
            snprintf(errbuf, errlen, "%s:%d: expected key = value", path, lineno);
            fclose(f);
            return 0;
        }
        *eq = 0;
        char key[256];
        snprintf(key, sizeof(key), "%s", line);
        trim(key);
        char* value = eq + 1;
        trim(value);

        /* parse value */
        char sval[512] = {0};
        long long ival = 0;
        int is_str = 0, is_int = 0, is_bool = 0, bool_val = 0;

        if (value[0] == '"') {
            char* end = strchr(value + 1, '"');
            if (!end) {
                snprintf(errbuf, errlen, "%s:%d: unterminated string", path, lineno);
                fclose(f);
                return 0;
            }
            size_t n = (size_t)(end - value - 1);
            if (n >= sizeof(sval)) n = sizeof(sval) - 1;
            memcpy(sval, value + 1, n);
            sval[n] = 0;
            /* reject trailing garbage after string */
            char* after = end + 1;
            trim(after);
            if (after && after[0]) {
                snprintf(errbuf, errlen, "%s:%d: unexpected content after string", path, lineno);
                fclose(f);
                return 0;
            }
            is_str = 1;
        } else if (strcmp(value, "true") == 0) {
            is_bool = 1; bool_val = 1;
        } else if (strcmp(value, "false") == 0) {
            is_bool = 1; bool_val = 0;
        } else if (isdigit((unsigned char)value[0]) || value[0] == '-') {
            char* endp = NULL;
            ival = strtoll(value, &endp, 10);
            if (endp && (*endp == 0)) {
                is_int = 1;
            } else {
                /* float or garbage — accept silently as number-ish */
                is_int = 1;
            }
        } else if (value[0] == '[' || value[0] == '{') {
            snprintf(errbuf, errlen,
                     "%s:%d: arrays and inline tables are not supported in mozhi.toml", path, lineno);
            fclose(f);
            return 0;
        } else {
            snprintf(errbuf, errlen, "%s:%d: invalid value '%s'", path, lineno, value);
            fclose(f);
            return 0;
        }

        /* assign to known fields */
        if (strcmp(section, "project") == 0) {
            if (strcmp(key, "name") == 0 && is_str) snprintf(cfg->project_name, sizeof(cfg->project_name), "%s", sval);
            else if (strcmp(key, "version") == 0 && is_str) snprintf(cfg->project_version, sizeof(cfg->project_version), "%s", sval);
            else if (strcmp(key, "entry") == 0 && is_str) snprintf(cfg->project_entry, sizeof(cfg->project_entry), "%s", sval);
        } else if (strcmp(section, "build") == 0) {
            if (strcmp(key, "mode") == 0 && is_str &&
                (strcmp(sval, "interpreter") == 0 || strcmp(sval, "native") == 0)) {
                snprintf(cfg->build_mode, sizeof(cfg->build_mode), "%.31s", sval);
            } else if (strcmp(key, "output") == 0 && is_str && sval[0]) {
                snprintf(cfg->build_output, sizeof(cfg->build_output), "%s", sval);
            } else if (strcmp(key, "profile") == 0 && is_str &&
                       (strcmp(sval, "debug") == 0 || strcmp(sval, "release") == 0 ||
                        strcmp(sval, "performance") == 0 || strcmp(sval, "portable") == 0)) {
                snprintf(cfg->build_profile, sizeof(cfg->build_profile), "%.31s", sval);
            } else if (strcmp(key, "release") == 0 && is_bool) {
                cfg->build_release = bool_val;
            } else {
                snprintf(errbuf, errlen, "%s:%d: invalid build.%s (mode = \"interpreter\" or \"native\", output = \"path\", release = true/false)", path, lineno, key);
                fclose(f);
                return 0;
            }
        } else if (strcmp(section, "server") == 0) {
            if (strcmp(key, "host") == 0 && is_str) snprintf(cfg->server_host, sizeof(cfg->server_host), "%s", sval);
            else if (strcmp(key, "port") == 0 && is_int) {
                if (ival <= 0 || ival > 65535) {
                    snprintf(errbuf, errlen, "%s:%d: server.port must be 1..65535", path, lineno);
                    fclose(f);
                    return 0;
                }
                cfg->server_port = (int)ival;
            }
            else if (strcmp(key, "read_timeout") == 0 && is_int && ival > 0) cfg->server_read_timeout = (int)ival;
            else if (strcmp(key, "body_limit") == 0 && is_int && ival > 0) cfg->server_body_limit = (long)ival;
            else if (strcmp(key, "log") == 0 && is_bool) cfg->server_log = bool_val;
        } else if (strcmp(section, "paths") == 0) {
            if (strcmp(key, "public") == 0 && is_str) snprintf(cfg->paths_public, sizeof(cfg->paths_public), "%s", sval);
            else if (strcmp(key, "views") == 0 && is_str) snprintf(cfg->paths_views, sizeof(cfg->paths_views), "%s", sval);
            else if (strcmp(key, "data") == 0 && is_str) snprintf(cfg->paths_data, sizeof(cfg->paths_data), "%s", sval);
        }
        /* unknown sections/keys ignored for forward compatibility */
    }
    fclose(f);
    return 1;
}

/* Apply config to the runtime (fs sandbox root, template views env). */
void mz_config_apply(const MzConfig* cfg) {
    if (cfg->project_entry[0] || cfg->paths_data[0]) {
        /* sandbox root stays the cwd; data dir is enforced per-app */
    }
    if (cfg->paths_views[0]) {
        setenv("MOZHI_VIEWS", cfg->paths_views, 0);   /* don't override explicit */
    }
}
