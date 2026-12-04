// Runs M10's kernels written with Pia.Simd (tests/std/Inputs/simd_kernels.pia,
// ADR 0087 step 3) against C loops that round the same way, bit for bit.
//
// simd_dot keeps four partial sums, lane j adding xs[4m + j] * ys[4m + j]
// with one rounding each (fmaf; two for --lower=off), then adds the lanes in order and the
// tail with a separate multiply and add. simd_clamp_scale is
// min(max(x, 0), 1) * k with IEEE 754-2019's maximum and minimum, so -0.0
// clamps to +0.0 and a NaN stays NaN. BUILD.bazel compiles this file with
// -ffp-contract=off, so the tail's `s + x * y` is not fused here either.

#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// `fma` lowers to `math.fma`, one rounding. Its Pia body, which
// --lower=off compiles (BUILD.bazel defines PIA_BODY), rounds the product
// and then the sum; both are within the op's contract.
#ifdef PIA_BODY
#define FMA(a, b, c) ((a) * (b) + (c))
#else
#define FMA(a, b, c) fmaf(a, b, c)
#endif

float simd_dot(const float *xs, uint64_t nxs, const float *ys, uint64_t nys);
void simd_clamp_scale(const float *xs, uint64_t nxs, float k, float *dst,
                      uint64_t ndst);

static uint32_t bits(float x) {
  uint32_t u;
  memcpy(&u, &x, sizeof u);
  return u;
}

// Equal bits, or both NaN: a NaN's payload is the target's choice.
static int same(float x, float y) {
  return bits(x) == bits(y) || (isnan(x) && isnan(y));
}

static float dot(const float *xs, const float *ys, uint64_t n) {
  float acc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  uint64_t i = 0;
  for (; n - i >= 4; i += 4)
    for (int j = 0; j < 4; ++j)
      acc[j] = FMA(xs[i + j], ys[i + j], acc[j]);
  float s = ((acc[0] + acc[1]) + acc[2]) + acc[3];
  for (; i < n; ++i)
    s = s + xs[i] * ys[i];
  return s;
}

static float clamp01(float x) {
  if (isnan(x))
    return x;
  if (x > 1.0f)
    return 1.0f;
  if (x > 0.0f)
    return x;
  return 0.0f;
}

enum { kMax = 1027 };

int main(void) {
  static float xs[kMax], ys[kMax], got[kMax];
  int failures = 0;
  // Values on both sides of [0, 1], the ends, signed zeros, a subnormal,
  // infinities and a NaN for the clamp; the dot's inputs are finite and
  // vary in magnitude, so its rounding order shows.
  for (int i = 0; i < kMax; ++i) {
    xs[i] = (float)(i % 37) / 12.0f - 1.0f;
    ys[i] = (float)((i * 13) % 29) / 7.0f - 2.0f + (float)i * 1e-3f;
  }
  float specials[] = {0.0f,     -0.0f,     1.0f, 0x1p-140f, -0x1p-140f,
                      INFINITY, -INFINITY, NAN,  0.5f,      1.5f};
  // Lengths below, at and past four lanes, with every remainder.
  static const uint64_t lengths[] = {0, 1,  2,  3,  4,  5,   6,    7,   8,
                                     9, 15, 16, 17, 33, 100, 1001, kMax};
  for (size_t l = 0; l < sizeof lengths / sizeof *lengths; ++l) {
    uint64_t n = lengths[l];
    float want = dot(xs, ys, n);
    float d = simd_dot(xs, n, ys, n);
    if (!same(d, want)) {
      printf("simd_dot(n = %llu) = %a, C %a\n", (unsigned long long)n, d, want);
      ++failures;
    }
  }
  static float cs[kMax];
  memcpy(cs, xs, sizeof cs);
  for (size_t s = 0; s < sizeof specials / sizeof *specials; ++s)
    for (int i = (int)s; i < kMax; i += 11)
      cs[i] = specials[s];
  for (size_t l = 0; l < sizeof lengths / sizeof *lengths; ++l) {
    uint64_t n = lengths[l];
    float k = 2.5f;
    simd_clamp_scale(cs, n, k, got, n);
    for (uint64_t i = 0; i < n; ++i) {
      float want = clamp01(cs[i]) * k;
      if (!same(got[i], want)) {
        printf("simd_clamp_scale(n = %llu)[%llu] of %a = %a, C %a\n",
               (unsigned long long)n, (unsigned long long)i, cs[i], got[i],
               want);
        ++failures;
      }
    }
  }
  if (failures) {
    printf("%d failures\n", failures);
    return 1;
  }
  printf("simd_kernels: every kernel equals C bit for bit\n");
  return 0;
}
