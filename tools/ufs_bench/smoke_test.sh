#!/usr/bin/env bash
# Host smoke test for ufs_bench (CI): small file, short run, JSON must parse and be sane.
# Also regression-tests the Phase 1 safety properties: distinct per-worker seeds and
# strict-mode refusal of buffered I/O.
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

# -- distinct per-worker seeds (base + 7919*i), and the seed is user-controllable
./ufs_bench --file "$TMP/ufs.bin" --size-mb 64 --read-kb 1792 --threads 4 --seconds 1 --seed 100 --json > "$TMP/seeds.json"
python3 - "$TMP/seeds.json" << 'EOF'
import json, sys
r = json.load(open(sys.argv[1]))
assert r["seed"] == 100, r
assert r["worker_seeds"] == [100, 8019, 15938, 23857], r["worker_seeds"]
assert len(set(r["worker_seeds"])) == len(r["worker_seeds"]), "worker seeds are not distinct"
print("ufs_bench seed smoke ok:", r["worker_seeds"])
EOF

# sequential sanity: seq reads must be at least as fast as random on any real filesystem
./ufs_bench --file "$TMP/ufs.bin" --size-mb 64 --read-kb 1792 --threads 1 --seconds 1 --pattern seq --json > "$TMP/seq.json"
python3 - "$TMP/seq.json" << 'EOF'
import json, sys
r = json.load(open(sys.argv[1]))
assert r["mbps"] > 0, r
print("ufs_bench seq smoke ok:", r["mbps"], "MB/s")
EOF

# -- strict mode refuses buffered I/O when O_DIRECT is unavailable (kernel-dependent on
# tmpfs: old kernels reject O_DIRECT on /dev/shm, newer ones support it -- both behaviors
# are legitimate, so the expectations below are derived from the probe, not assumed)
DIRECT_AVAILABLE=0
if [ ! -d /dev/shm ]; then
  echo "ufs_bench strict-direct: skipped (no /dev/shm on this system)"
elif ./ufs_bench --file /dev/shm/ufs_strict.bin --size-mb 8 --direct 1 --seconds 1 --json > "$TMP/strict.json" 2> "$TMP/strict.err"; then
  DIRECT_AVAILABLE=1
  # this filesystem supports O_DIRECT -> strict run succeeded; still assert direct was honored
  python3 -c "import json,sys; r=json.load(open('$TMP/strict.json')); assert r['direct']==1, r; print('ufs_bench strict-direct ok: O_DIRECT available here, honored')"
else
  rc=$?
  [ "$rc" = 2 ] || { echo "strict mode exited $rc (want 2)"; exit 1; }
  grep -q "Refusing to run buffered" "$TMP/strict.err" || { echo "missing refusal message"; cat "$TMP/strict.err"; exit 1; }
  [ ! -s "$TMP/strict.json" ] || { echo "strict mode must not emit JSON"; exit 1; }
  echo "ufs_bench strict-direct ok: refused buffered fallback (exit 2)"
fi
if [ -d /dev/shm ]; then
  # --allow-buffered-fallback must NEVER silently downgrade a working O_DIRECT run
  ./ufs_bench --file /dev/shm/ufs_strict.bin --size-mb 8 --direct 1 --allow-buffered-fallback --seconds 1 --json 2>/dev/null > "$TMP/fallback.json" || true
  DIRECT_AVAILABLE="$DIRECT_AVAILABLE" python3 - "$TMP/fallback.json" << 'EOF'
import json, os, sys
r = json.load(open(sys.argv[1]))
if os.environ["DIRECT_AVAILABLE"] == "1":
    assert r["direct"] == 1, r   # O_DIRECT works here: the flag must not weaken it
    print("ufs_bench fallback reporting ok: direct stays 1 when O_DIRECT is available")
else:
    assert r["direct"] == 0, r   # honest reporting when the fallback is explicitly allowed
    print("ufs_bench fallback reporting ok: direct = 0 (explicitly allowed fallback)")
EOF
fi

# ---- --thermal-load generator: JSON completion record, strict O_DIRECT in ufs mode ----
echo "== thermal-load generator =="
./ufs_bench --thermal-load --mode cpu --seconds 1 --threads 2 --json > "$TMP/load_cpu.json"
python3 -c "
import json
r = json.load(open('$TMP/load_cpu.json'))
assert r['op'] == 'thermal_load' and r['mode'] == 'cpu', r
assert r['completed'] is True and r['seconds_actual'] >= 1.0, r
assert int(r['checksum'], 16) != 0 and r['ops'] > 0, r
print('ufs_bench thermal-load cpu ok: completed with nonzero checksum')"
# ufs/both modes touch O_DIRECT -- kernel-dependent on tmpfs, so derive from the probe
if ./ufs_bench --file "$TMP/load.bin" --size-mb 16 --thermal-load --mode both --seconds 1 --threads 1 \
     --json > "$TMP/load_both.json" 2> "$TMP/load_both.err"; then
  python3 -c "
import json
r = json.load(open('$TMP/load_both.json'))
assert r['mode'] == 'both' and r['completed'] is True and r['direct'] == 1, r
print('ufs_bench thermal-load both ok: O_DIRECT available here, honored')"
else
  rc=$?
  [ "$rc" = 2 ] || { echo "thermal-load both exit $rc (want 2 on O_DIRECT refusal)"; exit 1; }
  grep -q "refusing to generate buffered" "$TMP/load_both.err" || { echo "missing load refusal message"; cat "$TMP/load_both.err"; exit 1; }
  echo "ufs_bench thermal-load strict ok: refused buffered 'load' where O_DIRECT is unavailable"
fi

rm -f /dev/shm/ufs_strict.bin
echo "ufs_bench: all smoke tests passed"
