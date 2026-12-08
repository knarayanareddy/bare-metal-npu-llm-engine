/* s23_gguf.c -- minimal read-only GGUF parser (see s23_gguf.h). */
#include "s23_gguf.h"

#include <string.h>

typedef struct {
  const uint8_t *p;
  uint64_t len;
  uint64_t off;
} rd_t;

static int rd_u32(rd_t *r, uint32_t *o) {
  if (r->len - r->off < 4) return -1;
  memcpy(o, r->p + r->off, 4); r->off += 4; return 0;
}
static int rd_u64(rd_t *r, uint64_t *o) {
  if (r->len - r->off < 8) return -1;
  memcpy(o, r->p + r->off, 8); r->off += 8; return 0;
}
static int rd_str(rd_t *r, const char **s, uint64_t *len) {
  uint64_t n;
  if (rd_u64(r, &n) != 0) return -1;
  if (n > r->len - r->off) return -1;
  *s = (const char *)(r->p + r->off);
  *len = n;
  r->off += n;
  return 0;
}

static int kv_is(const s23_gguf_kv_t *kv, const char *key) {
  size_t n = strlen(key);
  return kv->key_len == n && memcmp(kv->key, key, n) == 0;
}
static int t_is(const s23_gguf_tensor_t *t, const char *name) {
  size_t n = strlen(name);
  return t->name_len == n && memcmp(t->name, name, n) == 0;
}

static int skip_value(rd_t *r, uint32_t type, uint32_t *elem_type, uint64_t *n_elems) {
  uint32_t u32; uint64_t u64; const char *s; uint64_t sl;
  switch (type) {
    case S23_GGUF_V_BOOL: case S23_GGUF_V_UINT8: case S23_GGUF_V_INT8:
      if (r->len - r->off < 1) return -1;
      r->off += 1; return 0;
    case S23_GGUF_V_UINT16: case S23_GGUF_V_INT16:
      if (r->len - r->off < 2) return -1;
      r->off += 2; return 0;
    case S23_GGUF_V_UINT32: case S23_GGUF_V_INT32: case S23_GGUF_V_FLOAT32:
      return rd_u32(r, &u32);
    case S23_GGUF_V_UINT64: case S23_GGUF_V_INT64:
      return rd_u64(r, &u64);
    case S23_GGUF_V_STRING:
      return rd_str(r, &s, &sl);
    case S23_GGUF_V_ARRAY: {
      uint32_t et; uint64_t n;
      if (rd_u32(r, &et) != 0 || rd_u64(r, &n) != 0) return -1;
      if (elem_type) *elem_type = et;
      if (n_elems) *n_elems = n;
      for (uint64_t i = 0; i < n; i++)
        if (skip_value(r, et, 0, 0) != 0) return -1;
      return 0;
    }
    default:
      return -1;   /* unknown type: refuse rather than guess */
  }
}

/* tables are capped; oversized metadata is refused (fail-closed). The tables
 * are static (single-threaded loader use); string data points into the caller's
 * buffer and stays valid as long as the buffer does. */
#define S23_GGUF_MAX_KV 4096
#define S23_GGUF_MAX_TENSORS 65536

static s23_gguf_kv_t g_kvs[S23_GGUF_MAX_KV];
static s23_gguf_tensor_t g_tensors[S23_GGUF_MAX_TENSORS];

