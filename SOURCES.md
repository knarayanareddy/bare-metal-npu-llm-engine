# Sources

Pinned references for the model, hardware, and Engram-layout claims in this repository.
Every number in the web report that is *not* from one of these sources is an explicit,
adjustable assumption.

## Model: Qwen4-35B-A3B (+Engram)

| Claim | Source |
|---|---|
| 40 layers, hidden 2048, 256 experts (top-8 + 1 shared), expert FFN 512, 30 Gated DeltaNet + 10 attention layers, ~20B-param n-gram (Engram) table | Qwen4-35B-A3B model card — https://huggingface.co/Qwen/Qwen4-35B-A3B |
| ~3.32B active matrix weights (used for `flopsPerToken = 6.64e9`) | public size analysis — https://mostlyquantized.com/blog/qwen4-35b-a3b |
| Q4_K_M-style mixed quants move ~2.9 GB active DRAM per token (the `dramFactor` hint ≈ 1.7) | same analysis as above |
| Engram tensor layout: **128 × 160,003,584 values** (128-value packed rows, ~20.48B values), 16 rows gathered per token | Unsloth Engram notes — https://huggingface.co/unsloth/Qwen4-35B-A3B-GGUF/blob/main/engram/README.md |

## Hardware / platform

| Claim | Source |
|---|---|
| Hexagon v73 on SD 8 Gen 2 (HMX FP16, 8 MB VTCM), v81 on 8 Elite class | Qualcomm AI Hub HMX table — https://aihub.qualcomm.com/ |
| Custom DSP skel libraries via FastRPC, rpcmem/dmabuf, multi-session virtual devices, practical IOVA mapping limits | llama.cpp Snapdragon backend — https://github.com/ggml-org/llama.cpp/blob/master/docs/backend/snapdragon/README.md (pinned: master @ bd9a15f, 2026-12-04) |
| Custom HVX/HMX op libraries on v73 | htp-ops-lib — https://github.com/haozixu/htp-ops-lib |
| S23 Ultra memory/storage: LPDDR5X-8533 (~68 GB/s peak), UFS 4.0 (vendor spec up to ~4.2 GB/s sequential) | Samsung Galaxy S23 Ultra product/spec pages |
| Gated DeltaNet / hybrid linear-attention design background | DeepSeek paper + vLLM/SemiAnalysis Engram offload write-ups |

## Standing caveats

* **Nothing here has been measured on a phone.** NPU-visible DRAM bandwidth, sustained UFS
  random-read throughput (hot and thermally throttled), real routing locality, and LMK/thermal
  behaviour are the four decisive unknowns — see `measurements/README.md` for the protocol.
* The C prototype is a **mechanism prototype** (see `prototype/README.md`), not a structurally
  faithful Qwen4 runtime: no Hyper-Connections, sparse attention + indexer, MTP, or vision.
* The `fold8` calculator preset is reverse-engineered from a quoted 22/520 tok/s claim and is
  labelled as such in the UI; it is not validation of that claim.
