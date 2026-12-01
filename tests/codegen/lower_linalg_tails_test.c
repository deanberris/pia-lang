// Runs lower_linalg_tails.pia against C (#674): ops of 7, 37 and 129
// lanes, whose remainders are narrower vectors, masked vectors or scalar
// loops. Each output buffer is a little larger than the op's, filled with
// a guard value, so a remainder that writes past the end shows.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void add7(const int32_t *a, const int32_t *b, int32_t *c);
void scale37(float s, const float *a, float *c);
void max129(const uint8_t *a, const uint8_t *b, uint8_t *c);
void matmul37(const int32_t *a, const int32_t *b, int32_t *c);

enum { Guard = 16 };

static int guarded(const void *p, size_t n, size_t size) {
  const unsigned char *bytes = (const unsigned char *)p + n * size;
  for (size_t i = 0; i < Guard * size; ++i)
    if (bytes[i] != 0xa5)
      return 0;
  return 1;
}

static int failures;

static void fail(const char *what, int i) {
  if (failures++ < 10)
    fprintf(stderr, "%s: element %d differs\n", what, i);
}

static void run(void) {
  int32_t a7[7], b7[7], c7[7 + Guard];
  float a37[37], c37[37 + Guard];
  uint8_t a129[129], b129[129], c129[129 + Guard];
  int32_t a16[16], b148[148], c148[148 + Guard];
  for (int i = 0; i < 7; ++i) {
    a7[i] = (int32_t)((uint32_t)rand() << 16 ^ (uint32_t)rand());
    b7[i] = (int32_t)((uint32_t)rand() << 16 ^ (uint32_t)rand());
  }
  for (int i = 0; i < 37; ++i)
    a37[i] = (float)rand() / (float)RAND_MAX * 200.0f - 100.0f;
  for (int i = 0; i < 129; ++i) {
    a129[i] = (uint8_t)rand();
    b129[i] = (uint8_t)rand();
  }
  for (int i = 0; i < 16; ++i)
    a16[i] = rand() % 2001 - 1000;
  for (int i = 0; i < 148; ++i)
    b148[i] = (int32_t)((uint32_t)rand() << 16 ^ (uint32_t)rand());
  float s = (float)rand() / (float)RAND_MAX - 0.5f;
  memset(c7, 0xa5, sizeof c7);
  memset(c37, 0xa5, sizeof c37);
  memset(c129, 0xa5, sizeof c129);
  memset(c148, 0xa5, sizeof c148);

  add7(a7, b7, c7);
  scale37(s, a37, c37);
  max129(a129, b129, c129);
  matmul37(a16, b148, c148);

  for (int i = 0; i < 7; ++i)
    if (c7[i] != (int32_t)((uint32_t)a7[i] + (uint32_t)b7[i]))
      fail("add7", i);
  for (int i = 0; i < 37; ++i) {
    float m = s * a37[i];
    if (memcmp(&c37[i], &m, sizeof m) != 0)
      fail("scale37", i);
  }
  for (int i = 0; i < 129; ++i)
    if (c129[i] != (a129[i] < b129[i] ? b129[i] : a129[i]))
      fail("max129", i);
  for (int i = 0; i < 4; ++i)
    for (int j = 0; j < 37; ++j) {
      uint32_t sum = 0;
      for (int p = 0; p < 4; ++p)
        sum += (uint32_t)a16[i * 4 + p] * (uint32_t)b148[p * 37 + j];
      if (c148[i * 37 + j] != (int32_t)sum)
        fail("matmul37", i * 37 + j);
    }
  if (!guarded(c7, 7, 4))
    fail("add7 wrote past the end", 7);
  if (!guarded(c37, 37, 4))
    fail("scale37 wrote past the end", 37);
  if (!guarded(c129, 129, 1))
    fail("max129 wrote past the end", 129);
  if (!guarded(c148, 148, 4))
    fail("matmul37 wrote past the end", 148);
}

int main(void) {
  srand(674);
  for (int n = 0; n < 2000 && failures < 10; ++n)
    run();
  if (failures) {
    fprintf(stderr, "%d failures\n", failures);
    return 1;
  }
  printf("lower_linalg_tails: all agree\n");
  return 0;
}
