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

int32_t mv_cpu(float *, uint64_t, const float *, uint64_t, const float *,
               uint64_t);
int32_t mv_gpu(float *, uint64_t, const float *, uint64_t, const float *,
               uint64_t);

static uint64_t state = 0x9e3779b97f4a7c15ull;

// Uniform in [-1, 1).
static float next(void) {
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return (float)((double)(state >> 11) / 4503599627370496.0 - 1.0);
}

static int shape(uint64_t rows, uint64_t cols) {
  float *w = malloc(4 * rows * cols), *x = malloc(4 * cols);
  float *cpu = malloc(4 * rows), *gpu = malloc(4 * rows);
  if (!w || !x || !cpu || !gpu)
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
  printf("%5llu x %-4llu %llu rows outside the bound, %llu differ in bits "
         "from the CPU, worst GPU error %.3g of the row's magnitudes (gamma "
         "%.3g)\n",
         (unsigned long long)rows, (unsigned long long)cols,
         (unsigned long long)bad, (unsigned long long)differ, worst, gamma);
  free(w);
  free(x);
  free(cpu);
  free(gpu);
  return bad != 0;
}

int main(void) {
  int bad = 0;
  bad |= shape(1, 1);
  bad |= shape(7, 3);
  bad |= shape(288, 288);
  bad |= shape(768, 288);
  bad |= shape(288, 768);
  bad |= shape(32000, 288);
  return bad;
}
