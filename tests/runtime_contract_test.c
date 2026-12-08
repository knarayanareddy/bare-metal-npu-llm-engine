/* runtime_contract_test.c -- host gates for brief PR 8 (runtime skeleton).
 *
 * HOST-TESTED here (device/correctness gates stay UNVERIFIED per the agreed scope):
 *   - GGUF reader: structure validation, metadata access, fail-closed parsing.
 *   - Pinned Qwen4 text-only contract enforcement (8.1): unsupported arch,
 *     missing Engram tensor, wrong tensor layout, quantization mismatch,
 *     vision/MTP out-of-scope rejection, unset contract fields fail closed.
 *   - Provenance hashes (8.1): SHA-256 known-answer vectors (model/tensor
 *     hashes recorded by the runtime).
 *   - Scheduler (8.2.4): LRU eviction, in-flight NEVER counted as cache-
 *     resident, byte accounting.
 *   - Backend interface (8.2.5): explicit selection result, no silent fallback.
 *   - Tokenizer seam (8.2.3): explicit not-implemented (no hand-written
 *     tokenizer, no fallback).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s23_gguf.h"
#include "s23_model_repository.h"
#include "s23_scheduler.h"
#include "s23_backend.h"
#include "s23_tokenizer.h"

static int fails = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", msg); fails++; } } while (0)

/* ---- synthetic GGUF fixture writer ----------------------------------------- */
typedef struct { uint8_t buf[16384]; size_t len; } blob_t;
static void b_u32(blob_t *b, uint32_t v) { memcpy(b->buf + b->len, &v, 4); b->len += 4; }
static void b_u64(blob_t *b, uint64_t v) { memcpy(b->buf + b->len, &v, 8); b->len += 8; }
static void b_str(blob_t *b, const char *s) {
  uint64_t n = strlen(s); b_u64(b, n); memcpy(b->buf + b->len, s, (size_t)n); b->len += (size_t)n;
}
static void b_kv_str(blob_t *b, const char *k, const char *v) {
  b_str(b, k); b_u32(b, S23_GGUF_V_STRING); b_str(b, v);
}
static void b_kv_u64(blob_t *b, const char *k, uint64_t v) {
  b_str(b, k); b_u32(b, S23_GGUF_V_UINT64); b_u64(b, v);
}
static void b_tensor(blob_t *b, const char *name, uint32_t n_dims,
                     uint64_t d0, uint64_t d1, uint32_t dtype) {
  b_str(b, name); b_u32(b, n_dims);
  b_u64(b, d0);
  if (n_dims > 1) b_u64(b, d1);
  b_u32(b, dtype); b_u64(b, 0);
}
static void b_finish(blob_t *b) { while (b->len % 32) b->buf[b->len++] = 0; }
static void b_header(blob_t *b, uint64_t n_tensors, uint64_t n_kv) {
  memset(b, 0, sizeof *b);
  b_u32(b, S23_GGUF_MAGIC); b_u32(b, S23_GGUF_VERSION);
  b_u64(b, n_tensors); b_u64(b, n_kv);
}

/* valid pinned-contract fixture: arch + quant + engram + 2 expert layers x 64 */
static void build_valid(blob_t *b, int experts_per_layer) {
  b_header(b, (uint64_t)(1 + 2 * experts_per_layer), 4);
  b_kv_str(b, "general.architecture", "qwen4_moe");
  b_kv_str(b, "s23.quant_layout", "int4_g64_bf16");
  b_kv_u64(b, "s23.experts_per_layer", (uint64_t)experts_per_layer);
  b_kv_u64(b, "s23.vocab_size", 151000);
  b_tensor(b, "engram.table", 2, 1024, 512, 14);
  for (int l = 0; l < 2; l++)
    for (int e = 0; e < experts_per_layer; e++) {
      char name[64];
      snprintf(name, sizeof name, "experts.blk%d.%d", l, e);
      b_tensor(b, name, 2, 64, 64, 14);
    }
}

