# s23engine — host mechanism prototype

A miniature C model sharing the **key mechanisms** of the Qwen4-35B-A3B(+Engram) runtime, so the
scheduling, I/O and memory behaviour can be tested before any Hexagon code exists.

> **It is a mechanism prototype, not a structurally faithful Qwen4 runtime.** It omits
> four-stream Hyper-Connections / gated residual, the sparse-attention indexer, the exact GDN
> output gate and head mapping, MTP, vision, and the exact Engram table geometry at full scale
> (the row *layout* is faithful: packed 128-value rows read through 4 KiB pages). Do not use it
> to validate performance claims — use it to validate scheduling and byte accounting.

```
bash run_demo.sh         # builds, generates ~230 MB of synthetic weights, runs all experiments
./s23engine run --dir data --prompt 64 --gen 32 --cache-mb 40 --flash-mbps 2800 --flash-lat-us 100
bash tests/regression.sh # -Werror + sanitizer build + determinism + mechanism-metric assertions
```

> If `./run_demo.sh` says `Permission denied` (ZIP export), use `bash run_demo.sh`.

| real model                         | this prototype                              |
|------------------------------------|---------------------------------------------|
| 40 layers, 30 DeltaNet + 10 attn   | 12 layers, 9 gated-delta + 3 attn           |
| 256 experts, top-8 + 1 shared      | 128 experts, top-8 + 1 shared               |
| d=2048, expert FFN 512, ~1.77 MB   | d=256, FFN 256, 104 KB per expert           |
| 20.5B-param Engram (11.5 GB), packed 128-value rows (128 × 160,003,584), 16 rows/token | 1M packed 128-value rows × 68 B (68 MB), 16 rows/token, same read geometry |
| int4-ish (4.5 bpw) experts         | int4 + bf16 group-64 scales                 |

## What is real

* **Expert streaming**: experts live in `experts.bin` only. A bounded LRU cache with pinning, async I/O workers,
  `O_DIRECT` reads (falls back to `pread + fadvise(DONTNEED)`), and a low-priority queue for speculative prefetch.
* **Engram with the real row geometry**: hashed n-gram rows (orders 2 and 3, 4 heads × 2 slices = 16 rows/token)
  stored as packed 128-value rows and fetched via the 4 KiB page(s) that contain each scattered row — so the
  naive read amplification (~64 KiB moved per ~1 KiB useful at real bpw) and page-straddle behaviour are
  represented, not idealised. Issued as soon as token ids are known, consumed at layer 1 behind a context gate.
  The table is never loaded.
* **Chunked prefill with per-expert grouping**: each expert is read at most once per chunk per layer.
* **Gated DeltaNet** recurrence (`S = a·S; S += b (v − S k) kᵀ`), GQA attention with partial RoPE, shared+routed MoE.
* **Flash model**: `--flash-mbps / --flash-lat-us` emulate UFS 4.0 bandwidth and latency on top of real reads.
* **Honest metrics**: `decode_ready_frac` / `decode_inflight_frac` / `decode_demand_frac` are reported separately;
  an in-flight load can still stall its consumer, so `stall_expert_s` / `stall_engram_s` are the ground-truth
  stall metrics, and `decode_hit_rate` means "resident or overlapped", not "did not stall".
* **Determinism check**: identical token hash regardless of cache size (down to the 16-slot / 1.70 MB floor),
  prefetch state, or worker count.

## What is NOT real

* Weights are random, so text is meaningless. Router popularity skew (`--skew`) is *synthetic*; real hit rates
  must be measured from a routing trace of the real checkpoint (`tools/routing_trace/`).
* The mini-model is compute-bound on a CPU, so absolute tok/s here says nothing about the phone. Use the analytic
  model in the web app for real-scale numbers; use this code to validate mechanisms and byte accounting.
* Structural omissions vs Qwen4 (see the box above): treat performance conclusions as invalid.
* No production Hexagon implementation is included — `../hexagon/` is a scaffold only (no
  loadable skel, no HVX/HMX kernels); nothing here has run on a phone.

## Porting map (host → Hexagon v73)

| function here        | on device                                                              |
|----------------------|------------------------------------------------------------------------|
| `qmatmul`            | HMX tile GEMM (int8/fp16), int4 dequant on HVX into VTCM tiles         |
| `mix_delta`          | chunked GDN kernel (WY form) on HMX for prefill, HVX AXPY for decode   |
| `mix_attn`           | flash-attention on HMX, KV in DRAM via UDMA                            |
| expert cache + jobs  | CPU-side I/O thread (`io_uring`/`O_DIRECT`) → rpcmem/dmabuf slots      |
| `moe_layer` window   | UDMA double-buffer: expert i+1 streams to VTCM while expert i computes |
| `engram_issue/apply` | CPU I/O thread issues page reads; NPU gathers 16 rows from a DRAM ring |

See `../hexagon/` and `../android/` for the FastRPC/JNI scaffold and `../tests/hexagon_parity/`
for the numerical parity harness the DSP kernels must satisfy.
