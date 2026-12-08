#!/usr/bin/env bash
# Build, generate synthetic weights, then run the three experiments the feasibility report relies on.
# Note: ZIP exports strip the executable bit; run this as `bash prototype/run_demo.sh` if ./ fails.
set -euo pipefail
cd "$(dirname "$0")"
# RESULTS_DIR: where experiment outputs go (default: results/, the tracked snapshots).
# reproduce.sh points this at results-scratch/ so runs never dirty tracked files;
# tools/update_tracked_data.sh is the documented step that refreshes the snapshots.
RESULTS_DIR="${RESULTS_DIR:-results}"
# Canonical build recipe (shared with tests/regression.sh): no -ffast-math / -march=native, so
# the token hash and mechanism metrics are reproducible across hosts and compiler targets.
gcc -O2 -Wall -Wextra -Wpedantic -Werror -pthread -o s23engine s23engine.c -lm
mkdir -p data "$RESULTS_DIR"
[ -f data/experts.bin ] || ./s23engine gen data
FLASH="--flash-mbps 2800 --flash-lat-us 100"       # S23 Ultra UFS 4.0: ~2.8 GB/s sustained, ~100 us latency

echo "### 1. determinism: output must not depend on residency / prefetch / worker count"
# --cache-mb 1 hits the 16-slot floor (1.70 MB) -- the smallest cache the engine allows.
for cfg in "--cache-mb 1 --spec 0 --workers 1" "--cache-mb 4 --spec 0 --workers 1" "--cache-mb 4 --spec 1 --workers 4" "--cache-mb 40 --spec 1 --workers 4" "--cache-mb 400 --spec 1 --workers 2"; do
  printf "%-40s " "$cfg"; ./s23engine run --dir data --prompt 48 --gen 24 $cfg --json | sed -E 's/.*"token_hash":"([0-9a-f]+)".*/\1/'
done | tee "$RESULTS_DIR"/determinism.txt

echo "### 2. decode vs expert-cache size (emulated UFS 4.0), spec prefetch on/off"
: > "$RESULTS_DIR"/sweep_cache.jsonl
for mb in 8 16 24 40 64 100 164; do for spec in 0 1; do
  ./s23engine run --dir data --prompt 32 --gen 48 --cache-mb $mb --spec $spec $FLASH --json >> "$RESULTS_DIR"/sweep_cache.jsonl
done; done
cat "$RESULTS_DIR"/sweep_cache.jsonl | sed -E 's/.*"cache_mb":([0-9.]+).*"spec":([01]).*"prefill_tps":([0-9.]+),"decode_tps":([0-9.]+),"decode_hit_rate":([0-9.]+),"decode_ready_frac":([0-9.]+).*"decode_expert_mb_per_tok":([0-9.]+).*/cache=\1MB spec=\2 prefill=\3 decode=\4 tok\/s resident-or-overlapped=\5 (ready=\6) flashMB\/tok=\7/'

echo "### 3. prefill vs chunk size at 15% residency (flash-bound regime)"
: > "$RESULTS_DIR"/sweep_chunk.jsonl
for c in 1 4 16 64 128; do
  ./s23engine run --dir data --prompt 128 --gen 1 --cache-mb 25 --chunk $c $FLASH --json >> "$RESULTS_DIR"/sweep_chunk.jsonl
done
cat "$RESULTS_DIR"/sweep_chunk.jsonl | sed -E 's/.*"prefill_tps":([0-9.]+).*"expert_mb_read":([0-9.]+).*/prefill=\1 tok\/s, expert MB read=\2/'
