/* Calls box.pia's `both` for debugger_test.sh. A buffer of records is one
   buffer per field: a square's sides, then a rect's ws and hs, with the
   rects' length between. */
#include <stdint.h>
#include <stdio.h>

uint32_t both(uint8_t *sq_side, uint64_t sq_len, uint8_t *rc_w, uint64_t rc_len,
              uint8_t *rc_h);

int main(void) {
  uint8_t side[1], w[1], h[1];
  printf("%u\n", both(side, 1, w, 1, h));
  return 0;
}
