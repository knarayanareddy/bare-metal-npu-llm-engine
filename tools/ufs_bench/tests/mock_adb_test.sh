#!/usr/bin/env bash
# Mock-adb tests for run_ufs_bench.sh safety + honesty properties (no device needed):
#   A. a non-AArch64 binary is refused BEFORE any adb operation (zero calls)
#   B. deployment is strictly ordered: mkdir -> push -> chmod -> test -x -> benchmark,
#      and only ufs_bench.android is ever pushed (never the x86 host binary)
#   C. push / chmod / test -x failures abort before any remote benchmark runs
#   D. ANDROID_SERIAL is honored on every adb call
#   E. a device result with direct != 1 is rejected
#   F. the large data files are removed afterwards unless --keep-files
#   G. thermal load: builtin load JSON is validated; a failed load aborts the post_load phase
#   H. --device-load-cmd executes via adb shell ONLY and is refused in --host-mock
#   I. host-mock rows carry honest labels
#
# ("benchmark" = invocations carrying --read-kb; load invocations carry --thermal-load.)
set -euo pipefail
cd "$(dirname "$0")/.."    # -> tools/ufs_bench
make -s ufs_bench

TMP=$(mktemp -d)
FAIL=0
note() { echo "  $*"; }

# keep any real cross-built binary out of the way; restore afterwards
RESTORE=0
if [ -e ufs_bench.android ]; then mv ufs_bench.android "$TMP/real.android"; RESTORE=1; fi
cleanup() {
  rm -rf "$TMP"
  if [ "$RESTORE" = 1 ]; then mv "$TMP/real.android" ufs_bench.android; fi
  rm -f ufs_bench.android
}
trap cleanup EXIT

# ---- fake adb: logs every call as "adb <args>"; behavior via MOCK_* env ----
cat > "$TMP/adb" << 'FAKE'
#!/usr/bin/env bash
echo "adb $*" >> "$MOCK_LOG"
[ "$1" = "-s" ] && shift 2    # honor ANDROID_SERIAL like the real CLI
case "$1" in
  get-state) echo device ;;
  get-serialno) echo MOCKSERIAL123 ;;
  push)
    [ "${MOCK_PUSH_FAIL:-0}" = 1 ] && { echo "push error" >&2; exit 1; }
    exit 0 ;;
  shell)
    shift
    case "$*" in
      "mkdir -p "*) exit 0 ;;
      "chmod 755 "*)
        [ "${MOCK_CHMOD_FAIL:-0}" = 1 ] && exit 1
        exit 0 ;;
      "test -x "*)
        [ "${MOCK_TESTX_FAIL:-0}" = 1 ] && exit 1
        exit 0 ;;
      "rm -f "*) exit 0 ;;
      sha256sum*) sha256sum "${MOCK_LOCAL_BIN:-./ufs_bench.android}" 2>/dev/null | awk '{print $1"  remote"}' ;;
      getprop\ ro.product.model) echo "SM-S918B" ;;
      getprop\ ro.build.version.release) echo "14" ;;
      getprop\ ro.build.fingerprint) echo "mock/fingerprint" ;;
      dumpsys\ battery) echo "  temperature: 301" ;;
      dumpsys\ thermalservice) echo "Temperature{mValue=36.5, mName=SKIN, mType=SKIN}"; echo "mStatus: 2" ;;
      *--thermal-load*)
        if [ "${MOCK_LOAD_FAIL:-0}" = 1 ]; then
          echo '{"op":"thermal_load","mode":"cpu","seconds_requested":2,"seconds_actual":0.4,"threads":4,"completed":false,"checksum":"0","ops":3,"direct":0,"errors":1}'
        else
          echo '{"op":"thermal_load","mode":"cpu","seconds_requested":2,"seconds_actual":2.01,"threads":4,"completed":true,"checksum":"abcdef0123456789","ops":999999,"direct":0,"errors":0}'
        fi ;;
      echo\ LOAD_PID=*)
        echo "LOAD_PID=4242"
        [ "${MOCK_DEVCMD_FAIL:-0}" = 1 ] && echo "LOAD_RC=1" || echo "LOAD_RC=0" ;;
      *--read-kb*)
        DIRECT="${MOCK_DIRECT:-1}"
        echo "{\"file\":\"/data/local/tmp/s23_ufs_bench/ufs_bench.bin\",\"size_mb\":2048,\"read_kb\":1792,\"qd\":4,\"seconds\":10,\"pattern\":\"rand\",\"direct\":$DIRECT,\"seed\":42,\"mbps\":1200.0,\"iops\":670.2,\"lat_mean_us\":100,\"lat_p50_us\":90,\"lat_p99_us\":200,\"ops\":6702}" ;;
      *) ;;
    esac ;;
