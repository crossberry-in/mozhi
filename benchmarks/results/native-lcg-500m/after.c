/* Mozhi: proved int64-domain integer specialization. */
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
int main(void) {
uint32_t mzv_x = (uint32_t)UINT64_C(123456789);
uint32_t mzv_i = (uint32_t)UINT64_C(0);
{
while (((uint64_t)mzv_i < UINT64_C(500000000))) {
mzv_x = (uint32_t)((((uint64_t)mzv_x * UINT64_C(1664525)) + UINT64_C(1013904223)));
mzv_i = (uint32_t)((uint64_t)mzv_i + UINT64_C(1));
}
}
printf("%" PRIu64, (uint64_t)mzv_x);
putchar('\n');
return 0;
}
