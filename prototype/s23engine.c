// s23engine.c -- host-side reference pipeline for "one model, one chip" inference.
//
// A *mechanism prototype*: a miniature model sharing the key mechanisms of Qwen4-35B-A3B (+Engram).
// It is NOT a structurally faithful Qwen4 runtime: no four-stream Hyper-Connections / gated
// residual, no sparse attention + indexer, simplified GDN gate/head mapping, no MTP, no vision.
// It exists to validate the streaming/I/O/memory mechanisms and the byte accounting -- not
// model performance and not phone speed. Mechanisms represented:
//   - 3:1 Gated-DeltaNet : gated-attention layer pattern
//   - every layer is an MoE: top-8 routed int4 experts + 1 resident shared expert
//   - an Engram layer: hashed n-gram rows looked up in a big table that lives ONLY on flash
//
// The parts that decide whether the idea works on a phone are real here:
//   * routed experts are NOT resident. They live in experts.bin and are streamed through a
//     bounded RAM cache (LRU + pinning) by async I/O workers (O_DIRECT when available)
//   * the Engram table is never loaded; rows are packed 128-value rows (the real GGUF geometry)
//     fetched via the 4 KiB page(s) that contain them, issued the moment token ids are known
//     and consumed at the Engram layer (id-addressed => prefetchable, but scattered => the
//     naive reader moves ~64 KiB/token for ~1.1 KiB of useful payload at real-scale bpw)
//   * prefill is processed in chunks and MoE is grouped per expert, so every expert is read
//     at most once per chunk per layer (this is what makes prefill flash-bound, not FLOP-bound)
//   * a flash device model (bandwidth + latency) emulates UFS 4.0 so the overlap can be tested
//
// The math kernels here are plain C. On the phone they would be replaced by HVX/HMX kernels
// behind the same function boundaries (qmatmul, delta_step, attention).
//
// Weights are synthetic (random). Output text is meaningless; the I/O + scheduling pipeline,
// determinism, and bytes-moved accounting are what this validates.
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <pthread.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>
#include <stdatomic.h>
#include <sys/stat.h>

enum {
  D = 256, NL = 12, NE = 128, TOPK = 8, FF = 256, VOC = 1024, GS = 64, NG = D / GS,
  NQK = 2, NVH = 4, DK = 32, DV = 32,
  NH = 4, NKV = 2, HD = 32, ROT = 16, MAXCTX = 1024,
  // Engram: mirror the real GGUF tensor geometry -- packed 128-value rows (the stored tensor is
  // 128 x 160,003,584 values). A row is 68 B here (128 int4 + 2 bf16 group scales) and is fetched
  // via the 4 KiB page(s) that contain it; 16 rows/token (2 slices x 4 heads x 2 orders) cover
  // the D-wide update. Scattered page reads => realistic read amplification, not padded rows.
  ER_ROWS = 1 << 20, EG_ROW_VALUES = 128, EG_ROW_BYTES = 68, EG_SLICES = D / EG_ROW_VALUES,
  EG_HEADS = 4, EG_ORDERS = 2, EG_LAYER = 1,
  EG_PER_TOK = EG_HEADS * EG_ORDERS * EG_SLICES, PAGE = 4096, MAXCHUNK = 128,
  MAT_BYTES = FF * (D / 2) + FF * NG * 2,          // int4 data + bf16 group scales = 34816
  EXP_BYTES = 106496                                // 3 matrices padded to 26 pages
};

static inline int is_attn(int l) { return (l & 3) == 3; }

/* ------------------------------ utils ------------------------------ */
static uint64_t now_ns(void) {
  struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec;
}
static uint64_t splitmix(uint64_t *s) {
  uint64_t z = (*s += 0x9e3779b97f4a7c15ull);
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
  return z ^ (z >> 31);
}
static float frand(uint64_t *s) { return (float)(splitmix(s) >> 40) / 8388608.0f - 1.0f; }
static float fgauss(uint64_t *s) { return (frand(s) + frand(s) + frand(s) + frand(s)) * 0.866f; }
static float bf16_to_f(uint16_t v) { uint32_t u = (uint32_t)v << 16; float f; memcpy(&f, &u, 4); return f; }
static uint16_t f_to_bf16(float f) { uint32_t u; memcpy(&u, &f, 4); return (uint16_t)(u >> 16); }
static float sigmoidf(float x) { return 1.0f / (1.0f + expf(-x)); }
static float siluf(float x) { return x * sigmoidf(x); }
static size_t g_resident_bytes = 0;
static void *xmalloc(size_t n) { void *p = calloc(1, n); if (!p) { perror("calloc"); exit(1); } g_resident_bytes += n; return p; }
static float *randmat(int rows, int cols, uint64_t seed) {
  float *m = xmalloc((size_t)rows * cols * 4); uint64_t s = seed; float sc = 1.0f / sqrtf((float)cols);
  for (size_t i = 0; i < (size_t)rows * cols; i++) m[i] = fgauss(&s) * sc;
  return m;
}
static void matvec(const float *W, int rows, int cols, const float *x, float *out) {
  for (int r = 0; r < rows; r++) { const float *w = W + (size_t)r * cols; float a = 0; for (int c = 0; c < cols; c++) a += w[c] * x[c]; out[r] = a; }
}
static void rmsnorm(const float *x, float *o, int n) {
  float ss = 0; for (int i = 0; i < n; i++) ss += x[i] * x[i];
  float r = 1.0f / sqrtf(ss / n + 1e-6f); for (int i = 0; i < n; i++) o[i] = x[i] * r;
}
static void l2norm(float *x, int n) {
  float ss = 0; for (int i = 0; i < n; i++) ss += x[i] * x[i];
  float r = 1.0f / sqrtf(ss + 1e-6f); for (int i = 0; i < n; i++) x[i] *= r;
}

