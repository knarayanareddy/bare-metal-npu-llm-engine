/* s23_tokenizer.h -- tokenizer contract (brief PR 8.2.3).
 *
 * The first runtime REUSES the llama.cpp tokenizer bound to the pinned llama.cpp
 * commit (tools/llama_baseline/build_android_baseline.sh pins it). This project
 * does NOT hand-write a Qwen4 tokenizer (brief 8.1) and does NOT define a second
 * model format. The functions below are the integration seam: they are compiled
 * into the runtime and return S23_TOK_ERR_NOT_IMPLEMENTED until the runtime is
 * linked against the pinned llama.cpp build -- an explicit error, never a
 * substitute tokenizer.
 *
 * Golden tests against the baseline (8.2.3) run once the pinned llama.cpp build
 * and a real tokenizer file are available; they are UNVERIFIED in this sandbox.
 */
#ifndef S23_TOKENIZER_H
#define S23_TOKENIZER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
  S23_TOK_OK = 0,
  S23_TOK_ERR_ARGS = -1,
  S23_TOK_ERR_NOT_IMPLEMENTED = -2,   /* pinned llama.cpp not linked yet */
  S23_TOK_ERR_TOKENIZER = -3,         /* tokenizer file rejected         */
};

typedef struct s23_tokenizer s23_tokenizer_t;

/* Load the tokenizer that belongs to the GGUF model at `model_path` (llama.cpp
 * resolves the tokenizer metadata/files; nothing is downloaded). */
int s23_tokenizer_load(const char *model_path, s23_tokenizer_t **out);
void s23_tokenizer_free(s23_tokenizer_t *t);

/* text -> ids (caller supplies capacity; returns count or negative error) */
int s23_tokenizer_encode(s23_tokenizer_t *t, const char *text, int32_t *ids, int cap);
/* id -> piece */
int s23_tokenizer_decode(s23_tokenizer_t *t, int32_t id, char *buf, int cap);

#ifdef __cplusplus
}
#endif
#endif /* S23_TOKENIZER_H */
