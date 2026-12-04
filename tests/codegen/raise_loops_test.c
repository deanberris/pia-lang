// Runs raise_loops.pia against C (#676), bit for bit, at every length up
// to 70, so each function's whole vectors, peeled remainder and empty case
// all run on both targets. Each output has guard values past its end.

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void scale(const float *xs, size_t n, float k, float *dst, size_t m);
void relu_add(const float *xs, size_t n, float *dst, size_t m);
void window(const int32_t *xs, size_t n, size_t lo, size_t hi, int32_t *dst,
            size_t m);
void diff(const int32_t *xs, size_t n, int32_t *dst, size_t m);
int32_t total(const int32_t *xs, size_t n);
size_t bytes(const uint8_t *xs, size_t n);
int32_t peak(const int32_t *xs, size_t n);
float dot(const float *xs, size_t n, const float *ys, size_t m);
float dot_strict(const float *xs, size_t n, const float *ys, size_t m);

enum { Max = 70, Guard = 16 };

static int failures;

static void fail(const char *what, size_t n, size_t i) {
  if (failures++ < 10)
    fprintf(stderr, "%s at length %zu: element %zu differs\n", what, n, i);
}

static int sameFloat(float x, float y) { return memcmp(&x, &y, 4) == 0; }

static float randomFloat(void) {
  // Negatives, zeros of both signs and fractions, so the select and the
  // rounding both show.
  switch (rand() % 8) {
  case 0:
    return 0.0f;
  case 1:
    return -0.0f;
  default:
    return ((float)rand() / (float)RAND_MAX - 0.5f) * 100.0f;
  }
}

static void run(size_t n) {
  float xs[Max], dst[Max + Guard], before[Max];
  int32_t ix[Max + 1], idst[Max + Guard];
  for (size_t i = 0; i < n; ++i) {
    xs[i] = randomFloat();
    before[i] = dst[i] = randomFloat();
  }
  for (size_t i = 0; i <= n; ++i)
    ix[i] = (int32_t)((uint32_t)rand() << 16 ^ (uint32_t)rand());
  float k = randomFloat();

  memset(dst + n, 0xa5, Guard * sizeof(float));
  scale(xs, n, k, dst, n);
  for (size_t i = 0; i < n; ++i) {
    float e = xs[i] * k;
    if (!sameFloat(dst[i], e))
      fail("scale", n, i);
  }
  for (size_t i = 0; i < Guard * sizeof(float); ++i)
    if (((unsigned char *)(dst + n))[i] != 0xa5)
      fail("scale wrote past the end", n, n);

  for (size_t i = 0; i < n; ++i)
    dst[i] = before[i];
  relu_add(xs, n, dst, n);
  for (size_t i = 0; i < n; ++i) {
    float r = xs[i] < 0.0f ? 0.0f : xs[i];
    float e = before[i] + r;
    if (!sameFloat(dst[i], e))
      fail("relu_add", n, i);
  }

  size_t lo = n ? (size_t)rand() % (n + 1) : 0;
  size_t hi = lo + (n - lo ? (size_t)rand() % (n - lo + 1) : 0);
  memset(idst, 0x5a, sizeof idst);
  window(ix, n, lo, hi, idst, n);
  for (size_t i = 0; i < n + Guard; ++i) {
    int32_t e = 0x5a5a5a5a;
    if (i >= lo && i < hi)
      e = (int32_t)((uint32_t)ix[i] * 3u + 1u);
    if (idst[i] != e)
      fail("window", n, i);
  }

  memset(idst, 0x5a, sizeof idst);
  diff(ix, n + 1, idst, n);
  for (size_t i = 0; i < n; ++i)
    if (idst[i] != (int32_t)((uint32_t)ix[i + 1] - (uint32_t)ix[i]))
      fail("diff", n, i);

  uint32_t sum = 0;
  for (size_t i = 0; i < n; ++i)
    sum += (uint32_t)ix[i];
  if (total(ix, n) != (int32_t)sum)
    fail("total", n, 0);

  uint8_t bx[Max];
  size_t bsum = 0;
  for (size_t i = 0; i < n; ++i)
    bsum += bx[i] = (uint8_t)rand();
  if (bytes(bx, n) != bsum)
    fail("bytes", n, 0);

  int32_t m = INT32_MIN;
  for (size_t i = 0; i < n; ++i)
    m = ix[i] > m ? ix[i] : m;
  if (peak(ix, n) != m)
    fail("peak", n, 0);

  // In order, so the strict sum agrees bit for bit. The licensed one may
  // add in any order: it is within the bound for every order of n terms
  // of at most 50 * 50 each, n * 2500 * n * 2^-24 with room to spare.
  float s = 0.0f;
  for (size_t i = 0; i < n; ++i)
    s = s + xs[i] * before[i];
  if (!sameFloat(dot_strict(xs, n, before, n), s))
    fail("dot_strict", n, 0);
  float d = dot(xs, n, before, n);
  float bound = (float)n * (float)n * 2500.0f * 0x1p-22f;
  if (!(d - s <= bound && s - d <= bound))
    fail("dot", n, 0);
}

int main(void) {
  srand(676);
  for (int round = 0; round < 50; ++round)
    for (size_t n = 0; n <= Max; ++n)
      run(n);
  if (failures) {
    fprintf(stderr, "%d failures\n", failures);
    return 1;
  }
  printf("raise_loops: all agree\n");
  return 0;
}