/* --------------------------- int4 matmul ---------------------------- */
// Matrix layout: data[rows][128] (byte i of group g: low nibble = elem g*64+i, high = g*64+i+32),
// followed by bf16 scales[rows][4]. value = (nibble-8) * scale.
static void dequant_row(const uint8_t *mat, int r, float *w) {
  const uint8_t *d = mat + (size_t)r * (D / 2);
  const uint16_t *sc = (const uint16_t *)(mat + (size_t)FF * (D / 2));
  for (int g = 0; g < NG; g++) {
    float s = bf16_to_f(sc[r * NG + g]);
    for (int i = 0; i < 32; i++) {
      uint8_t b = d[g * 32 + i];
      w[g * GS + i] = ((int)(b & 15) - 8) * s;
      w[g * GS + i + 32] = ((int)(b >> 4) - 8) * s;
    }
  }
}
// out[m][rows] = X[m][256] * W^T ; the dequantized row is reused across all m tokens
static void qmatmul(const uint8_t *mat, const float *x, int m, float *out) {
  float w[D];
  for (int r = 0; r < FF; r++) {
    dequant_row(mat, r, w);
    for (int j = 0; j < m; j++) { const float *xj = x + (size_t)j * D; float a = 0; for (int c = 0; c < D; c++) a += w[c] * xj[c]; out[(size_t)j * FF + r] = a; }
  }
}

/* ---------------------------- flash model --------------------------- */
static double g_mbps = 0, g_lat_us = 0;
static pthread_mutex_t dev_m = PTHREAD_MUTEX_INITIALIZER;
static uint64_t dev_busy = 0;
static atomic_ullong st_bytes_exp, st_bytes_eg, st_reads_exp, st_reads_eg;
static void flash_delay(size_t bytes) {
  if (g_mbps <= 0) return;
  pthread_mutex_lock(&dev_m);
  uint64_t now = now_ns(), start = now > dev_busy ? now : dev_busy;
  dev_busy = start + (uint64_t)((double)bytes * 1000.0 / g_mbps);       // bytes / (MB/s) in ns
  uint64_t done = dev_busy + (uint64_t)(g_lat_us * 1000.0);
  pthread_mutex_unlock(&dev_m);
  struct timespec ts = { .tv_sec = done / 1000000000ull, .tv_nsec = done % 1000000000ull };
  clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
}

/* ------------------- expert cache + async loader -------------------- */
typedef struct { int key, state, pin, spec; uint64_t last; uint8_t *buf; } Entry;   // state 0 empty 1 loading 2 ready
typedef struct Job { int kind; Entry *e; off_t off; size_t len; void *dst; struct Job *next; } Job;
static Entry *cache; static int nslots; static int slot_of[NL * NE];
static pthread_mutex_t cm = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t cc = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t jm = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t jc = PTHREAD_COND_INITIALIZER;
static Job *jq_hi, *jq_hi_tail, *jq_lo, *jq_lo_tail; static int quit_workers;
static int fd_exp_d = -1, fd_exp_b = -1, fd_eg_d = -1, fd_eg_b = -1; static int g_direct_ok = 0;
static uint64_t tick;
static atomic_int eg_pending;
static uint64_t st_hit, st_inflight, st_miss, st_spec_issued, st_spec_used, st_spec_wasted;