static int parse_tables(rd_t *r, s23_gguf_t *out) {
  if (out->n_kv > S23_GGUF_MAX_KV || out->n_tensors > S23_GGUF_MAX_TENSORS) return -2;

  for (uint64_t i = 0; i < out->n_kv; i++) {
    const char *key; uint64_t klen;
    if (rd_str(r, &key, &klen) != 0) return -2;
    uint32_t type;
    if (rd_u32(r, &type) != 0) return -2;
    g_kvs[i].key = key;
    g_kvs[i].key_len = klen;
    g_kvs[i].type = type;
    g_kvs[i].elem_type = 0;
    g_kvs[i].n_elems = 0;
    if (type == S23_GGUF_V_ARRAY) {
      /* consume to learn element type/count, then re-read scalar leaves */
      uint64_t save = r->off;
      if (skip_value(r, type, &g_kvs[i].elem_type, &g_kvs[i].n_elems) != 0) return -2;
      r->off = save;
      if (skip_value(r, type, 0, 0) != 0) return -2;
    } else {
      switch (type) {
        case S23_GGUF_V_BOOL: g_kvs[i].v.b = r->p[r->off]; r->off += 1; break;
        case S23_GGUF_V_UINT8: g_kvs[i].v.u = r->p[r->off]; r->off += 1; break;
        case S23_GGUF_V_INT8: g_kvs[i].v.i = (int8_t)r->p[r->off]; r->off += 1; break;
        case S23_GGUF_V_UINT16: { uint16_t x; memcpy(&x, r->p + r->off, 2); g_kvs[i].v.u = x; r->off += 2; break; }
        case S23_GGUF_V_INT16: { int16_t x; memcpy(&x, r->p + r->off, 2); g_kvs[i].v.i = x; r->off += 2; break; }
        case S23_GGUF_V_UINT32: { uint32_t x; memcpy(&x, r->p + r->off, 4); g_kvs[i].v.u = x; r->off += 4; break; }
        case S23_GGUF_V_INT32: { int32_t x; memcpy(&x, r->p + r->off, 4); g_kvs[i].v.i = x; r->off += 4; break; }
        case S23_GGUF_V_FLOAT32: { float x; memcpy(&x, r->p + r->off, 4); g_kvs[i].v.f = x; r->off += 4; break; }
        case S23_GGUF_V_UINT64: { uint64_t x; memcpy(&x, r->p + r->off, 8); g_kvs[i].v.u = x; r->off += 8; break; }
        case S23_GGUF_V_INT64: { int64_t x; memcpy(&x, r->p + r->off, 8); g_kvs[i].v.i = x; r->off += 8; break; }
        case S23_GGUF_V_STRING: {
          const char *s; uint64_t sl;
          if (rd_str(r, &s, &sl) != 0) return -2;
          g_kvs[i].v.s.p = s; g_kvs[i].v.s.len = sl;
          break;
        }
        default: return -2;
      }
    }
  }
  out->kvs = g_kvs;

  for (uint64_t i = 0; i < out->n_tensors; i++) {
    const char *name; uint64_t nlen;
    if (rd_str(r, &name, &nlen) != 0) return -2;
    uint32_t n_dims;
    if (rd_u32(r, &n_dims) != 0 || n_dims == 0 || n_dims > 4) return -2;
    g_tensors[i].name = name;
    g_tensors[i].name_len = nlen;
    g_tensors[i].n_dims = n_dims;
    for (uint32_t d = 0; d < 4; d++) g_tensors[i].dims[d] = 0;
    for (uint32_t d = 0; d < n_dims; d++)
      if (rd_u64(r, &g_tensors[i].dims[d]) != 0) return -2;
    if (rd_u32(r, &g_tensors[i].dtype) != 0) return -2;
    if (rd_u64(r, &g_tensors[i].offset) != 0) return -2;
  }
  out->tensors = g_tensors;

  uint64_t align = 32;   /* GGUF default; "general.alignment" overrides */
  for (uint64_t i = 0; i < out->n_kv; i++)
    if (kv_is(&g_kvs[i], "general.alignment") && g_kvs[i].type == S23_GGUF_V_UINT64)
      align = g_kvs[i].v.u;
  if (align == 0 || (align & (align - 1)) != 0) return -2;
  out->data_start = (r->off + align - 1) & ~(align - 1);
  if (out->data_start > r->len) return -2;
  return 0;
}

int s23_gguf_parse(const void *buf, uint64_t len, s23_gguf_t *out) {
  if (!buf || !out) return -1;
  memset(out, 0, sizeof *out);
  rd_t r = { (const uint8_t *)buf, len, 0 };

  uint32_t magic, version;
  if (rd_u32(&r, &magic) != 0 || magic != S23_GGUF_MAGIC) return -2;
  if (rd_u32(&r, &version) != 0 || version != S23_GGUF_VERSION) return -2;
  uint64_t n_tensors, n_kv;
  if (rd_u64(&r, &n_tensors) != 0 || rd_u64(&r, &n_kv) != 0) return -2;
  /* sanity caps: a corrupt count must fail fast, never allocate wildly */
  if (n_tensors > (1u << 20) || n_kv > (1u << 20)) return -2;

  out->version = version;
  out->n_tensors = n_tensors;
  out->n_kv = n_kv;
  out->file_size = len;
  return parse_tables(&r, out);
}

int s23_gguf_get_str(const s23_gguf_t *g, const char *key, const char **s, uint64_t *len) {
  if (!g || !key) return 0;
  for (uint64_t i = 0; i < g->n_kv; i++)
    if (g->kvs[i].type == S23_GGUF_V_STRING && kv_is(&g->kvs[i], key)) {
      *s = g->kvs[i].v.s.p; *len = g->kvs[i].v.s.len;
      return 1;
    }
  return 0;
}

int s23_gguf_get_u64(const s23_gguf_t *g, const char *key, uint64_t *out) {
  if (!g || !key) return 0;
  for (uint64_t i = 0; i < g->n_kv; i++)
    if (kv_is(&g->kvs[i], key)) {
      switch (g->kvs[i].type) {
        case S23_GGUF_V_UINT8: case S23_GGUF_V_UINT16:
        case S23_GGUF_V_UINT32: case S23_GGUF_V_UINT64:
          *out = g->kvs[i].v.u; return 1;
        case S23_GGUF_V_INT8: case S23_GGUF_V_INT16:
        case S23_GGUF_V_INT32: case S23_GGUF_V_INT64:
          if (g->kvs[i].v.i < 0) return 0;
          *out = (uint64_t)g->kvs[i].v.i; return 1;
        default: return 0;
      }
    }
  return 0;
}

const s23_gguf_tensor_t *s23_gguf_find_tensor(const s23_gguf_t *g, const char *name) {
  if (!g || !name) return 0;
  for (uint64_t i = 0; i < g->n_tensors; i++)
    if (t_is(&g->tensors[i], name)) return &g->tensors[i];
  return 0;
}

uint64_t s23_gguf_count_prefix(const s23_gguf_t *g, const char *prefix) {
  uint64_t n = 0;
  size_t pl = strlen(prefix);
  if (!g) return 0;
  for (uint64_t i = 0; i < g->n_tensors; i++)
    if (g->tensors[i].name_len >= pl && memcmp(g->tensors[i].name, prefix, pl) == 0) n++;
  return n;
}
