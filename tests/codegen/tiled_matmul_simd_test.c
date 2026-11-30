// Runs sgemm_4x16, the vector-register tile tiled_matmul_simd.pia
// generates, compiled by piac --emit=obj. The kernel adds each entry's
// products in the order of p with one fused multiply-add a step, and a
// fused multiply-add rounds once, so it must equal the chain
// acc = fmaf(a[i][p], b[p][j], acc) bit for bit. Then it prints the
// kernel's time beside sgemm_4x4's, the scalar-register tile of
// tiled_matmul.pia, as a report: nothing is checked about the times.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void sgemm_4x16(uint64_t m, uint64_t n, uint64_t k, const float *a, uint64_t na,
                const float *b, uint64_t nb, float *c, uint64_t nc);
void sgemm_4x4(uint64_t m, uint64_t n, uint64_t k, const float *a, uint64_t na,
               const float *b, uint64_t nb, float *c, uint64_t nc);

static int failures = 0;

// A fixed sequence, so a failure reproduces.
static uint64_t state = 0x9e3779b97f4a7c15u;
static uint64_t next_bits(void) {
  state = state * 6364136223846793005u + 1442695040888963407u;
  return state >> 11;
}
static float next_unit(void) {
  return (float)((double)next_bits() / (double)(1ull << 53) * 2.0 - 1.0);
}

static uint32_t bits(float x) {
  uint32_t u;
  memcpy(&u, &x, sizeof u);
  return u;
}

static void check(uint64_t m, uint64_t n, uint64_t k) {
  float *a = malloc(m * k * sizeof(float) + 1);
  float *b = malloc(k * n * sizeof(float) + 1);
  float *c = malloc(m * n * sizeof(float) + 1);
  for (uint64_t i = 0; i < m * k; ++i)
    a[i] = next_unit();
  for (uint64_t i = 0; i < k * n; ++i)
    b[i] = next_unit();
  // The kernel must write every entry, so start from values it never makes.
  for (uint64_t i = 0; i < m * n; ++i)
    c[i] = NAN;
  sgemm_4x16(m, n, k, a, m * k, b, k * n, c, m * n);
  for (uint64_t i = 0; i < m; ++i)
    for (uint64_t j = 0; j < n; ++j) {
      float want = 0.0f;
      for (uint64_t p = 0; p < k; ++p)
        want = fmaf(a[i * k + p], b[p * n + j], want);
      if (bits(c[i * n + j]) != bits(want)) {
        printf("sgemm_4x16 %llux%llux%llu: c[%llu][%llu] = %.9g, want %.9g\n",
               (unsigned long long)m, (unsigned long long)n,
               (unsigned long long)k, (unsigned long long)i,
               (unsigned long long)j, c[i * n + j], want);
        ++failures;
        goto done;
      }
    }
done:
  free(a);
  free(b);
  free(c);
}

typedef void kernel(uint64_t, uint64_t, uint64_t, const float *, uint64_t,
                    const float *, uint64_t, float *, uint64_t);

static double seconds(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

// The least of several runs, in milliseconds.
static double time_ms(kernel *f, uint64_t d, const float *a, const float *b,
                      float *c) {
  double best = 1e30;
  for (int rep = 0; rep < 7; ++rep) {
    double t0 = seconds();
    f(d, d, d, a, d * d, b, d * d, c, d * d);
    double t = seconds() - t0;
    if (t < best)
      best = t;
  }
  return best * 1e3;
}

static void report(uint64_t d) {
  float *a = malloc(d * d * sizeof(float));
  float *b = malloc(d * d * sizeof(float));
  float *c = malloc(d * d * sizeof(float));
  for (uint64_t i = 0; i < d * d; ++i) {
    a[i] = next_unit();
    b[i] = next_unit();
  }
  double vec = time_ms(sgemm_4x16, d, a, b, c);
  double scalar = time_ms(sgemm_4x4, d, a, b, c);
  double flops = 2.0 * (double)d * (double)d * (double)d;
  printf("%llux%llux%llu: sgemm_4x16 (simd) %.3f ms, %.1f GFLOP/s; "
         "sgemm_4x4 (scalar registers) %.3f ms, %.1f GFLOP/s\n",
         (unsigned long long)d, (unsigned long long)d, (unsigned long long)d,
         vec, flops / vec * 1e-6, scalar, flops / scalar * 1e-6);
  free(a);
  free(b);
  free(c);
}

int main(void) {
  static const uint64_t shapes[][3] = {
      {4, 16, 1},   {4, 16, 7},    {8, 48, 33},
      {16, 16, 64}, {64, 32, 257}, {4, 64, 0},
  };
  for (size_t s = 0; s < sizeof shapes / sizeof shapes[0]; ++s)
    check(shapes[s][0], shapes[s][1], shapes[s][2]);
  if (failures) {
    printf("%d failures\n", failures);
    return 1;
  }
  printf("tiled_matmul_simd: all shapes match\n");
  report(64);
  report(288);
  return 0;
}
