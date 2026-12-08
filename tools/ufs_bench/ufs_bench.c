/* ufs_bench -- random-read microbenchmark for the P1 phone measurements.
 *
 * Measures the sustained throughput and latency of large random reads (default 1.8 MB, the
 * routed-expert size at real scale) from a big preallocated file. This is the decisive
 * unknown #1 for the streaming design: decode tok/s is linear in this number (see
 * measurements/README.md). Runs on a Linux host (regression/smoke) and on Android via the NDK
 * or a Termux gcc; see run_ufs_bench.sh for the adb sweep driver.
 *
 *   ./ufs_bench --file /data/local/tmp/ufs.bin --size-mb 2048 --read-kb 1792 \
 *               --threads 4 --seconds 10 --direct 1 --json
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

typedef struct {
  int fd, direct, read_kb, threads, seconds, pattern_seq;
  size_t size;
  uint64_t seed;
  /* outputs */
  uint64_t ops, bytes;
  uint64_t *lat_us; int nlat, caplat;
} Bench;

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
  Bench *b = (Bench *)arg;
  size_t rb = (size_t)b->read_kb * 1024;
  void *buf = NULL;
  if (posix_memalign(&buf, 4096, rb) != 0) { perror("posix_memalign"); exit(1); }
  uint64_t seed = b->seed, end = now_ns() + (uint64_t)b->seconds * 1000000000ull;
  uint64_t seq = 0;
  for (;;) {
    size_t off;
    if (b->pattern_seq) { off = (size_t)(seq++ % (b->size / rb)) * rb; }
    else { off = (size_t)(splitmix(&seed) % (b->size / rb)) * rb; }
    uint64_t t0 = now_ns();
    if (t0 >= end) break;
    ssize_t r = pread(b->fd, buf, rb, (off_t)off);
    uint64_t t1 = now_ns();
    if (r != (ssize_t)rb) { fprintf(stderr, "short read %zd at %zu (%s)\n", r, off, strerror(errno)); exit(1); }
    __sync_fetch_and_add(&b->ops, 1);
    __sync_fetch_and_add(&b->bytes, (uint64_t)r);
    int i = __sync_fetch_and_add(&b->nlat, 1);
    if (i < b->caplat) b->lat_us[i] = (t1 - t0) / 1000;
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
  if (fstat(fd, &st) == 0 && (size_t)st.st_size >= size_mb * 1024 * 1024) return fd;
  fprintf(stderr, "creating %s (%zu MB)...\n", path, size_mb);
  char *z = calloc(1, 1 << 20);
  for (size_t i = 0; i < size_mb; i++) if (write(fd, z, 1 << 20) != 1 << 20) { perror("write"); exit(1); }
  free(z);
  return fd;
}

int main(int argc, char **argv) {
  const char *file = "ufs.bin"; size_t size_mb = 512; int read_kb = 1792, threads = 4, seconds = 5, direct = 0, json = 0, seq = 0;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--file")) file = argv[++i];
    else if (!strcmp(argv[i], "--size-mb")) size_mb = (size_t)atol(argv[++i]);
    else if (!strcmp(argv[i], "--read-kb")) read_kb = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--threads")) threads = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--seconds")) seconds = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--direct")) direct = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--pattern")) seq = !strcmp(argv[++i], "seq");
    else if (!strcmp(argv[i], "--json")) json = 1;
    else { fprintf(stderr, "usage: %s [--file f] [--size-mb N] [--read-kb K] [--threads Q] [--seconds S] [--direct 0|1] [--pattern rand|seq] [--json]\n", argv[0]); return 1; }
  }
  if (threads < 1) threads = 1;
  if (threads > 64) threads = 64;

  int fd = ensure_file(file, size_mb);
  int fd_d = -1;
  if (direct) {
    fd_d = open(file, O_RDONLY | O_DIRECT);
    if (fd_d < 0) fprintf(stderr, "O_DIRECT unavailable (%s); falling back to buffered reads\n", strerror(errno));
  }
  Bench b = { .fd = fd_d >= 0 ? fd_d : fd, .direct = fd_d >= 0, .read_kb = read_kb, .threads = threads,
              .seconds = seconds, .pattern_seq = seq, .size = size_mb * 1024 * 1024, .seed = 42,
              .caplat = 1 << 20 };
  b.lat_us = calloc((size_t)b.caplat, sizeof(uint64_t));

  pthread_t th[64];
  uint64_t t0 = now_ns();
  for (int i = 0; i < threads; i++) pthread_create(&th[i], NULL, worker, &b);
  for (int i = 0; i < threads; i++) pthread_join(th[i], NULL);
  double secs = (now_ns() - t0) * 1e-9;

  double mbps = (double)b.bytes / 1e6 / secs, iops = (double)b.ops / secs;
  qsort(b.lat_us, (size_t)b.nlat, sizeof(uint64_t), cmp_u64);
  double p50 = b.nlat ? b.lat_us[b.nlat / 2] : 0, p99 = b.nlat ? b.lat_us[(int)(b.nlat * 0.99)] : 0;
  double mean = 0; for (int i = 0; i < b.nlat; i++) mean += b.lat_us[i]; mean = b.nlat ? mean / b.nlat : 0;

  if (json) {
    printf("{\"file\":\"%s\",\"size_mb\":%zu,\"read_kb\":%d,\"qd\":%d,\"seconds\":%d,\"pattern\":\"%s\",\"direct\":%d,"
           "\"mbps\":%.1f,\"iops\":%.1f,\"lat_mean_us\":%.0f,\"lat_p50_us\":%.0f,\"lat_p99_us\":%.0f,\"ops\":%llu}\n",
           file, size_mb, read_kb, threads, seconds, seq ? "seq" : "rand", b.direct, mbps, iops, mean, p50, p99,
           (unsigned long long)b.ops);
  } else {
    printf("ufs_bench: %llu x %d KiB random reads, QD=%d, %s, %.1f s\n", (unsigned long long)b.ops, read_kb, threads, b.direct ? "O_DIRECT" : "buffered", secs);
    printf("  throughput %.1f MB/s  (%.1f IOPS)   lat mean %.0f us, p50 %.0f us, p99 %.0f us\n", mbps, iops, mean, p50, p99);
  }
  free(b.lat_us);
  return 0;
}