esac
FAKE
chmod +x "$TMP/adb"

# fake readelf: claims AArch64 only when MOCK_FAKE_ARCH=1; otherwise the REAL readelf runs
# (so test A exercises the genuine x86 detection)
REAL_READELF=$(command -v readelf)
cat > "$TMP/readelf" << FAKE
#!/usr/bin/env bash
if [ "\${MOCK_FAKE_ARCH:-0}" = 1 ]; then
  echo "  Machine:                           AArch64"
else
  exec "$REAL_READELF" "\$@"
fi
FAKE
chmod +x "$TMP/readelf"

# ---- A. non-AArch64 rejected before ANY adb operation ----
note "A: x86 binary refused before any adb call"
cp ./ufs_bench ufs_bench.android
: > "$TMP/logA"
if PATH="$TMP:$PATH" MOCK_LOG="$TMP/logA" bash ./run_ufs_bench.sh > "$TMP/outA" 2>&1; then
  note "FAIL: accepted a non-ARM64 binary"; FAIL=1
else
  grep -q "not an ARM64 binary" "$TMP/outA" || { note "FAIL: missing arch refusal"; FAIL=1; }
  [ ! -s "$TMP/logA" ] || { note "FAIL: adb was called before arch validation:"; cat "$TMP/logA"; FAIL=1; }
  [ "$FAIL" = 0 ] && note "ok: refused with zero adb calls"
fi
rm -f ufs_bench.android

# ---- B. ordering + push source ----
note "B: deployment order and push source"
cp ./ufs_bench ufs_bench.android   # MOCK_FAKE_ARCH=1 claims AArch64
: > "$TMP/logB"
PATH="$TMP:$PATH" MOCK_FAKE_ARCH=1 MOCK_LOG="$TMP/logB" MOCK_LOCAL_BIN=./ufs_bench.android QDS="4" SECONDS_PER_RUN=1 \
  bash ./run_ufs_bench.sh > "$TMP/outB" 2>&1 || { note "FAIL: device-path run failed"; cat "$TMP/outB"; FAIL=1; }
idx() { grep -n -- "$1" "$TMP/logB" | head -1 | cut -d: -f1; }
i_mkdir=$(idx "shell mkdir"); i_push=$(idx "push "); i_chmod=$(idx "shell chmod")
i_testx=$(idx "shell test -x"); i_run=$(idx "--read-kb")
if [ -n "$i_mkdir" ] && [ -n "$i_push" ] && [ -n "$i_chmod" ] && [ -n "$i_testx" ] && [ -n "$i_run" ] \
   && [ "$i_mkdir" -lt "$i_push" ] && [ "$i_push" -lt "$i_chmod" ] \
   && [ "$i_chmod" -lt "$i_testx" ] && [ "$i_testx" -lt "$i_run" ]; then
  note "ok: mkdir($i_mkdir) < push($i_push) < chmod($i_chmod) < test -x($i_testx) < run($i_run)"
else
  note "FAIL: deployment ordering violated"; cat "$TMP/logB"; FAIL=1
