#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
int main(void) {
    uint32_t x = UINT32_C(123456789);
    for (uint64_t i = 0; i < UINT64_C(500000000); ++i)
        x = x * UINT32_C(1664525) + UINT32_C(1013904223);
    printf("%" PRIu32 "\n", x);
    return 0;
}
