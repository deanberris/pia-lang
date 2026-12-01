// Calls lines.pia's `total` for debugger_test.sh, which stops in it.
#include <stdint.h>
#include <stdio.h>

// int{0..1000} is a u16 in C, and int{0..1000000} an i32 (abi.md).
int32_t total(uint16_t n);

int main(void) {
  printf("%d\n", (int)total(4));
  return 0;
}
