// Differential test of Pia.Float.Attention against llama2.c's run.c
// (Karpathy, MIT): RoPE frequencies, RoPE rotation, KV cache storage, and
// multi-head / grouped-query attention across stories260K and stories15M
// geometries.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

float pia_rope_freq(uint64_t head_dim, uint64_t head_size);
int32_t pia_rope(float *q, uint64_t q_len, float *k, uint64_t k_len,
                 uint64_t pos, uint64_t head_size);
int32_t pia_kv_store(float *cache, uint64_t cache_len, const float *vec,
                     uint64_t vec_len, uint64_t pos, uint64_t seq_len);
int32_t pia_kv_store_t(float *cache, uint64_t cache_len, const float *vec,
                       uint64_t vec_len, uint64_t pos, uint64_t seq_len);
int32_t pia_gqa_attention(float *dst, uint64_t dst_len, float *scores,
                          uint64_t scores_len, float *probs, uint64_t probs_len,
                          float *exp_buf, uint64_t exp_len, const float *q,
                          uint64_t q_len, const float *key_cache,
                          uint64_t key_len, const float *value_cache,
                          uint64_t val_len, uint64_t pos, uint64_t seq_len,
                          uint64_t n_heads, uint64_t n_kv_heads,
                          uint64_t head_size);

// --- Reference llama2.c run.c (MIT) ---

static uint64_t rng_state = 0x123456789abcdef0ULL;
static float next_val(void) {
  rng_state ^= rng_state >> 12;
  rng_state ^= rng_state << 25;
  rng_state ^= rng_state >> 27;
  uint32_t u = (uint32_t)((rng_state * 0x2545F4914F6CDD1DULL) >> 32);
  float f = ((float)(u >> 8) / 16777216.0f) * 4.0f - 2.0f;
  return f;
}