static s23_model_contract_t pinned_contract(int experts, uint64_t vocab) {
  s23_model_contract_t c = s23_qwen4_text_contract();
  c.experts_per_layer = (uint64_t)experts;
  c.vocab_size = vocab;
  return c;
}

static void test_gguf_reader(void) {
  blob_t b; s23_gguf_t g; const char *s; uint64_t sl, u;
  build_valid(&b, 2);
  b_finish(&b);
  CHECK(s23_gguf_parse(b.buf, b.len, &g) == 0, "valid GGUF parses");
  CHECK(g.n_tensors == 5 && g.n_kv == 4, "counts parsed");
  CHECK(s23_gguf_get_str(&g, "general.architecture", &s, &sl) == 1 && sl == 9, "string KV read");
  CHECK(s23_gguf_get_u64(&g, "s23.vocab_size", &u) == 1 && u == 151000, "u64 KV read");
  CHECK(s23_gguf_find_tensor(&g, "engram.table") != 0, "tensor lookup");
  CHECK(s23_gguf_count_prefix(&g, "experts.") == 4, "prefix count");

  b_header(&b, 0, 0);
  b.buf[0] = 'X';
  CHECK(s23_gguf_parse(b.buf, b.len, &g) == -2, "bad magic rejected");
  b_header(&b, 0, 0);
  b_finish(&b);
  CHECK(s23_gguf_parse(b.buf, 11, &g) == -2, "truncated header rejected");
  CHECK(s23_gguf_parse(NULL, 100, &g) == -1, "NULL buffer rejected");
}

