// The litmus battery for the Apple GPU's float model (ADR 0068, sections
// 6 and 7): every kernel of float_litmus.pia on the GPU against the same
// spread on the CPU, bit for bit. The inputs are random bit patterns, so
// they cover the whole exponent range, mixed with the cases a device is
// most likely to treat differently: subnormals, zeros of both signs, the
// smallest normals, the largest finite values, infinities and NaNs. A
// difference is counted by what the CPU's result is, so a failure says
// whether the device flushes subnormals, rounds differently, or fused a
// product into a sum it was told to keep apart.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N 1000003u
#define ROW 8u

void add_cpu(const float *, uint64_t, const float *, uint64_t, float *,
             uint64_t);
int32_t add_gpu(const float *, uint64_t, const float *, uint64_t, float *,
                uint64_t);
void sub_cpu(const float *, uint64_t, const float *, uint64_t, float *,
             uint64_t);
int32_t sub_gpu(const float *, uint64_t, const float *, uint64_t, float *,
                uint64_t);
void mul_cpu(const float *, uint64_t, const float *, uint64_t, float *,
             uint64_t);
int32_t mul_gpu(const float *, uint64_t, const float *, uint64_t, float *,
                uint64_t);
void muladd_cpu(const float *, uint64_t, const float *, uint64_t, const float *,
                uint64_t, float *, uint64_t);
int32_t muladd_gpu(const float *, uint64_t, const float *, uint64_t,
                   const float *, uint64_t, float *, uint64_t);
int32_t fused_gpu(const float *, uint64_t, const float *, uint64_t,
                  const float *, uint64_t, float *, uint64_t);
void rows_cpu(const float *, uint64_t, const float *, uint64_t, float *,
              uint64_t);
int32_t rows_gpu(const float *, uint64_t, const float *, uint64_t, float *,
                 uint64_t);

static uint64_t state = 0x9e3779b97f4a7c15ull;

static uint32_t next(void) {
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return (uint32_t)(state >> 16);
}

static float from_bits(uint32_t u) {
  float f;
  memcpy(&f, &u, 4);
  return f;
}

static uint32_t bits(float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  return u;
}

// One input: a random pattern, or one of the edge classes.
static float input(void) {
  uint32_t r = next(), sign = next() & 0x80000000u;
  switch (r % 16) {
  case 0:
    return from_bits(sign | (next() & 0x007fffffu)); // subnormal
  case 1:
    return from_bits(sign); // zero
  case 2:
    return from_bits(sign | 0x00800000u | (next() & 0xffu)); // smallest normals
  case 3:
    return from_bits(sign | 0x7f7fff00u | (next() & 0xffu)); // largest finite
  case 4:
    return from_bits(sign | 0x7f800000u); // infinity
  case 5:
    return from_bits(sign | 0x7fc00000u | (next() & 0xffu)); // NaN
  case 6:
  case 7:
  case 8: // near 1
    return from_bits(sign | 0x3f000000u | (next() & 0x01ffffffu));
  case 9:
  case 10: // small normals
    return from_bits(sign | ((1u + next() % 60u) << 23) |
                     (next() & 0x007fffffu));
  default:
    return from_bits(next());
  }
}

static int subnormal(float f) {
  return f != 0.0f && fabsf(f) < 1.17549435e-38f;
}

struct counts {
  uint64_t total, nan, subnormal_out, subnormal_in, other;
};

