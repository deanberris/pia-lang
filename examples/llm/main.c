// examples/llm/main.c: CLI runner for the proved Pia Llama 2 engine (ADR 0067,
// M4). Reads the safetensors checkpoint and tokenizer.bin from disk, sizes and
// allocates buffers from pia_stories_inspect, runs the proved Pia pipeline via
// pia_stories_run, and prints the generated text and throughput.
//
// Usage:
//   stories <model.safetensors> <tokenizer.bin> [options]
// Options:
//   -t <float>  temperature in [0, inf], default 1.0 (0 = greedy)
//   -p <float>  top-p nucleus sampling in [0, 1], default 0.9
//   -n <int>    number of steps to run, default 256 (0 = seq_len)
//   -s <int>    random seed, default time(NULL)
//   -i <string> input prompt, default ""

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "examples/llm/pia_stories.h"

#ifdef __APPLE__
// src/runtime/metal/metal_shim.h: where pia_gpu_run's time has gone.
void pia_gpu_run_times(uint64_t *runs, uint64_t *bind_ns, uint64_t *encode_ns,
                       uint64_t *wait_ns, uint64_t *back_ns);
#endif

enum { kTensorFields = 11, kMaxTensors = 4096 };

static uint8_t *read_entire_file(const char *path, uint64_t *out_len) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    fprintf(stderr, "error: cannot open '%s'\n", path);
    return NULL;
  }
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return NULL;
  }
  long sz = ftell(f);
  if (sz < 0) {
    fclose(f);
    return NULL;
  }
  if (fseek(f, 0, SEEK_SET) != 0) {
    fclose(f);
    return NULL;
  }
  uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1);
  if (!buf) {
    fclose(f);
    return NULL;
  }
  if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
    free(buf);
    fclose(f);
    return NULL;
  }
  buf[sz] = 0;
  fclose(f);
  *out_len = (uint64_t)sz;
  return buf;
}

static const char *error_message(int32_t rc) {
  switch (rc) {
  case 0:
    return "ok";
  case -1:
    return "invalid safetensors container";
  case -2:
    return "missing __metadata__ in safetensors header";
  case -3:
    return "invalid model config in __metadata__";
  case -4:
    return "missing required weight tensor";
  case -5:
    return "unexpected weight tensor dtype or shape";
  case -6:
    return "weight value is non-finite or exceeds |w| <= 100";
  case -7:
    return "buffer size or step count out of bounds";
  case -8:
    return "activation overflow during forward pass";
  case -9:
    return "invalid sampling hyperparameter (temperature or top-p)";
  case -10:
    return "invalid tokenizer file or prompt encoding failure";
  case -11:
    return "the GPU could not run a matrix-vector product (-g 1)";
  default:
    return "unknown error";
  }
}

// The checkpoint mapped read-only, as run.c maps its own: the weights are
// read once, by load_weights as it checks and copies them, with no copy of
// the whole file before that.
static uint8_t *map_entire_file(const char *path, uint64_t *out_len) {
  int fd = open(path, O_RDONLY);
  if (fd < 0) {
    fprintf(stderr, "error: cannot open '%s'\n", path);
    return NULL;
  }
  struct stat st;
  if (fstat(fd, &st) != 0 || st.st_size <= 0) {
    close(fd);
    return NULL;
  }
  // The whole checkpoint is read once, in order, so ask for it all now:
  // one fault per page of a 60 MB file costs more than reading it.
  int flags = MAP_PRIVATE;
#ifdef MAP_POPULATE
  flags |= MAP_POPULATE;
#endif
  void *p = mmap(NULL, (size_t)st.st_size, PROT_READ, flags, fd, 0);
  close(fd);
  if (p == MAP_FAILED) {
    fprintf(stderr, "error: cannot map '%s'\n", path);
    return NULL;
  }
  *out_len = (uint64_t)st.st_size;
  return (uint8_t *)p;
}

// One zeroed block for every weight, so that copying the checkpoint in
// faults its pages in large steps rather than one 4 KiB page at a time:
// huge pages where Linux allows them, and prefaulted in one call. Without
// it, the copy spent more time in the kernel than run.c's whole startup.
static void *map_weights(size_t bytes, void **base, size_t *base_len) {
  size_t huge = (size_t)2 << 20;
  size_t len = (bytes + huge - 1) / huge * huge + huge;
  int flags = MAP_PRIVATE | MAP_ANONYMOUS;
  void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, flags, -1, 0);
  if (p == MAP_FAILED) {
    fprintf(stderr, "error: out of memory (%zu bytes)\n", bytes);
    exit(1);
  }
  *base = p;
  *base_len = len;
  // Start at a 2 MiB boundary so that every huge page is whole.
  uint8_t *start =
      (uint8_t *)(((uintptr_t)p + huge - 1) & ~(uintptr_t)(huge - 1));
