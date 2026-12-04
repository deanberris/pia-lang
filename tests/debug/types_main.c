// Calls types.pia's `run` for debugger_test.sh, which stops in `g` and `f`.
#include <stdint.h>
#include <stdio.h>

// int{0..10} is a u8 in C (abi.md).
uint16_t run(uint8_t k);

int main(void) {
  printf("%d\n", (int)run(1));
  return 0;
}
