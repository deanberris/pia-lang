// Differential test of Pia.Llm.Sample against llama2.c's run.c (Karpathy, MIT).
// Checks xorshift64* bit-for-bit, argmax, multinomial, top-p, full sampling,
// and safety edge cases (n = 1, zero-probability tokens, empty cutoff).

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

// Pia C ABI declarations (slices are (ptr, len); slice of prob_index is
// (prob_ptr, len, index_ptr) per docs/codegen.md).
uint32_t pia_xorshift_u32(uint64_t *state, uint64_t state_len);
float pia_xorshift_f32(uint64_t *state, uint64_t state_len);
int64_t pia_argmax(const float *xs, uint64_t n);
int64_t pia_sample_mult(const float *probs, uint64_t n, float coin);
int64_t pia_sample_topp(const float *probs, uint64_t n, float topp, float coin,
                        float *buf_prob, uint64_t buf_len, uint64_t *buf_idx);
int64_t pia_sample_full(const float *logits, uint64_t n, float *scaled,
                        uint64_t scaled_len, float *probs, uint64_t probs_len,
                        float *exp_buf, uint64_t exp_len, float *buf_prob,
                        uint64_t buf_len, uint64_t *buf_idx, float temperature,
                        float topp, uint64_t *state, uint64_t state_len);

// --- Reference implementation from llama2.c run.c (MIT) ---

static uint32_t ref_random_u32(uint64_t *state) {
  *state ^= *state >> 12;
  *state ^= *state << 25;
  *state ^= *state >> 27;
  return (uint32_t)((*state * 0x2545F4914F6CDD1DULL) >> 32);
}

static float ref_random_f32(uint64_t *state) {
  return (ref_random_u32(state) >> 8) / 16777216.0f;
}

static int ref_argmax(const float *probabilities, int n) {
  int max_i = 0;
  float max_p = probabilities[0];
  for (int i = 1; i < n; i++) {
    if (probabilities[i] > max_p) {
      max_i = i;
      max_p = probabilities[i];
    }
  }
  return max_i;
}

static int ref_sample_mult(const float *probabilities, int n, float coin) {
  float cdf = 0.0f;
  for (int i = 0; i < n; i++) {
    cdf += probabilities[i];
    if (coin < cdf) {
      return i;
    }
  }
  return n - 1;
}

typedef struct {
  float prob;
  int index;
} RefProbIndex;

static int ref_compare(const void *a, const void *b) {
  const RefProbIndex *a_ = (const RefProbIndex *)a;
  const RefProbIndex *b_ = (const RefProbIndex *)b;
  if (a_->prob > b_->prob) return -1;
  if (a_->prob < b_->prob) return 1;
  return 0;
}

static int ref_sample_topp(const float *probabilities, int n, float topp,
                           RefProbIndex *probindex, float coin) {
  int n0 = 0;
  const float cutoff = (1.0f - topp) / (n - 1);
  for (int i = 0; i < n; i++) {
    if (probabilities[i] >= cutoff) {
      probindex[n0].index = i;
      probindex[n0].prob = probabilities[i];
      n0++;
    }
  }
  qsort(probindex, (size_t)n0, sizeof(RefProbIndex), ref_compare);
  float cumulative_prob = 0.0f;
  int last_idx = n0 - 1;
  for (int i = 0; i < n0; i++) {
    cumulative_prob += probindex[i].prob;
    if (cumulative_prob > topp) {
      last_idx = i;
      break;
    }
  }
  float r = coin * cumulative_prob;
  float cdf = 0.0f;
  for (int i = 0; i <= last_idx; i++) {
    cdf += probindex[i].prob;
    if (r < cdf) {
      return probindex[i].index;
    }
  }
  return probindex[last_idx].index;
}

static void ref_softmax(float *x, int size) {
  float max_val = x[0];
  for (int i = 1; i < size; i++) {
    if (x[i] > max_val) max_val = x[i];
  }
  float sum = 0.0f;
  for (int i = 0; i < size; i++) {
    x[i] = expf(x[i] - max_val);
    sum += x[i];
  }
  for (int i = 0; i < size; i++) {
    x[i] /= sum;
  }
}

