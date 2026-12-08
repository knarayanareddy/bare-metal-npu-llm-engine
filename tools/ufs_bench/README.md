# ufs_bench — the P1 device measurement (decisive unknown #1)

Random-read microbenchmark for `local-mixture`'s blocking input: can the Galaxy S23 Ultra's
UFS stream routed expert weights fast enough to make the streaming design plausible? Every
decode token reads 566 MB of routed-expert bytes (from `prototype/results/sweep_cache.jsonl`),
so **decode tok/s ≈ UFS MB/s / 566** until the device says otherwise. This tool produces the
number and nothing else.

## Build

```bash
# host (regression/smoke only — not a device measurement)
make -C tools/ufs_bench

# Android ARM64 (requires an NDK, r25+; r28b recommended)
make -C tools/ufs_bench android NDK="$ANDROID_NDK_HOME"
```

The host tag (linux-x86_64 / darwin-x86_64 / darwin-arm64) is detected; the target fails with
an exact error when the NDK is unset or invalid. `make clean` removes both binaries. The host
binary `ufs_bench` is x86 — **the adb driver never selects or pushes it** (enforced and
test-covered: `tests/mock_adb_test.sh`).

## Exact S23 procedure

```bash
make -C tools/ufs_bench android NDK="$ANDROID_NDK_HOME"   # once
bash tools/ufs_bench/run_ufs_bench.sh                     # hot pass: QD 1 2 4 8 16
```

Then, for the thermal picture (labels are truthful — a `warm` pass only happens after real
load, and `throttled` only after a sustained soak):

```bash
bash tools/ufs_bench/run_ufs_bench.sh \
  --thermal-load-cmd 'sha256sum /dev/zero' --load-seconds 60 \
  --throttle-seconds 1800
```

Requirements: an authorized `adb` device (`adb devices` shows `device`), ~2 GB free on
`/data/local/tmp`. The driver verifies the binary is ARM64 (via `readelf`/`file`) before any
push, records battery temperature before/after every pass, and **rejects any result with
`direct != 1`** — page-cache numbers are not device measurements. The benchmark itself fails
hard when `--direct 1` is requested but `O_DIRECT` is unavailable (override only with
`--allow-buffered-fallback`, which is then honestly reported as `direct: 0`).

`--host-mock` runs the host binary locally for tests; such results are labeled `host-mock`
and are **not** device measurements.

## Interpreting results

Output is one JSON object per pass in `results/ufs_sweep.jsonl`
(`measurements/schema.json`), including `phase` (`hot`/`warm`/`throttled`),
`battery_c_before`/`battery_c_after`, device model/serial/Android version/fingerprint, and the
`seed`/`worker_seeds` actually used (each worker runs with a distinct deterministic seed
`base + 7919*i` so queue-depth runs issue independent reads).

- **`mbps` is decimal MB/s.** The web calculator takes GB/s: `flashGBps = mbps / 1000`.
  Use the QD≥4 sustained **hot** median as the decode-relevant throughput and the QD1
  p50 as `flashLatUs`.
- Compare hot vs `throttled` passes to see thermal throttling headroom; that is exactly the
  decoding benchmark the review demanded.

## Cost of a full sweep

5 queue depths × 10 s + ~2 GB file creation ≈ 2–3 minutes on the phone.

## Tests

```bash
bash tools/ufs_bench/smoke_test.sh             # host smoke + seed + strict-O_DIRECT properties
bash tools/ufs_bench/tests/mock_adb_test.sh    # x86-refusal, direct!=1 rejection, host-mock, arg guard
```