static void enqueue(Job *j, int lo) {
  pthread_mutex_lock(&jm); j->next = NULL;
  if (lo) { if (jq_lo_tail) jq_lo_tail->next = j; else jq_lo = j; jq_lo_tail = j; }
  else { if (jq_hi_tail) jq_hi_tail->next = j; else jq_hi = j; jq_hi_tail = j; }
  pthread_cond_signal(&jc); pthread_mutex_unlock(&jm);
}
static void do_pread(int fdd, int fdb, void *dst, size_t len, off_t off) {
  ssize_t r = -1;
  if (fdd >= 0) r = pread(fdd, dst, len, off);
  if (r != (ssize_t)len) { r = pread(fdb, dst, len, off); posix_fadvise(fdb, off, len, POSIX_FADV_DONTNEED); }
  if (r != (ssize_t)len) { fprintf(stderr, "short read %zd/%zu @%ld (%s)\n", r, len, (long)off, strerror(errno)); exit(1); }
}
static void *worker(void *arg) {
  (void)arg;
  for (;;) {
    pthread_mutex_lock(&jm);
    while (!jq_hi && !jq_lo && !quit_workers) pthread_cond_wait(&jc, &jm);
    if (!jq_hi && !jq_lo && quit_workers) { pthread_mutex_unlock(&jm); return NULL; }
    Job *j;
    if (jq_hi) { j = jq_hi; jq_hi = j->next; if (!jq_hi) jq_hi_tail = NULL; }
    else { j = jq_lo; jq_lo = j->next; if (!jq_lo) jq_lo_tail = NULL; }
    pthread_mutex_unlock(&jm);
    if (j->kind == 0) {
      do_pread(fd_exp_d, fd_exp_b, j->dst, j->len, j->off); flash_delay(j->len);
      atomic_fetch_add(&st_bytes_exp, j->len); atomic_fetch_add(&st_reads_exp, 1);
      pthread_mutex_lock(&cm); j->e->state = 2; pthread_cond_broadcast(&cc); pthread_mutex_unlock(&cm);
    } else {
      do_pread(fd_eg_d, fd_eg_b, j->dst, j->len, j->off); flash_delay(j->len);
      atomic_fetch_add(&st_bytes_eg, j->len); atomic_fetch_add(&st_reads_eg, 1);
      atomic_fetch_sub(&eg_pending, 1);
      pthread_mutex_lock(&cm); pthread_cond_broadcast(&cc); pthread_mutex_unlock(&cm);
    }
    free(j);
  }
}
// status: 0 = hit(ready) 1 = in-flight(overlapped) 2 = miss(demand load) ; returns NULL if nonblock and no victim
static Entry *acquire(int key, int pin, int spec, int nonblock, int *status) {
  pthread_mutex_lock(&cm);
  int s = slot_of[key];
  if (s >= 0) {
    Entry *e = &cache[s]; e->pin += pin; e->last = ++tick;
    if (status) *status = e->state == 2 ? 0 : 1;
    if (!spec && e->spec) { e->spec = 0; st_spec_used++; }
    pthread_mutex_unlock(&cm); return e;
  }
  for (;;) {
    int v = -1; uint64_t best = ~0ull;
    for (int i = 0; i < nslots; i++) {
      Entry *e = &cache[i]; if (e->state == 1 || e->pin) continue;
      if (e->state == 0) { v = i; break; }
      if (e->last < best) { best = e->last; v = i; }
    }
    if (v >= 0) { s = v; break; }
    if (nonblock) { pthread_mutex_unlock(&cm); return NULL; }
    pthread_cond_wait(&cc, &cm);
  }
  Entry *e = &cache[s];
  if (e->state == 2) { slot_of[e->key] = -1; if (e->spec) st_spec_wasted++; }
  e->key = key; e->state = 1; e->pin = pin; e->spec = spec; e->last = ++tick; slot_of[key] = s;
  if (spec) st_spec_issued++;
  pthread_mutex_unlock(&cm);
  Job *j = calloc(1, sizeof(Job)); j->kind = 0; j->e = e; j->off = (off_t)key * EXP_BYTES; j->len = EXP_BYTES; j->dst = e->buf;
  enqueue(j, spec);
  if (status) *status = 2;
  return e;
}
static double st_stall_exp_s, st_stall_eg_s;
static void wait_ready(Entry *e) {
  uint64_t t0 = now_ns();
  pthread_mutex_lock(&cm); while (e->state != 2) pthread_cond_wait(&cc, &cm); pthread_mutex_unlock(&cm);
  st_stall_exp_s += (now_ns() - t0) * 1e-9;
}
static void release(Entry *e) { pthread_mutex_lock(&cm); e->pin--; pthread_cond_broadcast(&cc); pthread_mutex_unlock(&cm); }

/* ------------------------------ model ------------------------------- */
typedef struct { float *wq, *wk, *wv, *wb, *wa, *wo; float alog[NVH], dtb[NVH]; } DeltaW;
typedef struct { float *wq, *wk, *wv, *wo; } AttW;
typedef struct { float *router, bias[NE], *sg, *su, *sd; } MoeW;
static DeltaW dw[NL]; static AttW aw[NL]; static MoeW mw[NL];
static float *emb, *lm_head;
static float *S[NL];                 // delta state [NVH][DV][DK]
static float *kc[NL], *vc[NL];       // KV cache [MAXCTX][NKV*HD]
static int hist[MAXCTX + 1];
static float skew = 1.0f, spec_on = 1;

static void init_model(uint64_t seed) {
  emb = randmat(VOC, D, seed ^ 1); lm_head = randmat(VOC, D, seed ^ 2);
  for (int l = 0; l < NL; l++) {
    uint64_t s = seed * 1000 + l * 17;
    if (is_attn(l)) {
      aw[l].wq = randmat(NH * HD, D, s + 1); aw[l].wk = randmat(NKV * HD, D, s + 2);
      aw[l].wv = randmat(NKV * HD, D, s + 3); aw[l].wo = randmat(D, NH * HD, s + 4);
      kc[l] = xmalloc((size_t)MAXCTX * NKV * HD * 4); vc[l] = xmalloc((size_t)MAXCTX * NKV * HD * 4);
    } else {
      dw[l].wq = randmat(NQK * DK, D, s + 1); dw[l].wk = randmat(NQK * DK, D, s + 2);
      dw[l].wv = randmat(NVH * DV, D, s + 3); dw[l].wb = randmat(NVH, D, s + 4);
      dw[l].wa = randmat(NVH, D, s + 5); dw[l].wo = randmat(D, NVH * DV, s + 6);
      for (int h = 0; h < NVH; h++) { dw[l].alog[h] = logf(0.05f + 0.05f * h); dw[l].dtb[h] = 0; }
      S[l] = xmalloc((size_t)NVH * DV * DK * 4);
    }
    mw[l].router = randmat(NE, D, s + 7);
    mw[l].sg = randmat(FF, D, s + 8); mw[l].su = randmat(FF, D, s + 9); mw[l].sd = randmat(D, FF, s + 10);
    // synthetic popularity skew (real models are skewed; measure on a real trace before trusting hit rates)
    int perm[NE]; for (int i = 0; i < NE; i++) perm[i] = i;
    uint64_t ps = s + 99; for (int i = NE - 1; i > 0; i--) { int j = splitmix(&ps) % (i + 1); int t = perm[i]; perm[i] = perm[j]; perm[j] = t; }
    for (int r = 0; r < NE; r++) mw[l].bias[perm[r]] = skew * 3.0f * (1.0f - logf(1.0f + r) / logf(1.0f + NE));
  }
}

