#!/usr/bin/env bash
# Real-model baseline runner (review §7 / brief Phase 4): record what llama.cpp actually
# does with YOUR checkpoint on YOUR machine. No checkpoint is ever downloaded by this
# script -- you supply the GGUF path.
#
#   bash run_baseline.sh --model /path/model.gguf --bench /path/llama-bench \
#        [--backend cpu|vulkan|metal|cuda] [--threads N] [--out FILE] [--sha256]
#
# llamacpp pin: 7b9a6d7ec0d29416186e768d3e8c3800f7f06821 (2026-12-08)
#   ALL flags used here were verified against tools/llama-bench/README.md at that exact
#   commit (see README.md "Flag provenance"). No flags are guessed.
#
# CPU-fallback detection: llama-bench's JSON reports the backend that ACTUALLY ran in the
# `backends` field. If you requested vulkan/metal/cuda and the run says CPU, this script
# FAILS (unless --allow-cpu-fallback) and labels any recorded rows fallback_detected=true.
# A GPU measurement that silently fell back to CPU is never recorded as a GPU number.
set -euo pipefail
cd "$(dirname "$0")"

LLAMACPP_PIN="7b9a6d7ec0d29416186e768d3e8c3800f7f06821"

die() { echo "error: $*" >&2; exit 1; }

MODEL="" BENCH="" BACKEND="cpu" THREADS="" NPROMPT=2048 NGEN=256 REPS=3
OUT="" ALLOW_FALLBACK=0 DO_SHA=0 QUANT="" TOKENIZER="" CTX="" SESSIONS=""
while [ $# -gt 0 ]; do
  case "$1" in
    --model) MODEL="$2"; shift ;;
    --bench) BENCH="$2"; shift ;;
    --backend) BACKEND="$2"; shift ;;
    --threads) THREADS="$2"; shift ;;
    --n-prompt) NPROMPT="$2"; shift ;;
    --n-gen) NGEN="$2"; shift ;;
    --reps) REPS="$2"; shift ;;
    --out) OUT="$2"; shift ;;
    --quant) QUANT="$2"; shift ;;          # recorded verbatim (e.g. Q4_K_M)
    --tokenizer) TOKENIZER="$2"; shift ;;  # recorded with its SHA-256
    --ctx) CTX="$2"; shift ;;
    --sessions) SESSIONS="$2"; shift ;;
    --sha256) DO_SHA=1 ;;
    --allow-cpu-fallback) ALLOW_FALLBACK=1 ;;
    -h|--help) sed -n '2,18p' "$0"; exit 0 ;;
    *) die "unknown argument '$1' (see --help)" ;;
  esac
  shift
done

[ -n "$MODEL" ] || die "--model is required (user-supplied GGUF path; this tool never downloads checkpoints)"
[ -f "$MODEL" ] || die "model file not found: $MODEL"
[ -n "$BENCH" ] || die "--bench is required (path to a llama-bench binary built from the pinned commit)"
[ -x "$BENCH" ] || die "not executable: $BENCH"
case "$BACKEND" in cpu|vulkan|metal|cuda) ;; *) die "--backend must be cpu|vulkan|metal|cuda" ;; esac

mkdir -p ../../measurements
[ -n "$OUT" ] || OUT="../../measurements/llama_baseline.$(date -u +%Y%m%dT%H%M%SZ).json"

# ---- preflight: list devices (recorded as metadata) ----
DEVICES=$("$BENCH" --list-devices 2>&1 || true)

# ---- flags: every one verified against the pinned README (see README.md) ----
ARGS=(-m "$MODEL" -p "$NPROMPT" -n "$NGEN" -r "$REPS" -o jsonl)
if [ -n "$THREADS" ]; then ARGS+=(-t "$THREADS"); fi
case "$BACKEND" in
  cpu) ARGS+=(-ngl 0) ;;                     # -ngl/--n-gpu-layers 0 = CPU only
  *)   ARGS+=(-ngl -1) ;;                    # -1 = offload all layers to the GPU backend
esac

