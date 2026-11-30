// C ABI declarations for examples/llm/stories.pia (ADR 0067, M4).
// Slices of scalars are (ptr, len); slices of records are SoA per
// docs/codegen.md ("C ABI"):
// - [ST.tensor]: 11 fields (f0, len, f1, ..., f10)
// - [Tok.piece]: 3 fields (start, len, stop, key)
// - [S.prob_index]: 2 fields (prob, len, index)
#ifndef PIA_EXAMPLES_LLM_STORIES_H_
#define PIA_EXAMPLES_LLM_STORIES_H_

#include <stdint.h>

int32_t pia_stories_inspect(const uint8_t *model_file, uint64_t model_len,
                            uint64_t *ts0, uint64_t ts_len, uint64_t *ts1,
                            uint64_t *ts2, uint64_t *ts3, uint64_t *ts4,
                            uint64_t *ts5, uint64_t *ts6, uint64_t *ts7,
                            uint64_t *ts8, uint64_t *ts9, uint64_t *ts10,
                            uint64_t *out_cfg, uint64_t out_cfg_len);

// 0 when the 12 weights can be used in place in model_file, at the byte
// offsets written to offs[0..12] (tok_emb, rms_att, wq, wk, wv, wo,
// rms_ffn, w1, w2, w3, rms_final, wcls); 1 when they must be copied.
int32_t pia_stories_offsets(const uint8_t *model_file, uint64_t model_len,
                            uint64_t *ts0, uint64_t ts_len, uint64_t *ts1,
                            uint64_t *ts2, uint64_t *ts3, uint64_t *ts4,
                            uint64_t *ts5, uint64_t *ts6, uint64_t *ts7,
                            uint64_t *ts8, uint64_t *ts9, uint64_t *ts10,
                            uint64_t *offs, uint64_t offs_len);

int32_t pia_tok_encode(const uint8_t *tok_file, uint64_t tok_len,
                       uint64_t vocab_size, const uint8_t *prompt,
                       uint64_t prompt_len, uint64_t *p_start, uint64_t p_len,
                       uint64_t *p_stop, int32_t *p_key, uint32_t *table,
                       uint64_t table_len, uint32_t *tok_buf,
                       uint64_t tok_buf_len, uint64_t *at_buf,
                       uint64_t at_buf_len, uint64_t *out_n,
                       uint64_t out_n_len);

int32_t pia_tok_decode(const uint8_t *tok_file, uint64_t tok_len,
                       const uint64_t *p_start, uint64_t p_len,
                       const uint64_t *p_stop, const int32_t *p_key,
                       const uint32_t *tokens, uint64_t tokens_len,
                       uint64_t n_tokens, uint8_t *out_text,
                       uint64_t out_text_len, uint64_t *out_n,
                       uint64_t out_n_len);

int32_t pia_stories_generate(
    const uint8_t *model_file, uint64_t model_len,
    const uint32_t *prompt_tokens, uint64_t prompt_tokens_len,
    uint64_t n_prompt, uint64_t steps, float temperature, float topp,
    uint64_t seed, uint8_t gpu, uint8_t mapped, uint64_t *ts0, uint64_t ts_len,
    uint64_t *ts1,
    uint64_t *ts2, uint64_t *ts3, uint64_t *ts4, uint64_t *ts5, uint64_t *ts6,
    uint64_t *ts7, uint64_t *ts8, uint64_t *ts9, uint64_t *ts10, float *tok_emb,
    uint64_t tok_emb_len, float *rms_att, uint64_t rms_att_len, float *wq,
    uint64_t wq_len, float *wk, uint64_t wk_len, float *wv, uint64_t wv_len,
    float *wo, uint64_t wo_len, float *rms_ffn, uint64_t rms_ffn_len, float *w1,
    uint64_t w1_len, float *w2, uint64_t w2_len, float *w3, uint64_t w3_len,
    float *rms_final, uint64_t rms_final_len, float *wcls, uint64_t wcls_len,
    float *x, uint64_t x_len, float *xb, uint64_t xb_len, float *xb2,
    uint64_t xb2_len, float *hb, uint64_t hb_len, float *hb2, uint64_t hb2_len,
    float *q, uint64_t q_len, float *k, uint64_t k_len, float *v,
    uint64_t v_len, float *scores, uint64_t scores_len, float *probs,
    uint64_t probs_len, float *exp_buf, uint64_t exp_buf_len, float *key_cache,
    uint64_t key_cache_len, float *value_cache, uint64_t value_cache_len,
    float *logits, uint64_t logits_len, float *sample_scaled,
    uint64_t sample_scaled_len, float *sample_probs, uint64_t sample_probs_len,
    float *sample_exp, uint64_t sample_exp_len, float *sbuf_prob,
    uint64_t sbuf_len, uint64_t *sbuf_idx, uint32_t *out_tokens,
    uint64_t out_tokens_len, uint64_t *out_n, uint64_t out_n_len);

int32_t pia_stories_run(
    const uint8_t *model_file, uint64_t model_len, const uint8_t *tok_file,
    uint64_t tok_len, const uint8_t *prompt, uint64_t prompt_len,
    uint64_t steps, float temperature, float topp, uint64_t seed, uint8_t gpu,
    uint8_t mapped,
    uint64_t *ts0, uint64_t ts_len, uint64_t *ts1, uint64_t *ts2, uint64_t *ts3,
    uint64_t *ts4, uint64_t *ts5, uint64_t *ts6, uint64_t *ts7, uint64_t *ts8,
    uint64_t *ts9, uint64_t *ts10, uint64_t *p_start, uint64_t p_len,
    uint64_t *p_stop, int32_t *p_key, uint32_t *tok_buf, uint64_t tok_buf_len,
    uint64_t *at_buf, uint64_t at_buf_len, float *tok_emb, uint64_t tok_emb_len,
    float *rms_att, uint64_t rms_att_len, float *wq, uint64_t wq_len, float *wk,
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
    uint64_t *out_counts, uint64_t out_counts_len);

int32_t pia_stories_logits(
    const uint8_t *model_file, uint64_t model_len, const uint32_t *tokens,
    uint64_t tokens_len, uint64_t n_steps, uint8_t gpu, uint64_t *ts0,
    uint64_t ts_len, uint64_t *ts1, uint64_t *ts2, uint64_t *ts3, uint64_t *ts4,
    uint64_t *ts5, uint64_t *ts6, uint64_t *ts7, uint64_t *ts8, uint64_t *ts9,
    uint64_t *ts10, float *tok_emb, uint64_t tok_emb_len, float *rms_att,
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
    float *logits, uint64_t logits_len);

#endif // PIA_EXAMPLES_LLM_STORIES_H_