static void test_contract_gates(void) {
  blob_t b; s23_gguf_t g; const char *why;
  s23_model_contract_t c = pinned_contract(2, 151000);

  build_valid(&b, 2);
  b_finish(&b);
  CHECK(s23_gguf_parse(b.buf, b.len, &g) == 0 && s23_model_validate(&g, &c, &why) == S23_MODEL_OK,
        "valid pinned model accepted");

  /* unset contract fields fail closed */
  s23_model_contract_t unset = s23_qwen4_text_contract();
  CHECK(s23_model_validate(&g, &unset, &why) == S23_MODEL_ERR_CONTRACT,
        "S23_PIN_UNVERIFIED contract fields fail closed");

  /* unsupported architecture */
  b_header(&b, 1, 2);
  b_kv_str(&b, "general.architecture", "llama");
  b_kv_str(&b, "s23.quant_layout", "int4_g64_bf16");
  b_tensor(&b, "engram.table", 2, 4, 4, 14);
  b_finish(&b);
  CHECK(s23_gguf_parse(b.buf, b.len, &g) == 0 &&
        s23_model_validate(&g, &c, &why) == S23_MODEL_ERR_UNSUPPORTED_ARCH,
        "unsupported architecture rejected");

  /* missing Engram tensor (must FAIL, never silently disable) */
  b_header(&b, 1, 2);
  b_kv_str(&b, "general.architecture", "qwen4_moe");
  b_kv_str(&b, "s23.quant_layout", "int4_g64_bf16");
  b_tensor(&b, "token_embd.weight", 2, 4, 4, 14);
  b_finish(&b);
  CHECK(s23_gguf_parse(b.buf, b.len, &g) == 0 &&
        s23_model_validate(&g, &c, &why) == S23_MODEL_ERR_NO_ENGRAM,
        "missing Engram tensor rejected");

  /* wrong Engram layout (rank 1) */
  b_header(&b, 1, 2);
  b_kv_str(&b, "general.architecture", "qwen4_moe");
  b_kv_str(&b, "s23.quant_layout", "int4_g64_bf16");
  b_tensor(&b, "engram.table", 1, 1024, 0, 14);
  b_finish(&b);
  CHECK(s23_gguf_parse(b.buf, b.len, &g) == 0 &&
        s23_model_validate(&g, &c, &why) == S23_MODEL_ERR_LAYOUT,
        "wrong tensor layout rejected");

  /* quantization mismatch */
  b_header(&b, 2, 2);
  b_kv_str(&b, "general.architecture", "qwen4_moe");
  b_kv_str(&b, "s23.quant_layout", "q8_0");
  b_tensor(&b, "engram.table", 2, 4, 4, 14);
  b_tensor(&b, "experts.blk0.0", 2, 4, 4, 14);
  b_finish(&b);
  CHECK(s23_gguf_parse(b.buf, b.len, &g) == 0 &&
        s23_model_validate(&g, &c, &why) == S23_MODEL_ERR_QUANT,
        "quantization mismatch rejected");

  /* missing quant_layout declaration */
  b_header(&b, 2, 1);
  b_kv_str(&b, "general.architecture", "qwen4_moe");
  b_tensor(&b, "engram.table", 2, 4, 4, 14);
  b_tensor(&b, "experts.blk0.0", 2, 4, 4, 14);
  b_finish(&b);
  CHECK(s23_gguf_parse(b.buf, b.len, &g) == 0 &&
        s23_model_validate(&g, &c, &why) == S23_MODEL_ERR_QUANT,
        "missing quant_layout rejected");

  /* vision tensors: out of scope */
  b_header(&b, 2, 2);
  b_kv_str(&b, "general.architecture", "qwen4_moe");
  b_kv_str(&b, "s23.quant_layout", "int4_g64_bf16");
  b_tensor(&b, "engram.table", 2, 4, 4, 14);
  b_tensor(&b, "vision.patch.weight", 2, 4, 4, 14);
  b_finish(&b);
  CHECK(s23_gguf_parse(b.buf, b.len, &g) == 0 &&
        s23_model_validate(&g, &c, &why) == S23_MODEL_ERR_SCOPE,
        "vision tensors rejected (out of scope)");

  /* MTP tensors: out of scope */
  b_header(&b, 2, 2);
  b_kv_str(&b, "general.architecture", "qwen4_moe");
  b_kv_str(&b, "s23.quant_layout", "int4_g64_bf16");
  b_tensor(&b, "engram.table", 2, 4, 4, 14);
  b_tensor(&b, "mtp.0.weight", 2, 4, 4, 14);
  b_finish(&b);
  CHECK(s23_gguf_parse(b.buf, b.len, &g) == 0 &&
        s23_model_validate(&g, &c, &why) == S23_MODEL_ERR_SCOPE,
        "MTP tensors rejected (out of scope)");

  /* expert count inconsistent with pinned experts-per-layer */
  b_header(&b, 2, 2);
  b_kv_str(&b, "general.architecture", "qwen4_moe");
  b_kv_str(&b, "s23.quant_layout", "int4_g64_bf16");
  b_tensor(&b, "engram.table", 2, 4, 4, 14);
  b_tensor(&b, "experts.blk0.0", 2, 4, 4, 14);
  b_finish(&b);
  CHECK(s23_gguf_parse(b.buf, b.len, &g) == 0 &&
        s23_model_validate(&g, &c, &why) == S23_MODEL_ERR_LAYOUT,
        "inconsistent expert count rejected");
}

