/* s23_tokenizer.c -- llama.cpp tokenizer seam (see s23_tokenizer.h).
 * Every entry point fails explicitly until the runtime links the pinned
 * llama.cpp tokenizer. There is no fallback tokenizer anywhere in this project.
 */
#include "s23_tokenizer.h"

int s23_tokenizer_load(const char *model_path, s23_tokenizer_t **out) {
  (void)model_path; (void)out;
  return S23_TOK_ERR_NOT_IMPLEMENTED;
}
void s23_tokenizer_free(s23_tokenizer_t *t) { (void)t; }
int s23_tokenizer_encode(s23_tokenizer_t *t, const char *text, int32_t *ids, int cap) {
  (void)t; (void)text; (void)ids; (void)cap;
  return S23_TOK_ERR_NOT_IMPLEMENTED;
}
int s23_tokenizer_decode(s23_tokenizer_t *t, int32_t id, char *buf, int cap) {
  (void)t; (void)id; (void)buf; (void)cap;
  return S23_TOK_ERR_NOT_IMPLEMENTED;
}
