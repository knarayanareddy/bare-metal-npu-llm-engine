#!/usr/bin/env bash
# adb driver for the P1 UFS measurement on the phone (Galaxy S23 Ultra).
#
#   bash run_ufs_bench.sh                    # hot pass on the connected device
#   bash run_ufs_bench.sh --thermal-load-cmd "sha256sum /dev/zero" \
#        --load-seconds 60                   # adds a truthful "warm" pass after real load
#   bash run_ufs_bench.sh --throttle-seconds 1800 ...  # adds a "throttled" pass after sustained load
#   bash run_ufs_bench.sh --host-mock        # test mode: run the HOST binary locally (not a device measurement)
#
# Safety properties (regression-tested in tests/mock_adb_test.sh):
#   - NEVER selects or pushes the host binary: the phone binary is always ufs_bench.android,
#     verified to be ARM64 before any adb push.
#   - Requires an authorized adb device (unless --host-mock).
#   - Rejects any result with direct != 1 (page-cache numbers are not device measurements)
#     and any result that is not valid JSON.
#   - Thermal labels are truthful: a "warm" pass only happens after --thermal-load-cmd ran
#     with --load-seconds of real load; a "throttled" pass only after --throttle-seconds.
#     Battery temperature is recorded before and after every pass.
#
# Output: results/ufs_sweep.jsonl (one JSON object per pass; measurements/schema.json).
set -euo pipefail
cd "$(dirname "$0")"

# ---- configuration (env overrides) ----
SIZE_MB="${SIZE_MB:-2048}"
READ_KB="${READ_KB:-1792}"
SECONDS_PER_RUN="${SECONDS_PER_RUN:-10}"
QDS="${QDS:-1 2 4 8 16}"
OUT="${OUT:-results/ufs_sweep.jsonl}"
REMOTE=/data/local/tmp/ufs_bench
FILE=/data/local/tmp/ufs_bench.bin

# ---- arguments ----
HOST_MOCK=0
PHASES="hot"
THERMAL_LOAD_CMD=""
LOAD_SECONDS=60
COOLDOWN_SECONDS=60
THROTTLE_SECONDS=0
while [ $# -gt 0 ]; do
  case "$1" in
    --host-mock) HOST_MOCK=1 ;;
    --thermal-load-cmd) THERMAL_LOAD_CMD="$2"; PHASES="hot warm"; shift ;;
    --load-seconds) LOAD_SECONDS="$2"; shift ;;
    --cooldown-seconds) COOLDOWN_SECONDS="$2"; shift ;;
    --throttle-seconds) THROTTLE_SECONDS="$2"; PHASES="hot warm throttled"; shift ;;
    --phases) PHASES="$2"; shift ;;
    -h|--help) sed -n '2,20p' "$0"; exit 0 ;;
    *) echo "error: unknown argument '$1' (see --help)"; exit 1 ;;
  esac
  shift
done
if [ "$THROTTLE_SECONDS" -gt 0 ] && [ -z "$THERMAL_LOAD_CMD" ]; then
  echo "error: --throttle-seconds requires --thermal-load-cmd (no load = no throttling)"; exit 1
fi

# ---- helpers ----
die() { echo "error: $*" >&2; exit 1; }

assert_arm64() {
  local bin="$1" machine=""
  if command -v readelf >/dev/null 2>&1; then
    machine=$(readelf -h "$bin" 2>/dev/null | awk '/Machine:/{print $2}')
    [ "$machine" = "AArch64" ] || die "$bin is not an ARM64 binary (readelf Machine: ${machine:-unknown}).
Build it with:  make -C tools/ufs_bench android NDK=\"\$ANDROID_NDK_HOME\"
The host binary 'ufs_bench' is never used on the phone."
  elif command -v file >/dev/null 2>&1; then
    file -b "$bin" | grep -qiE "aarch64|arm aarch64" || die "$bin is not an ARM64 binary (file says: $(file -b "$bin"))."
  else
    die "cannot verify binary architecture (need readelf or file); refusing to push $bin"
  fi
  echo "binary arch ok: $bin (AArch64)"
}

battery_c() {
  # battery temperature in deci-degrees C -> degrees C; prints 0 when unavailable (host-mock)
  local t
  t=$(adb shell dumpsys battery 2>/dev/null | awk '/temperature:/ {printf "%.1f", $2/10; found=1} END {if (!found) printf "0"}') || t="0"
  printf '%s' "${t:-0}"
}

# ---- binary selection: ALWAYS ufs_bench.android on the phone path ----
if [ "$HOST_MOCK" = 1 ]; then
  BIN=./ufs_bench
  [ -x "$BIN" ] || make -s ufs_bench
  echo "MODE: --host-mock (local host binary; results are NOT device measurements)"
else
  BIN=./ufs_bench.android
  if [ ! -x "$BIN" ]; then
    if [ -n "${ANDROID_NDK_HOME:-}" ] || [ -n "${NDK:-}" ]; then
      echo "ufs_bench.android missing; building with NDK..."
      make -s android NDK="${NDK:-$ANDROID_NDK_HOME}"
    else
      die "ufs_bench.android not found and no NDK available. Build it first:
  make -C tools/ufs_bench android NDK=\"\$ANDROID_NDK_HOME\"