static void mix_delta(int l, const float *xn, float *out) {
  float q[NQK * DK], k[NQK * DK], v[NVH * DV], b[NVH], a[NVH], o[NVH * DV];
  matvec(dw[l].wq, NQK * DK, D, xn, q); matvec(dw[l].wk, NQK * DK, D, xn, k); matvec(dw[l].wv, NVH * DV, D, xn, v);
  matvec(dw[l].wb, NVH, D, xn, b); matvec(dw[l].wa, NVH, D, xn, a);
  for (int h = 0; h < NQK; h++) { l2norm(q + h * DK, DK); l2norm(k + h * DK, DK); }
  for (int h = 0; h < NVH; h++) {
    int g = h / (NVH / NQK); float beta = sigmoidf(b[h]);
    float sp = logf(1.0f + expf(a[h] + dw[l].dtb[h])); float alpha = expf(-expf(dw[l].alog[h]) * sp);   // decay gate
    float *St = S[l] + (size_t)h * DV * DK; const float *kk = k + g * DK, *qq = q + g * DK;
    for (int i = 0; i < DV; i++) {
      float *row = St + i * DK; float kv = 0;
      for (int t = 0; t < DK; t++) { row[t] *= alpha; kv += row[t] * kk[t]; }
      float d = (v[h * DV + i] - kv) * beta; float oo = 0;                 // delta rule: S += beta (v - S k) k^T
      for (int t = 0; t < DK; t++) { row[t] += d * kk[t]; oo += row[t] * qq[t]; }
      o[h * DV + i] = oo / sqrtf((float)DK);
    }
    float tmp[DV]; rmsnorm(o + h * DV, tmp, DV); memcpy(o + h * DV, tmp, sizeof tmp);
  }
  matvec(dw[l].wo, D, NVH * DV, o, out);
}
static void rope(float *x, int pos) {
  for (int i = 0; i < ROT / 2; i++) {
    float f = powf(10000.0f, -2.0f * i / ROT), c = cosf(pos * f), s = sinf(pos * f);
    float a = x[i], b = x[i + ROT / 2]; x[i] = a * c - b * s; x[i + ROT / 2] = a * s + b * c;
  }
}
static void mix_attn(int l, const float *xn, int pos, float *out) {
  float q[NH * HD], k[NKV * HD], v[NKV * HD], o[NH * HD];
  matvec(aw[l].wq, NH * HD, D, xn, q); matvec(aw[l].wk, NKV * HD, D, xn, k); matvec(aw[l].wv, NKV * HD, D, xn, v);
  for (int h = 0; h < NH; h++) rope(q + h * HD, pos);
  for (int h = 0; h < NKV; h++) rope(k + h * HD, pos);
  memcpy(kc[l] + (size_t)pos * NKV * HD, k, sizeof k); memcpy(vc[l] + (size_t)pos * NKV * HD, v, sizeof v);
  for (int h = 0; h < NH; h++) {
    int g = h / (NH / NKV); float sc[MAXCTX], mx = -1e30f;
    for (int t = 0; t <= pos; t++) {
      const float *kk = kc[l] + (size_t)t * NKV * HD + g * HD; float a = 0;
      for (int i = 0; i < HD; i++) a += q[h * HD + i] * kk[i];
      sc[t] = a / sqrtf((float)HD); if (sc[t] > mx) mx = sc[t];
    }
    float z = 0; for (int t = 0; t <= pos; t++) { sc[t] = expf(sc[t] - mx); z += sc[t]; }
    for (int i = 0; i < HD; i++) o[h * HD + i] = 0;
    for (int t = 0; t <= pos; t++) { const float *vv = vc[l] + (size_t)t * NKV * HD + g * HD; float p = sc[t] / z; for (int i = 0; i < HD; i++) o[h * HD + i] += p * vv[i]; }
  }
  matvec(aw[l].wo, D, NH * HD, o, out);
}

