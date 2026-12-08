#!/usr/bin/env bash
# Refresh the tracked generated snapshots (prototype/results/, src/data/prototype.ts).
# This is the ONLY supported way to update them; reproduce.sh verifies but never rewrites.
# Review the diff and commit it deliberately.
set -euo pipefail
cd "$(dirname "$0")/.."
bash prototype/run_demo.sh                       # writes prototype/results/ (tracked snapshots)
python3 tools/gen_web_data.py                    # rewrites src/data/prototype.ts
echo
echo "tracked snapshots refreshed; review with: git diff prototype/results src/data/prototype.ts"
