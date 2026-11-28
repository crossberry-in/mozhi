#include <stdio.h>
#include <math.h>
static double mz_identity(double x) { return x; }
int main(void) {
double mzv_n = 500000000.0;
double mzv_x = 123456789.0;
double mzv_i = 0.0;
while (((mzv_i) < (mzv_n))) {
(mzv_x = fmod(((((mzv_x) * (1664525.0))) + (1013904223.0)), 4294967296.0));
(mzv_i = ((mzv_i) + (1.0)));

}
printf("%.15g", (double)(mzv_x));
putchar('\n');
return 0;
}