/* ------------------------------ engram ------------------------------ */
// Real layout: packed 128-value rows scattered over the table. A row is fetched via the 4 KiB
// page(s) that contain it (a row can straddle a page boundary) and extracted, then assembled
// slice-wise into a D-wide vector per (head, order). 16 scattered rows/token => ~64 KiB/token
// moved naively vs ~1.1 KiB of useful payload at real-scale bpw; a hot-row cache / page
// coalescing is P5 work. Rows are addressed by n-gram hash of token ids only => prefetchable.
static uint8_t *eg_buf;   // [MAXCHUNK][EG_PER_TOK][2 pages]
static uint64_t eg_hash(int p, int order, int head, int slice) {
  uint64_t h = 0xcbf29ce484222325ull ^ ((uint64_t)order << 56) ^ ((uint64_t)head << 48) ^ ((uint64_t)slice << 40);
  for (int i = 0; i < order; i++) { int t = p - i >= 0 ? hist[p - i] : 0; h = (h ^ (uint64_t)(t + 1)) * 0x100000001b3ull; h ^= h >> 29; }
  uint64_t s = h; return splitmix(&s);
}
static off_t eg_row_off(int p, int order, int head, int slice) {
  return (off_t)(eg_hash(p, order, head, slice) % ER_ROWS) * EG_ROW_BYTES;
}
static inline int eg_idx(int j, int oi, int h, int sl) {
  return ((j * EG_ORDERS + oi) * EG_HEADS + h) * EG_SLICES + sl;
}
static void engram_issue(int p0, int n) {
  for (int j = 0; j < n; j++) for (int oi = 0; oi < EG_ORDERS; oi++) for (int h = 0; h < EG_HEADS; h++) for (int sl = 0; sl < EG_SLICES; sl++) {
    off_t off = eg_row_off(p0 + j, oi + 2, h, sl);
    off_t pg = off & ~(off_t)(PAGE - 1);
    size_t within = (size_t)(off & (PAGE - 1));
    uint8_t *dst = eg_buf + (size_t)eg_idx(j, oi, h, sl) * 2 * PAGE;
    int npg = (within + EG_ROW_BYTES > PAGE) ? 2 : 1;
    for (int k = 0; k < npg; k++) {
      Job *jb = calloc(1, sizeof(Job));
      jb->kind = 1; jb->off = pg + (off_t)k * PAGE; jb->len = PAGE;
      jb->dst = dst + (size_t)k * PAGE;
      atomic_fetch_add(&eg_pending, 1);
      enqueue(jb, 0);
    }
  }
}
static void engram_apply(int p0, int n, float (*x)[D]) {
  uint64_t t0 = now_ns();
  pthread_mutex_lock(&cm); while (atomic_load(&eg_pending) > 0) pthread_cond_wait(&cc, &cm); pthread_mutex_unlock(&cm);
  st_stall_eg_s += (now_ns() - t0) * 1e-9;
  for (int j = 0; j < n; j++) {
    float e[D] = {0}, w[EG_ROW_VALUES], xn[D];
    for (int oi = 0; oi < EG_ORDERS; oi++) for (int h = 0; h < EG_HEADS; h++) for (int sl = 0; sl < EG_SLICES; sl++) {
      off_t off = eg_row_off(p0 + j, oi + 2, h, sl);
      size_t within = (size_t)(off & (PAGE - 1));
      const uint8_t *entry = eg_buf + (size_t)eg_idx(j, oi, h, sl) * 2 * PAGE;
      uint8_t row[EG_ROW_BYTES];
      if (within + EG_ROW_BYTES <= PAGE) memcpy(row, entry + within, EG_ROW_BYTES);
      else {
        size_t first = PAGE - within;
        memcpy(row, entry + within, first);
        memcpy(row + first, entry + PAGE, EG_ROW_BYTES - first);
      }
      const uint16_t *sc = (const uint16_t *)(row + EG_ROW_VALUES / 2);
      for (int g = 0; g < EG_ROW_VALUES / GS; g++) {
        float s = bf16_to_f(sc[g]);
        for (int i = 0; i < 32; i++) {
          uint8_t b = row[g * 32 + i];
          w[g * GS + i] = ((int)(b & 15) - 8) * s;
          w[g * GS + i + 32] = ((int)(b >> 4) - 8) * s;
        }
      }
      for (int c = 0; c < EG_ROW_VALUES; c++) e[sl * EG_ROW_VALUES + c] += w[c] * (1.0f / (EG_HEADS * EG_ORDERS));
    }
    rmsnorm(x[j], xn, D); float dot = 0; for (int c = 0; c < D; c++) dot += xn[c] * e[c];
    float gate = sigmoidf(dot * 4.0f - 1.0f);                                  // context-aware gate
    for (int c = 0; c < D; c++) x[j][c] += gate * e[c] * 8.0f;
  }
}

/* ------------------------------ MoE layer --------------------------- */
static void route(int l, const float *xn, int *idx, float *wt) {
  float lg[NE]; matvec(mw[l].router, NE, D, xn, lg); for (int e = 0; e < NE; e++) lg[e] += mw[l].bias[e];
  float mx = -1e30f; uint8_t used[NE] = {0};
  for (int k = 0; k < TOPK; k++) {
    int b = -1; for (int e = 0; e < NE; e++) if (!used[e] && (b < 0 || lg[e] > lg[b])) b = e;
    used[b] = 1; idx[k] = b; wt[k] = lg[b]; if (k == 0) mx = lg[b];
  }
  float z = 0; for (int k = 0; k < TOPK; k++) { wt[k] = expf(wt[k] - mx); z += wt[k]; } for (int k = 0; k < TOPK; k++) wt[k] /= z;
}
static uint64_t st_expert_applies;
static void moe_layer(int l, int n, float (*x)[D]) {
  static float xn[MAXCHUNK][D], acc[MAXCHUNK][D];
  static int ridx[MAXCHUNK][TOPK]; static float rwt[MAXCHUNK][TOPK];
  for (int j = 0; j < n; j++) { rmsnorm(x[j], xn[j], D); route(l, xn[j], ridx[j], rwt[j]); }
  // group tokens by expert
  static int cnt[NE]; static int tl[NE][MAXCHUNK]; static float tw[NE][MAXCHUNK];
  memset(cnt, 0, sizeof cnt);
  for (int j = 0; j < n; j++) for (int k = 0; k < TOPK; k++) { int e = ridx[j][k]; tl[e][cnt[e]] = j; tw[e][cnt[e]] = rwt[j][k]; cnt[e]++; }
  int order[NE], nu = 0; for (int e = 0; e < NE; e++) if (cnt[e]) order[nu++] = e;
  for (int a = 1; a < nu; a++) { int v = order[a], b = a - 1; while (b >= 0 && cnt[order[b]] < cnt[v]) { order[b + 1] = order[b]; b--; } order[b + 1] = v; }  // busiest first
  // pass 1: pin everything already resident/in-flight so lookahead loads cannot evict it
  Entry *ent[NE] = {0}; int W = nslots / 4; if (W > 8) W = 8; if (W < 2) W = 2;
  int budget = nslots - 2 * W;
  for (int i = 0; i < nu && budget > 0; i++) {
    int key = l * NE + order[i]; pthread_mutex_lock(&cm); int s = slot_of[key]; pthread_mutex_unlock(&cm);
    if (s >= 0) { int st; ent[i] = acquire(key, 1, 0, 1, &st); if (st == 0) st_hit++; else st_inflight++; budget--; }
  }
  // speculative prefetch for the next layer (decode only): router(l+1) on this layer's normed state
  if (spec_on && n == 1 && l + 1 < NL) {
    int si[TOPK]; float sw[TOPK]; route(l + 1, xn[0], si, sw);
    for (int k = 0; k < TOPK; k++) acquire((l + 1) * NE + si[k], 0, 1, 1, NULL);
  }
  // pass 2: lookahead window of demand loads (issue misses early so flash overlaps compute)
  int issued = 0;
  for (int i = 0; i < nu && issued < W; i++) {
    if (!ent[i]) { int st; ent[i] = acquire(l * NE + order[i], 1, 0, 1, &st); if (!ent[i]) break; st_miss += (st == 2); st_hit += (st == 0); st_inflight += (st == 1); }
    issued++;
  }
  // shared expert (resident) overlaps the loads in flight
  static float g[MAXCHUNK * FF], u[MAXCHUNK * FF], y[MAXCHUNK * D];
  for (int j = 0; j < n; j++) {
    float gg[FF], uu[FF], aa[FF], yy[D];
    matvec(mw[l].sg, FF, D, xn[j], gg); matvec(mw[l].su, FF, D, xn[j], uu);
    for (int i = 0; i < FF; i++) aa[i] = siluf(gg[i]) * uu[i];
    matvec(mw[l].sd, D, FF, aa, yy); memcpy(acc[j], yy, sizeof yy);
  }
  static float xin[MAXCHUNK * D], aact[MAXCHUNK * FF];
  for (int i = 0; i < nu; i++) {
    int e = order[i];
    if (!ent[i]) { int st; ent[i] = acquire(l * NE + e, 1, 0, 0, &st); st_miss += (st == 2); st_hit += (st == 0); st_inflight += (st == 1); }
    // keep the window full
    for (int q = i + 1; q < nu && q <= i + W; q++) if (!ent[q]) { int st; ent[q] = acquire(l * NE + order[q], 1, 0, 1, &st); if (!ent[q]) break; st_miss += (st == 2); st_hit += (st == 0); st_inflight += (st == 1); }
    wait_ready(ent[i]);
    int m = cnt[e]; const uint8_t *B = ent[i]->buf;
    for (int t = 0; t < m; t++) memcpy(xin + (size_t)t * D, xn[tl[e][t]], D * 4);
    qmatmul(B, xin, m, g); qmatmul(B + MAT_BYTES, xin, m, u);
    for (int t = 0; t < m * FF; t++) aact[t] = siluf(g[t]) * u[t];
    qmatmul(B + 2 * MAT_BYTES, aact, m, y);
    for (int t = 0; t < m; t++) { float w = tw[e][t]; float *ac = acc[tl[e][t]]; for (int c = 0; c < D; c++) ac[c] += w * y[(size_t)t * D + c]; }
    st_expert_applies += m; release(ent[i]);
  }
  for (int j = 0; j < n; j++) for (int c = 0; c < D; c++) x[j][c] += acc[j][c];
}

