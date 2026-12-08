# P1 measurements — the four numbers this project lives or dies by

Per the review ("Measure the decisive phone parameters first"): the architecture is plausible,
but the performance case rests on four unmeasured physical quantities. This folder is the
contract for measuring them on a real Galaxy S23 Ultra and feeding them back into the web
calculator. **Gate A of `IMPLEMENTATION_PLAN.md` is evaluated on these results — do not start
kernel work before they exist.**

| # | Unknown | Tool | Calculator input | Kill threshold (Gate A) |
|---|---|---|---|---|
| 1 | Sustained 1.8 MB random-read UFS throughput, hot and throttled | `tools/ufs_bench/` | `flashGBps` (hot QD≥4 median), `flashLatUs` (QD1 p50) | < 1.5 GB/s hot → decode story dies at 4.5 bpw |
| 2 | Real routing locality (skew + LRU hit curve) | `tools/routing_trace/` | `zipf`, `cacheEfficiency` | LRU hit < 40% at the 3 GB cache fraction → stop/re-scope |
| 3 | NPU-visible DRAM bandwidth | `tools/llama_baseline/` (llama.cpp `llama-bench` with HTP offload) or a UDMA ping-pong in the spike | `dramGBps` | < 20 GB/s → even 100%-hit decode < 12 tok/s |
| 4 | Thermal + LMK behaviour under sustained streaming | `ufs_bench` post_load/sustained_load passes (proven on-device load) + Android memory logs | raises/lowers 1–3 over time | sustained < 60% of hot numbers → re-scope |
| 5 | Real-model ground truth (prefill + decode tok/s) | `tools/llama_baseline/` (pinned llama.cpp, CPU-fallback detection) | `measuredTps` | baseline for every Gate comparison |

`tools/llama_baseline/run_baseline.sh` records full provenance (llama.cpp pin, model path,
device list) and **refuses** to record a GPU run that silently fell back to CPU.

## Protocol

1. **UFS** (`tools/ufs_bench/README.md`): cool phone, airplane mode, screen off, unplugged.
   `bash tools/ufs_bench/run_ufs_bench.sh` runs the QD sweep hot (add
   `--load-mode both --load-seconds 60 --sustained-seconds ...` for proven-load phases)
   with battery temperatures and thermal-zone samples. Save `results/ufs_sweep.jsonl` here as `ufs_sweep.<device>.jsonl`.
2. **Routing** (`tools/routing_trace/README.md`): record a trace over a representative prompt
   corpus (≥ 2k tokens), extract the curve, save `routing_curve.<checkpoint>.json` here.
3. **DRAM bandwidth**: run `tools/llama_baseline/run_baseline.sh` with llama.cpp's
   Snapdragon backend (`docs/backend/snapdragon`) and weights offloaded to HTP, and read the
   eval-time memory throughput; or add a UDMA copy-benchmark to the spike for the
   NPU-visible number specifically.
4. **Thermals/LMK**: repeat (1) after 30 minutes of continuous load; log `dumpsys batterystats`
   and `logcat | grep lmkd` during a 10-minute streaming session.

## Feeding the calculator

Open the web report (`npm run dev`), pick the S23 preset, and set:

* `UFS read, sustained` = hot QD≥4 median MB/s / 1000
* `NPU-visible DRAM BW` = measured GB/s
* `Expert routing skew` = `fit.zipf_s`
* `Cache efficiency` = `fit.cache_efficiency`

Then read the decode card: that is the honest expected tok/s for this device — and the input
to Gate A. Results in this folder are gitignored except for `example.*` (keep devices
separate; commit only summaries if at all).