static void test_sha256(void) {
  char hex[65];
  s23_sha256_t s;
  s23_sha256_init(&s); s23_sha256_final(&s, hex);
  CHECK(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0,
        "SHA-256 empty vector");
  s23_sha256_init(&s); s23_sha256_update(&s, "abc", 3); s23_sha256_final(&s, hex);
  CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0,
        "SHA-256 'abc' vector");
  s23_sha256_init(&s);
  s23_sha256_update(&s, "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56);
  s23_sha256_final(&s, hex);
  CHECK(strcmp(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1") == 0,
        "SHA-256 56-byte vector");
}

static void test_scheduler(void) {
  s23_sched_t s;
  s23_sched_init(&s, 300);
  CHECK(s23_sched_prefetch(&s, 1, 100) == 0, "prefetch admitted");
  CHECK(s23_sched_prefetch(&s, 2, 100) == 0, "second prefetch admitted");
  CHECK(s.resident_bytes == 0 && s.in_flight_bytes == 200,
        "in-flight is NEVER counted as cache-resident");
  CHECK(s23_sched_touch(&s, 1) == 0, "in-flight entry is not touchable/resident");
  s23_sched_arrive(&s, 1);
  CHECK(s.resident_bytes == 100 && s.in_flight_bytes == 100, "arrival moves bytes");
  CHECK(s.bytes_read == 100, "bytes accounted on arrival");
  CHECK(s23_sched_touch(&s, 1) == 1, "resident entry touchable");
  s23_sched_arrive(&s, 2);
  CHECK(s.resident_bytes == 200 && s.in_flight_bytes == 0, "both resident");
  /* admit a third that forces LRU eviction (200 + 150 > 300): id 1 is LRU */
  CHECK(s23_sched_prefetch(&s, 3, 150) == 0, "third prefetch admitted");
  s23_sched_arrive(&s, 3);
  CHECK(s.resident_bytes == 250, "LRU eviction honors capacity");
  CHECK(s23_sched_touch(&s, 1) == 0, "evicted LRU entry is gone");
  CHECK(s23_sched_touch(&s, 2) == 1, "newer entry survived");
  CHECK(s.bytes_read == 350, "cumulative bytes_read");
  CHECK(s23_sched_prefetch(&s, 9, 9999) == -2, "oversized entry never admitted");
  s23_sched_drop(&s, 2);
  CHECK(s.resident_bytes == 150, "drop removes resident bytes");
}

static void test_backend_and_tokenizer(void) {
  s23_backend_kind_t out = (s23_backend_kind_t)99;
  CHECK(s23_backend_select(S23_BACKEND_CPU_REFERENCE, &out) == 0 &&
        out == S23_BACKEND_CPU_REFERENCE, "cpu_reference selectable");
  CHECK(s23_backend_select(S23_BACKEND_HEXAGON_SCALAR, &out) == 0 &&
        out == S23_BACKEND_HEXAGON_SCALAR, "hexagon_scalar selectable");
  out = (s23_backend_kind_t)99;
  CHECK(s23_backend_select(S23_BACKEND_HEXAGON_HVX, &out) == -1 && out == 99,
        "hvx rejected until device-verified (no silent fallback)");
  CHECK(s23_backend_select(S23_BACKEND_HEXAGON_HMX, &out) == -1 && out == 99,
        "hmx rejected until device-verified (no silent fallback)");
  CHECK(s23_backend_info(S23_BACKEND_HEXAGON_HVX)->device_verified == 0,
        "hvx capability honestly reports no device evidence");

  s23_tokenizer_t *t = 0;
  CHECK(s23_tokenizer_load("model.gguf", &t) == S23_TOK_ERR_NOT_IMPLEMENTED,
        "tokenizer seam is explicit not-implemented (no hand-written fallback)");
  CHECK(s23_tokenizer_encode(0, "hi", 0, 0) == S23_TOK_ERR_NOT_IMPLEMENTED,
        "encode seam explicit");
  CHECK(s23_tokenizer_decode(0, 1, 0, 0) == S23_TOK_ERR_NOT_IMPLEMENTED,
        "decode seam explicit");
}

int main(void) {
  test_gguf_reader();
  test_contract_gates();
  test_sha256();
  test_scheduler();
  test_backend_and_tokenizer();
  if (fails) { printf("%d runtime-contract FAILURE(S)\n", fails); return 1; }
  printf("RUNTIME CONTRACT: PASS (GGUF reader, pinned Qwen4 gates, hashes, scheduler, backend, tokenizer seam)\n");
  return 0;
}
