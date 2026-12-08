#!/usr/bin/env bash
# Mock-adb tests for run_ufs_bench.sh safety properties (no device needed):
#   A. refuses to run when the phone binary is not ARM64 (x86 host binary) and never pushes it
#   B. rejects a device result with direct != 1 (page-cache numbers are not measurements)
#   C. --host-mock mode works locally and labels results honestly
#   D. --throttle-seconds without --thermal-load-cmd is refused
set -euo pipefail
cd "$(dirname "$0")/.."    # -> tools/ufs_bench
make -s ufs_bench

TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
FAIL=0
note() { echo "  $*"; }

# keep any real cross-built binary out of the way; restore afterwards
RESTORE=0
if [ -e ufs_bench.android ]; then mv ufs_bench.android "$TMP/real.android"; RESTORE=1; fi
trap 'rm -rf "$TMP"; [ "$RESTORE" = 1 ] && mv "$TMP/real.android" ufs_bench.android || true' EXIT

# ---- fake adb: logs every call; behavior driven by MOCK_MODE ----
cat > "$TMP/adb" << 'FAKE'
#!/usr/bin/env bash
echo "adb $*" >> "$MOCK_LOG"
case "$1" in
  get-state) echo device ;;
  get-serialno) echo MOCKSERIAL123 ;;
  push) exit 0 ;;
  shell)
    shift
    case "$*" in
      getprop\ ro.product.model) echo "SM-S918B" ;;
      getprop\ ro.build.version.release) echo "14" ;;
      getprop\ ro.build.fingerprint) echo "mock/fingerprint" ;;
      dumpsys\ battery) echo "  temperature: 301" ;;
      *ufs_bench*)
        if [ "$MOCK_MODE" = "direct0" ]; then
          echo '{"file":"/data/local/tmp/ufs_bench.bin","size_mb":2048,"read_kb":1792,"qd":4,"seconds":10,"pattern":"rand","direct":0,"seed":42,"mbps":1200.0,"iops":670.2,"lat_mean_us":100,"lat_p50_us":90,"lat_p99_us":200,"ops":6702}'
        else
          echo '{"file":"/data/local/tmp/ufs_bench.bin","size_mb":2048,"read_kb":1792,"qd":4,"seconds":10,"pattern":"rand","direct":1,"seed":42,"mbps":1200.0,"iops":670.2,"lat_mean_us":100,"lat_p50_us":90,"lat_p99_us":200,"ops":6702}'
        fi ;;
      *) ;;
    esac ;;
esac
FAKE
chmod +x "$TMP/adb"

# ---- A. x86 binary must be refused, never pushed ----
note "A: x86 ufs_bench.android is refused before any push"
cp ./ufs_bench ufs_bench.android     # an x86 binary misnamed as the android binary
: > "$TMP/logA"
if PATH="$TMP:$PATH" MOCK_LOG="$TMP/logA" MOCK_MODE=ok bash ./run_ufs_bench.sh > "$TMP/outA" 2>&1; then
  note "FAIL: script accepted a non-ARM64 binary"; FAIL=1
else
  grep -q "not an ARM64 binary" "$TMP/outA" || { note "FAIL: missing arch refusal message"; cat "$TMP/outA"; FAIL=1; }
  grep -q "push" "$TMP/logA" && { note "FAIL: adb push happened before the arch check"; cat "$TMP/logA"; FAIL=1; }
  [ "$FAIL" = 0 ] && note "ok: refused (exit != 0), zero adb push calls"
fi
rm -f ufs_bench.android

# ---- B. direct=0 result must be rejected ----
note "B: direct=0 device result is rejected"
cp ./ufs_bench ufs_bench.android
# fake readelf claims the fake binary is AArch64 so the script reaches the result check
cat > "$TMP/readelf" << 'FAKE'
#!/usr/bin/env bash
echo "  Machine:                           AArch64"
FAKE
chmod +x "$TMP/readelf"
: > "$TMP/logB"
if PATH="$TMP:$PATH" MOCK_LOG="$TMP/logB" MOCK_MODE=direct0 QDS="4" bash ./run_ufs_bench.sh > "$TMP/outB" 2>&1; then
  note "FAIL: script accepted a direct=0 result"; FAIL=1
else
  grep -q "rejecting result with direct=0" "$TMP/outB" || { note "FAIL: missing direct rejection message"; cat "$TMP/outB"; FAIL=1; }
  [ "$FAIL" = 0 ] && note "ok: direct=0 result rejected"
fi
rm -f ufs_bench.android

# ---- C. --host-mock works and labels results ----
note "C: --host-mock runs locally"
QDS="2" SECONDS_PER_RUN=1 READ_KB=64 OUT="$TMP/mock.jsonl" bash ./run_ufs_bench.sh --host-mock > "$TMP/outC" 2>&1 || { note "FAIL: --host-mock run failed"; cat "$TMP/outC"; FAIL=1; }
python3 - "$TMP/mock.jsonl" << 'EOF' || FAIL=1
import json, sys
rows = [json.loads(l) for l in open(sys.argv[1]) if l.strip()]
assert len(rows) == 1, rows
r = rows[0]
assert r["phase"] == "hot", r
assert "battery_c_before" in r and "battery_c_after" in r, r
assert r["device_serial"] == "host-mock", r
assert r["seed"] == 42, r
print("  ok: host-mock result carries phase/battery/seed and honest host-mock device labels")
EOF

# ---- D. throttling without load is refused ----
note "D: --throttle-seconds without --thermal-load-cmd is refused"
if bash ./run_ufs_bench.sh --host-mock --throttle-seconds 60 > "$TMP/outD" 2>&1; then
  note "FAIL: throttling without load was accepted"; FAIL=1
else
  grep -q "requires --thermal-load-cmd" "$TMP/outD" || { note "FAIL: missing refusal message"; FAIL=1; }
  [ "$FAIL" = 0 ] && note "ok: refused"
fi

[ "$FAIL" = 0 ] && echo "mock-adb tests: all passed" || { echo "mock-adb tests: FAILED"; exit 1; }