fi
grep " push " "$TMP/logB" | grep -v "ufs_bench.android" | grep -q . \
  && { note "FAIL: something other than ufs_bench.android was pushed:"; grep " push " "$TMP/logB"; FAIL=1; } \
  || note "ok: only ufs_bench.android was pushed"

# ---- C. failures abort before any benchmark ----
note "C: push/chmod/test failures abort before the benchmark"
for f in MOCK_PUSH_FAIL MOCK_CHMOD_FAIL MOCK_TESTX_FAIL; do
  : > "$TMP/logC"
  if env PATH="$TMP:$PATH" MOCK_FAKE_ARCH=1 MOCK_LOG="$TMP/logC" MOCK_LOCAL_BIN=./ufs_bench.android "$f"=1 QDS="4" \
       bash ./run_ufs_bench.sh > "$TMP/outC" 2>&1; then
    note "FAIL: $f=1 run succeeded"; FAIL=1
  fi
  if grep -q -- "--read-kb" "$TMP/logC"; then
    note "FAIL: $f=1 still ran the remote benchmark"; FAIL=1
  else
    note "ok: $f=1 aborted with no benchmark"
  fi
done

# ---- D. ANDROID_SERIAL honored ----
note "D: ANDROID_SERIAL is honored"
: > "$TMP/logD"
ANDROID_SERIAL=MOCKSERIAL123 PATH="$TMP:$PATH" MOCK_FAKE_ARCH=1 MOCK_LOG="$TMP/logD" MOCK_LOCAL_BIN=./ufs_bench.android QDS="4" \
  bash ./run_ufs_bench.sh > "$TMP/outD" 2>&1 || { note "FAIL: serial run failed"; cat "$TMP/outD"; FAIL=1; }
if grep -v "^adb -s MOCKSERIAL123" "$TMP/logD" | grep -q "^adb"; then
  note "FAIL: some adb calls did not use -s MOCKSERIAL123:"; grep -v "^adb -s MOCKSERIAL123" "$TMP/logD"; FAIL=1
else
  note "ok: all adb calls carry -s MOCKSERIAL123"
fi

# ---- E. direct=0 rejected ----
note "E: direct=0 result rejected"
: > "$TMP/logE"
if MOCK_DIRECT=0 PATH="$TMP:$PATH" MOCK_FAKE_ARCH=1 MOCK_LOG="$TMP/logE" MOCK_LOCAL_BIN=./ufs_bench.android QDS="4" \
     bash ./run_ufs_bench.sh > "$TMP/outE" 2>&1; then
  note "FAIL: direct=0 accepted"; FAIL=1
else
  grep -q "rejecting result with direct=0" "$TMP/outE" && note "ok: rejected" || { note "FAIL: missing message"; cat "$TMP/outE"; FAIL=1; }
fi

# ---- F. cleanup ----
note "F: cleanup"
grep -q "shell rm -f /data/local/tmp/s23_ufs_bench/ufs_bench.bin" "$TMP/logB" \
  && note "ok: default run removes the benchmark file" \
  || { note "FAIL: no rm of the benchmark file in the default run"; FAIL=1; }
: > "$TMP/logF"
PATH="$TMP:$PATH" MOCK_FAKE_ARCH=1 MOCK_LOG="$TMP/logF" MOCK_LOCAL_BIN=./ufs_bench.android QDS="4" \
  bash ./run_ufs_bench.sh --keep-files > /dev/null 2>&1 || true
grep -q "shell rm -f" "$TMP/logF" && { note "FAIL: --keep-files still removed files"; FAIL=1; } || note "ok: --keep-files retains files"

# ---- G. builtin thermal load ----
note "G: builtin load phases"
: > "$TMP/logG"
PATH="$TMP:$PATH" MOCK_FAKE_ARCH=1 MOCK_LOG="$TMP/logG" MOCK_LOCAL_BIN=./ufs_bench.android QDS="4" \
  bash ./run_ufs_bench.sh --load-seconds 2 --load-mode cpu > "$TMP/outG" 2>&1 || { note "FAIL: load run failed"; cat "$TMP/outG"; FAIL=1; }
