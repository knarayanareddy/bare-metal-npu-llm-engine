#!/usr/bin/env bash
# adb driver for the P1 UFS measurement on the phone (Galaxy S23 Ultra).
# Sweeps queue depth with 1.8 MB random reads, hot and after a cool-down, and records the
# device battery temperature alongside each result so thermal throttling is visible.
#
#   bash run_ufs_bench.sh                 # full sweep -> results/ufs_sweep.jsonl
#   READ_KB=256 QDS="1 4" bash run_ufs_bench.sh   # quick variant
#
# Prereqs: adb with an authorized S23 Ultra, and one of:
#   (a) an NDK build:      make android NDK=$ANDROID_NDK_HOME && STRIP=.android bash run_ufs_bench.sh
#   (b) Termux gcc on device (pkg install clang; build in Termux directly).
set -euo pipefail
cd "$(dirname "$0")"
SUFFIX="${STRIP:-}"
BIN="ufs_bench${SUFFIX}"
REMOTE=/data/local/tmp/ufs_bench
FILE=/data/local/tmp/ufs_bench.bin
SIZE_MB="${SIZE_MB:-2048}"
READ_KB="${READ_KB:-1792}"
SECONDS_PER_RUN="${SECONDS_PER_RUN:-10}"
QDS="${QDS:-1 2 4 8 16}"

[ -x "./$BIN" ] || make -s ${SUFFIX:+android}
adb push "./$BIN" "$REMOTE" >/dev/null
adb shell chmod 755 "$REMOTE"

mkdir -p results
OUT=results/ufs_sweep.jsonl
: > "$OUT"

temp() { adb shell dumpsys battery 2>/dev/null | awk '/temperature:/ {printf "%.1f", $2/10}'; }

echo "== prefilling $SIZE_MB MB test file on device (one-time) =="
adb shell "$REMOTE --file $FILE --size-mb $SIZE_MB --read-kb $READ_KB --threads 1 --seconds 1" >/dev/null

for phase in hot warm; do
  for qd in $QDS; do
    t=$(temp)
    echo "-- $phase: QD=$qd, battery ${t:-?} C"
    adb shell "$REMOTE --file $FILE --size-mb $SIZE_MB --read-kb $READ_KB --threads $qd --seconds $SECONDS_PER_RUN --direct 1 --json" \
      | python3 -c "import json,sys; r=json.load(sys.stdin); r['phase']='$phase'; r['battery_c']=float('${t:-0}'); print(json.dumps(r))" >> "$OUT"
  done
  echo "   (60 s cooldown before the warm pass...)"
  [ "$phase" = hot ] && sleep 60
done

echo
echo "results in $OUT -- copy to measurements/ and set the calculator's flashGBps"
echo "to the QD>=4 sustained median of the HOT phase (that is the decode-relevant number)."
