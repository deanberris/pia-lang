// Runs affine_loops.pia against C (#675), bit for bit: blur at every length
// up to 70, so the whole vectors, the scalar rest and the empty case all
// run, pair (two loops fused into one) at the same lengths, matmul16 on
// random floats of mixed magnitudes, stack on random
// bytes, carry, whose iterations depend on each other, and rows for every
// row width that divides the length. Outputs have guard values past their
// end.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void blur(const float *xs, size_t n, float *dst, size_t m);
void matmul16(const float *a, size_t na, const float *b, size_t nb, float *c,
              size_t nc);
void stack(const uint8_t *src, size_t n, uint8_t *dst, size_t m);
void carry(const int32_t *xs, size_t n, int32_t *dst, size_t m);
void rows(const int32_t *src, size_t n, size_t width, int32_t *dst, size_t m);
void pair(const float *xs, size_t n, float *sums, size_t ns, float *prods,
          size_t np);

enum { Max = 70, Guard = 16 };

static int failures;

static void fail(const char *what, size_t n, size_t i) {
  if (failures++ < 10)
    fprintf(stderr, "%s at length %zu: element %zu differs\n", what, n, i);
}

static int sameFloat(float x, float y) { return memcmp(&x, &y, 4) == 0; }

static float randomFloat(void) {
  float m = (float)rand() / (float)RAND_MAX - 0.5f;
  return m * (float)(1 << (rand() % 20));
}

static void checkBlur(size_t n) {
  float xs[Max + 2], dst[Max + Guard];
  for (size_t i = 0; i < n + 2; ++i)
    xs[i] = randomFloat();
  memset(dst, 0xa5, sizeof dst);
  blur(xs, n + 2, dst, n);
  for (size_t i = 0; i < n; ++i) {
    float s = xs[i] + xs[i + 1];
    s = s + xs[i + 2];
    if (!sameFloat(dst[i], s))
      fail("blur", n, i);
  }
  for (size_t i = n * sizeof(float); i < sizeof dst; ++i)
    if (((unsigned char *)dst)[i] != 0xa5)
      fail("blur wrote past the end", n, i);
}

static void checkMatmul(void) {
  float a[256], b[256], c[256];
  for (int i = 0; i < 256; ++i) {
    a[i] = randomFloat();
    b[i] = randomFloat();
  }
  matmul16(a, 256, b, 256, c, 256);
  for (int i = 0; i < 16; ++i)
    for (int j = 0; j < 16; ++j) {
      float s = 0.0f;
      for (int p = 0; p < 16; ++p) {
        float m = a[i * 16 + p] * b[p * 16 + j];
        s = s + m;
      }
      if (!sameFloat(c[i * 16 + j], s))
        fail("matmul16", 16, (size_t)(i * 16 + j));
    }
}

static void checkPair(size_t n) {
  float xs[Max + 2], sums[Max + Guard], prods[Max + Guard];
  for (size_t i = 0; i < n + 2; ++i)
    xs[i] = randomFloat();
  memset(sums, 0xa5, sizeof sums);
  memset(prods, 0xa5, sizeof prods);
  pair(xs, n + 2, sums, n, prods, n);
  for (size_t i = 0; i < n; ++i) {
    float s = xs[i] + xs[i + 1];
    float d = xs[i + 1] - xs[i + 2];
    float p = s * d;
    if (!sameFloat(sums[i], s))
      fail("pair sums", n, i);
    if (!sameFloat(prods[i], p))
      fail("pair prods", n, i);
  }
  for (size_t i = n * sizeof(float); i < sizeof sums; ++i)
    if (((unsigned char *)sums)[i] != 0xa5 ||
        ((unsigned char *)prods)[i] != 0xa5)
      fail("pair wrote past the end", n, i);
}

static void checkStack(void) {
  uint8_t src[21 * 37], dst[20 * 37 + Guard];
  for (size_t i = 0; i < sizeof src; ++i)
    src[i] = (uint8_t)rand();
  memset(dst, 0x5a, sizeof dst);
  stack(src, sizeof src, dst, 20 * 37);
  for (size_t i = 0; i < 20 * 37; ++i) {
    unsigned s = (unsigned)src[i] + src[i + 37];
    if (dst[i] != (s > 255 ? 255 : s))
      fail("stack", 20 * 37, i);
  }
  for (size_t i = 20 * 37; i < sizeof dst; ++i)
    if (dst[i] != 0x5a)
      fail("stack wrote past the end", 20 * 37, i);
}

static void checkCarry(size_t n) {
  int32_t xs[Max], dst[Max], expected[Max];
  for (size_t i = 0; i < n; ++i) {
    xs[i] = rand() - RAND_MAX / 2;
    expected[i] = dst[i] = rand() - RAND_MAX / 2;
  }
  carry(xs, n, dst, n);
  for (size_t i = 1; i < n; ++i)
    expected[i] = (int32_t)((uint32_t)expected[i - 1] + (uint32_t)xs[i]);
  for (size_t i = 0; i < n; ++i)
    if (dst[i] != expected[i])
      fail("carry", n, i);
}

static void checkRows(size_t n) {
  int32_t src[Max], dst[Max + Guard];
  for (size_t i = 0; i < n; ++i)
    src[i] = rand() - RAND_MAX / 2;
  for (size_t width = 1; width <= n; ++width) {
    if (n % width)
      continue;
    memset(dst, 0x5a, sizeof dst);
    rows(src, n, width, dst, n);
    for (size_t i = 0; i < n; ++i)
      if (dst[i] != (int32_t)((uint32_t)src[i] * 3u))
        fail("rows", n, i);
    for (size_t i = n; i < Max + Guard; ++i)
      if (dst[i] != 0x5a5a5a5a)
        fail("rows wrote past the end", n, i);
  }
}

int main(void) {
  srand(675);
  for (int round = 0; round < 50; ++round) {
    for (size_t n = 0; n <= Max; ++n) {
      checkBlur(n);
      checkCarry(n);
      checkRows(n);
      checkPair(n);
    }
    checkMatmul();
    checkStack();
  }
  if (failures) {
    fprintf(stderr, "%d failures\n", failures);
    return 1;
  }
  printf("affine_loops: all agree\n");
  return 0;
}