int main(void) {
  // 1. xorshift64* bit-for-bit over multiple seeds.
  const uint64_t seeds[] = {1ULL, 42ULL, 1337ULL, 0xCAFEBABE12345678ULL};
  for (size_t s = 0; s < sizeof(seeds) / sizeof(seeds[0]); s++) {
    uint64_t pia_st = seeds[s];
    uint64_t ref_st = seeds[s];
    for (int i = 0; i < 2000; i++) {
      uint32_t g = pia_xorshift_u32(&pia_st, 1);
      uint32_t w = ref_random_u32(&ref_st);
      if (g != w || pia_st != ref_st) {
        fprintf(stderr, "xorshift_u32 mismatch at seed %zu step %d: got %u want %u\n",
                s, i, g, w);
        return 1;
      }
      float gf = pia_xorshift_f32(&pia_st, 1);
      float wf = ref_random_f32(&ref_st);
      if (gf != wf || pia_st != ref_st) {
        fprintf(stderr, "xorshift_f32 mismatch at seed %zu step %d: got %g want %g\n",
                s, i, gf, wf);
        return 2;
      }
    }
  }

  // 2. argmax on varied arrays.
  const float a1[] = {-5.0f, -1.0f, -3.0f, -1.0f};
  if (pia_argmax(a1, 4) != ref_argmax(a1, 4)) {
    fprintf(stderr, "argmax a1 failed\n");
    return 3;
  }
  const float a2[] = {42.0f};
  if (pia_argmax(a2, 1) != 0) {
    fprintf(stderr, "argmax single element failed\n");
    return 4;
  }
  const float a3[] = {0.1f, 0.2f, 0.5f, 0.9f, 0.4f};
  if (pia_argmax(a3, 5) != ref_argmax(a3, 5)) {
    fprintf(stderr, "argmax a3 failed\n");
    return 5;
  }

  // 3. sample_mult on positive distribution (matches run.c) and sparse distribution.
  const float p_pos[] = {0.05f, 0.15f, 0.30f, 0.25f, 0.20f, 0.05f};
  uint64_t st = 12345ULL;
  for (int i = 0; i < 200; i++) {
    float coin = ref_random_f32(&st);
    int64_t g = pia_sample_mult(p_pos, 6, coin);
    int w = ref_sample_mult(p_pos, 6, coin);
    if (g != w) {
      fprintf(stderr, "sample_mult mismatch at coin=%g: got %lld want %d\n",
              coin, (long long)g, w);
      return 6;
    }
  }
  // Support preservation: last entries are zero, coin near 1 must still pick index 2.
  const float p_sparse[] = {0.0f, 0.4f, 0.59f, 0.0f, 0.0f};
  int64_t gs = pia_sample_mult(p_sparse, 5, 0.9999f);
  if (gs != 2) {
    fprintf(stderr, "sample_mult support failed: got %lld want 2\n", (long long)gs);
    return 7;
  }

  // 4. sample_topp on distinct probabilities (unique sort order -> exact match with run.c).
  enum { kV = 16 };
  float logits[kV];
  float probs[kV];
  float scaled[kV];
  float exp_buf[kV];
  float buf_prob[kV];
  uint64_t buf_idx[kV];
  RefProbIndex ref_buf[kV];
  for (int i = 0; i < kV; i++) {
    logits[i] = -2.0f + 0.37f * (float)((i * 7 + 3) % kV);
    probs[i] = logits[i];
  }
  ref_softmax(probs, kV);
  const float topps[] = {0.2f, 0.5f, 0.8f, 0.9f, 0.99f};
  for (size_t t = 0; t < sizeof(topps) / sizeof(topps[0]); t++) {
    for (int i = 0; i < 100; i++) {
      float coin = ref_random_f32(&st);
      int64_t g = pia_sample_topp(probs, kV, topps[t], coin, buf_prob, kV, buf_idx);
      int w = ref_sample_topp(probs, kV, topps[t], ref_buf, coin);
      if (g != w) {
        fprintf(stderr, "sample_topp mismatch topp=%g coin=%g: got %lld want %d\n",
                topps[t], coin, (long long)g, w);
        return 8;
      }
    }
  }

  // Edge cases where run.c divides by zero or reads probindex[-1]:
  const float p_one[] = {1.0f};
  if (pia_sample_topp(p_one, 1, 0.9f, 0.5f, buf_prob, 1, buf_idx) != 0) {
    fprintf(stderr, "sample_topp n=1 failed\n");
    return 9;
  }
  float p_unif[kV];
  for (int i = 0; i < kV; i++) p_unif[i] = 1.0f / (float)kV;
  p_unif[5] += 1e-4f;
  // cutoff = (1 - 0.001) / 15 = 0.0666 > 1/16 = 0.0625 -> n0 = 0 -> falls back to argmax (5).
  int64_t g_empty = pia_sample_topp(p_unif, kV, 0.001f, 0.5f, buf_prob, kV, buf_idx);
  if (g_empty != 5) {
    fprintf(stderr, "sample_topp empty cutoff fallback failed: got %lld want 5\n",
            (long long)g_empty);
    return 10;
  }

  // 5. Full sample(): greedy, multinomial, and top-p.
  uint64_t full_st = 9999ULL;
  int64_t greedy = pia_sample_full(logits, kV, scaled, kV, probs, kV, exp_buf, kV,
                                   buf_prob, kV, buf_idx, 0.0f, 0.9f, &full_st, 1);
  if (greedy != ref_argmax(logits, kV) || full_st != 9999ULL) {
    fprintf(stderr, "sample_full greedy failed: got %lld\n", (long long)greedy);
    return 11;
  }

  uint64_t pia_s = 77777ULL;
  uint64_t ref_s = 77777ULL;
  for (int step = 0; step < 50; step++) {
    float temp = 0.8f;
    float topp = (step % 2 == 0) ? 1.0f : 0.9f;
    int64_t g = pia_sample_full(logits, kV, scaled, kV, probs, kV, exp_buf, kV,
                                buf_prob, kV, buf_idx, temp, topp, &pia_s, 1);
    float ref_p[kV];
    for (int i = 0; i < kV; i++) ref_p[i] = logits[i] / temp;
    ref_softmax(ref_p, kV);
    float coin = ref_random_f32(&ref_s);
    int w = (topp >= 1.0f) ? ref_sample_mult(ref_p, kV, coin)
                           : ref_sample_topp(ref_p, kV, topp, ref_buf, coin);
    if (g != w || pia_s != ref_s) {
      fprintf(stderr, "sample_full step %d (topp=%g) mismatch: got %lld want %d\n",
              step, topp, (long long)g, w);
      return 12;
    }
  }

  return 0;
}
