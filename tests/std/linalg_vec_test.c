// Runs tests/std/Inputs/linalg_vec.pia's Pia.Linalg ops against C loops,
// exact for integers. Built twice: from the linalg ops, vectorised in MLIR
// (src/codegen/Vectorize.h), and from the Pia bodies (--lower=off).

#include <stdint.h>
#include <stdio.h>

uint32_t vec_matmul(int32_t *x, uint64_t nx, int8_t *y, uint64_t ny, int8_t *z,
                    uint64_t nz);
uint32_t vec_matmul_odd(int32_t *x, uint64_t nx, int8_t *y, uint64_t ny,
                        int8_t *z, uint64_t nz);
uint32_t vec_plus(int32_t *x, uint64_t nx, int32_t *y, uint64_t ny, int32_t *z,
                  uint64_t nz);
uint32_t vec_fill(int32_t *x, uint64_t nx, int32_t *y, uint64_t ny);

static int failures;

static void check(const char *what, const int32_t *got, const int32_t *want,
                  int n) {
  for (int i = 0; i < n; ++i)
    if (got[i] != want[i]) {
      fprintf(stderr, "%s: element %d is %d, want %d\n", what, i, got[i],
              want[i]);
      ++failures;
      return;
    }
}

// A deterministic spread of bytes over the whole range, -128 included.
static int8_t byte(int i, int seed) {
  return (int8_t)(uint8_t)(i * 37 + seed * 101 + (i >> 3) * 11);
}

static void matmul(const char *what, int m, int k, int n,
                   uint32_t (*f)(int32_t *, uint64_t, int8_t *, uint64_t,
                                 int8_t *, uint64_t)) {
  int8_t a[8 * 32], b[32 * 16];
  int32_t c[8 * 16], want[8 * 16];
  for (int i = 0; i < m * k; ++i)
    a[i] = byte(i, 1);
  for (int i = 0; i < k * n; ++i)
    b[i] = byte(i, 2);
  for (int i = 0; i < m * n; ++i)
    c[i] = 12345; // overwritten: the op fills with zero first
  for (int i = 0; i < m; ++i)
    for (int j = 0; j < n; ++j) {
      int32_t s = 0;
      for (int p = 0; p < k; ++p)
        s += (int32_t)a[i * k + p] * (int32_t)b[p * n + j];
      want[i * n + j] = s;
    }
  if (f(c, m * n, a, m * k, b, k * n) != 1) {
    fprintf(stderr, "%s: refused its buffers\n", what);
    ++failures;
    return;
  }
  check(what, c, want, m * n);
}

int main(void) {
  matmul("vec_matmul", 8, 32, 16, vec_matmul);
  matmul("vec_matmul_odd", 6, 10, 10, vec_matmul_odd);

  int32_t x[96], y[96], z[96], want[96];
  for (int i = 0; i < 96; ++i) {
    y[i] = i * 1000 - 50000;
    z[i] = 7 - i * 13;
    x[i] = 0;
    want[i] = y[i] + z[i];
  }
  if (vec_plus(x, 96, y, 96, z, 96) != 1)
    ++failures;
  check("vec_plus", x, want, 96);

  int32_t f[21], g[32], wf[21], wg[32];
  for (int i = 0; i < 21; ++i)
    f[i] = -1, wf[i] = 5;
  for (int i = 0; i < 32; ++i)
    g[i] = -1, wg[i] = 9;
  if (vec_fill(f, 21, g, 32) != 1)
    ++failures;
  check("vec_fill 3 x 7", f, wf, 21);
  check("vec_fill 2 x 16", g, wg, 32);

  if (failures)
    return 1;
  printf("linalg_vec: all ops match C\n");
  return 0;
}
