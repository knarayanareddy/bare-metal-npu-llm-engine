/* ufs_bench -- random-read microbenchmark for the P1 phone measurements.
 *
 * Measures the sustained throughput and latency of large random reads (default 1.8 MB, the
 * routed-expert size at real scale) from a big preallocated file. This is the decisive
 * unknown #1 for the streaming design: decode tok/s is linear in this number (see
 * measurements/README.md). Runs on a Linux host (regression/smoke) and on Android via the NDK;
 * see run_ufs_bench.sh for the adb sweep driver.
 *
 *   ./ufs_bench --file /data/local/tmp/s23_ufs_bench/ufs_bench.bin --size-mb 2048 \
 *               --read-kb 1792 --threads 4 --seconds 10 --direct 1 --seed 42 --json
 *
 * It also generates the thermal load ON THE DEVICE (never on the host): run_ufs_bench.sh
 * invokes `--thermal-load` through adb shell so "post_load"/"sustained_load" phases are proven by
 * a completion record, not by a host-side timer:
 *
 *   ./ufs_bench --thermal-load --seconds 60 --mode cpu|ufs|both --threads 4 --json
 *
 * Correctness properties (regression-tested in smoke_test.sh):
 *   - every worker uses a DISTINCT deterministic seed (base + 7919*thread) so queue-depth
 *     runs issue independent random reads, not correlated duplicates;
 *   - --direct 1 fails hard when O_DIRECT is unavailable unless --allow-buffered-fallback
 *     is given (a device measurement must never silently report page-cache numbers);
 *   - stored latency samples never exceed the allocated array;
 *   - --thermal-load reports a JSON completion record (requested/actual seconds, mode,
 *     threads, completed, checksum, direct) and exits nonzero when the load did not run
 *     for the requested duration or a worker failed.
 *
 * JSON fields match measurements/schema.json ("ufs-bench-result").
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <pthread.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>
#include <sys/stat.h>

enum { MAX_THREADS = 64, LAT_CAP = 1 << 20 };

typedef struct {
  int fd, direct, read_kb, threads, seconds, pattern_seq;
  size_t size;
  uint64_t base_seed;
  /* outputs */
  uint64_t ops, bytes;
  uint64_t lat_us[LAT_CAP];
  volatile int lat_stored;          /* capped at LAT_CAP */
  uint64_t worker_seeds[MAX_THREADS];
} Bench;

typedef struct { Bench *b; int index; } WorkerArg;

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

static void *worker(void *arg) {
  WorkerArg *wa = (WorkerArg *)arg;
  Bench *b = wa->b;
  size_t rb = (size_t)b->read_kb * 1024;
  size_t nblocks = b->size / rb;
  void *buf = NULL;
  if (posix_memalign(&buf, 4096, rb) != 0) { perror("posix_memalign"); exit(1); }
  uint64_t seed = b->worker_seeds[wa->index];   /* distinct per worker */
  uint64_t end = now_ns() + (uint64_t)b->seconds * 1000000000ull;
  uint64_t seq = (uint64_t)wa->index;           /* desynchronize seq patterns too */
  for (;;) {
    size_t off;
    if (b->pattern_seq) { off = (size_t)(seq++ % nblocks) * rb; }
    else { off = (size_t)(splitmix(&seed) % nblocks) * rb; }
    uint64_t t0 = now_ns();
    if (t0 >= end) break;
    ssize_t r = pread(b->fd, buf, rb, (off_t)off);
    uint64_t t1 = now_ns();
    if (r != (ssize_t)rb) { fprintf(stderr, "short read %zd at %zu (%s)\n", r, off, strerror(errno)); exit(1); }
    __sync_fetch_and_add(&b->ops, 1);
    __sync_fetch_and_add(&b->bytes, (uint64_t)r);
    int i = __sync_fetch_and_add(&b->lat_stored, 1);
    if (i < LAT_CAP) b->lat_us[i] = (t1 - t0) / 1000;   /* cap stored samples; never overrun */
  }
  free(buf);
  return NULL;
}

static int cmp_u64(const void *a, const void *b) {
  uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
  return x < y ? -1 : x > y ? 1 : 0;
}

static int ensure_file(const char *path, size_t size_mb) {
  int fd = open(path, O_RDWR | O_CREAT, 0644);
  if (fd < 0) { perror(path); return -1; }
  struct stat st;
  if (fstat(fd, &st) == 0 && st.st_size >= (off_t)(size_mb * 1024 * 1024)) return fd;
  fprintf(stderr, "creating %s (%zu MB)...\n", path, size_mb);
  static char z[1 << 20];   /* zero-filled; deterministic file content, no allocator */
  for (size_t i = 0; i < size_mb; i++) if (write(fd, z, 1 << 20) != 1 << 20) { perror("write"); exit(1); }
  return fd;
}

