/* qwen4_text_config.h -- the PINNED Qwen4 text-only configuration (brief PR 8.1).
 *
 * The first real-model runtime targets text-only Qwen4-35B-A3B + Engram. This
 * header is the single place the expected model configuration lives; every
 * field carries its provenance. Fields marked S23_PIN_UNVERIFIED have no source
 * in this repository yet and MUST be filled (and re-verified) against the pinned
 * llama.cpp Qwen4 configuration at first real-model integration -- the validator
 * fails closed on unset fields rather than guessing numbers.
 *
 * Scope rules (brief line 9): vision and MTP are explicitly OUT of scope; a
 * model that declares them must be REJECTED, not partially loaded.
 */
#ifndef S23_QWEN4_TEXT_CONFIG_H
#define S23_QWEN4_TEXT_CONFIG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define S23_PIN_UNVERIFIED 0

/* pinned contract checked against a loaded GGUF (see s23_model_repository.h):
 * a zero/NULL mandatory field means "not yet pinned" and validation FAILS. */
typedef struct {
  const char *arch;            /* general.architecture, exact match            */
  const char *quant_layout;    /* s23.quant_layout KV, exact match             */
  const char *engram_tensor;   /* required Engram tensor name                  */
  uint32_t engram_ndims;       /* required Engram tensor rank                  */
  uint64_t experts_per_layer;  /* routed experts per layer (MoE)               */
  uint64_t vocab_size;         /* tokenizer vocabulary size                    */
} s23_model_contract_t;

/* The pinned text-only Qwen4-35B-A3B + Engram contract.
 * Provenance:
 *   arch           "qwen4_moe"  -- S23_PIN_UNVERIFIED: must equal the ggml
 *                  architecture id of the pinned llama.cpp Qwen4 support; the
 *                  validator matches EXACTLY so a mismatch fails, never coerces.
 *   quant_layout   "int4_g64_bf16" -- this repository's weight layout (packed
 *                  int4 nibbles, bf16 group-64 scales; see ref_kernels.h and
 *                  brief PR 7.2/7.3).
 *   engram_tensor  "engram.table" -- this repository's Engram convention: one
 *                  packed table tensor; a missing table must FAIL the load
 *                  (brief 8.3: "a missing table must fail, not silently
 *                  disable the feature").
 *   experts/vocab  S23_PIN_UNVERIFIED: confirm against the pinned llama.cpp
 *                  Qwen4 config at integration and update here. */
static inline s23_model_contract_t s23_qwen4_text_contract(void) {
  s23_model_contract_t c;
  c.arch = "qwen4_moe";
  c.quant_layout = "int4_g64_bf16";
  c.engram_tensor = "engram.table";
  c.engram_ndims = 2;
  c.experts_per_layer = S23_PIN_UNVERIFIED;
  c.vocab_size = S23_PIN_UNVERIFIED;
  return c;
}

#ifdef __cplusplus
}
#endif
#endif /* S23_QWEN4_TEXT_CONFIG_H */
