#!/usr/bin/env bash
# One-command reproducibility: everything the review asked for in one place.
#   bash reproduce.sh
# = web typecheck + unit tests + build, C prototype regression tests, full demo,
#   and regeneration of the web chart data from the fresh results.
set -euo pipefail
cd "$(dirname "$0")"

echo "== 1/4 web: install + typecheck + unit tests + build =="
npm ci --no-audit --no-fund
npm run typecheck
npm test
npm run build

echo "== 2/4 prototype: regression tests (-Werror, sanitizers, determinism, metrics) =="
bash prototype/tests/regression.sh

echo "== 3/4 prototype: full demo (into results-scratch/; tracked snapshots untouched) =="
RESULTS_DIR=results-scratch bash prototype/run_demo.sh

echo "== 4/4 verify tracked snapshots (deterministic fields) =="
python3 tools/compare_results.py prototype/results-scratch prototype/results
python3 tools/gen_web_data.py --check

echo
echo "reproduce.sh: all steps passed."
echo "  web report:        dist/index.html (or: npm run dev)"
echo "  scratch results:   prototype/results-scratch/ (untracked)"
echo "  tracked snapshots: prototype/results/ + src/data/prototype.ts (verified, unchanged)"
echo "  to refresh tracked snapshots deliberately: bash tools/update_tracked_data.sh"
