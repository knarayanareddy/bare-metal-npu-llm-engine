/* s23_gguf.h -- minimal GGUF reader for the first real-model runtime (brief PR 8.1).
 *
 * GGUF is llama.cpp's model format (public, stable: magic "GGUF", u32 version,
 * u64 tensor_count, u64 kv_count, then metadata KVs, then tensor descriptors,
 * then the aligned data section). This reader is intentionally read-only and
 * minimal: it validates structure and exposes metadata + tensor descriptors so
 * the model repository can enforce the pinned Qwen4 text-only contract.
 *
 * The project does NOT define a second model format and does NOT hand-write a
 * tokenizer: tokenization goes through the pinned llama.cpp tokenizer (see
 * s23_tokenizer.h).
 */
#ifndef S23_GGUF_H
#define S23_GGUF_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define S23_GGUF_MAGIC 0x46554747u /* "GGUF" little-endian */
#define S23_GGUF_VERSION 3u

/* metadata value types (subset used by this runtime) */
enum {
  S23_GGUF_V_BOOL = 0, S23_GGUF_V_UINT8 = 1, S23_GGUF_V_INT8 = 2,
  S23_GGUF_V_UINT16 = 3, S23_GGUF_V_INT16 = 4, S23_GGUF_V_UINT32 = 5,
  S23_GGUF_V_INT32 = 6, S23_GGUF_V_FLOAT32 = 7, S23_GGUF_V_STRING = 9,
  S23_GGUF_V_ARRAY = 10, S23_GGUF_V_UINT64 = 11, S23_GGUF_V_INT64 = 12,
};

typedef struct {
  const char *key;
  uint64_t key_len;
  uint32_t type;          /* S23_GGUF_V_* (S23_GGUF_V_ARRAY for arrays)     */
  uint32_t elem_type;     /* for arrays: element type                        */
  uint64_t n_elems;       /* for arrays: element count                       */
  union {
    int64_t i; uint64_t u; double f; int b;
    struct { const char *p; uint64_t len; } s;   /* string (not NUL-terminated) */
  } v;
} s23_gguf_kv_t;

typedef struct {
  const char *name;
  uint64_t name_len;
  uint32_t n_dims;
  uint64_t dims[4];       /* GGUF order: dims[0] = innermost (columns)       */
  uint32_t dtype;         /* ggml type id (0=F32, 1=F16, 14=BF16, ...)       */
  uint64_t offset;        /* byte offset from the start of the data section  */
} s23_gguf_tensor_t;

typedef struct {
  uint32_t version;
  uint64_t n_tensors;
  uint64_t n_kv;
  uint64_t data_start;    /* file offset of the aligned data section         */
  uint64_t file_size;
  const s23_gguf_kv_t *kvs;
  const s23_gguf_tensor_t *tensors;
} s23_gguf_t;

/* Parse a GGUF image held in memory. Returns 0 on success, -1 on bad args,
 * -2 on a malformed/truncated file (never partially trusted after an error). */
int s23_gguf_parse(const void *buf, uint64_t len, s23_gguf_t *out);

/* Metadata lookup helpers. Return 1 + value when the key exists with the
 * requested type, else 0 (absence is a normal condition the caller gates on). */
int s23_gguf_get_str(const s23_gguf_t *g, const char *key, const char **s, uint64_t *len);
int s23_gguf_get_u64(const s23_gguf_t *g, const char *key, uint64_t *out);
const s23_gguf_tensor_t *s23_gguf_find_tensor(const s23_gguf_t *g, const char *name);
uint64_t s23_gguf_count_prefix(const s23_gguf_t *g, const char *prefix);

#ifdef __cplusplus
}
#endif
#endif /* S23_GGUF_H */
