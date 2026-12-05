/* Calls simd.pia's `lanes` for debugger_test.sh. */
#include <stdio.h>

float lanes(const float *a, float x);

int main(void) {
  float a[4] = {1, 2, 3, 4};
  printf("%g\n", lanes(a, 9));
  return 0;
}
