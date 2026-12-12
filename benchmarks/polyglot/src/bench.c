#include <stdio.h>
#include <stdint.h>

int main(void) {
    const int64_t n = 1000000;
    int64_t i = 1;
    int64_t total = 0;

    while (i <= n) {
        total += i;
        i++;
    }

    printf("%lld\n", (long long)total);
    return 0;
}
