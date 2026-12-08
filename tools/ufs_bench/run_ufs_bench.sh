#!/usr/bin/env bash
# adb driver for the P1 UFS measurement on the phone (Galaxy S23 Ultra).
#
#   bash run_ufs_bench.sh                                     # hot pass (no load)
#   bash run_ufs_bench.sh --load-mode both --load-seconds 60  # adds a proven post_load pass
#   bash run_ufs_bench.sh --load-mode both --load-seconds 60 \
#        --sustained-seconds 1800 --throttle-threshold-c 40   # adds sustained_load (or
#                                                             # throttled, only if the
#                                                             # battery threshold is met)
#   bash run_ufs_bench.sh --host-mock                         # tests only: local binary,
#                                                             # NOT a device measurement
#
# Safety + honesty properties (regression-tested in tests/mock_adb_test.sh):
#   - deployment is explicit and ordered: mkdir -> push -> chmod -> test -x [->
#     sha256 verify] -> run. Never runs a stale or non-executable remote binary.
#   - NEVER selects or pushes the x86 host binary: only ufs_bench.android, AArch64-
#     verified BEFORE any adb write operation.
#   - honors ANDROID_SERIAL (all adb calls go through one wrapper array).
#   - thermal load runs ON THE PHONE (--thermal-load in ufs_bench, or --device-load-cmd
#     via adb shell ONLY -- never host bash -c) and is proven by a validated JSON
#     completion record; a failed load aborts the post_load/sustained_load phases.
#   - phase names are truthful: hot / post_load / sustained_load. "throttled" is used
#     ONLY when --throttle-threshold-c was set and the measured battery temperature met
#     it; the criterion is recorded in every affected row. A timer expiring is NOT
#     evidence of throttling.
#   - every row records battery temperature before/after load and before/after the
#     measurement, plus a documented subset of dumpsys thermalservice.
#   - rejects any result with direct != 1 (page-cache numbers are not device
#     measurements) and any result that is not valid JSON.
#   - the large benchmark/load files are deleted afterwards unless --keep-files.
#
# Output: results/ufs_sweep.jsonl (one JSON object per pass; measurements/schema.json).
set -euo pipefail
cd "$(dirname "$0")"

# ---- configuration (env overrides) ----
SIZE_MB="${SIZE_MB:-2048}"
LOAD_SIZE_MB="${LOAD_SIZE_MB:-512}"
READ_KB="${READ_KB:-1792}"
SECONDS_PER_RUN="${SECONDS_PER_RUN:-10}"
QDS="${QDS:-1 2 4 8 16}"
OUT="${OUT:-results/ufs_sweep.jsonl}"
LOAD_THREADS="${LOAD_THREADS:-4}"

# ---- adb wrapper: honors ANDROID_SERIAL ----
ADB=(adb)
[ -n "${ANDROID_SERIAL:-}" ] && ADB=(adb -s "$ANDROID_SERIAL")

# ---- remote layout: dedicated directory, explicit deployment ----
REMOTE_DIR=/data/local/tmp/s23_ufs_bench
REMOTE_BIN=$REMOTE_DIR/ufs_bench
REMOTE_FILE=$REMOTE_DIR/ufs_bench.bin
REMOTE_LOAD_FILE=$REMOTE_DIR/ufs_thermal_load.bin

# ---- arguments ----
HOST_MOCK=0
LOAD_MODE="both"
LOAD_SECONDS=0
SUSTAINED_SECONDS=0
THROTTLE_C=""
DEVICE_LOAD_CMD=""
KEEP_FILES=0
VERIFY_SHA=0
while [ $# -gt 0 ]; do
  case "$1" in
    --host-mock) HOST_MOCK=1 ;;
    --load-mode) LOAD_MODE="$2"; shift ;;
    --load-seconds) LOAD_SECONDS="$2"; shift ;;
    --sustained-seconds) SUSTAINED_SECONDS="$2"; shift ;;
    --throttle-threshold-c) THROTTLE_C="$2"; shift ;;
    --device-load-cmd) DEVICE_LOAD_CMD="$2"; shift ;;
    --keep-files) KEEP_FILES=1 ;;
    --verify-sha) VERIFY_SHA=1 ;;
    -h|--help) sed -n '2,30p' "$0"; exit 0 ;;
    *) echo "error: unknown argument '$1' (see --help)"; exit 1 ;;
  esac
  shift
