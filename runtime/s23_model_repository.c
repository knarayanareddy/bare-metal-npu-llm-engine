/* s23_model_repository.c -- pinned-config validation + provenance hashes. */
#include "s23_model_repository.h"

#include <string.h>

int s23_model_validate(const s23_gguf_t *g, const s23_model_contract_t *c,
                       const char **why) {
  static const char *ok = "ok";
  if (why) *why = ok;
  if (!g || !c) { if (why) *why = "bad args"; return S23_MODEL_ERR_ARGS; }

  /* contract must be fully pinned: fail closed on any unset field */
  if (!c->arch || !c->quant_layout || !c->engram_tensor || c->engram_ndims == 0 ||
      c->experts_per_layer == 0 || c->vocab_size == 0) {
    if (why) *why = "pinned contract field unset (S23_PIN_UNVERIFIED): fill against the pinned llama.cpp Qwen4 config before real-model runs";
    return S23_MODEL_ERR_CONTRACT;
  }

  /* 1. architecture: exact match only (unsupported arch = hard fail) */
  const char *arch; uint64_t alen;
  if (!s23_gguf_get_str(g, "general.architecture", &arch, &alen)) {
    if (why) *why = "general.architecture missing";
    return S23_MODEL_ERR_MISSING_KV;
  }
  if (strlen(c->arch) != alen || memcmp(arch, c->arch, (size_t)alen) != 0) {
    if (why) *why = "unsupported architecture (exact match required)";
    return S23_MODEL_ERR_UNSUPPORTED_ARCH;
  }

  /* 2. scope: vision / MTP are explicitly out of scope -> reject, never partial */
  if (s23_gguf_count_prefix(g, "vision.") > 0 ||
      s23_gguf_count_prefix(g, "mm.") > 0 ||
      s23_gguf_count_prefix(g, "mtp.") > 0) {
    if (why) *why = "vision/MTP tensors declared: out of scope for the first runtime";
    return S23_MODEL_ERR_SCOPE;
  }
  if (s23_gguf_count_prefix(g, "blk.") + s23_gguf_count_prefix(g, "experts.") +
          s23_gguf_count_prefix(g, "token_embd") == 0) {
    if (why) *why = "no text model tensors found";
    return S23_MODEL_ERR_LAYOUT;
  }

  /* 3. Engram table: present with the pinned layout; missing = hard fail */
  const s23_gguf_tensor_t *eg = s23_gguf_find_tensor(g, c->engram_tensor);
  if (!eg) {
    if (why) *why = "Engram tensor missing (a missing table must fail, not silently disable Engram)";
    return S23_MODEL_ERR_NO_ENGRAM;
  }
  if (eg->n_dims != c->engram_ndims || eg->dims[0] == 0 || eg->dims[1] == 0) {
    if (why) *why = "Engram tensor layout mismatch";
    return S23_MODEL_ERR_LAYOUT;
  }

  /* 4. quantization: the pinned layout must be declared and exact */
  const char *q; uint64_t qlen;
  if (!s23_gguf_get_str(g, "s23.quant_layout", &q, &qlen)) {
    if (why) *why = "s23.quant_layout missing (cannot verify weight layout)";
    return S23_MODEL_ERR_QUANT;
  }
  if (strlen(c->quant_layout) != qlen || memcmp(q, c->quant_layout, (size_t)qlen) != 0) {
    if (why) *why = "quantization layout mismatch (pinned: int4 + bf16 group-64 scales)";
    return S23_MODEL_ERR_QUANT;
  }

  /* 5. routed experts present at the pinned density (count consistency) */
  uint64_t experts = s23_gguf_count_prefix(g, "experts.");
  if (experts == 0 || experts % c->experts_per_layer != 0) {
    if (why) *why = "routed expert tensor count inconsistent with the pinned experts-per-layer";
    return S23_MODEL_ERR_LAYOUT;
  }

  if (why) *why = ok;
  return S23_MODEL_OK;
}

/* ---- SHA-256 (FIPS 180-4), dependency-free --------------------------------- */
static const uint32_t K[64] = {
  0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
  0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
  0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
  0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
  0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
  0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
  0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
  0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2,
};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(uint32_t h[8], const uint8_t b[64]) {
  uint32_t w[64];
  for (int i = 0; i < 16; i++)
    w[i] = ((uint32_t)b[i * 4] << 24) | ((uint32_t)b[i * 4 + 1] << 16) |
           ((uint32_t)b[i * 4 + 2] << 8) | b[i * 4 + 3];
  for (int i = 16; i < 64; i++) {
    uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = h[0], b2 = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
  for (int i = 0; i < 64; i++) {
    uint32_t S1 = ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25);
    uint32_t ch = (e & f) ^ (~e & g);
    uint32_t t1 = hh + S1 + ch + K[i] + w[i];
    uint32_t S0 = ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22);
    uint32_t mj = (a & b2) ^ (a & c) ^ (b2 & c);
    uint32_t t2 = S0 + mj;
    hh = g; g = f; f = e; e = d + t1; d = c; c = b2; b2 = a; a = t1 + t2;
  }
  h[0] += a; h[1] += b2; h[2] += c; h[3] += d;
  h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void s23_sha256_init(s23_sha256_t *s) {
  memset(s, 0, sizeof *s);
  s->h[0] = 0x6a09e667; s->h[1] = 0xbb67ae85; s->h[2] = 0x3c6ef372; s->h[3] = 0xa54ff53a;
  s->h[4] = 0x510e527f; s->h[5] = 0x9b05688c; s->h[6] = 0x1f83d9ab; s->h[7] = 0x5be0cd19;
}

void s23_sha256_update(s23_sha256_t *s, const void *data, size_t n) {
  const uint8_t *p = (const uint8_t *)data;
  s->len += n;
  while (n > 0) {
    size_t take = 64 - s->tail_len;
    if (take > n) take = n;
    memcpy(s->tail + s->tail_len, p, take);
    s->tail_len += take; p += take; n -= take;
    if (s->tail_len == 64) { sha_block(s->h, s->tail); s->tail_len = 0; }
  }
}

void s23_sha256_final(s23_sha256_t *s, char hex_out[65]) {
  uint64_t bits = s->len * 8;
  uint8_t pad = 0x80;
  s23_sha256_update(s, &pad, 1);
  uint8_t zero = 0;
  while (s->tail_len != 56) s23_sha256_update(s, &zero, 1);
  uint8_t lenb[8];
  for (int i = 0; i < 8; i++) lenb[i] = (uint8_t)(bits >> (56 - 8 * i));
  s23_sha256_update(s, lenb, 8);
  static const char *hx = "0123456789abcdef";
  for (int i = 0; i < 8; i++)
    for (int j = 0; j < 4; j++) {
      uint8_t byte = (uint8_t)(s->h[i] >> (24 - 8 * j));
      hex_out[i * 8 + j * 2] = hx[byte >> 4];
      hex_out[i * 8 + j * 2 + 1] = hx[byte & 15];
    }
  hex_out[64] = '\0';
}
