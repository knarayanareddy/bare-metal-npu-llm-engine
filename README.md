# bare-metal-npu-llm-engine

A **runnable host-side feasibility prototype and implementation roadmap** for running
**Qwen4-35B-A3B + Engram** on a **Galaxy S23 Ultra** (Snapdragon 8 Gen 2, Hexagon v73) by
*streaming routed experts and the Engram n-gram table from UFS flash* instead of keeping the
~30 GB of weights resident.

> **What this is:** a static web report with a first-principles feasibility calculator, plus a
> working host C prototype (`prototype/s23engine.c`) that implements the expert-streaming
> cache, async I/O workers, Engram row prefetch, and chunked per-expert prefill with
> deterministic outputs and byte accounting.
>
> **What this is NOT:** a working phone workflow. There is no Android app, no production/loadable
> Hexagon skel (the `hexagon/` directory is a scaffold only), no
> real checkpoint loader, and no device measurement yet. Every throughput number is a
> hypothesis until the P1 device measurements exist. See [`IMPLEMENTATION_PLAN.md`](IMPLEMENTATION_PLAN.md)
> for the path from here to a device demo, and [`DEVICE_READINESS.md`](DEVICE_READINESS.md)
> for exactly what is verified vs blocked (current verdict: **host-ready only**).

## Repository map

| Path | What it is |
|---|---|
| `src/lib/model.ts` | First-principles feasibility model (memory, decode, prefill, TTFT, Engram I/O) |
| `src/components/` | Web report: claim audit, calculator, pipeline, prototype results, roadmap |
| `prototype/s23engine.c` | Host C mechanism prototype: streaming expert cache, LRU+pinning, async O_DIRECT I/O, speculative prefetch, chunked MoE grouping, on-flash Engram, gated DeltaNet + GQA |
| `prototype/run_demo.sh` | One-shot build + synthetic weights + the three experiments |
| `prototype/tests/regression.sh` | Sanitizer build + determinism + mechanism-metric regression tests |
| `tools/ufs_bench/` | **P1**: UFS random-read benchmark (host-testable, safe adb driver for the phone) |
| `tools/routing_trace/` | **P1**: expert-routing trace recorder + hit-rate curve extractor (Zipf-correct) |
| `tools/llama_baseline/` | **P1**: real-model llama.cpp baseline runner (pinned commit, verified flags, CPU-fallback detection) |
| `measurements/` | JSON schema + protocol for P1 device measurements |
| `android/`, `hexagon/` | FastRPC/JNI spike: CLI probe + hardened skel (host-verified logic; device build/run UNVERIFIED) |
| `tests/hexagon_parity/` | Host parity harness (fp64 oracle) + skel dispatch tests for the DSP kernels |
| `DEVICE_READINESS.md` | Verification matrix: what is proven, exact blockers, next S23 commands |
| `IMPLEMENTATION_PLAN.md` | The review response and detailed plan to realization |
| `SOURCES.md` | Pinned sources for model config, hardware, and Engram layout claims |

## Quickstart

```bash
# web report (React/Vite, builds to a single dist/index.html)
npm ci
npm run dev          # or: npm run build && npm run preview

# host C prototype — generates ~230 MB of synthetic weights and runs all experiments
bash prototype/run_demo.sh      # `./prototype/run_demo.sh` also works in a git clone

# everything: typecheck, unit tests, C regression tests, demo
bash reproduce.sh
```

> Note: ZIP exports of this repository strip the executable bit, so `./run_demo.sh` can fail
> with `Permission denied` there — use `bash prototype/run_demo.sh` (the script is
> executable in git).

## Headline feasibility numbers (S23 Ultra 12 GB defaults, model — not measurements)

* **~8.6 tok/s decode** with a ~59% expert-cache hit rate (3.2 GB cache ≈ 18% of experts).
* **~17 tok/s** is the DRAM-bandwidth ceiling of this assumption set even at 100% cache hits;
  the claimed 22 tok/s is **not supported** without a v81-class memory system.
* **~318 tok/s prefill** at 2048-token chunks → **~6.1 s** time-to-first-token for a 1k prompt.
* A fully-missed token streams **566 MB** of experts; at UFS 4.0 speeds the absolute floor is
  **~4.4 tok/s**. Decode is flash/DRAM-bound, not NPU-math-bound.

Adjust every assumption in the web calculator. Numbers are analytical, not device measurements.

## License

MIT — see [`LICENSE`](LICENSE).