// The cells where the GPU's bits are not the CPU's. Two NaNs agree.
static struct counts compare(const char *name, const float *cpu,
                             const float *gpu, uint64_t n, const float *a,
                             const float *b, uint64_t per) {
  struct counts c = {0, 0, 0, 0, 0};
  for (uint64_t i = 0; i < n; ++i) {
    if (bits(cpu[i]) == bits(gpu[i]) || (isnan(cpu[i]) && isnan(gpu[i])))
      continue;
    int in = 0;
    for (uint64_t j = 0; j < per; ++j)
      in |= subnormal(a[i * per + j]) || subnormal(b[i * per + j]);
    if (c.total < 5)
      fprintf(stderr, "%s[%llu]: GPU %08x (%g), CPU %08x (%g)\n", name,
              (unsigned long long)i, bits(gpu[i]), gpu[i], bits(cpu[i]),
              cpu[i]);
    ++c.total;
    if (isnan(cpu[i]) || isnan(gpu[i]))
      ++c.nan;
    else if (subnormal(cpu[i]))
      ++c.subnormal_out;
    else if (in)
      ++c.subnormal_in;
    else
      ++c.other;
  }
  printf("%-8s %llu of %llu cells differ (NaN %llu, subnormal result %llu, "
         "subnormal input %llu, other %llu)\n",
         name, (unsigned long long)c.total, (unsigned long long)n,
         (unsigned long long)c.nan, (unsigned long long)c.subnormal_out,
         (unsigned long long)c.subnormal_in, (unsigned long long)c.other);
  return c;
}

static int ran(const char *name, int32_t status) {
  if (status == 0)
    return 1;
  fprintf(stderr, "%s: the GPU run failed with %d\n", name, status);
  return 0;
}

int main(void) {
  float *a = malloc(4 * N * ROW), *b = malloc(4 * N * ROW), *d = malloc(4 * N);
  float *cpu = malloc(4 * N), *gpu = malloc(4 * N);
  if (!a || !b || !d || !cpu || !gpu)
    return 2;
  for (uint64_t i = 0; i < (uint64_t)N * ROW; ++i) {
    a[i] = input();
    b[i] = input();
  }
  for (uint64_t i = 0; i < N; ++i)
    d[i] = input();
  int bad = 0;

  add_cpu(a, N, b, N, cpu, N);
  if (!ran("add", add_gpu(a, N, b, N, gpu, N)))
    return 1;
  bad |= compare("add", cpu, gpu, N, a, b, 1).total != 0;

  sub_cpu(a, N, b, N, cpu, N);
  if (!ran("sub", sub_gpu(a, N, b, N, gpu, N)))
    return 1;
  bad |= compare("sub", cpu, gpu, N, a, b, 1).total != 0;

  mul_cpu(a, N, b, N, cpu, N);
  if (!ran("mul", mul_gpu(a, N, b, N, gpu, N)))
    return 1;
  bad |= compare("mul", cpu, gpu, N, a, b, 1).total != 0;

  muladd_cpu(a, N, b, N, d, N, cpu, N);
  if (!ran("muladd", muladd_gpu(a, N, b, N, d, N, gpu, N)))
    return 1;
  bad |= compare("muladd", cpu, gpu, N, a, b, 1).total != 0;

  // Licensed to fuse: each cell is the twice-rounded value or the fused one.
  if (!ran("fused", fused_gpu(a, N, b, N, d, N, gpu, N)))
    return 1;
  uint64_t fused = 0, neither = 0;
  for (uint64_t i = 0; i < N; ++i) {
    if (bits(gpu[i]) == bits(cpu[i]) || (isnan(gpu[i]) && isnan(cpu[i])))
      continue;
    float f = fmaf(a[i], b[i], d[i]);
    if (bits(gpu[i]) == bits(f) || (isnan(gpu[i]) && isnan(f)))
      ++fused;
    else if (neither++ < 5)
      fprintf(stderr, "fused[%llu]: GPU %08x, twice rounded %08x, fma %08x\n",
              (unsigned long long)i, bits(gpu[i]), bits(cpu[i]), bits(f));
  }
  printf("fused    %llu cells rounded once, %llu are neither value\n",
         (unsigned long long)fused, (unsigned long long)neither);
  bad |= neither != 0;

  rows_cpu(a, (uint64_t)N * ROW, b, (uint64_t)N * ROW, cpu, N);
  if (!ran("rows",
           rows_gpu(a, (uint64_t)N * ROW, b, (uint64_t)N * ROW, gpu, N)))
    return 1;
  bad |= compare("rows", cpu, gpu, N, a, b, ROW).total != 0;

  free(a);
  free(b);
  free(d);
  free(cpu);
  free(gpu);
  return bad;
}
