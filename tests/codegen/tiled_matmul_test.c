// Runs the kernels tiled_matmul.pia generates, compiled by piac
// --emit=obj, against naive triple loops in C. The i32 kernel wraps as
// unsigned arithmetic does, so it must equal the naive product bit for
// bit. The fast f32 kernel may sum each entry in any order and fuse into
// FMAs (ADR 0012), so each entry is checked against the bound that holds
// for every order, |computed - exact| <= gamma_k * sum |a_ip * b_pj| with
// gamma_k = k u / (1 - k u) (Higham, Accuracy and Stability of Numerical
// Algorithms, 2nd ed., section 3.1), where the exact value is computed
// in a double.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

void sgemm_4x4(uint64_t m, uint64_t n, uint64_t k, const float *a,
               uint64_t na, const float *b, uint64_t nb, float *c,
               uint64_t nc);
void imatmul_4x4(uint64_t m, uint64_t n, uint64_t k, const int32_t *a,
                 uint64_t na, const int32_t *b, uint64_t nb, int32_t *c,
                 uint64_t nc);

static int failures = 0;

// A fixed sequence, so a failure reproduces.
static uint64_t state = 0x9e3779b97f4a7c15u;
static uint64_t next_bits(void) {
  state = state * 6364136223846793005u + 1442695040888963407u;
  return state >> 11;
}
static double next_unit(void) {
  return (double)next_bits() / (double)(1ull << 53) * 2.0 - 1.0;
}

static void check_sgemm(uint64_t m, uint64_t n, uint64_t k) {
  float *a = malloc(m * k * sizeof(float) + 1);
  float *b = malloc(k * n * sizeof(float) + 1);
  float *c = malloc(m * n * sizeof(float) + 1);
  for (uint64_t i = 0; i < m * k; ++i)
    a[i] = (float)next_unit();
  for (uint64_t i = 0; i < k * n; ++i)
    b[i] = (float)next_unit();
  sgemm_4x4(m, n, k, a, m * k, b, k * n, c, m * n);
  double u = ldexp(1.0, -24);
  double gamma = k * u / (1.0 - k * u);
  for (uint64_t i = 0; i < m; ++i)
    for (uint64_t j = 0; j < n; ++j) {
      // Each product of two floats is exact in a double, and the sum of k
      // of them is within k * 2^-53 of exact, far below the f32 bound.
      double exact = 0.0, magnitude = 0.0;
      for (uint64_t p = 0; p < k; ++p) {
        double t = (double)a[i * k + p] * (double)b[p * n + j];
        exact += t;
        magnitude += fabs(t);
      }
      double err = fabs((double)c[i * n + j] - exact);
      double bound = gamma * magnitude + 1e-30;
      if (!(err <= bound)) {
        printf("sgemm_4x4 %llux%llux%llu: c[%llu][%llu] = %.9g, exact %.9g, "
               "error %.3g over the bound %.3g\n",
               (unsigned long long)m, (unsigned long long)n,
               (unsigned long long)k, (unsigned long long)i,
               (unsigned long long)j, c[i * n + j], exact, err, bound);
        ++failures;
        goto done;
      }
    }
done:
  free(a);
  free(b);
  free(c);
}

static void check_imatmul(uint64_t m, uint64_t n, uint64_t k) {
  int32_t *a = malloc(m * k * sizeof(int32_t) + 1);
  int32_t *b = malloc(k * n * sizeof(int32_t) + 1);
  int32_t *c = malloc(m * n * sizeof(int32_t) + 1);
  // Full-width values, so the sums wrap.
  for (uint64_t i = 0; i < m * k; ++i)
    a[i] = (int32_t)(uint32_t)next_bits();
  for (uint64_t i = 0; i < k * n; ++i)
    b[i] = (int32_t)(uint32_t)next_bits();
  imatmul_4x4(m, n, k, a, m * k, b, k * n, c, m * n);
  for (uint64_t i = 0; i < m; ++i)
    for (uint64_t j = 0; j < n; ++j) {
      uint32_t want = 0;
      for (uint64_t p = 0; p < k; ++p)
        want += (uint32_t)a[i * k + p] * (uint32_t)b[p * n + j];
      if ((uint32_t)c[i * n + j] != want) {
        printf("imatmul_4x4 %llux%llux%llu: c[%llu][%llu] = %d, want %d\n",
               (unsigned long long)m, (unsigned long long)n,
               (unsigned long long)k, (unsigned long long)i,
               (unsigned long long)j, c[i * n + j], (int32_t)want);
        ++failures;
        goto done;
      }
    }
done:
  free(a);
  free(b);
  free(c);
}

int main(void) {
  static const uint64_t shapes[][3] = {
      {4, 4, 1}, {4, 4, 7}, {8, 12, 33}, {16, 16, 64}, {64, 32, 257}, {4, 64, 0},
  };
  for (size_t s = 0; s < sizeof shapes / sizeof shapes[0]; ++s) {
    check_sgemm(shapes[s][0], shapes[s][1], shapes[s][2]);
    check_imatmul(shapes[s][0], shapes[s][1], shapes[s][2]);
  }
  if (failures) {
    printf("%d failures\n", failures);
    return 1;
  }
  printf("tiled_matmul: all shapes match\n");
  return 0;
}
