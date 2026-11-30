// examples/llm/stories_run.c: Thin C glue composing the proved Pia modules
// stories_tok.pia (pia_tok_encode / pia_tok_decode) and stories.pia
// (pia_stories_inspect / pia_stories_generate) into pia_stories_run.

#include "examples/llm/pia_stories.h"

#include <stdlib.h>

int32_t pia_stories_run(
    const uint8_t *model_file, uint64_t model_len, const uint8_t *tok_file,
    uint64_t tok_len, const uint8_t *prompt, uint64_t prompt_len,
    uint64_t steps, float temperature, float topp, uint64_t seed, uint8_t gpu,
    uint8_t mapped, uint64_t *ts0, uint64_t ts_len, uint64_t *ts1,
    uint64_t *ts2, uint64_t *ts3, uint64_t *ts4, uint64_t *ts5, uint64_t *ts6,
    uint64_t *ts7, uint64_t *ts8, uint64_t *ts9, uint64_t *ts10,
    uint64_t *p_start, uint64_t p_len, uint64_t *p_stop, int32_t *p_key,
    uint32_t *tok_buf, uint64_t tok_buf_len, uint64_t *at_buf,
    uint64_t at_buf_len, float *tok_emb, uint64_t tok_emb_len, float *rms_att,
    uint64_t rms_att_len, float *wq, uint64_t wq_len, float *wk,
    uint64_t wk_len, float *wv, uint64_t wv_len, float *wo, uint64_t wo_len,
    float *rms_ffn, uint64_t rms_ffn_len, float *w1, uint64_t w1_len, float *w2,
    uint64_t w2_len, float *w3, uint64_t w3_len, float *rms_final,
    uint64_t rms_final_len, float *wcls, uint64_t wcls_len, float *x,
    uint64_t x_len, float *xb, uint64_t xb_len, float *xb2, uint64_t xb2_len,
    float *hb, uint64_t hb_len, float *hb2, uint64_t hb2_len, float *q,
    uint64_t q_len, float *k, uint64_t k_len, float *v, uint64_t v_len,
    float *scores, uint64_t scores_len, float *probs, uint64_t probs_len,
    float *exp_buf, uint64_t exp_buf_len, float *key_cache,
    uint64_t key_cache_len, float *value_cache, uint64_t value_cache_len,
    float *logits, uint64_t logits_len, float *sample_scaled,
    uint64_t sample_scaled_len, float *sample_probs, uint64_t sample_probs_len,
    float *sample_exp, uint64_t sample_exp_len, float *sbuf_prob,
    uint64_t sbuf_len, uint64_t *sbuf_idx, uint32_t *out_tokens,
    uint64_t out_tokens_len, uint8_t *out_text, uint64_t out_text_len,
    uint64_t *out_counts, uint64_t out_counts_len) {
  if (out_counts_len < 2)
    return -7;
  uint64_t cfg[8] = {0};
  int32_t rc =
      pia_stories_inspect(model_file, model_len, ts0, ts_len, ts1, ts2, ts3,
                          ts4, ts5, ts6, ts7, ts8, ts9, ts10, cfg, 8);
  if (rc != 0)
    return rc;

  uint64_t vocab_size = cfg[5];
  uint64_t n_prompt = 0;
  // The tokenizer's hash index: twice the vocabulary keeps probes short.
  uint64_t table_len = 2 * vocab_size;
  uint32_t *table = (uint32_t *)malloc((table_len > 0 ? table_len : 1) *
                                       sizeof(uint32_t));
  if (!table)
    return -7;
  rc = pia_tok_encode(tok_file, tok_len, vocab_size, prompt, prompt_len,
                      p_start, p_len, p_stop, p_key, table, table_len, tok_buf,
                      tok_buf_len, at_buf, at_buf_len, &n_prompt, 1);
  free(table);
  if (rc != 0)
    return rc;

  uint64_t n_emitted = 0;
  rc = pia_stories_generate(
      model_file, model_len, tok_buf, tok_buf_len, n_prompt, steps, temperature,
      topp, seed, gpu, mapped, ts0, ts_len, ts1, ts2, ts3, ts4, ts5, ts6, ts7,
      ts8, ts9, ts10, tok_emb, tok_emb_len, rms_att, rms_att_len, wq, wq_len,
      wk, wk_len, wv, wv_len, wo, wo_len, rms_ffn, rms_ffn_len, w1, w1_len, w2,
      w2_len, w3, w3_len, rms_final, rms_final_len, wcls, wcls_len, x, x_len,
      xb, xb_len, xb2, xb2_len, hb, hb_len, hb2, hb2_len, q, q_len, k, k_len, v,
      v_len, scores, scores_len, probs, probs_len, exp_buf, exp_buf_len,
      key_cache, key_cache_len, value_cache, value_cache_len, logits,
      logits_len, sample_scaled, sample_scaled_len, sample_probs,
      sample_probs_len, sample_exp, sample_exp_len, sbuf_prob, sbuf_len,
      sbuf_idx, out_tokens, out_tokens_len, &n_emitted, 1);
  if (rc != 0)
    return rc;

  // Generation stops at BOS (token 1), as run.c's does, and like run.c the
  // text leaves that token out: it ends the story, it is not part of it.
  uint64_t n_text = n_emitted;
  if (n_text > 0 && out_tokens[n_text - 1] == 1)
    --n_text;
  uint64_t n_bytes = 0;
  rc = pia_tok_decode(tok_file, tok_len, p_start, p_len, p_stop, p_key,
                      out_tokens, out_tokens_len, n_text, out_text,
                      out_text_len, &n_bytes, 1);
  if (rc != 0)
    return rc;

  out_counts[0] = n_emitted;
  out_counts[1] = n_bytes;
  return 0;
}
