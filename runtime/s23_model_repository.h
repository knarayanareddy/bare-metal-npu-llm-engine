/* s23_model_repository.h -- ModelRepository (brief PR 8.2.1 / 8.1).
 *
 * Locates user-supplied model files (explicit local paths or Android SAF URIs
 * the caller has already resolved -- this code NEVER downloads), verifies
 * size/hash/config, and validates a loaded GGUF against the pinned Qwen4
 * text-only contract. Failures are explicit and fail-closed:
 *
 *   S23_MODEL_ERR_UNSUPPORTED_ARCH -- architecture != pinned (exact match)
 *   S23_MODEL_ERR_NO_ENGRAM        -- Engram tensor missing (never silently
 *                                     disabled)
 *   S23_MODEL_ERR_LAYOUT           -- wrong tensor layout (rank/dims)
 *   S23_MODEL_ERR_QUANT            -- quantization layout mismatch
 *   S23_MODEL_ERR_SCOPE            -- vision / MTP declared (out of scope)
 *   S23_MODEL_ERR_CONTRACT         -- pinned contract field unset
 *   S23_MODEL_ERR_HASH             -- recorded hash mismatch on re-verify
 *
 * Hashes: s23_sha256_* is a dependency-free SHA-256 (host/device portable) used
 * to record the model-file hash and a tensor manifest (names/sizes/dtypes), so
 * every run can be tied to exact artifacts.
 */
#ifndef S23_MODEL_REPOSITORY_H
#define S23_MODEL_REPOSITORY_H

#include <stddef.h>
#include <stdint.h>

#include "s23_gguf.h"
#include "qwen4_text_config.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
  S23_MODEL_OK = 0,
  S23_MODEL_ERR_ARGS = -1,
  S23_MODEL_ERR_CONTRACT = -2,
  S23_MODEL_ERR_UNSUPPORTED_ARCH = -3,
  S23_MODEL_ERR_SCOPE = -4,
  S23_MODEL_ERR_NO_ENGRAM = -5,
  S23_MODEL_ERR_LAYOUT = -6,
  S23_MODEL_ERR_QUANT = -7,
  S23_MODEL_ERR_HASH = -8,
  S23_MODEL_ERR_MISSING_KV = -9,
};

/* Validate a parsed GGUF against the contract. Returns S23_MODEL_OK or one of
 * the errors above; `why` (optional) receives a static description string. */
int s23_model_validate(const s23_gguf_t *g, const s23_model_contract_t *c,
                       const char **why);

/* ---- SHA-256 (recorded provenance) ---------------------------------------- */
typedef struct { uint64_t len; uint32_t h[8]; uint8_t tail[64]; uint64_t tail_len; } s23_sha256_t;
void s23_sha256_init(s23_sha256_t *s);
void s23_sha256_update(s23_sha256_t *s, const void *data, size_t n);
void s23_sha256_final(s23_sha256_t *s, char hex_out[65]);   /* 64 hex + NUL */

#ifdef __cplusplus
}
#endif
#endif /* S23_MODEL_REPOSITORY_H */
