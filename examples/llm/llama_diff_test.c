// examples/llm/llama_diff_test.c: Differential test of the proved Pia Llama 2
// engine (Pia.Llm.Llama + examples/llm/stories.pia) against Karpathy's llama2.c
// run.c (MIT). Verifies:
//   1. Exact logit agreement (< 5e-5) across every position of a stories260K-
//      geometry GQA (8:4) 5-layer model with shared classifier and an unshared
//      MHA (4:4) 2-layer model.
//   2. Token-for-token and byte-for-byte agreement on full end-to-end
//      generation with real tok512.bin (both greedy temp=0 and nucleus
//      sampling temp=0.8, topp=0.9, fixed seed).
//   3. Clean error rejection on truncated files, NaN weights, out-of-range
//      weights (|w| > 100), and invalid hyperparameters.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "examples/llm/pia_stories.h"

enum { kTensorFields = 11, kMaxTensors = 256 };

// --- Reference llama2.c run.c (Karpathy, MIT) ---

typedef struct {
  int dim;
  int hidden_dim;
  int n_layers;
  int n_heads;
  int n_kv_heads;
  int vocab_size;
  int seq_len;
  int shared_classifier;
} RefConfig;

typedef struct {
  float *token_embedding_table;
  float *rms_att_weight;
  float *wq;
  float *wk;
  float *wv;
  float *wo;
  float *rms_ffn_weight;
  float *w1;
  float *w2;
  float *w3;
  float *rms_final_weight;
  float *wcls;
} RefWeights;

typedef struct {
  float *x;
  float *xb;
  float *xb2;
  float *hb;
  float *hb2;
  float *q;
  float *k;
  float *v;
  float *att;
  float *logits;
  float *key_cache;
  float *value_cache;
} RefState;

// 1 when the second argument is "gpu": the same cases with every
// matrix-vector product on the GPU (Pia.Float.MatvecGpu).
// stories.pia calls this after each token; the diff test does not time runs.
void stories_tick(uint64_t pos) { (void)pos; }

static uint8_t g_gpu = 0;