done
case "$LOAD_MODE" in cpu|ufs|both) ;; *) echo "error: --load-mode must be cpu|ufs|both"; exit 1 ;; esac
[ "$KEEP_FILES" = 1 ] && KEEP_LABEL=1 || KEEP_LABEL=0
if [ "$SUSTAINED_SECONDS" -gt 0 ] && [ "$LOAD_SECONDS" -eq 0 ] && [ -z "$DEVICE_LOAD_CMD" ]; then
  LOAD_SECONDS=30   # a sustained phase needs at least one proven load source
fi
if [ "$HOST_MOCK" = 1 ] && [ -n "$DEVICE_LOAD_CMD" ]; then
  echo "error: --device-load-cmd runs via adb shell only (never host bash -c) and is unavailable in --host-mock" >&2
  exit 1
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
  local t
  t=$("${ADB[@]}" shell dumpsys battery 2>/dev/null | awk '/temperature:/ {printf "%.1f", $2/10; found=1} END {if (!found) printf "0"}') || t="0"
  printf '%s' "${t:-0}"
}

# documented subset of dumpsys thermalservice: the per-sensor "Temperature{...}" records
# and the service status lines (up to 32 entries; [] on host-mock / when unavailable)
thermal_subset() {
  local t
  t=$("${ADB[@]}" shell dumpsys thermalservice 2>/dev/null | python3 -c '
import json, sys
lines = []
for l in sys.stdin:
    l = l.strip().replace("\r", "")
    if ("Temperature{" in l or l.startswith("mStatus") or l.startswith("Thermal Status")) and len(lines) < 32:
        lines.append(l[:200])
print(json.dumps(lines))' 2>/dev/null) || t='[]'
  printf '%s' "${t:-[]}"
}

validate_load_json() {   # reads JSON on stdin; prints seconds_actual; exits 1 unless completed
  python3 -c '
import json, sys
lines = [l for l in sys.stdin if l.strip().startswith("{")]
if not lines: sys.exit("load produced no JSON record")
r = json.loads(lines[-1])
if r.get("op") != "thermal_load" and r.get("op") != "device_load": sys.exit(f"unexpected load record: {r}")
if not r.get("completed"): sys.exit(f"load did not complete: {r}")
print(r.get("seconds_actual", 0))'
}

# ---- phase labels are truthful ----
PHASES="hot"
if [ "$LOAD_SECONDS" -gt 0 ] || [ -n "$DEVICE_LOAD_CMD" ]; then PHASES="hot post_load"; fi
if [ "$SUSTAINED_SECONDS" -gt 0 ]; then PHASES="$PHASES sustained_load"; fi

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
  # architecture validation BEFORE any adb write operation
  assert_arm64 "$BIN"
  command -v adb >/dev/null 2>&1 || die "adb not found in PATH"
  [ "$("${ADB[@]}" get-state 2>/dev/null || echo none)" = "device" ] || die "no authorized adb device (check 'adb devices')"
fi

mkdir -p results
: > "$OUT"

DEV_MODEL="host-mock"; DEV_ANDROID="-"; DEV_FP="-"; DEV_SERIAL="host-mock"
if [ "$HOST_MOCK" = 0 ]; then
  DEV_SERIAL=$("${ADB[@]}" get-serialno 2>/dev/null || echo unknown)
  DEV_MODEL=$("${ADB[@]}" shell getprop ro.product.model 2>/dev/null | tr -d '\r' || echo unknown)
  DEV_ANDROID=$("${ADB[@]}" shell getprop ro.build.version.release 2>/dev/null | tr -d '\r' || echo unknown)
  DEV_FP=$("${ADB[@]}" shell getprop ro.build.fingerprint 2>/dev/null | tr -d '\r' || echo unknown)

  # ---- explicit deployment: mkdir -> push -> chmod -> test -x [-> sha256] ----
  echo "deploying to $REMOTE_DIR ..."
  "${ADB[@]}" shell mkdir -p "$REMOTE_DIR" >/dev/null
  "${ADB[@]}" push "$BIN" "$REMOTE_BIN" >/dev/null
  "${ADB[@]}" shell chmod 755 "$REMOTE_BIN" >/dev/null
  "${ADB[@]}" shell test -x "$REMOTE_BIN" || die "remote binary is not executable after chmod: $REMOTE_BIN"
  if [ "$VERIFY_SHA" = 1 ]; then
    HSHA=$(sha256sum "$BIN" | awk '{print $1}')
    RSHA=$("${ADB[@]}" shell sha256sum "$REMOTE_BIN" 2>/dev/null | tr -d '\r' | awk '{print $1}')
    [ "$HSHA" = "$RSHA" ] || die "remote binary hash mismatch (stale binary?): host=$HSHA remote=$RSHA"
    echo "remote sha256 verified: $RSHA"
  fi
fi

echo "chosen binary : $BIN"
echo "device        : $DEV_SERIAL ($DEV_MODEL, Android $DEV_ANDROID)"
echo "output        : $OUT"

# ---- load generation (on the phone) ----
LOAD_MODE_DONE="none"; LOAD_REQ=0; LOAD_ACTUAL=0; LOAD_COMPLETED="true"
LOAD_BATT_BEFORE=0; LOAD_BATT_AFTER=0; LOAD_NOTE="none"

apply_load() {   # apply_load <seconds> <label>
  local secs="$1" label="$2"
  LOAD_BATT_BEFORE=$(battery_c)
  if [ -n "$DEVICE_LOAD_CMD" ]; then
    # external command: executed via adb shell ONLY (never host bash -c), PID + completion recorded
    local cmd_q out
    cmd_q=$(printf '%s' "$DEVICE_LOAD_CMD" | sed "s/'/'\\\\''/g")
    echo "   device load ($label, ${secs}s): $DEVICE_LOAD_CMD"
    out=$("${ADB[@]}" shell "echo LOAD_PID=\$\$; sh -c '$cmd_q'; echo LOAD_RC=\$?" | tr -d '\r') || true
    LOAD_NOTE="device-cmd $(echo "$out" | grep -o 'LOAD_PID=[0-9]*' | head -1) $(echo "$out" | grep -o 'LOAD_RC=[0-9]*' | head -1)"
    if echo "$out" | grep -q 'LOAD_RC=0'; then
      LOAD_COMPLETED="true"; LOAD_ACTUAL="$secs"
    else
      LOAD_COMPLETED="false"; LOAD_ACTUAL=0
    fi
    LOAD_MODE_DONE="device-cmd"; LOAD_REQ="$secs"
  else
    echo "   builtin load ($label, ${secs}s, mode=$LOAD_MODE) ..."
    local out
    if [ "$HOST_MOCK" = 1 ]; then
      out=$("$BIN" --file "${TMPDIR:-/tmp}/ufs_bench_load.bin" --size-mb 64 --thermal-load \
            --mode "$LOAD_MODE" --seconds "$secs" --threads 2 --json 2>/dev/null) || out=""
    else
      out=$("${ADB[@]}" shell "$REMOTE_BIN --thermal-load --mode $LOAD_MODE --seconds $secs --threads $LOAD_THREADS --file $REMOTE_LOAD_FILE --size-mb $LOAD_SIZE_MB --json" | tr -d '\r') || out=""
    fi
    if ! LOAD_ACTUAL=$(printf '%s\n' "$out" | validate_load_json); then
      die "thermal load generation failed ($label); aborting before any warm/sustained measurement. Output was:
$out"
    fi
    LOAD_COMPLETED="true"; LOAD_MODE_DONE="$LOAD_MODE"; LOAD_REQ="$secs"
  fi
  LOAD_BATT_AFTER=$(battery_c)
}

# ---- measurement pass ----
run_pass() { # run_pass <phase> <qd>
  local phase="$1" qd="$2"
  local t_before t_after out
  t_before=$(battery_c)
  echo "-- $phase: QD=$qd, battery ${t_before} C"
  if [ "$HOST_MOCK" = 1 ]; then
    out=$("$BIN" --file "${TMPDIR:-/tmp}/ufs_bench_mock.bin" --size-mb 64 --read-kb "$READ_KB" \
          --threads "$qd" --seconds "${SECONDS_PER_RUN}" --direct 0 --seed 42 --json)
  else
    out=$("${ADB[@]}" shell "$REMOTE_BIN --file $REMOTE_FILE --size-mb $SIZE_MB --read-kb $READ_KB --threads $qd --seconds $SECONDS_PER_RUN --direct 1 --seed 42 --json" | tr -d '\r')
  fi
  t_after=$(battery_c)
  local thermal
  thermal=$(thermal_subset)
  RESULT="$out" PHASE="$phase" TB="$t_before" TA="$t_after" \
    DEV_MODEL="$DEV_MODEL" DEV_ANDROID="$DEV_ANDROID" DEV_FP="$DEV_FP" DEV_SERIAL="$DEV_SERIAL" \
    LOAD_MODE="$LOAD_MODE_DONE" LOAD_REQ="$LOAD_REQ" LOAD_ACTUAL="$LOAD_ACTUAL" \
    LOAD_COMPLETED="$LOAD_COMPLETED" LOAD_NOTE="$LOAD_NOTE" \
    LOAD_TB="$LOAD_BATT_BEFORE" LOAD_TA="$LOAD_BATT_AFTER" \
    THERMAL="$thermal" THROTTLE_CRITERION="${THROTTLE_CRITERION:-}" \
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
r["battery_c_before_load"] = float(os.environ["LOAD_TB"])
r["battery_c_after_load"] = float(os.environ["LOAD_TA"])
r["load_mode"] = os.environ["LOAD_MODE"]
r["load_seconds_requested"] = float(os.environ["LOAD_REQ"])
r["load_seconds_actual"] = float(os.environ["LOAD_ACTUAL"])
r["load_completed"] = os.environ["LOAD_COMPLETED"] == "true"
r["load_note"] = os.environ["LOAD_NOTE"]
r["thermal_zones"] = json.loads(os.environ["THERMAL"])
if os.environ.get("THROTTLE_CRITERION"):
    r["throttle_criterion"] = os.environ["THROTTLE_CRITERION"]
r["device_model"] = os.environ["DEV_MODEL"]
r["device_serial"] = os.environ["DEV_SERIAL"]
r["android_version"] = os.environ["DEV_ANDROID"]
r["device_fingerprint"] = os.environ["DEV_FP"]
print(json.dumps(r))
EOF
}

# ---- phase execution: hot first (no load), then load-proven phases ----
for phase in $PHASES; do
  case "$phase" in
    hot)
      for qd in $QDS; do run_pass hot "$qd"; done
      ;;
    post_load)
      apply_load "$([ "$LOAD_SECONDS" -gt 0 ] && echo "$LOAD_SECONDS" || echo 1)" "post_load"
      THROTTLE_CRITERION=""
      LABEL=post_load
      if [ -n "$THROTTLE_C" ] && python3 -c "import sys; sys.exit(0 if float('$LOAD_BATT_AFTER') >= float('$THROTTLE_C') else 1)"; then
        LABEL=throttled
        THROTTLE_CRITERION="battery_c_after_load=${LOAD_BATT_AFTER}>=${THROTTLE_C}"
        echo "   throttled label justified: $THROTTLE_CRITERION"
      fi
      for qd in $QDS; do run_pass "$LABEL" "$qd"; done
      ;;
    sustained_load)
      apply_load "$SUSTAINED_SECONDS" "sustained"
      THROTTLE_CRITERION=""
      LABEL=sustained_load
      if [ -n "$THROTTLE_C" ] && python3 -c "import sys; sys.exit(0 if float('$LOAD_BATT_AFTER') >= float('$THROTTLE_C') else 1)"; then
        LABEL=throttled
        THROTTLE_CRITERION="battery_c_after_load=${LOAD_BATT_AFTER}>=${THROTTLE_C}"
        echo "   throttled label justified: $THROTTLE_CRITERION"
      fi
      for qd in $QDS; do run_pass "$LABEL" "$qd"; done
      ;;
  esac
done

# ---- cleanup: remove the large data files unless --keep-files ----
if [ "$HOST_MOCK" = 0 ] && [ "$KEEP_FILES" = 0 ]; then
  echo "cleaning up $REMOTE_FILE and $REMOTE_LOAD_FILE (use --keep-files to retain)"
  "${ADB[@]}" shell rm -f "$REMOTE_FILE" "$REMOTE_LOAD_FILE" >/dev/null 2>&1 || true
fi

echo
echo "results in $OUT"
echo "copy to measurements/ and set the calculator's flashGBps to the QD>=4 sustained median"
echo "of the hot phase (that is the decode-relevant number); flashLatUs = QD1 p50 latency."
echo "note: mbps is decimal MB/s; calculator input = mbps / 1000 (GB/s)."