grep -q -- "--thermal-load" "$TMP/logG" || { note "FAIL: no on-device thermal-load invocation"; FAIL=1; }
: > "$TMP/logG2"
if MOCK_LOAD_FAIL=1 PATH="$TMP:$PATH" MOCK_FAKE_ARCH=1 MOCK_LOG="$TMP/logG2" MOCK_LOCAL_BIN=./ufs_bench.android QDS="4" \
     bash ./run_ufs_bench.sh --load-seconds 2 --load-mode cpu > "$TMP/outG2" 2>&1; then
  note "FAIL: failed load did not abort"; FAIL=1
else
  grep -q "thermal load generation failed" "$TMP/outG2" || { note "FAIL: missing load-failure message"; FAIL=1; }
  if awk '/--thermal-load/{seen=1} seen && /--read-kb/{found=1} END{exit !found}' "$TMP/logG2"; then
    note "FAIL: measurement ran after a failed load"; FAIL=1
  else
    note "ok: failed load aborts before measurement"
  fi
fi

# ---- H. --device-load-cmd ----
note "H: --device-load-cmd"
: > "$TMP/logH"
PATH="$TMP:$PATH" MOCK_FAKE_ARCH=1 MOCK_LOG="$TMP/logH" MOCK_LOCAL_BIN=./ufs_bench.android QDS="4" OUT="$TMP/devh.jsonl" \
  bash ./run_ufs_bench.sh --device-load-cmd 'sha256sum /dev/zero' --load-seconds 2 > "$TMP/outH" 2>&1 \
  || { note "FAIL: device-load-cmd run failed"; cat "$TMP/outH"; FAIL=1; }
grep -q "sh -c 'sha256sum /dev/zero'" "$TMP/logH" || { note "FAIL: device cmd not run via adb shell sh -c"; cat "$TMP/logH"; FAIL=1; }
python3 - "$TMP/devh.jsonl" << 'EOF' || FAIL=1
import json, sys
rows = [json.loads(l) for l in open(sys.argv[1]) if l.strip()]
post = [r for r in rows if r["phase"] == "post_load"]
assert post, rows
assert post[0]["load_completed"] is True, post[0]
assert "LOAD_PID=4242" in post[0]["load_note"], post[0]
print("  ok: device-load-cmd ran via adb shell with PID/completion recorded")
EOF
if bash ./run_ufs_bench.sh --host-mock --device-load-cmd 'true' > "$TMP/outH2" 2>&1; then
  note "FAIL: --host-mock accepted --device-load-cmd"; FAIL=1
else
  grep -q "adb shell only" "$TMP/outH2" && note "ok: refused in --host-mock (adb shell only)" || { note "FAIL: missing refusal"; FAIL=1; }
fi

# ---- I. host-mock labeling ----
note "I: host-mock rows"
QDS="2" SECONDS_PER_RUN=1 READ_KB=64 OUT="$TMP/mock.jsonl" bash ./run_ufs_bench.sh --host-mock > /dev/null 2>&1 || { note "FAIL: host-mock run failed"; FAIL=1; }
python3 - "$TMP/mock.jsonl" << 'EOF' || FAIL=1
import json, sys
rows = [json.loads(l) for l in open(sys.argv[1]) if l.strip()]
assert len(rows) == 1, rows
r = rows[0]
assert r["phase"] == "hot", r
assert r["load_mode"] == "none" and r["load_completed"] is True, r
assert "battery_c_before_load" in r and "thermal_zones" in r, r
assert r["device_serial"] == "host-mock", r
print("  ok: host-mock row carries phase/load/thermal fields with honest labels")
EOF

rm -f ufs_bench.android
[ "$FAIL" = 0 ] && echo "mock-adb tests: all passed" || { echo "mock-adb tests: FAILED"; exit 1; }