static void ref_softmax(float *x, int size) {
  float max_val = x[0];
  for (int i = 1; i < size; i++) {
    if (x[i] > max_val)
      max_val = x[i];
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

static void ref_rope(float *q, int dim, float *k, int kv_dim, int pos,
                     int head_size) {
  for (int i = 0; i < dim; i += 2) {
    int head_dim = i % head_size;
    float freq = 1.0f / powf(10000.0f, (float)head_dim / (float)head_size);
    float val = (float)pos * freq;
    float fcr = cosf(val);
    float fci = sinf(val);
    int rotn = i < kv_dim ? 2 : 1;
    for (int v = 0; v < rotn; v++) {
      float *vec = v == 0 ? q : k;
      float v0 = vec[i];
      float v1 = vec[i + 1];
      vec[i] = v0 * fcr - v1 * fci;
      vec[i + 1] = v0 * fci + v1 * fcr;
    }
  }
}

static void ref_gqa_attention(float *xb, const float *q, const float *key_cache,
                              const float *value_cache, int pos, int seq_len,
                              int n_heads, int n_kv_heads, int head_size) {
  int kv_dim = n_kv_heads * head_size;
  int kv_mul = n_heads / n_kv_heads;
  float *att = (float *)malloc((size_t)(pos + 1) * sizeof(float));
  for (int h = 0; h < n_heads; h++) {
    const float *qh = q + h * head_size;
    int kv_h = h / kv_mul;
    for (int t = 0; t <= pos; t++) {
      const float *kt = key_cache + t * kv_dim + kv_h * head_size;
      float score = 0.0f;
      for (int i = 0; i < head_size; i++)
        score += qh[i] * kt[i];
      score /= sqrtf((float)head_size);
      att[t] = score;
    }
    ref_softmax(att, pos + 1);
    float *xbh = xb + h * head_size;
    for (int i = 0; i < head_size; i++)
      xbh[i] = 0.0f;
    for (int t = 0; t <= pos; t++) {
      const float *vt = value_cache + t * kv_dim + kv_h * head_size;
      float a = att[t];
      for (int i = 0; i < head_size; i++)
        xbh[i] += a * vt[i];
    }
  }
  free(att);
}

static int test_geometry(const char *name, int n_heads, int n_kv_heads,
                         int head_size, int seq_len, int steps) {
  int dim = n_heads * head_size;
  int kv_dim = n_kv_heads * head_size;
  int cache_len = seq_len * kv_dim;
  float *kcache_pia = (float *)calloc((size_t)cache_len, sizeof(float));
  float *vcache_pia = (float *)calloc((size_t)cache_len, sizeof(float));
  float *kcache_ref = (float *)calloc((size_t)cache_len, sizeof(float));
  float *vcache_ref = (float *)calloc((size_t)cache_len, sizeof(float));
  float *q_pia = (float *)malloc((size_t)dim * sizeof(float));
  float *q_ref = (float *)malloc((size_t)dim * sizeof(float));
  float *k_pia = (float *)malloc((size_t)kv_dim * sizeof(float));
  float *k_ref = (float *)malloc((size_t)kv_dim * sizeof(float));
  float *v_vec = (float *)malloc((size_t)kv_dim * sizeof(float));
  float *out_pia = (float *)malloc((size_t)dim * sizeof(float));
  float *out_ref = (float *)malloc((size_t)dim * sizeof(float));
  float *scores = (float *)malloc((size_t)seq_len * sizeof(float));
  float *probs = (float *)malloc((size_t)seq_len * sizeof(float));
  float *exp_buf = (float *)malloc((size_t)seq_len * sizeof(float));

  int fails = 0;
  double worst_rope = 0.0;
  double worst_attn = 0.0;

  for (int pos = 0; pos < steps; pos++) {
    for (int i = 0; i < dim; i++)
      q_pia[i] = q_ref[i] = next_val();
    for (int i = 0; i < kv_dim; i++)
      k_pia[i] = k_ref[i] = next_val();
    for (int i = 0; i < kv_dim; i++)
      v_vec[i] = next_val();

    if (pia_rope(q_pia, (uint64_t)dim, k_pia, (uint64_t)kv_dim, (uint64_t)pos,
                 (uint64_t)head_size) != 0) {
      printf("%s pos=%d: pia_rope returned error\n", name, pos);
      fails++;
    }
    ref_rope(q_ref, dim, k_ref, kv_dim, pos, head_size);

    for (int i = 0; i < dim; i++) {
      double e = fabs((double)q_pia[i] - (double)q_ref[i]);
      if (e > worst_rope)
        worst_rope = e;
      if (e > 2e-5) {
        printf("%s pos=%d q[%d]: got %g want %g (err %g)\n", name, pos, i,
               q_pia[i], q_ref[i], e);
        fails++;
      }
    }
    for (int i = 0; i < kv_dim; i++) {
      double e = fabs((double)k_pia[i] - (double)k_ref[i]);
      if (e > worst_rope)
        worst_rope = e;
      if (e > 2e-5) {
        printf("%s pos=%d k[%d]: got %g want %g (err %g)\n", name, pos, i,
               k_pia[i], k_ref[i], e);
        fails++;
      }
    }

    // Both caches are coordinate-major (kv_store_t).
    if (pia_kv_store_t(kcache_pia, (uint64_t)cache_len, k_pia,
                       (uint64_t)kv_dim, (uint64_t)pos,
                       (uint64_t)seq_len) != 0 ||
        pia_kv_store_t(vcache_pia, (uint64_t)cache_len, v_vec, (uint64_t)kv_dim,
                       (uint64_t)pos, (uint64_t)seq_len) != 0) {
      printf("%s pos=%d: pia_kv_store returned error\n", name, pos);
      fails++;
    }
    memcpy(kcache_ref + pos * kv_dim, k_ref, (size_t)kv_dim * sizeof(float));
    memcpy(vcache_ref + pos * kv_dim, v_vec, (size_t)kv_dim * sizeof(float));

    if (pia_gqa_attention(out_pia, (uint64_t)dim, scores, (uint64_t)seq_len,
                          probs, (uint64_t)seq_len, exp_buf, (uint64_t)seq_len,
                          q_pia, (uint64_t)dim, kcache_pia, (uint64_t)cache_len,
                          vcache_pia, (uint64_t)cache_len, (uint64_t)pos,
                          (uint64_t)seq_len, (uint64_t)n_heads,
                          (uint64_t)n_kv_heads, (uint64_t)head_size) != 0) {
      printf("%s pos=%d: pia_gqa_attention returned error\n", name, pos);
      fails++;
    }
    ref_gqa_attention(out_ref, q_ref, kcache_ref, vcache_ref, pos, seq_len,
                      n_heads, n_kv_heads, head_size);

    for (int i = 0; i < dim; i++) {
      double e = fabs((double)out_pia[i] - (double)out_ref[i]);
      if (e > worst_attn)
        worst_attn = e;
      if (e > 2e-5) {
        printf("%s pos=%d out[%d]: got %g want %g (err %g)\n", name, pos, i,
               out_pia[i], out_ref[i], e);
        fails++;
      }
    }
  }

  printf("%s: worst_rope=%g worst_attn=%g fails=%d\n", name, worst_rope,
         worst_attn, fails);
  free(kcache_pia);
  free(vcache_pia);
  free(kcache_ref);
  free(vcache_ref);
  free(q_pia);
  free(q_ref);
  free(k_pia);
  free(k_ref);
  free(v_vec);
  free(out_pia);
  free(out_ref);
  free(scores);
  free(probs);
  free(exp_buf);
  return fails;
}

int main(void) {
  int fails = 0;

  // Check rope_freq across head_size = 8 (stories260K) and 48 (stories15M).
  int head_sizes[] = {8, 48, 64};
  for (int h = 0; h < 3; h++) {
    int hs = head_sizes[h];
    for (int d = 0; d < hs; d += 2) {
      float got = pia_rope_freq((uint64_t)d, (uint64_t)hs);
      float want = 1.0f / powf(10000.0f, (float)d / (float)hs);
      double err = fabs((double)got - (double)want);
      if (err > 1e-6) {
        printf("rope_freq(%d, %d): got %g want %g (err %g)\n", d, hs, got, want,
               err);
        fails++;
      }
    }
  }

  // stories260K geometry: dim=64, n_heads=8, n_kv_heads=4, head_size=8,
  // seq_len=512
  fails += test_geometry("stories260K_gqa2", 8, 4, 8, 512, 24);
  // stories15M geometry: dim=288, n_heads=6, n_kv_heads=6, head_size=48,
  // seq_len=256
  fails += test_geometry("stories15M_mha", 6, 6, 48, 256, 16);
  // Stronger GQA sharing (4:1): dim=64, n_heads=8, n_kv_heads=2, head_size=8
  fails += test_geometry("gqa4", 8, 2, 8, 64, 16);

  return fails != 0;
}
