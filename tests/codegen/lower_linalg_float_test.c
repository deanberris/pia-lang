// Runs lower_linalg_float.pia against C (#673). The unlicensed functions
// must match C bit for bit, built with -ffp-contract=off so that C rounds
// each multiply and each add too. matmul_fused must match the same sums
// with fmaf, in the same order, which is what @fp(contract) licenses and
// nothing more. dot, under @fp(reassoc), may add in any order, so it is
// checked against the exact sum within the bound on any order of n terms.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void matmul(const float *a, const float *b, float *c);
void matmul_fused(const float *a, const float *b, float *c);
void scale_add(float s, const float *a, const float *b, float *c);
void dot(const float *a, const float *b, float *c);

static int same(float x, float y) {
  if (isnan(x) && isnan(y))
    return 1;
  uint32_t u, v;
  memcpy(&u, &x, 4);
  memcpy(&v, &y, 4);
  return u == v;
}

static int checkMatmul(const float *a, const float *b) {
  float c[16], f[16];
  for (int i = 0; i < 16; ++i)
    c[i] = f[i] = 12345.0f;
  matmul(a, b, c);
  matmul_fused(a, b, f);
  int failures = 0;
  for (int i = 0; i < 4; ++i)
    for (int j = 0; j < 4; ++j) {
      float sum = 0.0f, fused = 0.0f;
      for (int p = 0; p < 4; ++p) {
        float m = a[i * 4 + p] * b[p * 4 + j];
        sum = sum + m;
        fused = fmaf(a[i * 4 + p], b[p * 4 + j], fused);
      }
      if (!same(c[i * 4 + j], sum)) {
        fprintf(stderr, "matmul c[%d][%d] = %a, expected %a\n", i, j,
                c[i * 4 + j], sum);
        ++failures;
      }
      if (!same(f[i * 4 + j], fused)) {
        fprintf(stderr, "matmul_fused c[%d][%d] = %a, expected %a\n", i, j,
                f[i * 4 + j], fused);
        ++failures;
      }
    }
  return failures;
}

static int checkScaleAdd(float s, const float *a, const float *b) {
  float c[16];
  scale_add(s, a, b, c);
  int failures = 0;
  for (int i = 0; i < 16; ++i) {
    float m = s * a[i];
    float r = m + b[i];
    if (!same(c[i], r)) {
      fprintf(stderr, "scale_add c[%d] = %a, expected %a\n", i, c[i], r);
      ++failures;
    }
  }
  return failures;
}

static int checkDot(const float *a, const float *b) {
  float c[1] = {12345.0f};
  dot(a, b, c);
  double exact = 0.0, mag = 0.0;
  for (int i = 0; i < 64; ++i) {
    exact += (double)a[i] * b[i];
    mag += fabs((double)a[i] * b[i]);
  }
  // Any order of 64 rounded adds, products fused or not, is within
  // 65 eps of the sum of the magnitudes.
  double bound = 65.0 * 0x1p-24 * mag + 0x1p-140;
  if (fabs(c[0] - exact) > bound) {
    fprintf(stderr, "dot = %a, exact %a, bound %a\n", c[0], exact, bound);
    return 1;
  }
  return 0;
}

static float randomFloat(void) {
  // Mixed magnitudes and signs, so that rounding shows in every sum.
  float m = (float)rand() / (float)RAND_MAX - 0.5f;
  return ldexpf(m, rand() % 40 - 20);
}

int main(void) {
  float a[64], b[64];
  int failures = 0;
  const float corners[] = {0.0f,    -0.0f,    1.0f,      -1.0f, 0x1p-149f,
                           3.4e38f, INFINITY, -INFINITY, NAN};
  for (int x = 0; x < 9; ++x)
    for (int y = 0; y < 9; ++y) {
      for (int i = 0; i < 16; ++i) {
        a[i] = corners[x];
        b[i] = corners[y];
      }
      failures += checkMatmul(a, b);
      failures += checkScaleAdd(corners[x], a, b);
    }
  srand(673);
  for (int n = 0; n < 20000 && failures < 10; ++n) {
    for (int i = 0; i < 64; ++i) {
      a[i] = randomFloat();
      b[i] = randomFloat();
    }
    failures += checkMatmul(a, b);
    failures += checkScaleAdd(randomFloat(), a, b);
    failures += checkDot(a, b);
  }
  if (failures) {
    fprintf(stderr, "%d failures\n", failures);
    return 1;
  }
  printf("lower_linalg_float: all agree\n");
  return 0;
}
