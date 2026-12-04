/*
 * c-package-runner.c — run a verified MZX package through the C host API.
 *
 * Build (from the bindings/ directory, with the engine built):
 *   cc -std=c11 -O2 -I include -I ../../target/release \
 *      examples/c-package-runner/c-package-runner.c \
 *      -L ../target/release -Wl,-rpath,<repo>/target/release \
 *      -lmozhi_engine -o c-package-runner
 *
 * Run:
 *   ./c-package-runner app.mzx
 */
#include "mozhi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int read_file(const char *path, uint8_t **out, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || (unsigned long)size > 16u << 20) {
        fclose(f);
        return -1;
    }
    uint8_t *bytes = malloc(size ? (size_t)size : 1);
    if (!bytes || fread(bytes, 1, (size_t)size, f) != (size_t)size) {
        free(bytes);
        fclose(f);
        return -1;
    }
    fclose(f);
    *out = bytes;
    *len = (size_t)size;
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s app.mzx\n", argv[0]);
        return 64;
    }

    /* 1. Check the linked library implements the ABI the host expects. */
    uint32_t abi = mz_runtime_abi_version();
    printf("engine ABI: %u\n", abi);
    if (abi != 1) {
        fprintf(stderr, "unexpected engine ABI %u\n", abi);
        return 1;
    }

    /* 2. Load the package bytes. */
    uint8_t *bytes = NULL;
    size_t len = 0;
    if (read_file(argv[1], &bytes, &len) != 0) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 1;
    }

    char error[256] = {0};
    mz_runtime *rt = mz_runtime_new(bytes, len, error, sizeof error);
    free(bytes);
    if (!rt) {
        fprintf(stderr, "load failed: %s\n", error);
        return 1;
    }
    printf("package loaded\n");

    /* 3. Execute. First call sizes the stdout buffer, second run captures it. */
    size_t required = 0;
    int rc = mz_runtime_run(rt, NULL, 0, &required, error, sizeof error);
    if (rc == 2 && required > 0) {
        uint8_t *out = malloc(required);
        rc = mz_runtime_run(rt, out, required, NULL, error, sizeof error);
        if (rc == 0) {
            printf("program output (%zu bytes):\n%.*s", required, (int)required,
                   (const char *)out);
        }
        free(out);
    } else if (rc == 0) {
        printf("program produced no output\n");
    }
    if (rc != 0 && rc != 2) {
        fprintf(stderr, "run failed: %s\n", error);
        mz_runtime_free(rt);
        return 1;
    }

    /* 4. Deterministic teardown. */
    mz_runtime_free(rt);
    rt = NULL;
    mz_runtime_free(NULL); /* NULL is documented as a no-op. */
    printf("runtime released\n");
    return 0;
}
