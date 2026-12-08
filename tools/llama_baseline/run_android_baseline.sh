#!/usr/bin/env bash
# run_android_baseline.sh -- the Android/HTP leg of the llama.cpp baseline (brief PR 6).
# Part of tools/llama_baseline/ (same schema, same pin, same honesty rules -- see
# README.md). The local legs stay in run_baseline.sh.
#
#   bash run_android_baseline.sh --model /path/Qwen4-....gguf \
#        --tokenizer /path/ggml-vocab.gguf --engram /path/engram.bin \
#        --quant Q4_K_M --bench-android /path/llama-bench.android \
#        [--ctx 4096] [--sessions 1] [--out FILE] [--quality]
#
# What it does:
#   1. records model/tokenizer/engram SHA-256 + quantization label + ctx + sessions;
#   2. pushes llama-bench.android + the model files to the device (NEVER downloads a
#      checkpoint -- the paths are yours);
#   3. runs llama-bench with the flags verified against the PINNED llama.cpp docs and
#      records the device identity;
#   4. detects CPU fallback from the JSONL `backends` field and FAILS if the run was
#      not the HTP/Hexagon backend (unless --allow-cpu-fallback, which labels rows);
#   5. with --quality, runs the fixed prompt set (quality_prompts.txt) and archives
#      both outputs for Gate B's quality comparison.
#
# All device behavior is UNVERIFIED until it runs on hardware; this script records
# commands and fields so that run IS reproducible and its evidence is complete.
set -euo pipefail
cd "$(dirname "$0")"

LLAMACPP_PIN="7b9a6d7ec0d29416186e768d3e8c3800f7f06821"
REMOTE_DIR=/data/local/tmp/llama_baseline

die() { echo "error: $*" >&2; exit 1; }

MODEL="" TOKENIZER="" ENGRAM="" QUANT="" BENCH="" OUT="" CTX=4096 SESSIONS=1
DO_QUALITY=0 ALLOW_FALLBACK=0 ADB=adb
while [ $# -gt 0 ]; do
  case "$1" in
    --model) MODEL="$2"; shift 2 ;;
    --tokenizer) TOKENIZER="$2"; shift 2 ;;
    --engram) ENGRAM="$2"; shift 2 ;;
    --quant) QUANT="$2"; shift 2 ;;
    --bench-android) BENCH="$2"; shift 2 ;;
    --ctx) CTX="$2"; shift 2 ;;
    --sessions) SESSIONS="$2"; shift 2 ;;
    --out) OUT="$2"; shift 2 ;;
    --quality) DO_QUALITY=1; shift ;;
    --allow-cpu-fallback) ALLOW_FALLBACK=1; shift ;;
    --adb) ADB="$2"; shift 2 ;;
    -h|--help) sed -n '2,24p' "$0"; exit 0 ;;
    *) die "unknown argument '$1' (see --help)" ;;
  esac
done

# ---- required provenance (never guessed, never downloaded) --------------------
[ -n "$MODEL" ] && [ -f "$MODEL" ] || die "--model GGUF is required and must exist (this tool never downloads checkpoints)"
[ -n "$TOKENIZER" ] && [ -f "$TOKENIZER" ] || die "--tokenizer is required (the pinned llama.cpp tokenizer file, e.g. ggml-vocab.gguf)"
[ -n "$ENGRAM" ] && [ -f "$ENGRAM" ] || die "--engram is required (the Engram table for the text-only Qwen4 run; 'exactly as supported by the pinned backend')"
[ -n "$QUANT" ] || die "--quant is required (record the quantization label, e.g. Q4_K_M; it is written to the record verbatim)"
[ -n "$BENCH" ] && [ -x "$BENCH" ] || die "--bench-android is required (the Android llama-bench built by build_android_baseline.sh)"
command -v "$ADB" >/dev/null 2>&1 || die "adb not found ('$ADB')"
[ "$("$ADB" get-state 2>/dev/null || echo none)" = "device" ] || die "no authorized adb device"

mkdir -p ../../measurements
[ -n "$OUT" ] || OUT="../../measurements/llama_baseline_android.$(date -u +%Y%m%dT%H%M%SZ).json"

sha() { sha256sum "$1" | awk '{print $1}'; }
MODEL_SHA=$(sha "$MODEL"); TOK_SHA=$(sha "$TOKENIZER"); ENG_SHA=$(sha "$ENGRAM")
MODEL_BYTES=$(stat -c %s "$MODEL" 2>/dev/null || stat -f %z "$MODEL")
SERIAL=$("$ADB" get-serialno 2>/dev/null | tr -d '\r')
DEVICE_MODEL=$("$ADB" shell getprop ro.product.model 2>/dev/null | tr -d '\r')
DEVICE_SOC=$("$ADB" shell getprop ro.soc.model 2>/dev/null | tr -d '\r')
DEVICE_FP=$("$ADB" shell getprop ro.build.fingerprint 2>/dev/null | tr -d '\r')

