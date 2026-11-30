/* The externs of tests/std/test_gen_run.pia. bad_max is wrong on purpose:
   it returns a, which breaks `result >= b` whenever b > a. */
#include <stdint.h>

uint8_t max_c(uint8_t a, uint8_t b) { return a > b ? a : b; }
int8_t dec_c(int8_t d) { return (int8_t)(d - 1); }
uint8_t bad_max(uint8_t a, uint8_t b) {
  (void)b;
  return a;
}