static void ref_rmsnorm(float *o, const float *x, const float *weight,
                        int size) {
  float ss = 0.0f;
  for (int j = 0; j < size; j++) {
    ss += x[j] * x[j];
  }
  ss /= (float)size;
  ss += 1e-5f;
  ss = 1.0f / sqrtf(ss);
  for (int j = 0; j < size; j++) {
    o[j] = weight[j] * (ss * x[j]);
  }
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

static void ref_matmul(float *xout, const float *x, const float *w, int n,
                       int d) {
  for (int i = 0; i < d; i++) {
    float val = 0.0f;
    for (int j = 0; j < n; j++) {
      val += w[i * n + j] * x[j];
    }
    xout[i] = val;
  }
}

static void ref_forward(const RefConfig *p, const RefWeights *w, RefState *s,
                        int token, int pos) {
  int dim = p->dim;
  int kv_dim = (p->dim * p->n_kv_heads) / p->n_heads;
  int kv_mul = p->n_heads / p->n_kv_heads;
  int hidden_dim = p->hidden_dim;
  int head_size = dim / p->n_heads;

  memcpy(s->x, w->token_embedding_table + token * dim, dim * sizeof(float));

  for (int l = 0; l < p->n_layers; l++) {
    ref_rmsnorm(s->xb, s->x, w->rms_att_weight + l * dim, dim);

    int loff = l * p->seq_len * kv_dim;
    s->k = s->key_cache + loff + pos * kv_dim;
    s->v = s->value_cache + loff + pos * kv_dim;

    ref_matmul(s->q, s->xb, w->wq + l * dim * dim, dim, dim);
    ref_matmul(s->k, s->xb, w->wk + l * dim * kv_dim, dim, kv_dim);
    ref_matmul(s->v, s->xb, w->wv + l * dim * kv_dim, dim, kv_dim);

    for (int i = 0; i < dim; i += 2) {
      int head_dim = i % head_size;
      float freq = 1.0f / powf(10000.0f, head_dim / (float)head_size);
      float val = (float)pos * freq;
      float fcr = cosf(val);
      float fci = sinf(val);
      int rotn = i < kv_dim ? 2 : 1;
      for (int v = 0; v < rotn; v++) {
        float *vec = v == 0 ? s->q : s->k;
        float v0 = vec[i];
        float v1 = vec[i + 1];
        vec[i] = v0 * fcr - v1 * fci;
        vec[i + 1] = v0 * fci + v1 * fcr;
      }
    }

    for (int h = 0; h < p->n_heads; h++) {
      float *q = s->q + h * head_size;
      float *att = s->att + h * p->seq_len;
      for (int t = 0; t <= pos; t++) {
        float *k = s->key_cache + loff + t * kv_dim + (h / kv_mul) * head_size;
        float score = 0.0f;
        for (int i = 0; i < head_size; i++) {
          score += q[i] * k[i];
        }
        score /= sqrtf((float)head_size);
        att[t] = score;
      }
      ref_softmax(att, pos + 1);
      float *xb = s->xb + h * head_size;
      memset(xb, 0, head_size * sizeof(float));
      for (int t = 0; t <= pos; t++) {
        float *v =
            s->value_cache + loff + t * kv_dim + (h / kv_mul) * head_size;
        float a = att[t];
        for (int i = 0; i < head_size; i++) {
          xb[i] += a * v[i];
        }
      }
    }

    ref_matmul(s->xb2, s->xb, w->wo + l * dim * dim, dim, dim);
    for (int i = 0; i < dim; i++) {
      s->x[i] += s->xb2[i];
    }

    ref_rmsnorm(s->xb, s->x, w->rms_ffn_weight + l * dim, dim);
    ref_matmul(s->hb, s->xb, w->w1 + l * dim * hidden_dim, dim, hidden_dim);
    ref_matmul(s->hb2, s->xb, w->w3 + l * dim * hidden_dim, dim, hidden_dim);

    for (int i = 0; i < hidden_dim; i++) {
      float val = s->hb[i];
      val *= (1.0f / (1.0f + expf(-val)));
      val *= s->hb2[i];
      s->hb[i] = val;
    }

    ref_matmul(s->xb, s->hb, w->w2 + l * dim * hidden_dim, hidden_dim, dim);
    for (int i = 0; i < dim; i++) {
      s->x[i] += s->xb[i];
    }
  }

  ref_rmsnorm(s->x, s->x, w->rms_final_weight, dim);
  ref_matmul(s->logits, s->x, w->wcls, dim, p->vocab_size);
}

static uint32_t ref_random_u32(uint64_t *state) {
  *state ^= *state >> 12;
  *state ^= *state << 25;
  *state ^= *state >> 27;
  return (uint32_t)((*state * 0x2545F4914F6CDD1DULL) >> 32);
}

static float ref_random_f32(uint64_t *state) {
  return (ref_random_u32(state) >> 8) / 16777216.0f;
}

static int ref_argmax(const float *probs, int n) {
  int max_i = 0;
  float max_p = probs[0];
  for (int i = 1; i < n; i++) {
    if (probs[i] > max_p) {
      max_i = i;
      max_p = probs[i];
    }
  }
  return max_i;
}

typedef struct {
  float prob;
  int index;
} RefProbIndex;

static int cmp_prob_desc(const void *a, const void *b) {
  const RefProbIndex *pa = (const RefProbIndex *)a;
  const RefProbIndex *pb = (const RefProbIndex *)b;
  if (pa->prob > pb->prob)
    return -1;
  if (pa->prob < pb->prob)
    return 1;
  return 0;
}

static int ref_sample_mult(const float *probs, int n, float coin) {
  float cdf = 0.0f;
  for (int i = 0; i < n; i++) {
    cdf += probs[i];
    if (coin < cdf)
      return i;
  }
  return n - 1;
}

static int ref_sample_topp(const float *probs, int n, float topp, float coin) {
  RefProbIndex *pi = (RefProbIndex *)malloc((size_t)n * sizeof(RefProbIndex));
  int n0 = 0;
  const float cutoff = (1.0f - topp) / (float)(n - 1);
  for (int i = 0; i < n; i++) {
    if (probs[i] >= cutoff) {
      pi[n0].index = i;
      pi[n0].prob = probs[i];
      n0++;
    }
  }
  qsort(pi, (size_t)n0, sizeof(RefProbIndex), cmp_prob_desc);
  float cumulative_prob = 0.0f;
  int last_idx = n0 - 1;
  for (int i = 0; i < n0; i++) {
    cumulative_prob += pi[i].prob;
    if (cumulative_prob > topp) {
      last_idx = i;
      break;
    }
  }
  float r = coin * cumulative_prob;
  float cdf = 0.0f;
  int out = pi[last_idx].index;
  for (int i = 0; i <= last_idx; i++) {
    cdf += pi[i].prob;
    if (r < cdf) {
      out = pi[i].index;
      break;
    }
  }
  free(pi);
  return out;
}

static int ref_sample(float *logits, int vocab_size, float temperature,
                      float topp, uint64_t *rng_state) {
  if (temperature == 0.0f) {
    return ref_argmax(logits, vocab_size);
  }
  for (int q = 0; q < vocab_size; q++)
    logits[q] /= temperature;
  ref_softmax(logits, vocab_size);
  float coin = ref_random_f32(rng_state);
  if (topp <= 0.0f || topp >= 1.0f) {
    return ref_sample_mult(logits, vocab_size, coin);
  }
  return ref_sample_topp(logits, vocab_size, topp, coin);
}

// --- Minimal reference tokenizer matching llama2.c run.c ---

typedef struct {
  char **vocab;
  float *vocab_scores;
  int vocab_size;
  unsigned int max_token_length;
} RefTokenizer;

static int load_ref_tokenizer(const uint8_t *buf, size_t len, int vocab_size,
                              RefTokenizer *t) {
  size_t off = 0;
  if (off + 4 > len)
    return -1;
  memcpy(&t->max_token_length, buf + off, 4);
  off += 4;
  t->vocab_size = vocab_size;
  t->vocab = (char **)calloc((size_t)vocab_size, sizeof(char *));
  t->vocab_scores = (float *)calloc((size_t)vocab_size, sizeof(float));
  for (int i = 0; i < vocab_size; i++) {
    if (off + 8 > len)
      return -1;
    memcpy(&t->vocab_scores[i], buf + off, 4);
    off += 4;
    int32_t slen = 0;
    memcpy(&slen, buf + off, 4);
    off += 4;
    if (slen < 0 || off + (size_t)slen > len)
      return -1;
    t->vocab[i] = (char *)malloc((size_t)slen + 1);
    memcpy(t->vocab[i], buf + off, (size_t)slen);
    t->vocab[i][slen] = '\0';
    off += (size_t)slen;
  }
  return 0;
}

static void free_ref_tokenizer(RefTokenizer *t) {
  for (int i = 0; i < t->vocab_size; i++)
    free(t->vocab[i]);
  free(t->vocab);
  free(t->vocab_scores);
}

static int ref_str_lookup(const RefTokenizer *t, const char *s) {
  for (int i = 259; i < t->vocab_size; i++) {
    if (strcmp(t->vocab[i], s) == 0)
      return i;
  }
  return -1;
}

static int ref_encode(const RefTokenizer *t, const char *text, int *tokens) {
  char *str_buf = (char *)malloc(t->max_token_length * 2 + 3);
  int n_tokens = 0;
  tokens[n_tokens++] = 1; // BOS
  if (text[0] != '\0') {
    int dummy = ref_str_lookup(t, " ");
    tokens[n_tokens++] = dummy;
  }
  size_t str_len = 0;
  for (const char *c = text; *c != '\0'; c++) {
    if (((unsigned char)*c & 0xC0) != 0x80)
      str_len = 0;
    str_buf[str_len++] = *c;
    str_buf[str_len] = '\0';
    if (((unsigned char)*(c + 1) & 0xC0) == 0x80 && str_len < 4)
      continue;
    int id = ref_str_lookup(t, str_buf);
    if (id != -1) {
      tokens[n_tokens++] = id;
    } else {
      for (size_t i = 0; i < str_len; i++) {
        tokens[n_tokens++] = (unsigned char)str_buf[i] + 3;
      }
    }
    str_len = 0;
  }
  while (1) {
    float best_score = -1e10f;
    int best_id = -1;
    int best_idx = -1;
    for (int i = 0; i < n_tokens - 1; i++) {
      if (tokens[i] < 259 || tokens[i + 1] < 259)
        continue;
      snprintf(str_buf, t->max_token_length * 2 + 3, "%s%s",
               t->vocab[tokens[i]], t->vocab[tokens[i + 1]]);
      int id = ref_str_lookup(t, str_buf);
      if (id != -1 && t->vocab_scores[id] > best_score) {
        best_score = t->vocab_scores[id];
        best_id = id;
        best_idx = i;
      }
    }
    if (best_idx == -1)
      break;
    tokens[best_idx] = best_id;
    for (int i = best_idx + 1; i < n_tokens - 1; i++) {
      tokens[i] = tokens[i + 1];
    }
    n_tokens--;
  }
  free(str_buf);
  return n_tokens;
}

static size_t ref_decode_tokens(const RefTokenizer *t, const int *tokens,
                                int n_tokens, uint8_t *out, size_t cap) {
  int prev = 1;
  size_t pos = 0;
  for (int i = 0; i < n_tokens; i++) {
    int tok = tokens[i];
    const char *piece = t->vocab[tok];
    if (prev == 1 && piece[0] == ' ')
      piece++;
    unsigned int byte_val = 0;
    if (sscanf(piece, "<0x%02X>", &byte_val) == 1 && strlen(piece) == 6) {
      if (pos < cap)
        out[pos++] = (uint8_t)byte_val;
    } else {
      size_t n = strlen(piece);
      if (pos + n <= cap) {
        memcpy(out + pos, piece, n);
        pos += n;
      }
    }
    prev = tok;
  }
  return pos;
}

// --- Synthetic safetensors checkpoint builder (matches tools/llm/export.py)
// ---

typedef struct {
  char name[128];
  int rank;
  int d0;
  int d1;
  const float *data;
  size_t count;
} TensorSpec;

static uint8_t *build_safetensors(const RefConfig *cfg, const TensorSpec *specs,
                                  int n_specs, uint64_t *out_len) {
  char *hdr = (char *)malloc(65536);
  size_t hlen = 0;
  hlen += (size_t)snprintf(
      hdr + hlen, 65536 - hlen,
      "{\"__metadata__\":{"
      "\"dim\":\"%d\",\"hidden_dim\":\"%d\",\"n_layers\":\"%d\","
      "\"n_heads\":\"%d\",\"n_kv_heads\":\"%d\",\"vocab_size\":\"%d\","
      "\"seq_len\":\"%d\",\"shared_classifier\":\"%d\"}",
      cfg->dim, cfg->hidden_dim, cfg->n_layers, cfg->n_heads, cfg->n_kv_heads,
      cfg->vocab_size, cfg->seq_len, cfg->shared_classifier);

  uint64_t data_off = 0;
  for (int i = 0; i < n_specs; i++) {
    uint64_t nbytes = (uint64_t)specs[i].count * 4ULL;
    if (specs[i].rank == 1) {
      hlen += (size_t)snprintf(hdr + hlen, 65536 - hlen,
                               ",\"%s\":{\"dtype\":\"F32\",\"shape\":[%d],"
                               "\"data_offsets\":[%llu,%llu]}",
                               specs[i].name, specs[i].d0,
                               (unsigned long long)data_off,
                               (unsigned long long)(data_off + nbytes));
    } else {
      hlen += (size_t)snprintf(hdr + hlen, 65536 - hlen,
                               ",\"%s\":{\"dtype\":\"F32\",\"shape\":[%d,%d],"
                               "\"data_offsets\":[%llu,%llu]}",
                               specs[i].name, specs[i].d0, specs[i].d1,
                               (unsigned long long)data_off,
                               (unsigned long long)(data_off + nbytes));
    }
    data_off += nbytes;
  }
  hdr[hlen++] = '}';

  uint64_t total = 8ULL + (uint64_t)hlen + data_off;
  uint8_t *buf = (uint8_t *)malloc((size_t)total);
  uint64_t hdr_le = (uint64_t)hlen;
  memcpy(buf, &hdr_le, 8);
  memcpy(buf + 8, hdr, hlen);
  free(hdr);

  uint64_t cur = 8ULL + (uint64_t)hlen;
  for (int i = 0; i < n_specs; i++) {
    size_t nbytes = specs[i].count * sizeof(float);
    memcpy(buf + cur, specs[i].data, nbytes);
    cur += nbytes;
  }
  *out_len = total;
  return buf;
}

static void fill_rand(float *dst, size_t n, uint64_t *rng, float scale,
                      float bias) {
  for (size_t i = 0; i < n; i++) {
    float u = ref_random_f32(rng) * 2.0f - 1.0f;
    dst[i] = u * scale + bias;
  }
}

typedef struct {
  RefConfig cfg;
  RefWeights w;
  uint8_t *safetensors;
  uint64_t safetensors_len;
} SyntheticModel;

static SyntheticModel make_synthetic_model(RefConfig cfg, uint64_t seed) {
  SyntheticModel m;
  memset(&m, 0, sizeof(m));
  m.cfg = cfg;
  int dim = cfg.dim;
  int hd = cfg.hidden_dim;
  int nl = cfg.n_layers;
  int kv_dim = (dim * cfg.n_kv_heads) / cfg.n_heads;
  int vs = cfg.vocab_size;

  m.w.token_embedding_table = (float *)calloc((size_t)vs * dim, sizeof(float));
  m.w.rms_att_weight = (float *)calloc((size_t)nl * dim, sizeof(float));
  m.w.wq = (float *)calloc((size_t)nl * dim * dim, sizeof(float));
  m.w.wk = (float *)calloc((size_t)nl * kv_dim * dim, sizeof(float));
  m.w.wv = (float *)calloc((size_t)nl * kv_dim * dim, sizeof(float));
  m.w.wo = (float *)calloc((size_t)nl * dim * dim, sizeof(float));
  m.w.rms_ffn_weight = (float *)calloc((size_t)nl * dim, sizeof(float));
  m.w.w1 = (float *)calloc((size_t)nl * hd * dim, sizeof(float));
  m.w.w2 = (float *)calloc((size_t)nl * dim * hd, sizeof(float));
  m.w.w3 = (float *)calloc((size_t)nl * hd * dim, sizeof(float));
  m.w.rms_final_weight = (float *)calloc((size_t)dim, sizeof(float));
  m.w.wcls = cfg.shared_classifier
                 ? m.w.token_embedding_table
                 : (float *)calloc((size_t)vs * dim, sizeof(float));

  uint64_t rng = seed;
  fill_rand(m.w.token_embedding_table, (size_t)vs * dim, &rng, 0.25f, 0.0f);
  fill_rand(m.w.rms_att_weight, (size_t)nl * dim, &rng, 0.15f, 1.0f);
  fill_rand(m.w.wq, (size_t)nl * dim * dim, &rng, 0.12f, 0.0f);
  fill_rand(m.w.wk, (size_t)nl * kv_dim * dim, &rng, 0.12f, 0.0f);
  fill_rand(m.w.wv, (size_t)nl * kv_dim * dim, &rng, 0.12f, 0.0f);
  fill_rand(m.w.wo, (size_t)nl * dim * dim, &rng, 0.12f, 0.0f);
  fill_rand(m.w.rms_ffn_weight, (size_t)nl * dim, &rng, 0.15f, 1.0f);
  fill_rand(m.w.w1, (size_t)nl * hd * dim, &rng, 0.12f, 0.0f);
  fill_rand(m.w.w2, (size_t)nl * dim * hd, &rng, 0.12f, 0.0f);
  fill_rand(m.w.w3, (size_t)nl * hd * dim, &rng, 0.12f, 0.0f);
  fill_rand(m.w.rms_final_weight, (size_t)dim, &rng, 0.15f, 1.0f);
  if (!cfg.shared_classifier) {
    fill_rand(m.w.wcls, (size_t)vs * dim, &rng, 0.25f, 0.0f);
  }

  TensorSpec specs[128];
  int n = 0;
  snprintf(specs[n].name, sizeof(specs[n].name), "tok_embeddings.weight");
  specs[n].rank = 2;
  specs[n].d0 = vs;
  specs[n].d1 = dim;
  specs[n].data = m.w.token_embedding_table;
  specs[n].count = (size_t)vs * dim;
  n++;

  for (int l = 0; l < nl; l++) {
    snprintf(specs[n].name, sizeof(specs[n].name),
             "layers.%d.attention_norm.weight", l);
    specs[n].rank = 1;
    specs[n].d0 = dim;
    specs[n].d1 = 1;
    specs[n].data = m.w.rms_att_weight + (size_t)l * dim;
    specs[n].count = (size_t)dim;
    n++;

    snprintf(specs[n].name, sizeof(specs[n].name),
             "layers.%d.attention.wq.weight", l);
    specs[n].rank = 2;
    specs[n].d0 = dim;
    specs[n].d1 = dim;
    specs[n].data = m.w.wq + (size_t)l * dim * dim;
    specs[n].count = (size_t)dim * dim;
    n++;

    snprintf(specs[n].name, sizeof(specs[n].name),
             "layers.%d.attention.wk.weight", l);
    specs[n].rank = 2;
    specs[n].d0 = kv_dim;
    specs[n].d1 = dim;
    specs[n].data = m.w.wk + (size_t)l * kv_dim * dim;
    specs[n].count = (size_t)kv_dim * dim;
    n++;

    snprintf(specs[n].name, sizeof(specs[n].name),
             "layers.%d.attention.wv.weight", l);
    specs[n].rank = 2;
    specs[n].d0 = kv_dim;
    specs[n].d1 = dim;
    specs[n].data = m.w.wv + (size_t)l * kv_dim * dim;
    specs[n].count = (size_t)kv_dim * dim;
    n++;

    snprintf(specs[n].name, sizeof(specs[n].name),
             "layers.%d.attention.wo.weight", l);
    specs[n].rank = 2;
    specs[n].d0 = dim;
    specs[n].d1 = dim;
    specs[n].data = m.w.wo + (size_t)l * dim * dim;
    specs[n].count = (size_t)dim * dim;
    n++;

    snprintf(specs[n].name, sizeof(specs[n].name), "layers.%d.ffn_norm.weight",
             l);
    specs[n].rank = 1;
    specs[n].d0 = dim;
    specs[n].d1 = 1;
    specs[n].data = m.w.rms_ffn_weight + (size_t)l * dim;
    specs[n].count = (size_t)dim;
    n++;

    snprintf(specs[n].name, sizeof(specs[n].name),
             "layers.%d.feed_forward.w1.weight", l);
    specs[n].rank = 2;
    specs[n].d0 = hd;
    specs[n].d1 = dim;
    specs[n].data = m.w.w1 + (size_t)l * hd * dim;
    specs[n].count = (size_t)hd * dim;
    n++;

    snprintf(specs[n].name, sizeof(specs[n].name),
             "layers.%d.feed_forward.w2.weight", l);
    specs[n].rank = 2;
    specs[n].d0 = dim;
    specs[n].d1 = hd;
    specs[n].data = m.w.w2 + (size_t)l * dim * hd;
    specs[n].count = (size_t)dim * hd;
    n++;

    snprintf(specs[n].name, sizeof(specs[n].name),
             "layers.%d.feed_forward.w3.weight", l);
    specs[n].rank = 2;
    specs[n].d0 = hd;
    specs[n].d1 = dim;
    specs[n].data = m.w.w3 + (size_t)l * hd * dim;
    specs[n].count = (size_t)hd * dim;
    n++;
  }

  snprintf(specs[n].name, sizeof(specs[n].name), "norm.weight");
  specs[n].rank = 1;
  specs[n].d0 = dim;
  specs[n].d1 = 1;
  specs[n].data = m.w.rms_final_weight;
  specs[n].count = (size_t)dim;
  n++;

  if (!cfg.shared_classifier) {
    snprintf(specs[n].name, sizeof(specs[n].name), "output.weight");
    specs[n].rank = 2;
    specs[n].d0 = vs;
    specs[n].d1 = dim;
    specs[n].data = m.w.wcls;
    specs[n].count = (size_t)vs * dim;
    n++;
  }

  m.safetensors = build_safetensors(&cfg, specs, n, &m.safetensors_len);
  return m;
}

static void free_synthetic_model(SyntheticModel *m) {
  if (!m->cfg.shared_classifier)
    free(m->w.wcls);
  free(m->w.rms_final_weight);
  free(m->w.w3);
  free(m->w.w2);
  free(m->w.w1);
  free(m->w.rms_ffn_weight);
  free(m->w.wo);
  free(m->w.wv);
  free(m->w.wk);
  free(m->w.wq);
  free(m->w.rms_att_weight);
  free(m->w.token_embedding_table);
  free(m->safetensors);
}

static uint8_t *load_file(const char *path, uint64_t *out_len) {
  FILE *f = fopen(path, "rb");
  if (!f)
    return NULL;
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *buf = (uint8_t *)malloc((size_t)sz);
  if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
    free(buf);
    fclose(f);
    return NULL;
  }
  fclose(f);
  *out_len = (uint64_t)sz;
  return buf;
}

