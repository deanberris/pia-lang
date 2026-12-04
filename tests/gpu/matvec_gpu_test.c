// Pia.Float.MatvecGpu on the GPU against Pia.Float.Matvec on the CPU
// (ADR 0068, step 6), at the shapes of the 0.1.0 model's projections:
// stories15M's 288 x 288 attention weights, its 768 x 288 feed-forward
// weights and its 32000 x 288 classifier. Each output must be within the
// two proved bounds of the other: both are within gamma n of the row's
// sum of magnitudes of the exact dot product, which is computed here in
// double. The reductions are licensed to reassociate, so the bits may
// differ.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "src/runtime/metal/metal_shim.h"

int32_t mv_cpu(float *, uint64_t, const float *, uint64_t, const float *,
               uint64_t);
int32_t mv_gpu(float *, uint64_t, const float *, uint64_t, const float *,
               uint64_t);

void time_cpu(float *, uint64_t, const float *, uint64_t, const float *,
              uint64_t);
int32_t time_gpu(float *, uint64_t, const float *, uint64_t, const float *,
                 uint64_t);

static uint64_t state = 0x9e3779b97f4a7c15ull;

// Uniform in [-1, 1).
static float next(void) {
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return (float)((double)(state >> 11) / 4503599627370496.0 - 1.0);
}

static double now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

// The matrix is one slice of a larger allocation, `skew` bytes into a
// page, as one layer's weights are in a model's.
static int shape(uint64_t rows, uint64_t cols, uint64_t skew) {
  float *block = malloc(4 * rows * cols + skew), *x = malloc(4 * cols);
  float *w = block ? (float *)((char *)block + skew) : NULL;
  float *cpu = malloc(4 * rows), *gpu = malloc(4 * rows);
  if (!block || !x || !cpu || !gpu)
    return 2;
  for (uint64_t i = 0; i < rows * cols; ++i)
    w[i] = next();
  for (uint64_t i = 0; i < cols; ++i)
    x[i] = 8.0f * next();
  int32_t c = mv_cpu(cpu, rows, w, rows * cols, x, cols);
  int32_t g = mv_gpu(gpu, rows, w, rows * cols, x, cols);
  if (c != 0 || g != 0) {
    fprintf(stderr, "%llu x %llu: the CPU answered %d and the GPU %d\n",
            (unsigned long long)rows, (unsigned long long)cols, c, g);
    return 1;
  }
  // gamma n = 1.01 (n + 1) eps, and the device's step error for elements
  // within 100: flush * (100 + 100 + 6) a term.
  double gamma = 1.01 * (double)(cols + 1) * 0x1p-24;
  double slack = 1.01 * (double)cols * 1.1754944e-38 * 206.0;
  uint64_t bad = 0, differ = 0;
  double worst = 0;
  for (uint64_t r = 0; r < rows; ++r) {
    double exact = 0, mag = 0;
    for (uint64_t j = 0; j < cols; ++j) {
      double p = (double)w[r * cols + j] * x[j];
      exact += p;
      mag += fabs(p);
    }
    double bound = gamma * mag + slack;
    double eg = fabs((double)gpu[r] - exact), ec = fabs((double)cpu[r] - exact);
    differ += gpu[r] != cpu[r];
    if (mag > 0 && eg / mag > worst)
      worst = eg / mag;
    if (!(eg <= bound) || !(ec <= bound)) {
      if (bad++ < 5)
        fprintf(stderr,
                "%llu x %llu row %llu: GPU %.9g, CPU %.9g, exact %.17g, "
                "bound %.3g\n",
                (unsigned long long)rows, (unsigned long long)cols,
                (unsigned long long)r, gpu[r], cpu[r], exact, bound);
    }
  }
  // The time of one product, the best of 20 after the first: a report,
  // not a check.
  double tc = 1e30, tg = 1e30;
  uint64_t n0, b0, e0, w0, c0, n1, b1, e1, w1, c1;
  pia_gpu_run_times(&n0, &b0, &e0, &w0, &c0);
  for (int k = 0; k < 20; ++k) {
    double t0 = now_ms();
    time_cpu(cpu, rows, w, rows * cols, x, cols);
    double t1 = now_ms();
    time_gpu(gpu, rows, w, rows * cols, x, cols);
    double t2 = now_ms();
    if (t1 - t0 < tc)
      tc = t1 - t0;
    if (t2 - t1 < tg)
      tg = t2 - t1;
  }
  printf("%5llu x %-4llu at +%llu: CPU %.3f ms, GPU %.3f ms a product\n",
         (unsigned long long)rows, (unsigned long long)cols,
         (unsigned long long)skew, tc, tg);
  // Where the shim spent those 20 dispatches, a mean of each part.
  pia_gpu_run_times(&n1, &b1, &e1, &w1, &c1);
  double n = (double)(n1 - n0 ? n1 - n0 : 1) * 1e6;
  printf("%5llu x %-4llu a dispatch: bind %.3f ms, encode %.3f ms, commit "
         "and wait %.3f ms, copy back %.3f ms\n",
         (unsigned long long)rows, (unsigned long long)cols,
         (double)(b1 - b0) / n, (double)(e1 - e0) / n, (double)(w1 - w0) / n,
         (double)(c1 - c0) / n);
  printf("%5llu x %-4llu %llu rows outside the bound, %llu differ in bits "
         "from the CPU, worst GPU error %.3g of the row's magnitudes (gamma "
         "%.3g)\n",
         (unsigned long long)rows, (unsigned long long)cols,
         (unsigned long long)bad, (unsigned long long)differ, worst, gamma);
  free(block);
  free(x);
  free(cpu);
  free(gpu);
  return bad != 0;
}

int main(void) {
  int bad = 0;
  bad |= shape(1, 1, 0);
  bad |= shape(7, 3, 0);
  bad |= shape(288, 288, 0);
  bad |= shape(288, 288, 4096);
  bad |= shape(768, 288, 0);
  bad |= shape(768, 288, 4096);
  bad |= shape(288, 768, 4096);
  bad |= shape(32000, 288, 0);
  bad |= shape(32000, 288, 4096);
  return bad;
}