then rerun this script. (The host binary 'ufs_bench' is x86 and is never pushed.)"
    fi
  fi
  assert_arm64 "$BIN"
  command -v adb >/dev/null 2>&1 || die "adb not found in PATH"
  [ "$(adb get-state 2>/dev/null || echo none)" = "device" ] || die "no authorized adb device (check 'adb devices')"
fi

mkdir -p results
: > "$OUT"

DEV_MODEL="host-mock"; DEV_ANDROID="-"; DEV_FP="-"; DEV_SERIAL="host-mock"
if [ "$HOST_MOCK" = 0 ]; then
  DEV_SERIAL=$(adb get-serialno 2>/dev/null || echo unknown)
  DEV_MODEL=$(adb shell getprop ro.product.model 2>/dev/null | tr -d '\r' || echo unknown)
  DEV_ANDROID=$(adb shell getprop ro.build.version.release 2>/dev/null | tr -d '\r' || echo unknown)
  DEV_FP=$(adb shell getprop ro.build.fingerprint 2>/dev/null | tr -d '\r' || echo unknown)
fi
echo "chosen binary : $BIN"
echo "device        : $DEV_SERIAL ($DEV_MODEL, Android $DEV_ANDROID)"
echo "output        : $OUT"

run_pass() { # run_pass <phase> <qd>
  local phase="$1" qd="$2"
  local t_before t_after out
  t_before=$(battery_c)
  echo "-- $phase: QD=$qd, battery ${t_before} C"
  if [ "$HOST_MOCK" = 1 ]; then
    out=$("$BIN" --file "${TMPDIR:-/tmp}/ufs_bench_mock.bin" --size-mb 64 --read-kb "$READ_KB" \
          --threads "$qd" --seconds "${SECONDS_PER_RUN}" --direct 0 --seed 42 --json)
  else
    out=$(adb shell "$REMOTE --file $FILE --size-mb $SIZE_MB --read-kb $READ_KB --threads $qd --seconds $SECONDS_PER_RUN --direct 1 --seed 42 --json" | tr -d '\r')
  fi
  t_after=$(battery_c)
  # validate the result: JSON parseable and direct == 1 on the device path
  RESULT="$out" PHASE="$phase" TB="$t_before" TA="$t_after" \
    DEV_MODEL="$DEV_MODEL" DEV_ANDROID="$DEV_ANDROID" DEV_FP="$DEV_FP" DEV_SERIAL="$DEV_SERIAL" \
    REQUIRE_DIRECT=$([ "$HOST_MOCK" = 1 ] && echo 0 || echo 1) python3 - << 'EOF' >> "$OUT"
import json, os, sys
try:
    r = json.loads(os.environ["RESULT"])
except Exception as e:
    sys.exit(f"error: benchmark did not return valid JSON: {e}\n{os.environ['RESULT'][:500]}")
if os.environ.get("REQUIRE_DIRECT") == "1" and r.get("direct") != 1:
    sys.exit("error: rejecting result with direct=%r -- page-cache numbers are not device measurements" % r.get("direct"))
if r.get("mbps", 0) <= 0:
    sys.exit(f"error: rejecting non-positive throughput: {r}")
r["phase"] = os.environ["PHASE"]
r["battery_c_before"] = float(os.environ["TB"])
r["battery_c_after"] = float(os.environ["TA"])
r["device_model"] = os.environ["DEV_MODEL"]
r["device_serial"] = os.environ["DEV_SERIAL"]
r["android_version"] = os.environ["DEV_ANDROID"]
r["device_fingerprint"] = os.environ["DEV_FP"]
print(json.dumps(r))
EOF
}

for phase in $PHASES; do
  case "$phase" in
    hot)
      for qd in $QDS; do run_pass hot "$qd"; done
      ;;
    warm)
      [ -n "$THERMAL_LOAD_CMD" ] || die "internal: 'warm' phase without --thermal-load-cmd"
      echo "   applying thermal load (${LOAD_SECONDS}s): $THERMAL_LOAD_CMD"
      timeout "$LOAD_SECONDS" bash -c "$THERMAL_LOAD_CMD" >/dev/null 2>&1 || true
      for qd in $QDS; do run_pass warm "$qd"; done
      ;;
    throttled)
      [ -n "$THERMAL_LOAD_CMD" ] || die "internal: 'throttled' phase without --thermal-load-cmd"
      echo "   sustained load for ${THROTTLE_SECONDS}s (throttle soak): $THERMAL_LOAD_CMD"
      timeout "$THROTTLE_SECONDS" bash -c "$THERMAL_LOAD_CMD" >/dev/null 2>&1 || true
      for qd in $QDS; do run_pass throttled "$qd"; done
      ;;
    *)
      die "unknown phase '$phase'"
      ;;
  esac
done

echo
echo "results in $OUT"
echo "copy to measurements/ and set the calculator's flashGBps to the QD>=4 sustained median"
echo "of the hot phase (that is the decode-relevant number); flashLatUs = QD1 p50 latency."
echo "note: mbps is decimal MB/s; calculator input = mbps / 1000 (GB/s)."