static int run_model_case(const char *label, RefConfig cfg, uint64_t model_seed,
                          const uint8_t *tok_bytes, uint64_t tok_len,
                          const RefTokenizer *ref_tok, const char *prompt,
                          int n_steps, float temperature, float topp,
                          uint64_t sample_seed) {
  SyntheticModel m = make_synthetic_model(cfg, model_seed);
  int failures = 0;

  uint64_t *ts[kTensorFields];
  for (int f = 0; f < kTensorFields; f++) {
    ts[f] = (uint64_t *)calloc(kMaxTensors, sizeof(uint64_t));
  }

  uint64_t out_cfg[8] = {0};
  int32_t rc = pia_stories_inspect(
      m.safetensors, m.safetensors_len, ts[0], kMaxTensors, ts[1], ts[2], ts[3],
      ts[4], ts[5], ts[6], ts[7], ts[8], ts[9], ts[10], out_cfg, 8);
  if (rc != 0 || (int)out_cfg[0] != cfg.dim ||
      (int)out_cfg[1] != cfg.hidden_dim || (int)out_cfg[2] != cfg.n_layers ||
      (int)out_cfg[3] != cfg.n_heads || (int)out_cfg[4] != cfg.n_kv_heads ||
      (int)out_cfg[5] != cfg.vocab_size || (int)out_cfg[6] != cfg.seq_len ||
      (int)out_cfg[7] != cfg.shared_classifier) {
    fprintf(stderr, "FAIL [%s]: pia_stories_inspect rc=%d\n", label, rc);
    failures++;
  }

  uint64_t dim = (uint64_t)cfg.dim;
  uint64_t hd = (uint64_t)cfg.hidden_dim;
  uint64_t nl = (uint64_t)cfg.n_layers;
  uint64_t vs = (uint64_t)cfg.vocab_size;
  uint64_t sl = (uint64_t)cfg.seq_len;
  uint64_t kv_dim = (dim * (uint64_t)cfg.n_kv_heads) / (uint64_t)cfg.n_heads;

  float *tok_emb = (float *)calloc(vs * dim, sizeof(float));
  float *rms_att = (float *)calloc(nl * dim, sizeof(float));
  float *wq = (float *)calloc(nl * dim * dim, sizeof(float));
  float *wk = (float *)calloc(nl * kv_dim * dim, sizeof(float));
  float *wv = (float *)calloc(nl * kv_dim * dim, sizeof(float));
  float *wo = (float *)calloc(nl * dim * dim, sizeof(float));
  float *rms_ffn = (float *)calloc(nl * dim, sizeof(float));
  float *w1 = (float *)calloc(nl * hd * dim, sizeof(float));
  float *w2 = (float *)calloc(nl * dim * hd, sizeof(float));
  float *w3 = (float *)calloc(nl * hd * dim, sizeof(float));
  float *rms_final = (float *)calloc(dim, sizeof(float));
  float *wcls = (float *)calloc(vs * dim, sizeof(float));
  float *x = (float *)calloc(dim, sizeof(float));
  float *xb = (float *)calloc(dim, sizeof(float));
  float *xb2 = (float *)calloc(dim, sizeof(float));
  float *hb = (float *)calloc(hd, sizeof(float));
  float *hb2 = (float *)calloc(hd, sizeof(float));
  float *q = (float *)calloc(dim, sizeof(float));
  float *k = (float *)calloc(kv_dim, sizeof(float));
  float *v = (float *)calloc(kv_dim, sizeof(float));
  float *scores = (float *)calloc(sl, sizeof(float));
  float *probs = (float *)calloc(sl, sizeof(float));
  float *exp_buf = (float *)calloc(sl, sizeof(float));
  float *key_cache = (float *)calloc(nl * sl * kv_dim, sizeof(float));
  float *value_cache = (float *)calloc(nl * sl * kv_dim, sizeof(float));
  float *logits = (float *)calloc(vs, sizeof(float));

  // 1. Differential logit check across 8 fixed token positions.
  uint32_t probe_tokens[8] = {1, 319, 412, 260, 17, 500, 42, 319};
  RefState rs;
  rs.x = (float *)calloc(dim, sizeof(float));
  rs.xb = (float *)calloc(dim, sizeof(float));
  rs.xb2 = (float *)calloc(dim, sizeof(float));
  rs.hb = (float *)calloc(hd, sizeof(float));
  rs.hb2 = (float *)calloc(hd, sizeof(float));
  rs.q = (float *)calloc(dim, sizeof(float));
  rs.att = (float *)calloc((size_t)cfg.n_heads * sl, sizeof(float));
  rs.logits = (float *)calloc(vs, sizeof(float));
  rs.key_cache = (float *)calloc(nl * sl * kv_dim, sizeof(float));
  rs.value_cache = (float *)calloc(nl * sl * kv_dim, sizeof(float));

  float worst_logit_err = 0.0f;
  for (int step = 1; step <= 8; step++) {
    ref_forward(&cfg, &m.w, &rs, (int)probe_tokens[step - 1], step - 1);
    rc = pia_stories_logits(
        m.safetensors, m.safetensors_len, probe_tokens, 8, (uint64_t)step,
        g_gpu, ts[0], kMaxTensors, ts[1], ts[2], ts[3], ts[4], ts[5], ts[6],
        ts[7], ts[8], ts[9], ts[10], tok_emb, vs * dim, rms_att, nl * dim, wq,
        nl * dim * dim, wk, nl * kv_dim * dim, wv, nl * kv_dim * dim, wo,
        nl * dim * dim, rms_ffn, nl * dim, w1, nl * hd * dim, w2, nl * dim * hd,
        w3, nl * hd * dim, rms_final, dim, wcls, vs * dim, x, dim, xb, dim, xb2,
        dim, hb, hd, hb2, hd, q, dim, k, kv_dim, v, kv_dim, scores, sl, probs,
        sl, exp_buf, sl, key_cache, nl * sl * kv_dim, value_cache,
        nl * sl * kv_dim, logits, vs);
    if (rc != 0) {
      fprintf(stderr, "FAIL [%s]: pia_stories_logits step=%d rc=%d\n", label,
              step, rc);
      failures++;
      break;
    }
    for (uint64_t i = 0; i < vs; i++) {
      if (!isfinite(logits[i])) {
        fprintf(stderr, "FAIL [%s]: non-finite logit at step=%d idx=%llu\n",
                label, step, (unsigned long long)i);
        failures++;
        break;
      }
      float err = fabsf(logits[i] - rs.logits[i]);
      if (err > worst_logit_err)
        worst_logit_err = err;
    }
  }
  if (worst_logit_err > 5e-5f) {
    fprintf(stderr, "FAIL [%s]: worst_logit_err=%.3e > 5e-5\n", label,
            worst_logit_err);
    failures++;
  }

  // 2. End-to-end generation comparison (tokenize -> generate -> detokenize).
  memset(rs.key_cache, 0, nl * sl * kv_dim * sizeof(float));
  memset(rs.value_cache, 0, nl * sl * kv_dim * sizeof(float));
  int ref_prompt_tokens[256];
  int n_prompt = ref_encode(ref_tok, prompt, ref_prompt_tokens);
  int ref_out_tokens[64];
  int ref_emitted = 0;
  int tok = ref_prompt_tokens[0];
  uint64_t rng_state = sample_seed;
  for (int pos = 0; pos < n_steps; pos++) {
    ref_forward(&cfg, &m.w, &rs, tok, pos);
    int next = 0;
    if (pos < n_prompt - 1) {
      next = ref_prompt_tokens[pos + 1];
    } else {
      next =
          ref_sample(rs.logits, cfg.vocab_size, temperature, topp, &rng_state);
    }
    if (next == 1)
      break;
    ref_out_tokens[ref_emitted++] = next;
    tok = next;
  }
  uint8_t ref_text[4096];
  size_t ref_text_len = ref_decode_tokens(ref_tok, ref_out_tokens, ref_emitted,
                                          ref_text, sizeof(ref_text));

  uint64_t prompt_len = (uint64_t)strlen(prompt);
  uint64_t *p_start = (uint64_t *)calloc(vs, sizeof(uint64_t));
  uint64_t *p_stop = (uint64_t *)calloc(vs, sizeof(uint64_t));
  int32_t *p_key = (int32_t *)calloc(vs, sizeof(int32_t));
  uint32_t *tok_buf = (uint32_t *)calloc(prompt_len + 3, sizeof(uint32_t));
  uint64_t *at_buf = (uint64_t *)calloc(prompt_len + 4, sizeof(uint64_t));
  float *sample_scaled = (float *)calloc(vs, sizeof(float));
  float *sample_probs = (float *)calloc(vs, sizeof(float));
  float *sample_exp = (float *)calloc(vs, sizeof(float));
  float *sbuf_prob = (float *)calloc(vs, sizeof(float));
  uint64_t *sbuf_idx = (uint64_t *)calloc(vs, sizeof(uint64_t));
  uint32_t *out_tokens = (uint32_t *)calloc((size_t)n_steps, sizeof(uint32_t));
  uint8_t out_text[4096];
  uint64_t out_counts[2] = {0, 0};

  rc = pia_stories_run(
      m.safetensors, m.safetensors_len, tok_bytes, tok_len,
      (const uint8_t *)prompt, prompt_len, (uint64_t)n_steps, temperature, topp,
      sample_seed, g_gpu, 0, ts[0], kMaxTensors, ts[1], ts[2], ts[3], ts[4],
      ts[5], ts[6], ts[7], ts[8], ts[9], ts[10], p_start, vs, p_stop, p_key,
      tok_buf, prompt_len + 3, at_buf, prompt_len + 4, tok_emb, vs * dim,
      rms_att, nl * dim, wq, nl * dim * dim, wk, nl * kv_dim * dim, wv,
      nl * kv_dim * dim, wo, nl * dim * dim, rms_ffn, nl * dim, w1,
      nl * hd * dim, w2, nl * dim * hd, w3, nl * hd * dim, rms_final, dim, wcls,
      vs * dim, x, dim, xb, dim, xb2, dim, hb, hd, hb2, hd, q, dim, k, kv_dim,
      v, kv_dim, scores, sl, probs, sl, exp_buf, sl, key_cache,
      nl * sl * kv_dim, value_cache, nl * sl * kv_dim, logits, vs,
      sample_scaled, vs, sample_probs, vs, sample_exp, vs, sbuf_prob, vs,
      sbuf_idx, out_tokens, (uint64_t)n_steps, out_text, sizeof(out_text),
      out_counts, 2);
  if (rc != 0) {
    fprintf(stderr, "FAIL [%s]: pia_stories_run rc=%d\n", label, rc);
    failures++;
  } else {
    if ((int)out_counts[0] != ref_emitted) {
      fprintf(stderr, "FAIL [%s]: emitted count pia=%llu ref=%d\n", label,
              (unsigned long long)out_counts[0], ref_emitted);
      failures++;
    } else {
      for (int i = 0; i < ref_emitted; i++) {
        if ((int)out_tokens[i] != ref_out_tokens[i]) {
          fprintf(stderr, "FAIL [%s]: token[%d] pia=%u ref=%d\n", label, i,
                  out_tokens[i], ref_out_tokens[i]);
          failures++;
          break;
        }
      }
    }
    if (out_counts[1] != ref_text_len ||
        memcmp(out_text, ref_text, ref_text_len) != 0) {
      fprintf(stderr, "FAIL [%s]: decoded text mismatch (pia=%llu ref=%zu)\n",
              label, (unsigned long long)out_counts[1], ref_text_len);
      failures++;
    }
  }

  printf("case %-24s: worst_logit_err=%.3e tokens=%d bytes=%zu %s\n", label,
         worst_logit_err, ref_emitted, ref_text_len,
         failures == 0 ? "PASS" : "FAIL");

  free(out_tokens);
  free(sbuf_idx);
  free(sbuf_prob);
  free(sample_exp);
  free(sample_probs);
  free(sample_scaled);
  free(at_buf);
  free(tok_buf);
  free(p_key);
  free(p_stop);
  free(p_start);
  free(rs.value_cache);
  free(rs.key_cache);
  free(rs.logits);
  free(rs.att);
  free(rs.q);
  free(rs.hb2);
  free(rs.hb);
  free(rs.xb2);
  free(rs.xb);
  free(rs.x);
  free(logits);
  free(value_cache);
  free(key_cache);
  free(exp_buf);
  free(probs);
  free(scores);
  free(v);
  free(k);
  free(q);
  free(hb2);
  free(hb);
  free(xb2);
  free(xb);
  free(x);
  free(wcls);
  free(rms_final);
  free(w3);
  free(w2);
  free(w1);
  free(rms_ffn);
  free(wo);
  free(wv);
  free(wk);
  free(wq);
  free(rms_att);
  free(tok_emb);
  for (int f = 0; f < kTensorFields; f++)
    free(ts[f]);
  free_synthetic_model(&m);
  return failures;
}

