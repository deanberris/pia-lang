/* Runs fn_borrowed.pia: borrowed references to functions, plain lambdas
   and lambdas that capture a scalar or a buffer (ADR 0071, section 4). */
#include <stdint.h>
#include <stdio.h>
#include <stddef.h>
uint8_t m1(uint8_t), m4(uint8_t), m5(uint8_t, uint8_t), m6(uint8_t, uint8_t);
uint32_t total(const uint8_t *, size_t, uint8_t);
int main(void) {
  if (m1(5) != 6) { printf("m1 %d\n", m1(5)); return 1; }
  if (m4(9) != 3) { printf("m4\n"); return 2; }
  if (m5(5, 9) != 7 || m5(9, 5) != 10) { printf("m5 %d %d\n", m5(5,9), m5(9,5)); return 3; }
  if (m6(5, 9) != 5 || m6(9, 5) != 5) { printf("m6\n"); return 4; }
  uint8_t xs[] = {1, 2, 3, 4};
  if (total(xs, 4, 10) != 50) { printf("total %u\n", total(xs, 4, 10)); return 5; }
  printf("fn_borrowed: all passed\n");
  return 0;
}
