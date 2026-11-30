// Runs box_lease.pia, compiled by piac --emit=obj: boxes over a concept
// made through the heap's lease (ADR 0046, the 2026-11-30 amendment). An
// object too large for the line is in a block from malloc; calls through
// the box reach it, `consume` copies it out, and dropping the box drops
// the object once. `closed_c` counts each file's drops.

#include <stdint.h>
#include <stdio.h>

static int drops[8];

void closed_c(int32_t fd) {
  if (fd >= 0 && fd < 8)
    ++drops[fd];
}

uint32_t made(uint64_t k);
uint32_t small(uint8_t k);
uint32_t held(int32_t fd);
uint64_t consumed(uint64_t k);

static int expect(const char *what, long got, long want) {
  if (got == want)
    return 0;
  fprintf(stderr, "%s: got %ld, want %ld\n", what, got, want);
  return 1;
}

int main(void) {
  int bad = 0;
  bad |= expect("made", made(100), 114);
  bad |= expect("made, past the bound", made(6000), 10000);
  bad |= expect("small", small(7), 49);
  bad |= expect("held", held(3), 1);
  bad |= expect("held drops its file once", drops[3], 1);
  bad |= expect("consumed", consumed(42), 42);
  return bad;
}