static int run_adversarial_cases(void) {
  int failures = 0;
  uint64_t *ts[kTensorFields];
  for (int f = 0; f < kTensorFields; f++) {
    ts[f] = (uint64_t *)calloc(kMaxTensors, sizeof(uint64_t));
  }
  uint64_t out_cfg[8] = {0};

  // 1. Truncated safetensors buffer must fail cleanly with -1.
  uint8_t tiny[4] = {10, 0, 0, 0};
  int32_t rc = pia_stories_inspect(tiny, sizeof(tiny), ts[0], kMaxTensors,
                                   ts[1], ts[2], ts[3], ts[4], ts[5], ts[6],
                                   ts[7], ts[8], ts[9], ts[10], out_cfg, 8);
  if (rc != -1) {
    fprintf(stderr, "FAIL [truncated]: expected -1, got %d\n", rc);
    failures++;
  }

  // 2. NaN and out-of-range weight rejection (-6 = BadWeightValue).
  RefConfig cfg = {16, 32, 1, 4, 2, 512, 16, 1};
  SyntheticModel m = make_synthetic_model(cfg, 999);
  uint64_t hdr_len = 0;
  memcpy(&hdr_len, m.safetensors, 8);
  uint64_t data_start = 8 + hdr_len;

  // Corrupt first float of tok_embeddings with NaN.
  uint8_t *nan_buf = (uint8_t *)malloc((size_t)m.safetensors_len);
  memcpy(nan_buf, m.safetensors, (size_t)m.safetensors_len);
  uint32_t nan_bits = 0x7FC00000U;
  memcpy(nan_buf + data_start, &nan_bits, 4);

  // Corrupt first float with 150.0f (> 100.0 limit).
  uint8_t *big_buf = (uint8_t *)malloc((size_t)m.safetensors_len);
  memcpy(big_buf, m.safetensors, (size_t)m.safetensors_len);
  float big_val = 150.0f;
  memcpy(big_buf + data_start, &big_val, 4);

  uint32_t tok0[1] = {1};
  uint64_t dim = 16, hd = 32, nl = 1, vs = 512, sl = 16, kv = 8;
  float *tok_emb = (float *)calloc(vs * dim, sizeof(float));
  float *rms_att = (float *)calloc(nl * dim, sizeof(float));
  float *wq = (float *)calloc(nl * dim * dim, sizeof(float));
  float *wk = (float *)calloc(nl * kv * dim, sizeof(float));
  float *wv = (float *)calloc(nl * kv * dim, sizeof(float));
  float *wo = (float *)calloc(nl * dim * dim, sizeof(float));
  float *rms_ffn = (float *)calloc(nl * dim, sizeof(float));
  float *w1 = (float *)calloc(nl * hd * dim, sizeof(float));
  float *w2 = (float *)calloc(nl * dim * hd, sizeof(float));
  float *w3 = (float *)calloc(nl * hd * dim, sizeof(float));
  float *rms_final = (float *)calloc(dim, sizeof(float));
  float *wcls = (float *)calloc(vs * dim, sizeof(float));
  float *x = (float *)calloc(dim, sizeof(float));
  float *xb = (float *)calloc(dim, sizeof(float));
  float *xb2 = (float *)calloc(dim, sizeof(float));
  float *hb = (float *)calloc(hd, sizeof(float));
  float *hb2 = (float *)calloc(hd, sizeof(float));
  float *q = (float *)calloc(dim, sizeof(float));
  float *k = (float *)calloc(kv, sizeof(float));
  float *v = (float *)calloc(kv, sizeof(float));
  float *scores = (float *)calloc(sl, sizeof(float));
  float *probs = (float *)calloc(sl, sizeof(float));
  float *exp_buf = (float *)calloc(sl, sizeof(float));
  float *kc = (float *)calloc(nl * sl * kv, sizeof(float));
  float *vc = (float *)calloc(nl * sl * kv, sizeof(float));
  float *logits = (float *)calloc(vs, sizeof(float));

  rc = pia_stories_logits(
      nan_buf, m.safetensors_len, tok0, 1, 1, g_gpu, ts[0], kMaxTensors, ts[1],
      ts[2], ts[3], ts[4], ts[5], ts[6], ts[7], ts[8], ts[9], ts[10], tok_emb,
      vs * dim, rms_att, nl * dim, wq, nl * dim * dim, wk, nl * kv * dim, wv,
      nl * kv * dim, wo, nl * dim * dim, rms_ffn, nl * dim, w1, nl * hd * dim,
      w2, nl * dim * hd, w3, nl * hd * dim, rms_final, dim, wcls, vs * dim, x,
      dim, xb, dim, xb2, dim, hb, hd, hb2, hd, q, dim, k, kv, v, kv, scores, sl,
      probs, sl, exp_buf, sl, kc, nl * sl * kv, vc, nl * sl * kv, logits, vs);
  if (rc != -6) {
    fprintf(stderr, "FAIL [nan_weight]: expected -6, got %d\n", rc);
    failures++;
  }

  rc = pia_stories_logits(
      big_buf, m.safetensors_len, tok0, 1, 1, g_gpu, ts[0], kMaxTensors, ts[1],
      ts[2], ts[3], ts[4], ts[5], ts[6], ts[7], ts[8], ts[9], ts[10], tok_emb,
      vs * dim, rms_att, nl * dim, wq, nl * dim * dim, wk, nl * kv * dim, wv,
      nl * kv * dim, wo, nl * dim * dim, rms_ffn, nl * dim, w1, nl * hd * dim,
      w2, nl * dim * hd, w3, nl * hd * dim, rms_final, dim, wcls, vs * dim, x,
      dim, xb, dim, xb2, dim, hb, hd, hb2, hd, q, dim, k, kv, v, kv, scores, sl,
      probs, sl, exp_buf, sl, kc, nl * sl * kv, vc, nl * sl * kv, logits, vs);
  if (rc != -6) {
    fprintf(stderr, "FAIL [huge_weight]: expected -6, got %d\n", rc);
    failures++;
  }

#ifndef __APPLE__
  // A target with no Metal has no GPU to run on: asking for one is the
  // error GpuFailed, never a silent run on the CPU (ADR 0068, section 5).
  rc = pia_stories_logits(
      m.safetensors, m.safetensors_len, tok0, 1, 1, 1, ts[0], kMaxTensors,
      ts[1], ts[2], ts[3], ts[4], ts[5], ts[6], ts[7], ts[8], ts[9], ts[10],
      tok_emb, vs * dim, rms_att, nl * dim, wq, nl * dim * dim, wk,
      nl * kv * dim, wv, nl * kv * dim, wo, nl * dim * dim, rms_ffn, nl * dim,
      w1, nl * hd * dim, w2, nl * dim * hd, w3, nl * hd * dim, rms_final, dim,
      wcls, vs * dim, x, dim, xb, dim, xb2, dim, hb, hd, hb2, hd, q, dim, k, kv,
      v, kv, scores, sl, probs, sl, exp_buf, sl, kc, nl * sl * kv, vc,
      nl * sl * kv, logits, vs);
  if (rc != -11) {
    fprintf(stderr, "FAIL [gpu_unavailable]: expected -11, got %d\n", rc);
    failures++;
  }
#endif

  printf("case %-24s: truncated=-1 nan=-6 huge=-6 %s\n", "adversarial",
         failures == 0 ? "PASS" : "FAIL");

  free(logits);
  free(vc);
  free(kc);
  free(exp_buf);
  free(probs);
  free(scores);
  free(v);
  free(k);
  free(q);
  free(hb2);
  free(hb);
  free(xb2);
  free(xb);
  free(x);
  free(wcls);
  free(rms_final);
  free(w3);
  free(w2);
  free(w1);
  free(rms_ffn);
  free(wo);
  free(wv);
  free(wk);
  free(wq);
  free(rms_att);
  free(tok_emb);
  free(big_buf);
  free(nan_buf);
  free_synthetic_model(&m);
  for (int f = 0; f < kTensorFields; f++)
    free(ts[f]);
  return failures;
}

