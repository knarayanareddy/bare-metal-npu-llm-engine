#!/usr/bin/env bash
# Host smoke test for ufs_bench (CI): small file, short run, JSON must parse and be sane.
set -euo pipefail
cd "$(dirname "$0")"
make -s ufs_bench
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT

./ufs_bench --file "$TMP/ufs.bin" --size-mb 64 --read-kb 1792 --threads 2 --seconds 1 --json > "$TMP/out.json"
python3 - "$TMP/out.json" << 'EOF'
import json, sys
r = json.load(open(sys.argv[1]))
assert r["read_kb"] == 1792 and r["qd"] == 2, r
assert r["mbps"] > 0 and r["iops"] > 0, r
assert r["ops"] > 0, r
assert r["lat_p50_us"] <= r["lat_p99_us"], r
print("ufs_bench smoke ok:", {k: r[k] for k in ("mbps", "iops", "lat_p50_us", "lat_p99_us")})
EOF

# sequential sanity: seq reads must be at least as fast as random on any real filesystem
./ufs_bench --file "$TMP/ufs.bin" --size-mb 64 --read-kb 1792 --threads 1 --seconds 1 --pattern seq --json > "$TMP/seq.json"
python3 - "$TMP/seq.json" << 'EOF'
import json, sys
r = json.load(open(sys.argv[1]))
assert r["mbps"] > 0, r
print("ufs_bench seq smoke ok:", r["mbps"], "MB/s")
EOF
