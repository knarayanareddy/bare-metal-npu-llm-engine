#!/usr/bin/env bash
# Regression tests for the s23engine mechanism prototype.
# Asserts: warning-free (-Werror) build, sanitizer-clean run, determinism across cache /
# prefetch / worker configs (including the 16-slot / 1.70 MB floor), and the
# host-independent mechanism metrics (hit fractions, bytes moved, Engram reads, token hashes).
# Throughput (tok/s) is host-dependent and deliberately NOT asserted.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p data results

echo "== build: -Wall -Wextra -Wpedantic -Werror =="
gcc -O2 -Wall -Wextra -Wpedantic -Werror -pthread -o s23engine s23engine.c -lm

echo "== build: ASan + UBSan =="
gcc -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -pthread -o s23engine.asan s23engine.c -lm

echo "== generate synthetic weights (deterministic seed) =="
./s23engine gen data

echo "== sanitizer smoke run =="
./s23engine.asan run --dir data --prompt 16 --gen 8 --cache-mb 4 --flash-mbps 2800 --flash-lat-us 100 --json > results/asan_smoke.json
rm -f s23engine.asan

echo "== determinism across cache/prefetch/worker configs (incl. 16-slot floor) =="
# Canonical hash for the determinism workload (prompt 48, gen 24, seed 42, canonical -O2 build).
EXPECT_DET=44f009dfe44072a6
for cfg in "--cache-mb 1 --spec 0 --workers 1" "--cache-mb 4 --spec 0 --workers 1" "--cache-mb 4 --spec 1 --workers 4" "--cache-mb 40 --spec 1 --workers 4" "--cache-mb 400 --spec 1 --workers 2"; do
  h=$(./s23engine run --dir data --prompt 48 --gen 24 $cfg --json | sed -E 's/.*"token_hash":"([0-9a-f]+)".*/\1/')
  printf "%-40s %s" "$cfg" "$h"
  if [ "$h" != "$EXPECT_DET" ]; then echo "  MISMATCH (expected $EXPECT_DET)"; exit 1; fi
  echo "  ok"
done

echo "== mechanism metrics (host-independent) =="
./s23engine run --dir data --prompt 32 --gen 48 --cache-mb 8 --spec 0 --flash-mbps 2800 --flash-lat-us 100 --json > results/regression_probe.json
./s23engine run --dir data --prompt 32 --gen 48 --cache-mb 8 --spec 1 --flash-mbps 2800 --flash-lat-us 100 --json >> results/regression_probe.json
python3 - << 'EOF'
import json, sys

rows = [json.loads(l) for l in open("results/regression_probe.json")]
assert len(rows) == 2, rows
a, b = rows

# same math regardless of residency/prefetch (different workload hash than the determinism cfg)
assert a["token_hash"] == b["token_hash"] == "9a7d8203f45765bd", a["token_hash"]

def approx(x, y, tol): assert abs(x - y) <= tol, (x, y)

# cache=8 MB spec=0 (deterministic: no speculative loads in flight): every demand load misses here
approx(a["decode_hit_rate"], 0.0, 1e-9); approx(a["decode_demand_frac"], 1.0, 1e-9)
approx(a["decode_expert_mb_per_tok"], 10.22, 0.01)
# spec=1: prefetch overlaps loads (resident-or-overlapped up sharply); prefetch spends extra
# bytes on wrong guesses. The ready/in-flight SPLIT is timing-dependent (I/O races) and is not
# pinned -- only its invariant and the totals are.
approx(b["decode_hit_rate"], 0.6727, 0.02); approx(b["decode_demand_frac"], 0.3273, 0.02)
approx(b["decode_ready_frac"] + b["decode_inflight_frac"], b["decode_hit_rate"], 2e-4)  # 4-decimal JSON rounding
approx(b["decode_expert_mb_per_tok"], 12.72, 0.2)
# Engram: 16 scattered rows/token over 80 tokens -> ~1280 rows + page-straddle extras
assert a["engram_reads"] == 1305, a["engram_reads"]
approx(a["engram_mb_read"], 5.35, 0.02)
print("mechanism metrics ok")
EOF

echo "== all prototype regression tests passed =="