/* ---- thermal load generator (runs ON THE DEVICE via run_ufs_bench.sh) --------
 * Generates proven load for the post_load / sustained_load phases. `cpu` workers burn a
 * volatile checksum (the loop cannot be optimized away); `ufs` workers do the same strict
 * O_DIRECT random reads as the benchmark against a dedicated load file. `both` starts
 * `--threads` CPU workers AND `--threads` UFS workers. The JSON completion record is the
 * proof the load actually ran; the process exits nonzero if it did not. */

typedef struct {
  volatile uint64_t checksum;
  volatile uint64_t ops;
  volatile int err;
  int fd;              /* UFS worker read fd (strict O_DIRECT), -1 for CPU workers */
  size_t size, rb;
  uint64_t end_ns;
  int idx;
} ThermalLoad;

static void *load_cpu_worker(void *arg) {
  ThermalLoad *L = (ThermalLoad *)arg;
  uint64_t c = 0x2545F4914F6CDD1Dull ^ (uint64_t)L->idx * 0x9E3779B97F4A7C15ull;
  uint64_t sink = 0;
  while (now_ns() < L->end_ns) {
    for (int i = 0; i < 2048; i++) { c ^= c << 13; c ^= c >> 7; c ^= c << 17; sink += c; }
    __sync_fetch_and_add(&L->ops, 2048);
  }
  __sync_fetch_and_add(&L->checksum, sink ^ c);   /* volatile-computed: loop cannot vanish */
  return NULL;
}

static void *load_ufs_worker(void *arg) {
  ThermalLoad *L = (ThermalLoad *)arg;
  size_t rb = L->rb, nblocks = L->size / rb;
  void *buf = NULL;
  if (posix_memalign(&buf, 4096, rb) != 0) { L->err = 1; return NULL; }
  uint64_t seed = 0xC0FFEEull + 7919ull * (uint64_t)L->idx;
  uint64_t cs = 0;
  for (;;) {
    uint64_t t = now_ns();
    if (t >= L->end_ns) break;
    size_t off = (size_t)(splitmix(&seed) % nblocks) * rb;
    ssize_t r = pread(L->fd, buf, rb, (off_t)off);
    if (r != (ssize_t)rb) { L->err = 1; break; }
    cs += ((const uint8_t *)buf)[0] + ((const uint8_t *)buf)[r - 1];
    __sync_fetch_and_add(&L->ops, 1);
    __sync_fetch_and_add(&L->checksum, (uint64_t)r);
  }
  __sync_fetch_and_add(&L->checksum, cs);
  free(buf);
  return NULL;
}