/* ------------------------------ forward ----------------------------- */
static int g_pos = 0;
static int forward_chunk(const int *tok, int n) {
  static float x[MAXCHUNK][D]; int p0 = g_pos;
  for (int j = 0; j < n; j++) { hist[p0 + j] = tok[j]; memcpy(x[j], emb + (size_t)tok[j] * D, D * 4); }
  engram_issue(p0, n);                                     // ids are known => rows fetch while layer 0 computes
  for (int l = 0; l < NL; l++) {
    for (int j = 0; j < n; j++) {
      float xn[D], o[D]; rmsnorm(x[j], xn, D);
      if (is_attn(l)) mix_attn(l, xn, p0 + j, o); else mix_delta(l, xn, o);
      for (int c = 0; c < D; c++) x[j][c] += o[c];
    }
    if (l == EG_LAYER) engram_apply(p0, n, x);
    moe_layer(l, n, x);
  }
  g_pos += n;
  float xn[D], lg[VOC]; rmsnorm(x[n - 1], xn, D); matvec(lm_head, VOC, D, xn, lg);
  int best = 0; for (int i = 1; i < VOC; i++) if (lg[i] > lg[best]) best = i;
  return best;
}

/* --------------------------- file generation ------------------------ */
static void quant_matrix(uint64_t *rs, uint8_t *dst) {
  uint16_t *sc = (uint16_t *)(dst + FF * (D / 2));
  for (int r = 0; r < FF; r++) for (int g = 0; g < NG; g++) {
    float w[GS], mx = 1e-8f; for (int i = 0; i < GS; i++) { w[i] = fgauss(rs) * (1.0f / 16.0f); if (fabsf(w[i]) > mx) mx = fabsf(w[i]); }
    uint16_t sb = f_to_bf16(mx / 7.0f); float s = bf16_to_f(sb); sc[r * NG + g] = sb;
    for (int i = 0; i < 32; i++) {
      int a = (int)lrintf(w[i] / s) + 8, b = (int)lrintf(w[i + 32] / s) + 8; a = a < 0 ? 0 : a > 15 ? 15 : a; b = b < 0 ? 0 : b > 15 ? 15 : b;
      dst[r * (D / 2) + g * 32 + i] = (uint8_t)(a | (b << 4));
    }
  }
}
static int gen_files(const char *dir, uint64_t seed) {
  char p[512]; snprintf(p, sizeof p, "%s/experts.bin", dir); FILE *f = fopen(p, "wb"); if (!f) { perror(p); return 1; }
  uint8_t *blob = calloc(1, EXP_BYTES); uint64_t rs = seed * 7919;
  for (int l = 0; l < NL; l++) for (int e = 0; e < NE; e++) { memset(blob, 0, EXP_BYTES); for (int m = 0; m < 3; m++) quant_matrix(&rs, blob + m * MAT_BYTES); fwrite(blob, 1, EXP_BYTES, f); }
  fclose(f); free(blob);
  snprintf(p, sizeof p, "%s/engram.bin", dir); f = fopen(p, "wb"); if (!f) { perror(p); return 1; }
  uint8_t *rows = calloc(4096, EG_ROW_BYTES); uint64_t es = seed * 104729;
  for (long r = 0; r < ER_ROWS; r += 4096) {
    memset(rows, 0, 4096 * EG_ROW_BYTES);
    for (int i = 0; i < 4096; i++) {
      uint8_t *row = rows + (size_t)i * EG_ROW_BYTES; uint16_t *sc = (uint16_t *)(row + EG_ROW_VALUES / 2);
      for (int g = 0; g < EG_ROW_VALUES / GS; g++) { sc[g] = f_to_bf16(0.02f + 0.01f * frand(&es)); for (int k = 0; k < 32; k++) row[g * 32 + k] = (uint8_t)(splitmix(&es) & 0xff); }
    }
    fwrite(rows, EG_ROW_BYTES, 4096, f);
  }
  fclose(f); free(rows);
  printf("generated experts.bin (%d layers x %d experts x %d B = %.1f MB) and engram.bin (%d packed %d-value rows x %d B = %.1f MB) in %s\n",
         NL, NE, EXP_BYTES, (double)NL * NE * EXP_BYTES / 1e6, ER_ROWS, EG_ROW_VALUES, EG_ROW_BYTES, (double)ER_ROWS * EG_ROW_BYTES / 1e6, dir);
  return 0;
}