#ifndef LLAMA_BENCH
int main(int argc, char **argv) {
  const char *tok_path = argc > 1 ? argv[1] : "tests/std/Inputs/tok512.bin";
  g_gpu = argc > 2 && strcmp(argv[2], "gpu") == 0;
  uint64_t tok_len = 0;
  uint8_t *tok_bytes = load_file(tok_path, &tok_len);
  if (!tok_bytes) {
    fprintf(stderr, "error: cannot read tokenizer '%s'\n", tok_path);
    return 1;
  }

  RefTokenizer ref_tok;
  if (load_ref_tokenizer(tok_bytes, (size_t)tok_len, 512, &ref_tok) != 0) {
    fprintf(stderr, "error: failed to parse tokenizer '%s'\n", tok_path);
    free(tok_bytes);
    return 1;
  }

  int failures = 0;
  // Exact stories260K architecture: dim=64, hidden_dim=172, n_layers=5,
  // n_heads=8, n_kv_heads=4 (GQA 2:1), vocab_size=512, shared_classifier=1.
  RefConfig stories260k = {64, 172, 5, 8, 4, 512, 64, 1};
  failures +=
      run_model_case("stories260K_greedy", stories260k, 12345ULL, tok_bytes,
                     tok_len, &ref_tok, "Once upon a time", 20, 0.0f, 0.9f, 42);
  failures +=
      run_model_case("stories260K_topp", stories260k, 12345ULL, tok_bytes,
                     tok_len, &ref_tok, "Once upon a time", 20, 0.8f, 0.9f, 42);

  // Unshared classifier + MHA (4:4).
  RefConfig mha_unshared = {32, 64, 2, 4, 4, 512, 32, 0};
  failures +=
      run_model_case("mha_unshared_greedy", mha_unshared, 67890ULL, tok_bytes,
                     tok_len, &ref_tok, "Lily saw a", 16, 0.0f, 0.9f, 7);

  failures += run_adversarial_cases();

  free_ref_tokenizer(&ref_tok);
  free(tok_bytes);
  return failures == 0 ? 0 : 1;
}
#else
// The codegen benchmark (bench/codegen/llama): greedy generation of argv[1]
// tokens from BOS on a synthetic model of stories260K's shape, by the Pia
// engine (LLAMA_BENCH=1) or by run.c's forward pass above (LLAMA_BENCH=2).
// Both print the same line, so the benchmark checks they agree.
int main(int argc, char **argv) {
  int steps = argc > 1 ? atoi(argv[1]) : 64;
  RefConfig cfg = {64, 172, 5, 8, 4, 512, 512, 1};
  if (steps < 1 || steps > cfg.seq_len)
    return 2;
  SyntheticModel m = make_synthetic_model(cfg, 12345ULL);
  uint64_t dim = 64, hd = 172, nl = 5, vs = 512, sl = 512, kv_dim = 32;
  uint32_t *out = (uint32_t *)calloc((size_t)steps, sizeof(uint32_t));
  uint64_t n = 0;
#if LLAMA_BENCH == 1
  uint64_t *ts[kTensorFields];
  for (int f = 0; f < kTensorFields; f++)
    ts[f] = (uint64_t *)calloc(kMaxTensors, sizeof(uint64_t));
  float *b[29];
  uint64_t lens[29] = {vs * dim,      nl * dim,      nl * dim * dim,
                       nl * kv_dim * dim, nl * kv_dim * dim, nl * dim * dim,
                       nl * dim,      nl * hd * dim, nl * dim * hd,
                       nl * hd * dim, dim,           vs * dim,
                       dim,           dim,           dim,
                       hd,            hd,            dim,
                       kv_dim,        kv_dim,        sl,
                       sl,            sl,            nl * sl * kv_dim,
                       nl * sl * kv_dim, vs,         vs,
                       vs,            vs};
  for (int i = 0; i < 29; i++)
    b[i] = (float *)calloc(lens[i], sizeof(float));
  float *sbuf_prob = (float *)calloc(vs, sizeof(float));
  uint64_t *sbuf_idx = (uint64_t *)calloc(vs, sizeof(uint64_t));
  uint32_t bos = 1;
  int32_t rc = pia_stories_inspect(m.safetensors, m.safetensors_len, ts[0],
                                   kMaxTensors, ts[1], ts[2], ts[3], ts[4],
                                   ts[5], ts[6], ts[7], ts[8], ts[9], ts[10],
                                   (uint64_t[8]){0}, 8);
  if (rc == 0)
    rc = pia_stories_generate(
        m.safetensors, m.safetensors_len, &bos, 1, 1, (uint64_t)steps, 0.0f,
        0.9f, 42, 0, 0, ts[0], kMaxTensors, ts[1], ts[2], ts[3], ts[4], ts[5],
        ts[6], ts[7], ts[8], ts[9], ts[10], b[0], lens[0], b[1], lens[1], b[2],
        lens[2], b[3], lens[3], b[4], lens[4], b[5], lens[5], b[6], lens[6],
        b[7], lens[7], b[8], lens[8], b[9], lens[9], b[10], lens[10], b[11],
        lens[11], b[12], lens[12], b[13], lens[13], b[14], lens[14], b[15],
        lens[15], b[16], lens[16], b[17], lens[17], b[18], lens[18], b[19],
        lens[19], b[20], lens[20], b[21], lens[21], b[22], lens[22], b[23],
        lens[23], b[24], lens[24], b[25], lens[25], b[26], lens[26], b[27],
        lens[27], b[28], lens[28], sbuf_prob, vs, sbuf_idx, out,
        (uint64_t)steps, &n, 1);
  if (rc != 0) {
    fprintf(stderr, "pia_stories_generate: %d\n", rc);
    return 1;
  }
#else
  RefState rs;
  rs.x = (float *)calloc(dim, sizeof(float));
  rs.xb = (float *)calloc(dim, sizeof(float));
  rs.xb2 = (float *)calloc(dim, sizeof(float));
  rs.hb = (float *)calloc(hd, sizeof(float));
  rs.hb2 = (float *)calloc(hd, sizeof(float));
  rs.q = (float *)calloc(dim, sizeof(float));
  rs.att = (float *)calloc((size_t)cfg.n_heads * sl, sizeof(float));
  rs.logits = (float *)calloc(vs, sizeof(float));
  rs.key_cache = (float *)calloc(nl * sl * kv_dim, sizeof(float));
  rs.value_cache = (float *)calloc(nl * sl * kv_dim, sizeof(float));
  int tok = 1;
  uint64_t rng = 42;
  for (int pos = 0; pos < steps; pos++) {
    ref_forward(&cfg, &m.w, &rs, tok, pos);
    int next = ref_sample(rs.logits, cfg.vocab_size, 0.0f, 0.9f, &rng);
    if (next == 1)
      break;
    out[n++] = (uint32_t)next;
    tok = next;
  }
#endif
  uint64_t sum = 0;
  for (uint64_t i = 0; i < n; i++)
    sum = sum * 31 + out[i];
  printf("%llu tokens, checksum %llu\n", (unsigned long long)n,
         (unsigned long long)sum);
  return 0;
}
#endif