echo "running: llama-bench ${ARGS[*]}"
RAW=$("$BENCH" "${ARGS[@]}") || die "llama-bench failed"

# ---- parse + augment + fallback detection ----
RAW="$RAW" MODEL_PATH="$MODEL" MODEL_BYTES=$(stat -c %s "$MODEL" 2>/dev/null || stat -f %z "$MODEL") \
BACKEND_REQ="$BACKEND" ALLOW_FALLBACK="$ALLOW_FALLBACK" OUT="$OUT" \
PIN="$LLAMACPP_PIN" DEVICES="$DEVICES" DO_SHA="$DO_SHA" NPT="$NPROMPT" NGEN="$NGEN" \
QUANT="$QUANT" TOKENIZER="$TOKENIZER" CTX="$CTX" SESSIONS="$SESSIONS" \
python3 - << 'EOF'
import json, os, sys

rows = [json.loads(l) for l in os.environ["RAW"].splitlines() if l.strip()]
if not rows:
    sys.exit("error: llama-bench produced no JSONL rows")
req = os.environ["BACKEND_REQ"].upper()
fallback = any(str(r.get("backends", "")).upper() != req for r in rows)
if fallback and os.environ["ALLOW_FALLBACK"] != "1":
    actual = ", ".join(sorted({str(r.get("backends")) for r in rows}))
    sys.exit(
        f"error: CPU-FALLBACK DETECTED: requested backend {req} but llama-bench ran on: {actual}.\n"
        f"Refusing to record this as a {req} measurement. Re-run with --backend cpu to measure\n"
        f"the CPU number honestly, or --allow-cpu-fallback to record labeled fallback rows.")
meta = {
    "schema": "llama-baseline",
    "llamacpp_pin": os.environ["PIN"],
    "flags_verified_against": f"tools/llama-bench/README.md@{os.environ['PIN'][:12]}",
    "requested_backend": os.environ["BACKEND_REQ"],
    "fallback_detected": fallback,
    "model_path": os.environ["MODEL_PATH"],
    "model_bytes": int(os.environ["MODEL_BYTES"]),
    "model_sha256": None,
    "quantization": os.environ.get("QUANT") or None,
    "tokenizer_path": os.environ.get("TOKENIZER") or None,
    "tokenizer_sha256": None,
    "ctx_size": int(os.environ["CTX"]) if os.environ.get("CTX") else None,
    "sessions": int(os.environ["SESSIONS"]) if os.environ.get("SESSIONS") else None,
    "device_list": os.environ["DEVICES"],
    "workload": {"n_prompt": int(os.environ["NPT"]), "n_gen": int(os.environ["NGEN"])},
}
import hashlib
def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()
if os.environ.get("DO_SHA") == "1":
    meta["model_sha256"] = sha256(meta["model_path"])
if meta["tokenizer_path"]:
    import os.path
    if os.path.isfile(meta["tokenizer_path"]):
        meta["tokenizer_sha256"] = sha256(meta["tokenizer_path"])
out = {"meta": meta, "results": rows}
with open(os.environ["OUT"], "w") as f:
    json.dump(out, f, indent=2)
pp = [r for r in rows if r.get("n_prompt", 0) and not r.get("n_gen", 0)]
tg = [r for r in rows if r.get("n_gen", 0) and not r.get("n_prompt", 0)]
def tps(rs):
    return [round(r["avg_ts"], 2) for r in rs]
print(f"wrote {os.environ['OUT']}")
print(f"  backend requested/actual: {meta['requested_backend']} / {rows[0].get('backends')}"
      f"{'  (FALLBACK)' if fallback else ''}")
print(f"  prefill (pp {meta['workload']['n_prompt']}) t/s: {tps(pp)}")
print(f"  decode  (tg {meta['workload']['n_gen']}) t/s: {tps(tg)}")
print(f"  (avg_ts is tokens/second from llama-bench JSON at the pinned commit)")
EOF

echo
echo "record this with your model provenance; compare against the calculator's"
echo "measuredTps. Do NOT mark real-model baseline device-ready from a CPU run."
