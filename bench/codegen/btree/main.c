// The C entry point of the Pia B+ tree benchmark (#666): lends bt_run one
// buffer per element type, which its bump allocators carve the map's node
// pools from, as std::map and Rust's BTreeMap get theirs from malloc, and
// prints the six numbers btree.cpp and btree.rs print.

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int32_t bt_run(int32_t n, uint32_t *kmem, int64_t klen, uint64_t *vmem,
               int64_t vlen, uint32_t *umem, int64_t ulen, uint64_t *zmem,
               int64_t zlen, bool *bmem, int64_t blen, uint64_t *res,
               int64_t rlen);

int main(int argc, char **argv) {
  long n = argc > 1 ? atol(argv[1]) : 1000;
  if (n < 1 || n > 10000000)
    abort();
  // BtreeMap.with_capacity's pools for n entries, ni internal nodes and nl
  // leaves, twice over so that one widening fits.
  int64_t ni = n / 16 + 16, nl = n / 4 + 2;
  int64_t klen = 2 * (10 * ni + 10 * nl), vlen = 2 * 8 * nl;
  int64_t ulen = 2 * (9 * ni + nl), zlen = 2 * (2 * ni + nl + 4);
  int64_t blen = 2 * (3 * ni + 3 * nl);
  uint32_t *k = malloc(klen * sizeof *k), *u = malloc(ulen * sizeof *u);
  uint64_t *v = malloc(vlen * sizeof *v), *z = malloc(zlen * sizeof *z);
  bool *b = malloc(blen * sizeof *b);
  uint64_t res[6] = {0};
  if (!k || !u || !v || !z || !b)
    abort();
  if (bt_run((int32_t)n, k, klen, v, vlen, u, ulen, z, zlen, b, blen, res,
             6) != 0) {
    fprintf(stderr, "out of memory\n");
    return 1;
  }
  printf("size %" PRIu64 "\nhits %" PRIu64 "\nmisses %" PRIu64
         "\nseen %" PRIu64 "\nsum %" PRIu64 "\nerased %" PRIu64 "\n",
         res[0], res[1], res[2], res[3], res[4], res[5]);
  free(k);
  free(u);
  free(v);
  free(z);
  free(b);
  return 0;
}