static int run_thermal_load(int mode_both, int mode_ufs, const char *file, size_t size_mb,
                            int threads, int seconds, int json) {
  uint64_t t_start = now_ns();
  uint64_t end_ns = t_start + (uint64_t)seconds * 1000000000ull;
  int n_workers = threads * ((mode_both) ? 2 : 1);
  ThermalLoad *L = calloc((size_t)n_workers, sizeof *L);
  pthread_t *th = calloc((size_t)n_workers, sizeof *th);
  if (!L || !th) { fprintf(stderr, "error: out of memory\n"); return 1; }

  int fd = -1;
  if (mode_ufs || mode_both) {
    if ((size_t)size_mb * 1024 * 1024 < 1792u * 1024u) {
      fprintf(stderr, "error: --size-mb must hold at least one 1792 KiB read\n");
      free(L); free(th); return 1;
    }
    int cfd = ensure_file(file, size_mb);   /* create the dedicated load file if missing */
    if (cfd < 0) { free(L); free(th); return 1; }
    close(cfd);
    fd = open(file, O_RDONLY | O_DIRECT);   /* strict: the load must be real I/O */
    if (fd < 0) {
      fprintf(stderr, "error: --thermal-load mode %s requires O_DIRECT on %s (%s); "
                      "refusing to generate buffered 'load'\n",
              mode_both ? "both" : "ufs", file, strerror(errno));
      free(L); free(th); return 2;
    }
  }

  int n = 0;
  if (mode_both || !mode_ufs) {              /* cpu workers */
    for (int i = 0; i < threads; i++, n++) {
      L[n].fd = -1; L[n].end_ns = end_ns; L[n].idx = n;
      if (pthread_create(&th[n], NULL, load_cpu_worker, &L[n]) != 0) {
        fprintf(stderr, "error: pthread_create(cpu %d)\n", n); return 1;
      }
    }
  }
  if (mode_ufs || mode_both) {               /* ufs workers */
    for (int i = 0; i < threads; i++, n++) {
      L[n].fd = fd; L[n].end_ns = end_ns; L[n].idx = n;
      L[n].size = size_mb * 1024 * 1024; L[n].rb = 1792 * 1024;
      if (pthread_create(&th[n], NULL, load_ufs_worker, &L[n]) != 0) {
        fprintf(stderr, "error: pthread_create(ufs %d)\n", n); return 1;
      }
    }
  }
  for (int i = 0; i < n; i++) pthread_join(th[i], NULL);
  if (fd >= 0) close(fd);

  double actual = (double)(now_ns() - t_start) * 1e-9;
  uint64_t checksum = 0, ops = 0;
  int err = 0;
  for (int i = 0; i < n; i++) { checksum += L[i].checksum; ops += L[i].ops; err |= L[i].err; }
  int completed = (!err && actual + 0.05 >= (double)seconds && ops > 0);

  if (json) {
    printf("{\"op\":\"thermal_load\",\"mode\":\"%s\",\"seconds_requested\":%d,"
           "\"seconds_actual\":%.2f,\"threads\":%d,\"completed\":%s,"
           "\"checksum\":\"%016llx\",\"ops\":%llu,\"direct\":%d,\"errors\":%d}\n",
           mode_both ? "both" : mode_ufs ? "ufs" : "cpu", seconds, actual, threads,
           completed ? "true" : "false", (unsigned long long)checksum,
           (unsigned long long)ops, (mode_ufs || mode_both) ? 1 : 0, err);
  } else {
    printf("thermal_load: mode=%s requested=%ds actual=%.2fs threads=%d completed=%s "
           "checksum=%016llx ops=%llu\n",
           mode_both ? "both" : mode_ufs ? "ufs" : "cpu", seconds, actual, threads,
           completed ? "true" : "false", (unsigned long long)checksum,
           (unsigned long long)ops);
  }
  free(L); free(th);
  return completed ? 0 : 3;
}

static void usage(const char *argv0) {
  fprintf(stderr,
    "usage: %s [--file f] [--size-mb N] [--read-kb K] [--threads Q] [--seconds S]\n"
    "          [--direct 0|1] [--allow-buffered-fallback] [--pattern rand|seq]\n"
    "          [--seed N] [--json]\n"
    "       %s --thermal-load --seconds S --mode cpu|ufs|both --threads Q [--json]\n"
    "          [--file load-f] [--size-mb N]\n", argv0, argv0);
}