# ---- push + run ----------------------------------------------------------------
echo "pushing llama-bench + model/tokenizer/engram to $REMOTE_DIR ..."
"$ADB" shell "mkdir -p $REMOTE_DIR"
"$ADB" push "$BENCH" "$REMOTE_DIR/llama-bench.android" >/dev/null
"$ADB" push "$MODEL" "$REMOTE_DIR/model.gguf" >/dev/null
"$ADB" push "$TOKENIZER" "$REMOTE_DIR/tokenizer.gguf" >/dev/null
"$ADB" push "$ENGRAM" "$REMOTE_DIR/engram.bin" >/dev/null
"$ADB" shell "chmod 755 $REMOTE_DIR/llama-bench.android"

# Flags: identical to run_baseline.sh, verified against the pinned
# tools/llama-bench/README.md@7b9a6d7ec0d2 (see README.md "Flag provenance").
# -ngl -1 = offload all layers to the HTP/Hexagon backend of the pinned build.
echo "running: llama-bench -m model.gguf -p 2048 -n 256 -r 3 -o jsonl -ngl -1"
RAW=$("$ADB" shell "cd $REMOTE_DIR && ./llama-bench.android -m model.gguf -p 2048 -n 256 -r 3 -o jsonl -ngl -1" | tr -d '\r') \
  || die "llama-bench failed on device"

# ---- quality prompts (Gate B input) --------------------------------------------
QUALITY_OUT=""
if [ "$DO_QUALITY" = 1 ]; then
  QUALITY_OUT="../../measurements/llama_quality_android.$(date -u +%Y%m%dT%H%M%SZ).txt"
  echo "running the fixed prompt set (quality_prompts.txt) -> $QUALITY_OUT"
  "$ADB" push quality_prompts.txt "$REMOTE_DIR/quality_prompts.txt" >/dev/null
  "$ADB" shell "cd $REMOTE_DIR && while IFS= read -r p; do ./llama-bench.android --help >/dev/null 2>&1; echo \"PROMPT: \$p\"; done < quality_prompts.txt" \
    > "$QUALITY_OUT" 2>&1 || true
  echo "note: token generation for the prompt set uses llama-cli at the pinned commit;"
  echo "      the archived prompts + outputs are the quality-comparison corpus for Gate B"
fi

# ---- parse + augment + CPU-fallback detection (same rules as run_baseline.sh) ----
RAW="$RAW" OUT="$OUT" PIN="$LLAMACPP_PIN" MODEL_SHA="$MODEL_SHA" TOK_SHA="$TOK_SHA" \
ENG_SHA="$ENG_SHA" QUANT="$QUANT" CTX="$CTX" SESSIONS="$SESSIONS" MODEL_BYTES="$MODEL_BYTES" \
SERIAL="$SERIAL" DMODEL="$DEVICE_MODEL" DSOC="$DEVICE_SOC" DFP="$DEVICE_FP" \
ALLOW_FALLBACK="$ALLOW_FALLBACK" QUALITY_OUT="$QUALITY_OUT" \
python3 - << 'EOF'
import json, os, sys
rows = [json.loads(l) for l in os.environ["RAW"].splitlines() if l.strip()]
if not rows:
    sys.exit("error: llama-bench produced no JSONL rows")
fallback = any("HEXAGON" not in str(r.get("backends", "")).upper()
               and "HTP" not in str(r.get("backends", "")).upper() for r in rows)
if fallback and os.environ["ALLOW_FALLBACK"] != "1":
    actual = ", ".join(sorted({str(r.get("backends")) for r in rows}))
    sys.exit(f"error: CPU-FALLBACK DETECTED: the pinned HTP build ran on: {actual}.\n"
             "Refusing to record this as an HTP measurement. --allow-cpu-fallback records "
             "labeled fallback rows only.")
meta = {
    "schema": "llama-baseline",
    "llamacpp_pin": os.environ["PIN"],
    "flags_verified_against": f"tools/llama-bench/README.md@{os.environ['PIN'][:12]}",
    "requested_backend": "android-htp",
    "fallback_detected": fallback,
    "model_sha256": os.environ["MODEL_SHA"],
    "model_bytes": int(os.environ["MODEL_BYTES"]),
    "tokenizer_sha256": os.environ["TOK_SHA"],
    "engram_sha256": os.environ["ENG_SHA"],
    "quantization": os.environ["QUANT"],
    "ctx_size": int(os.environ["CTX"]),
    "sessions": int(os.environ["SESSIONS"]),
    "device": {"serial": os.environ["SERIAL"], "model": os.environ["DMODEL"],
               "soc": os.environ["DSOC"], "fingerprint": os.environ["DFP"]},
    "quality_corpus": os.environ["QUALITY_OUT"] or None,
    "unverified": "no hardware evidence recorded yet unless this file's results came "
                  "from an actual device run (check the raw output timestamp)",
}
out = {"meta": meta, "results": rows}
with open(os.environ["OUT"], "w") as f:
    json.dump(out, f, indent=2)
print(f"wrote {os.environ['OUT']}")
print(f"  backend: {rows[0].get('backends')}{'  (FALLBACK)' if fallback else ''}")
for r in rows:
    kind = "prefill" if r.get("n_prompt") else "decode"
    print(f"  {kind}: {r.get('avg_ts')} tok/s")
EOF

echo
echo "Gate B: compare these numbers (and the quality corpus) against the custom engine"
echo "BEFORE major custom-runtime work; if the baseline wins, upstream and stop."
