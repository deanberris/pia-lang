// The C entry point of the Pia B+ tree benchmark (#666): bt_run builds its
// map on Pia's default allocator, heaps over mapped pages that free and
// reuse blocks as std::map and Rust's BTreeMap do with malloc, and this
// prints the six numbers btree.cpp and btree.rs print.

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int32_t bt_run(int32_t n, uint64_t *res, int64_t rlen);

int main(int argc, char **argv) {
  long n = argc > 1 ? atol(argv[1]) : 1000;
  if (n < 1 || n > 10000000)
    abort();
  uint64_t res[6] = {0};
  if (bt_run((int32_t)n, res, 6) != 0) {
    fprintf(stderr, "out of memory\n");
    return 1;
  }
  printf("size %" PRIu64 "\nhits %" PRIu64 "\nmisses %" PRIu64
         "\nseen %" PRIu64 "\nsum %" PRIu64 "\nerased %" PRIu64 "\n",
         res[0], res[1], res[2], res[3], res[4], res[5]);
  return 0;
}
