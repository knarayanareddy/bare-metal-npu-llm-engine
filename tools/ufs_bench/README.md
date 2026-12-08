# ufs_bench — P1 decisive-unknown #1: sustained UFS random-read throughput

The expert-streaming design is linear in one phone number: how fast the S23 Ultra can sustain
**1.8 MB random reads** from storage at temperature. A fully-missed decode token streams
~566 MB of experts; at 2.5 GB/s that is ~8.6 tok/s, at 1.5 GB/s it is ~5.5 tok/s. This tool
measures exactly that, on-device.

## What it measures

* `mbps`, `iops` for `--read-kb` (default 1792) random reads at queue depth `--threads`
* latency mean / p50 / p99 per read
* `direct: 1` when `O_DIRECT` worked (bypasses the page cache — required for honest numbers)

## On the host (smoke / CI)

```bash
make
bash smoke_test.sh
```

## On the phone (the real P1 run)

```bash
# build with the NDK (or build in Termux)
make android NDK=$ANDROID_NDK_HOME

# full sweep: QD 1..16, hot then thermally loaded, with battery temperature per point
bash run_ufs_bench.sh            # -> results/ufs_sweep.jsonl
```

Protocol (see `../../measurements/README.md`):

1. Run the **hot** pass with the phone cool and unplugged, screen off, airplane mode.
2. The driver keeps the device busy between passes to produce a **warm** pass; repeat the hot
   pass after 30 minutes of sustained load to capture throttle behaviour.
3. Feed the QD>=4 sustained median of the hot phase into the calculator's `flashGBps` slider.
4. `flashLatUs` = p50 latency of the QD1 pass.

Output JSON conforms to `measurements/schema.json` (`ufs-bench-result`), plus `phase` and
`battery_c` fields added by the driver.