static long vm_kb(const char *key) {
  FILE *f = fopen("/proc/self/status", "r"); if (!f) return -1; char line[256]; long v = -1; size_t kl = strlen(key);
  while (fgets(line, sizeof line, f)) if (!strncmp(line, key, kl)) { sscanf(line + kl, " %ld", &v); break; }
  fclose(f); return v;
}

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: %s gen <dir> | run [--dir d] [--prompt N] [--gen N] [--cache-mb M] [--flash-mbps B] [--flash-lat-us U] [--workers W] [--chunk C] [--spec 0|1] [--skew S] [--seed N] [--json]\n", argv[0]); return 1; }
  uint64_t seed = 42;
  if (!strcmp(argv[1], "gen")) return gen_files(argc > 2 ? argv[2] : ".", seed);
  const char *dir = "."; int prompt = 64, gen = 32, workers = 4, chunk = 64, json = 0; double cache_mb = 8;
  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], "--dir")) dir = argv[++i]; else if (!strcmp(argv[i], "--prompt")) prompt = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--gen")) gen = atoi(argv[++i]); else if (!strcmp(argv[i], "--cache-mb")) cache_mb = atof(argv[++i]);
    else if (!strcmp(argv[i], "--flash-mbps")) g_mbps = atof(argv[++i]); else if (!strcmp(argv[i], "--flash-lat-us")) g_lat_us = atof(argv[++i]);
    else if (!strcmp(argv[i], "--workers")) workers = atoi(argv[++i]); else if (!strcmp(argv[i], "--chunk")) chunk = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--spec")) spec_on = atoi(argv[++i]); else if (!strcmp(argv[i], "--skew")) skew = atof(argv[++i]);
    else if (!strcmp(argv[i], "--seed")) seed = atoll(argv[++i]); else if (!strcmp(argv[i], "--json")) json = 1;
  }
  if (chunk > MAXCHUNK) chunk = MAXCHUNK;
  if (prompt + gen >= MAXCTX) { fprintf(stderr, "prompt+gen must be < %d\n", MAXCTX); return 1; }
  char p[512];
  snprintf(p, sizeof p, "%s/experts.bin", dir); fd_exp_b = open(p, O_RDONLY); fd_exp_d = open(p, O_RDONLY | O_DIRECT);
  snprintf(p, sizeof p, "%s/engram.bin", dir); fd_eg_b = open(p, O_RDONLY); fd_eg_d = open(p, O_RDONLY | O_DIRECT);
  if (fd_exp_b < 0 || fd_eg_b < 0) { fprintf(stderr, "missing weight files in %s (run: %s gen %s)\n", dir, argv[0], dir); return 1; }
  g_direct_ok = fd_exp_d >= 0 && fd_eg_d >= 0;
  nslots = (int)(cache_mb * 1e6 / EXP_BYTES); if (nslots < 16) nslots = 16; if (nslots > NL * NE) nslots = NL * NE;
  cache = xmalloc(sizeof(Entry) * nslots); for (int i = 0; i < nslots; i++) { cache[i].buf = aligned_alloc(PAGE, EXP_BYTES); memset(cache[i].buf, 0, EXP_BYTES); } g_resident_bytes += (size_t)nslots * EXP_BYTES;
  for (int i = 0; i < NL * NE; i++) slot_of[i] = -1;
  eg_buf = aligned_alloc(PAGE, (size_t)MAXCHUNK * EG_PER_TOK * 2 * PAGE); g_resident_bytes += (size_t)MAXCHUNK * EG_PER_TOK * 2 * PAGE;
  init_model(seed);
  pthread_t th[16]; if (workers > 16) workers = 16; for (int i = 0; i < workers; i++) pthread_create(&th[i], NULL, worker, NULL);

  int *prm = malloc(sizeof(int) * prompt); uint64_t ps = seed + 5; for (int i = 0; i < prompt; i++) prm[i] = splitmix(&ps) % VOC;
  uint64_t t0 = now_ns(); int last = 0;
  for (int i = 0; i < prompt; i += chunk) { int n = prompt - i < chunk ? prompt - i : chunk; last = forward_chunk(prm + i, n); }
  uint64_t t1 = now_ns();
  uint64_t h = 0xcbf29ce484222325ull; int tok = last; uint64_t dec_hit0 = st_hit, dec_miss0 = st_miss, dec_inf0 = st_inflight;
  uint64_t db0 = atomic_load(&st_bytes_exp);
  for (int i = 0; i < gen; i++) { h = (h ^ (uint64_t)tok) * 0x100000001b3ull; tok = forward_chunk(&tok, 1); }
  uint64_t t2 = now_ns();
  pthread_mutex_lock(&jm); quit_workers = 1; pthread_cond_broadcast(&jc); pthread_mutex_unlock(&jm); for (int i = 0; i < workers; i++) pthread_join(th[i], NULL);
  free(prm);

  double pf_s = (t1 - t0) * 1e-9, dc_s = (t2 - t1) * 1e-9;
  double pf_tps = prompt / pf_s, dc_tps = gen / dc_s;
  uint64_t dh = st_hit - dec_hit0, dm = st_miss - dec_miss0, di = st_inflight - dec_inf0; double dtot = dh + dm + di;
  // hit_rate = resident + overlapped-in-flight. An in-flight entry can still stall the consumer
  // briefly (see stall_expert_s), so ready/inflight/demand are reported separately and stall
  // seconds are the ground-truth metric for "did not stall".
  double hit_rate = dtot ? (dh + di) / dtot : 0;
  double ready_frac = dtot ? (double)dh / dtot : 0, inflight_frac = dtot ? (double)di / dtot : 0, demand_frac = dtot ? (double)dm / dtot : 0;
  double exp_mb = atomic_load(&st_bytes_exp) / 1e6, eg_mb = atomic_load(&st_bytes_eg) / 1e6;
  double dec_exp_mb_per_tok = gen ? (atomic_load(&st_bytes_exp) - db0) / 1e6 / gen : 0;
  double weight_total_mb = ((double)NL * NE * EXP_BYTES + (double)ER_ROWS * EG_ROW_BYTES) / 1e6;
  if (json) {
    printf("{\"cache_mb\":%.1f,\"slots\":%d,\"spec\":%d,\"skew\":%.2f,\"flash_mbps\":%.0f,\"lat_us\":%.0f,\"direct_io\":%d,"
           "\"prefill_tps\":%.2f,\"decode_tps\":%.2f,\"decode_hit_rate\":%.4f,\"decode_ready_frac\":%.4f,\"decode_inflight_frac\":%.4f,\"decode_demand_frac\":%.4f,\"expert_mb_read\":%.1f,\"engram_mb_read\":%.2f,"
           "\"decode_expert_mb_per_tok\":%.2f,\"engram_reads\":%llu,\"spec_issued\":%llu,\"spec_used\":%llu,\"spec_wasted\":%llu,"
           "\"stall_expert_s\":%.3f,\"stall_engram_s\":%.3f,\"resident_mb\":%.1f,\"peak_rss_mb\":%.1f,\"weights_on_flash_mb\":%.1f,\"token_hash\":\"%016llx\"}\n",
           cache_mb, nslots, (int)spec_on, skew, g_mbps, g_lat_us, g_direct_ok, pf_tps, dc_tps, hit_rate, ready_frac, inflight_frac, demand_frac, exp_mb, eg_mb, dec_exp_mb_per_tok,
           (unsigned long long)atomic_load(&st_reads_eg), (unsigned long long)st_spec_issued, (unsigned long long)st_spec_used, (unsigned long long)st_spec_wasted,
           st_stall_exp_s, st_stall_eg_s, g_resident_bytes / 1e6, vm_kb("VmHWM:") / 1024.0, weight_total_mb, (unsigned long long)h);
  } else {
    printf("== s23engine: %d layers (%d delta + %d attn), %d experts/layer top-%d, engram %d rows ==\n", NL, NL - NL / 4, NL / 4, NE, TOPK, ER_ROWS);
    printf("flash model      : %s, %.0f MB/s, %.0f us latency, O_DIRECT=%s\n", g_mbps > 0 ? "emulated" : "native", g_mbps, g_lat_us, g_direct_ok ? "yes" : "no(fadvise fallback)");
    printf("expert cache     : %.1f MB (%d slots of %d B) of %.1f MB expert weights  (%.0f%% resident)\n", nslots * (double)EXP_BYTES / 1e6, nslots, EXP_BYTES, (double)NL * NE * EXP_BYTES / 1e6, 100.0 * nslots / (NL * NE));
    printf("prefill          : %d tok in %.2fs = %.1f tok/s (chunk %d)\n", prompt, pf_s, pf_tps, chunk);
    printf("decode           : %d tok in %.2fs = %.1f tok/s\n", gen, dc_s, dc_tps);
    printf("decode expert hit: %.1f%% (ready %llu, overlapped in-flight %llu, demand miss %llu)\n", 100 * hit_rate, (unsigned long long)dh, (unsigned long long)di, (unsigned long long)dm);
    printf("spec prefetch    : issued %llu, useful %llu, wasted %llu\n", (unsigned long long)st_spec_issued, (unsigned long long)st_spec_used, (unsigned long long)st_spec_wasted);
    printf("flash traffic    : experts %.1f MB (%.2f MB/decoded tok), engram %.2f MB in %llu x 4KiB reads\n", exp_mb, dec_exp_mb_per_tok, eg_mb, (unsigned long long)atomic_load(&st_reads_eg));
    printf("stalls           : waiting on experts %.3fs, waiting on engram %.3fs\n", st_stall_exp_s, st_stall_eg_s);
    printf("RAM              : allocated %.1f MB, peak RSS %.1f MB  (weights on flash: %.1f MB, never fully resident)\n", g_resident_bytes / 1e6, vm_kb("VmHWM:") / 1024.0, weight_total_mb);
    printf("token hash       : %016llx\n", (unsigned long long)h);
  }
  return 0;
}
