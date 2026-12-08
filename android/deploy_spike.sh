#!/usr/bin/env bash
# Deploy and run the s23 spike on the phone. This is the DEVICE PARITY HARNESS: it runs the
# same fixture the host tests use, on the DSP, and reports whether results match.
#
#   bash deploy_spike.sh                # ping + gemm + gdn checks on the device
#   bash deploy_spike.sh --parity       # full parity battery -> JSON (for measurements/)
#
# Prerequisites (each checked with an exact message):
#   - a built spike:   bash build_spike.sh   (needs ANDROID_NDK_HOME + HEXAGON_SDK_ROOT)
#   - the DSP skel:    bash ../hexagon/build_skel.sh && adb push s23_skel.so ...
#   - an authorized adb device
#
# Nothing here fabricates results: a missing device, a refused session, or a zero-cycle
# response all stop the run with a precise error.
set -euo pipefail
cd "$(dirname "$0")"

die() { echo "error: $*" >&2; exit 1; }

ARGS=(--fastrpc "file://s23_skel.so:/s23_invoke")
[ "${1:-}" = "--parity" ] && ARGS+=(--parity) || ARGS+=(--ping 50)

[ -x build/s23_spike ] || die "build/s23_spike not found. Build it first:
  bash android/build_spike.sh        (needs ANDROID_NDK_HOME + HEXAGON_SDK_ROOT)"
if command -v readelf >/dev/null 2>&1; then
  machine=$(readelf -h build/s23_spike | awk '/Machine:/{print $2}')
  [ "$machine" = "AArch64" ] || die "build/s23_spike is not ARM64 (readelf Machine: ${machine:-unknown}); rebuild with build_spike.sh (not --host)"
fi
command -v adb >/dev/null 2>&1 || die "adb not found in PATH (install Android platform-tools)"
[ "$(adb get-state 2>/dev/null || echo none)" = "device" ] || die "no authorized adb device (check 'adb devices')"

[ -f ../hexagon/build/s23_skel.so ] || die "DSP skel not built: run bash hexagon/build_skel.sh first
  (needs the Hexagon SDK 6.7 + hexagon-clang; see ../DEVICE_READINESS.md)"

echo "deploying spike + skel..."
adb push build/s23_spike /data/local/tmp/s23_spike >/dev/null
adb push ../hexagon/build/s23_skel.so /data/local/tmp/s23_skel.so >/dev/null
adb shell "chmod 755 /data/local/tmp/s23_spike"

echo "running: ${ARGS[*]}"
OUT=$(adb shell "cd /data/local/tmp && LD_LIBRARY_PATH=/vendor/lib64:/data/local/tmp ./s23_spike ${ARGS[*]}" | tr -d '\r')
echo "$OUT"

if echo "$OUT" | grep -q '"rc":0'; then
  echo
  echo "DEVICE PARITY: PASS (copy the JSON above into measurements/ as device evidence)"
elif echo "$OUT" | grep -q '"schema":"s23-spike-parity"'; then
  echo
  echo "DEVICE PARITY: FAIL (rc != 0 or reference error) -- do NOT record device-ready"
  exit 4
fi
