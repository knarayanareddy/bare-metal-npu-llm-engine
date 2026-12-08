/* ufs_bench -- random-read microbenchmark for the P1 phone measurements.
 *
 * Measures the sustained throughput and latency of large random reads (default 1.8 MB, the
 * routed-expert size at real scale) from a big preallocated file. This is the decisive
 * unknown #1 for the streaming design: decode tok/s is linear in this number (see
 * measurements/README.md). Runs on a Linux host (regression/smoke) and on Android via the NDK;
 * see run_ufs_bench.sh for the adb sweep driver.
 *
 *   ./ufs_bench --file /data/local/tmp/ufs.bin --size-mb 2048 --read-kb 1792 \
 *               --threads 4 --seconds 10 --direct 1 --seed 42 --json
 *
 * Correctness properties (regression-tested in smoke_test.sh):
 *   - every worker uses a DISTINCT deterministic seed (base + 7919*thread) so queue-depth
 *     runs issue independent random reads, not correlated duplicates;
 *   - --direct 1 fails hard when O_DIRECT is unavailable unless --allow-buffered-fallback
 *     is given (a device measurement must never silently report page-cache numbers);
 *   - stored latency samples never exceed the allocated array.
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

static void usage(const char *argv0) {
  fprintf(stderr,
    "usage: %s [--file f] [--size-mb N] [--read-kb K] [--threads Q] [--seconds S]\n"
    "          [--direct 0|1] [--allow-buffered-fallback] [--pattern rand|seq]\n"
    "          [--seed N] [--json]\n", argv0);
}

int main(int argc, char **argv) {
  const char *file = "ufs.bin"; size_t size_mb = 512;
  int read_kb = 1792, threads = 4, seconds = 5, direct = 0, json = 0, seq = 0, allow_buffered = 0;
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
    else { usage(argv[0]); return 1; }
  }
  /* argument validation */
  if (read_kb < 4 || read_kb > 65536) { fprintf(stderr, "error: --read-kb must be 4..65536\n"); return 1; }
  if (threads < 1 || threads > MAX_THREADS) { fprintf(stderr, "error: --threads must be 1..%d\n", MAX_THREADS); return 1; }
  if (seconds < 1 || seconds > 3600) { fprintf(stderr, "error: --seconds must be 1..3600\n"); return 1; }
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