#ifdef MADV_HUGEPAGE
  madvise(start, len - (size_t)(start - (uint8_t *)p), MADV_HUGEPAGE);
#endif
#ifdef MADV_POPULATE_WRITE
  madvise(start, bytes, MADV_POPULATE_WRITE);
#endif
  return start;
}

static void *xcalloc(size_t count, size_t elem_size) {
  void *p = calloc(count > 0 ? count : 1, elem_size);
  if (!p) {
    fprintf(stderr, "error: out of memory (%zu x %zu bytes)\n", count,
            elem_size);
    exit(1);
  }
  return p;
}

static void usage(const char *prog) {
  fprintf(stderr,
          "Usage:   %s <model.safetensors> <tokenizer.bin> [options]\n"
          "Options:\n"
          "  -t <float>  temperature in [0, 5e5], default 1.0 (0 = greedy)\n"
          "  -p <float>  top-p in [0, 1], default 0.9\n"
          "  -n <int>    number of steps to run, default 256 (0 = seq_len)\n"
          "  -s <int>    random seed, default time(NULL)\n"
          "  -i <string> input prompt, default \"\"\n"
          "  -g <0|1>    1 runs the matrix-vector products on the GPU "
          "(macOS), default 0\n",
          prog);
}

static double now_seconds(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

// When main started, and when generate emitted its first token.
static double g_start, g_first;

// stories.pia calls this after each token generate emits.
void stories_tick(uint64_t pos) {
  if (g_first == 0.0)
    g_first = now_seconds();
  (void)pos;
}

int main(int argc, char **argv) {
  g_start = now_seconds();
  if (argc < 3) {
    usage(argv[0]);
    return 1;
  }

  const char *model_path = argv[1];
  const char *tok_path = argv[2];
  float temperature = 1.0f;
  float topp = 0.9f;
  uint64_t steps = 256;
  uint64_t seed = (uint64_t)time(NULL);
  const char *prompt = "";
  uint8_t gpu = 0;

  for (int i = 3; i < argc; i += 2) {
    if (i + 1 >= argc || argv[i][0] != '-' || strlen(argv[i]) != 2) {
      usage(argv[0]);
      return 1;
    }
    switch (argv[i][1]) {
    case 't':
      temperature = strtof(argv[i + 1], NULL);
      break;
    case 'p':
      topp = strtof(argv[i + 1], NULL);
      break;
    case 'n':
      steps = strtoull(argv[i + 1], NULL, 10);
      break;
    case 's':
      seed = strtoull(argv[i + 1], NULL, 10);
      break;
    case 'i':
      prompt = argv[i + 1];
      break;
    case 'g':
      gpu = strtoull(argv[i + 1], NULL, 10) != 0;
      break;
    default:
      usage(argv[0]);
      return 1;
    }
  }
  if (seed == 0)
    seed = 1;

  uint64_t model_len = 0;
  uint8_t *model_bytes = map_entire_file(model_path, &model_len);
  if (!model_bytes)
    return 1;

  uint64_t tok_len = 0;
  uint8_t *tok_bytes = read_entire_file(tok_path, &tok_len);
  if (!tok_bytes) {
    munmap(model_bytes, (size_t)model_len);
    return 1;
  }

  uint64_t *ts[kTensorFields];
  for (int f = 0; f < kTensorFields; ++f) {
    ts[f] = (uint64_t *)xcalloc(kMaxTensors, sizeof(uint64_t));
  }

  uint64_t cfg[8] = {0};
  int32_t rc = pia_stories_inspect(model_bytes, model_len, ts[0], kMaxTensors,
                                   ts[1], ts[2], ts[3], ts[4], ts[5], ts[6],
                                   ts[7], ts[8], ts[9], ts[10], cfg, 8);
  if (rc != 0) {
    fprintf(stderr, "error: inspect failed (%d: %s)\n", rc, error_message(rc));
    goto cleanup_early;
  }

  uint64_t dim = cfg[0];
  uint64_t hidden_dim = cfg[1];
  uint64_t n_layers = cfg[2];
  uint64_t n_heads = cfg[3];
  uint64_t n_kv_heads = cfg[4];
  uint64_t vocab_size = cfg[5];
  uint64_t seq_len = cfg[6];
  uint64_t kv_dim = (dim * n_kv_heads) / n_heads;

  if (steps == 0 || steps > seq_len)
    steps = seq_len;

  uint64_t prompt_len = (uint64_t)strlen(prompt);
  uint64_t tok_buf_len = prompt_len + 3;
  uint64_t at_buf_len = prompt_len + 4;

  uint64_t *p_start = (uint64_t *)xcalloc(vocab_size, sizeof(uint64_t));
  uint64_t *p_stop = (uint64_t *)xcalloc(vocab_size, sizeof(uint64_t));
  int32_t *p_key = (int32_t *)xcalloc(vocab_size, sizeof(int32_t));
  uint32_t *tok_buf = (uint32_t *)xcalloc(tok_buf_len, sizeof(uint32_t));
  uint64_t *at_buf = (uint64_t *)xcalloc(at_buf_len, sizeof(uint64_t));

  uint64_t tok_emb_len = vocab_size * dim;
  uint64_t rms_att_len = n_layers * dim;
  uint64_t wq_len = n_layers * dim * dim;
  uint64_t wk_len = n_layers * kv_dim * dim;
  uint64_t wv_len = n_layers * kv_dim * dim;
  uint64_t wo_len = n_layers * dim * dim;
  uint64_t rms_ffn_len = n_layers * dim;
  uint64_t w1_len = n_layers * hidden_dim * dim;
  uint64_t w2_len = n_layers * dim * hidden_dim;
  uint64_t w3_len = n_layers * hidden_dim * dim;
  uint64_t rms_final_len = dim;
  // A shared classifier is the embeddings (cfg[7]), so no copy of them.
  uint64_t wcls_len = cfg[7] ? 0 : vocab_size * dim;
  uint64_t cache_len = n_layers * seq_len * kv_dim;

  uint64_t lens[12] = {tok_emb_len, rms_att_len, wq_len,        wk_len,
                       wv_len,      wo_len,      rms_ffn_len,   w1_len,
                       w2_len,      w3_len,      rms_final_len, wcls_len};
  float *wts[12];
  void *arena_base = NULL;
  size_t arena_map_len = 0;

  // The weights in place, as run.c uses its checkpoint: the mapped file's
  // own bytes at the offsets Pia found, when each weight is one run of
  // little-endian floats on a 4-byte boundary. Pia still checks every
  // weight's bound before the first token, without the copy.
  uint8_t mapped = 0;
  uint64_t at[12] = {0};
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  if (pia_stories_offsets(model_bytes, model_len, ts[0], kMaxTensors, ts[1],
                          ts[2], ts[3], ts[4], ts[5], ts[6], ts[7], ts[8],
                          ts[9], ts[10], at, 12) == 0) {
    mapped = 1;
    for (int t = 0; t < 12; ++t)
      if (lens[t] > 0 && (at[t] % sizeof(float) != 0 ||
                          at[t] > model_len ||
                          lens[t] > (model_len - at[t]) / sizeof(float)))
        mapped = 0;
  }
#endif
  if (mapped) {
    for (int t = 0; t < 12; ++t)
      wts[t] = (float *)(void *)(model_bytes + at[t]);
  } else {
    // Each tensor starts on a 64-byte line, so the arena keeps the
    // alignment separate allocations had.
    uint64_t offs[12];
    uint64_t arena_len = 0;
    for (int t = 0; t < 12; ++t) {
      offs[t] = arena_len;
      arena_len += (lens[t] + 15) / 16 * 16;
    }
    size_t arena_bytes =
        (size_t)(arena_len > 0 ? arena_len : 1) * sizeof(float);
    float *arena =
        (float *)map_weights(arena_bytes, &arena_base, &arena_map_len);
    for (int t = 0; t < 12; ++t)
      wts[t] = arena + offs[t];
  }
  float *tok_emb = wts[0];
  float *rms_att = wts[1];
  float *wq = wts[2];
  float *wk = wts[3];
  float *wv = wts[4];
  float *wo = wts[5];
  float *rms_ffn = wts[6];
  float *w1 = wts[7];
  float *w2 = wts[8];
  float *w3 = wts[9];
  float *rms_final = wts[10];
  float *wcls = wts[11];

  float *x = (float *)xcalloc(dim, sizeof(float));
  float *xb = (float *)xcalloc(dim, sizeof(float));
  float *xb2 = (float *)xcalloc(dim, sizeof(float));
  float *hb = (float *)xcalloc(hidden_dim, sizeof(float));
  float *hb2 = (float *)xcalloc(hidden_dim, sizeof(float));
  float *q = (float *)xcalloc(dim, sizeof(float));
  float *k = (float *)xcalloc(kv_dim, sizeof(float));
  float *v = (float *)xcalloc(kv_dim, sizeof(float));
  float *scores = (float *)xcalloc(seq_len, sizeof(float));
  float *probs = (float *)xcalloc(seq_len, sizeof(float));
  float *exp_buf = (float *)xcalloc(seq_len, sizeof(float));
  float *key_cache = (float *)xcalloc(cache_len, sizeof(float));
  float *value_cache = (float *)xcalloc(cache_len, sizeof(float));
  float *logits = (float *)xcalloc(vocab_size, sizeof(float));

  float *sample_scaled = (float *)xcalloc(vocab_size, sizeof(float));
  float *sample_probs = (float *)xcalloc(vocab_size, sizeof(float));
  float *sample_exp = (float *)xcalloc(vocab_size, sizeof(float));
  float *sbuf_prob = (float *)xcalloc(vocab_size, sizeof(float));
  uint64_t *sbuf_idx = (uint64_t *)xcalloc(vocab_size, sizeof(uint64_t));

  uint32_t *out_tokens = (uint32_t *)xcalloc(steps, sizeof(uint32_t));
  uint64_t out_text_len = steps * 64 + 4096;
  uint8_t *out_text = (uint8_t *)xcalloc(out_text_len, sizeof(uint8_t));
  uint64_t out_counts[2] = {0, 0};

  // One run: read the files, load and check the weights, encode the
  // prompt and generate. stories.pia calls stories_tick after each token, so
  // the time of the first token gives the rate run.c reports, tokens after the
  // first over the time after it, from the same run as the whole time.
  rc = pia_stories_run(
      model_bytes, model_len, tok_bytes, tok_len, (const uint8_t *)prompt,
      prompt_len, steps, temperature, topp, seed, gpu, mapped, ts[0], kMaxTensors,
      ts[1], ts[2], ts[3], ts[4], ts[5], ts[6], ts[7], ts[8], ts[9], ts[10],
      p_start, vocab_size, p_stop, p_key, tok_buf, tok_buf_len, at_buf,
      at_buf_len, tok_emb, tok_emb_len, rms_att, rms_att_len, wq, wq_len, wk,
      wk_len, wv, wv_len, wo, wo_len, rms_ffn, rms_ffn_len, w1, w1_len, w2,
      w2_len, w3, w3_len, rms_final, rms_final_len, wcls, wcls_len, x, dim, xb,
      dim, xb2, dim, hb, hidden_dim, hb2, hidden_dim, q, dim, k, kv_dim, v,
      kv_dim, scores, seq_len, probs, seq_len, exp_buf, seq_len, key_cache,
      cache_len, value_cache, cache_len, logits, vocab_size, sample_scaled,
      vocab_size, sample_probs, vocab_size, sample_exp, vocab_size, sbuf_prob,
      vocab_size, sbuf_idx, out_tokens, steps, out_text, out_text_len,
      out_counts, 2);
  double t1 = now_seconds();

  if (rc != 0) {
    fprintf(stderr, "error: run failed (%d: %s)\n", rc, error_message(rc));
  } else {
    uint64_t n_tokens = out_counts[0];
    uint64_t n_bytes = out_counts[1];
    if (n_bytes > 0) {
      fwrite(out_text, 1, (size_t)n_bytes, stdout);
    }
    putchar('\n');
    // From the process's start, as run.c's whole run is timed outside.
    double whole = t1 - g_start;
    double after_first = t1 - g_first;
    if (n_tokens > 1 && g_first > 0.0 && after_first > 0.0) {
      fprintf(stderr,
              "achieved tok/s: %.2f (%llu tokens after the first in %.3fs, "
              "as run.c counts)\n",
              (double)(n_tokens - 1) / after_first,
              (unsigned long long)(n_tokens - 1), after_first);
    }
    if (whole > 0.0 && n_tokens > 0) {
      fprintf(stderr,
              "end to end: %llu tokens in %.3fs, from reading the files to "
              "the last token\n",
              (unsigned long long)n_tokens, whole);
    }
#ifdef __APPLE__
    // Where the GPU's share of that went, from the Metal shim's counters.
    if (gpu) {
      uint64_t runs, bind, encode, wait, back;
      pia_gpu_run_times(&runs, &bind, &encode, &wait, &back);
      double per = (double)(runs ? runs : 1) * 1e6;
      fprintf(stderr,
              "gpu: %llu dispatches; a dispatch: bind %.3f ms, encode %.3f "
              "ms, commit and wait %.3f ms, copy back %.3f ms\n",
              (unsigned long long)runs, (double)bind / per,
              (double)encode / per, (double)wait / per, (double)back / per);
    }
#endif
  }

  free(out_text);
  free(out_tokens);
  free(sbuf_idx);
  free(sbuf_prob);
  free(sample_exp);
  free(sample_probs);
  free(sample_scaled);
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
  if (arena_base)
    munmap(arena_base, arena_map_len);
  free(at_buf);
  free(tok_buf);
  free(p_key);
  free(p_stop);
  free(p_start);

cleanup_early:
  for (int f = 0; f < kTensorFields; ++f)
    free(ts[f]);
  free(tok_bytes);
  munmap(model_bytes, (size_t)model_len);
  return rc == 0 ? 0 : 1;
}
