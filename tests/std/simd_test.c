// Runs every Pia.Simd op, through tests/std/Inputs/simd_ops.pia, against
// the scalar C loop, bit for bit (ADR 0087, step 2): each lane of a vector
// op rounds as the scalar op does, `fma` rounds once (C's fmaf; twice for its body), `min` and
// `max` are IEEE 754-2019's minimum and maximum, and `sum` adds the lanes
// in order, lane 0 first. The wrapping integer ops are C's unsigned
// arithmetic at the lane's width.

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

void simd_splat(float x, float *d);
float simd_lanes(const float *a, float x, float *d);
void simd_arith(const float *a, const float *b, float *d);
void simd_fma(const float *a, const float *b, const float *c, float *d);
void simd_minmax(const float *a, const float *b, float *d);
float simd_sum(const float *a);
double simd_arith64(const double *a, const double *b, double *d);
void simd_wrap32(const int32_t *a, const int32_t *b, int32_t *d);
void simd_wrap8(const uint8_t *a, const uint8_t *b, uint8_t *d);

static uint32_t bits(float x) {
  uint32_t u;
  memcpy(&u, &x, sizeof u);
  return u;
}

static uint64_t bits64(double x) {
  uint64_t u;
  memcpy(&u, &x, sizeof u);
  return u;
}

// Equal bits, or both NaN: a NaN's payload is the target's choice.
static int same(float x, float y) {
  return bits(x) == bits(y) || (isnan(x) && isnan(y));
}

static int same64(double x, double y) {
  return bits64(x) == bits64(y) || (isnan(x) && isnan(y));
}

// IEEE 754-2019 minimum and maximum: NaN in gives NaN, and -0.0 < +0.0.
static float minimum(float x, float y) {
  if (isnan(x) || isnan(y)) return NAN;
  if (x < y) return x;
  if (y < x) return y;
  return signbit(x) ? x : y;
}

static float maximum(float x, float y) {
  if (isnan(x) || isnan(y)) return NAN;
  if (x < y) return y;
  if (y < x) return x;
  return signbit(x) ? y : x;
}

static int failures = 0;

static void check(const char *op, int lane, float got, float want) {
  if (same(got, want)) return;
  fprintf(stderr, "%s lane %d: %a, expected %a\n", op, lane, got, want);
  ++failures;
}

int main(void) {
  const float values[] = {0.0f,        -0.0f,     1.0f,      -1.0f,
                          0.1f,        3.0e38f,   -3.0e38f,  1.0e-45f,
                          1.17e-38f,   INFINITY,  -INFINITY, NAN,
                          16777216.0f, 0.333333f, -2.5f,     1.0e-7f};
  const int n = sizeof values / sizeof values[0];
  for (int i = 0; i < n; ++i)
    for (int j = 0; j < n; ++j) {
      float a[4], b[4], c[4], d[16];
      for (int l = 0; l < 4; ++l) {
        a[l] = values[(i + l) % n];
        b[l] = values[(j + 3 * l) % n];
        c[l] = values[(i + j + l) % n];
      }
      simd_splat(a[1], d);
      for (int l = 0; l < 4; ++l) check("splat", l, d[l], a[1]);
      float last = simd_lanes(a, b[0], d);
      check("lane", 3, last, a[3]);
      for (int l = 0; l < 4; ++l) check("with_lane", l, d[l], l == 2 ? b[0] : a[l]);
      simd_arith(a, b, d);
      for (int l = 0; l < 4; ++l) {
        check("plus", l, d[l], a[l] + b[l]);
        check("minus", l, d[4 + l], a[l] - b[l]);
        check("times", l, d[8 + l], a[l] * b[l]);
        check("over", l, d[12 + l], a[l] / b[l]);
      }
      simd_fma(a, b, c, d);
      for (int l = 0; l < 4; ++l) check("fma", l, d[l], FMA(a[l], b[l], c[l]));
      simd_minmax(a, b, d);
      for (int l = 0; l < 4; ++l) {
        check("min", l, d[l], minimum(a[l], b[l]));
        check("max", l, d[4 + l], maximum(a[l], b[l]));
      }
      volatile float s = a[0];
      s = s + a[1];
      s = s + a[2];
      s = s + a[3];
      check("sum", 0, simd_sum(a), s);
      double x[2] = {a[0], (double)a[1] / 3.0}, y[2] = {b[0], b[1]}, p[2];
      double got = simd_arith64(x, y, p);
      volatile double q0 = (x[0] + y[0]) * x[0], q1 = (x[1] + y[1]) * x[1];
      volatile double want = q0;
      want = want + q1;
      for (int l = 0; l < 2; ++l)
        if (!same64(p[l], x[l] + y[l])) {
          fprintf(stderr, "plus f64 lane %d: %a, expected %a\n", l, p[l], x[l] + y[l]);
          ++failures;
        }
      if (!same64(got, want)) {
        fprintf(stderr, "sum f64: %a, expected %a\n", got, (double)want);
        ++failures;
      }
    }
  const uint32_t ints[] = {0u,          1u,          2u,          0xffffffffu,
                           0x7fffffffu, 0x80000000u, 0x80000001u, 0x10000u,
                           0xffffu,     46341u,      0xdeadbeefu, 3u};
  const int ni = sizeof ints / sizeof ints[0];
  for (int i = 0; i < ni; ++i)
    for (int j = 0; j < ni; ++j) {
      int32_t a[4], b[4], d[12];
      uint8_t a8[16], b8[16], d8[48];
      for (int l = 0; l < 4; ++l) {
        a[l] = (int32_t)ints[(i + l) % ni];
        b[l] = (int32_t)ints[(j + 5 * l) % ni];
      }
      for (int l = 0; l < 16; ++l) {
        a8[l] = (uint8_t)(ints[(i + l) % ni] >> (l % 4 * 8));
        b8[l] = (uint8_t)(ints[(j + 7 * l) % ni] >> (l % 3 * 8));
      }
      simd_wrap32(a, b, d);
      for (int l = 0; l < 4; ++l) {
        uint32_t x = (uint32_t)a[l], y = (uint32_t)b[l];
        if ((uint32_t)d[l] != x + y || (uint32_t)d[4 + l] != x - y ||
            (uint32_t)d[8 + l] != x * y) {
          fprintf(stderr, "wrap i32 lane %d of %08x, %08x\n", l, x, y);
          ++failures;
        }
      }
      simd_wrap8(a8, b8, d8);
      for (int l = 0; l < 16; ++l) {
        unsigned x = a8[l], y = b8[l];
        if (d8[l] != (uint8_t)(x + y) || d8[16 + l] != (uint8_t)(x - y) ||
            d8[32 + l] != (uint8_t)(x * y)) {
          fprintf(stderr, "wrap u8 lane %d of %02x, %02x\n", l, x, y);
          ++failures;
        }
      }
    }
  if (failures) fprintf(stderr, "%d failures\n", failures);
  return failures != 0;
}