int main(int argc, char **argv) {
  const char *file = "ufs.bin"; size_t size_mb = 512;
  int read_kb = 1792, threads = 4, seconds = 5, direct = 0, json = 0, seq = 0, allow_buffered = 0;
  int thermal_load = 0, mode_both = 0, mode_ufs = 0;
  long seed = 42;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--file")) file = argv[++i];
    else if (!strcmp(argv[i], "--size-mb")) size_mb = (size_t)atol(argv[++i]);
    else if (!strcmp(argv[i], "--read-kb")) read_kb = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--threads")) threads = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--seconds")) seconds = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--direct")) direct = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--allow-buffered-fallback")) allow_buffered = 1;
    else if (!strcmp(argv[i], "--pattern")) seq = !strcmp(argv[++i], "seq");
    else if (!strcmp(argv[i], "--seed")) seed = atol(argv[++i]);
    else if (!strcmp(argv[i], "--json")) json = 1;
    else if (!strcmp(argv[i], "--thermal-load")) thermal_load = 1;
    else if (!strcmp(argv[i], "--mode")) {
      const char *m = argv[++i];
      if (!strcmp(m, "cpu")) { mode_both = 0; mode_ufs = 0; }
      else if (!strcmp(m, "ufs")) { mode_both = 0; mode_ufs = 1; }
      else if (!strcmp(m, "both")) { mode_both = 1; mode_ufs = 0; }
      else { fprintf(stderr, "error: --mode must be cpu|ufs|both\n"); return 1; }
    }
    else { usage(argv[0]); return 1; }
  }
  /* argument validation */
  if (threads < 1 || threads > MAX_THREADS) { fprintf(stderr, "error: --threads must be 1..%d\n", MAX_THREADS); return 1; }
  if (seconds < 1 || seconds > 3600) { fprintf(stderr, "error: --seconds must be 1..3600\n"); return 1; }
  if (thermal_load) {
    if (size_mb < 1 && (mode_ufs || mode_both)) {
      fprintf(stderr, "error: --size-mb must hold at least one read\n"); return 1;
    }
    return run_thermal_load(mode_both, mode_ufs, file, size_mb, threads, seconds, json);
  }
  if (read_kb < 4 || read_kb > 65536) { fprintf(stderr, "error: --read-kb must be 4..65536\n"); return 1; }
  if (size_mb < 1 || (size_t)size_mb * 1024 * 1024 < (size_t)read_kb * 1024) {
    fprintf(stderr, "error: --size-mb must hold at least one read\n"); return 1;
  }

  int fd = ensure_file(file, size_mb);
  if (fd < 0) return 1;
  int fd_d = -1, using_direct = 0;
  if (direct) {
    fd_d = open(file, O_RDONLY | O_DIRECT);
    if (fd_d < 0) {
      if (!allow_buffered) {
        fprintf(stderr, "error: --direct 1 requested but O_DIRECT unavailable (%s).\n"
                        "Refusing to run buffered (device measurements must not silently use the page cache).\n"
                        "Pass --allow-buffered-fallback to accept buffered reads (reported as direct: 0).\n",
                strerror(errno));
        return 2;
      }
      fprintf(stderr, "warning: O_DIRECT unavailable (%s); falling back to BUFFERED reads (--allow-buffered-fallback)\n", strerror(errno));
    } else {
      using_direct = 1;
    }
  }
  static Bench b;   /* ~8 MB of latency storage; keep off the stack */
  memset(&b, 0, sizeof b);
  b.fd = fd_d >= 0 ? fd_d : fd;
  b.direct = using_direct;
  b.read_kb = read_kb; b.threads = threads; b.seconds = seconds;
  b.pattern_seq = seq; b.size = size_mb * 1024 * 1024; b.base_seed = (uint64_t)seed;
  for (int i = 0; i < threads; i++) b.worker_seeds[i] = b.base_seed + 7919ull * (uint64_t)i;

  pthread_t th[MAX_THREADS];
  WorkerArg wargs[MAX_THREADS];
  uint64_t t0 = now_ns();
  for (int i = 0; i < threads; i++) {
    wargs[i].b = &b; wargs[i].index = i;
    int rc = pthread_create(&th[i], NULL, worker, &wargs[i]);
    if (rc != 0) { fprintf(stderr, "error: pthread_create(%d): %s\n", i, strerror(rc)); return 1; }
  }
  for (int i = 0; i < threads; i++) pthread_join(th[i], NULL);
  double secs = (now_ns() - t0) * 1e-9;

  double mbps = (double)b.bytes / 1e6 / secs, iops = (double)b.ops / secs;
  int stored = b.lat_stored > LAT_CAP ? LAT_CAP : b.lat_stored;
  qsort(b.lat_us, (size_t)stored, sizeof(uint64_t), cmp_u64);
  double p50 = stored ? b.lat_us[stored / 2] : 0, p99 = stored ? b.lat_us[(int)(stored * 0.99)] : 0;
  double mean = 0; for (int i = 0; i < stored; i++) mean += b.lat_us[i]; mean = stored ? mean / stored : 0;

  if (json) {
    printf("{\"file\":\"%s\",\"size_mb\":%zu,\"read_kb\":%d,\"qd\":%d,\"seconds\":%d,\"pattern\":\"%s\",\"direct\":%d,"
           "\"seed\":%llu,\"mbps\":%.1f,\"iops\":%.1f,\"lat_mean_us\":%.0f,\"lat_p50_us\":%.0f,\"lat_p99_us\":%.0f,\"ops\":%llu,\"worker_seeds\":[",
           file, size_mb, read_kb, threads, seconds, seq ? "seq" : "rand", b.direct,
           (unsigned long long)b.base_seed, mbps, iops, mean, p50, p99, (unsigned long long)b.ops);
    for (int i = 0; i < threads; i++) printf("%s%llu", i ? "," : "", (unsigned long long)b.worker_seeds[i]);
    printf("]}\n");
  } else {
    printf("ufs_bench: %llu x %d KiB random reads, QD=%d, %s, %.1f s (seed %llu)\n",
           (unsigned long long)b.ops, read_kb, threads, b.direct ? "O_DIRECT" : "buffered", secs,
           (unsigned long long)b.base_seed);
    printf("  throughput %.1f MB/s  (%.1f IOPS)   lat mean %.0f us, p50 %.0f us, p99 %.0f us\n", mbps, iops, mean, p50, p99);
    if (!b.direct && direct) printf("  NOTE: buffered fallback was explicitly allowed; not a valid device measurement\n");
  }
  return 0;
}
