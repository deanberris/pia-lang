// Calls shapes.pia's `run`, the program docs/debugging.md debugs.
#include <stdint.h>
#include <stdio.h>

// int{0..10} is a u8 in C (abi.md).
uint32_t run(uint8_t k);

int main(void) {
  printf("%u\n", run(2));
  return 0;
}
