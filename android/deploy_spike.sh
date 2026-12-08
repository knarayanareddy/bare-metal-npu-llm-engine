#!/usr/bin/env bash
# Deploy and run the s23 spike on the phone. This is the DEVICE PARITY HARNESS: it runs the
# same fixture the host tests use, on the DSP, and reports whether results match.
#
#   bash deploy_spike.sh                # ping + gemm + gdn checks on the device
#   bash deploy_spike.sh --parity       # full parity battery -> JSON (for measurements/)
#
# Prerequisites (each checked with an exact message):
#   - a built spike:   bash build_spike.sh   (needs ANDROID_NDK_HOME + HEXAGON_SDK_ROOT + qaic)
#   - the DSP skel:    bash ../hexagon/build_skel.sh   -> hexagon/build/libs23_skel.so
#   - an authorized adb device
#
# The spike opens the session with the GENERATED URI (s23_URI "&_dom=cdsp") and first
# requests unsigned-PD offload via remote_session_control(DSPRPC_CONTROL_UNSIGNED_MODULE);
# its return code is RECORDED in the output. A refused unsigned PD stops the run with an
# actionable message -- we never root/remount to hide a policy failure, and adb-shell
# success does NOT imply an ordinary app UID would have the same permission.
#
# Nothing here fabricates results: a missing device, a refused session, or a zero-cycle
# response all stop the run with a precise error.
set -euo pipefail
cd "$(dirname "$0")"

die() { echo "error: $*" >&2; exit 1; }

ARGS=(--fastrpc)
[ "${1:-}" = "--parity" ] && ARGS+=(--parity) || ARGS+=(--ping 50)

[ -x build/s23_spike ] || die "build/s23_spike not found. Build it first:
  bash android/build_spike.sh        (needs ANDROID_NDK_HOME + HEXAGON_SDK_ROOT + qaic)"
if command -v readelf >/dev/null 2>&1; then
  machine=$(readelf -h build/s23_spike | awk '/Machine:/{print $2}')
  [ "$machine" = "AArch64" ] || die "build/s23_spike is not ARM64 (readelf Machine: ${machine:-unknown}); rebuild with build_spike.sh (not --host)"
fi
command -v adb >/dev/null 2>&1 || die "adb not found in PATH (install Android platform-tools)"
[ "$(adb get-state 2>/dev/null || echo none)" = "device" ] || die "no authorized adb device (check 'adb devices')"

[ -f ../hexagon/build/libs23_skel.so ] || die "DSP skel not built: run bash hexagon/build_skel.sh first
  (needs the Hexagon SDK 6.7 + qaic + hexagon-clang; see ../DEVICE_READINESS.md).
  Note the filename is libs23_skel.so -- it must match the generated s23_URI."

echo "deploying spike + libs23_skel.so ..."
adb push build/s23_spike /data/local/tmp/s23_spike >/dev/null
adb push ../hexagon/build/libs23_skel.so /data/local/tmp/libs23_skel.so >/dev/null
adb shell "chmod 755 /data/local/tmp/s23_spike"

echo "running: ${ARGS[*]}"
OUT=$(adb shell "cd /data/local/tmp && LD_LIBRARY_PATH=/vendor/lib64:/data/local/tmp ./s23_spike ${ARGS[*]}" | tr -d '\r')
echo "$OUT"

if echo "$OUT" | grep -q '"enabled":false'; then
  echo
  echo "DEVICE POLICY: unsigned-PD offload was REFUSED (see the unsigned_pd_rc above)."
  echo "Record this return code as the FastRPC bring-up result. Do NOT root/remount the"
  echo "phone to hide it -- see DEVICE_READINESS.md (unsigned PD) for the supported paths."
  exit 5
fi
if echo "$OUT" | grep -q '"rc":0'; then
  echo
  echo "DEVICE PARITY: PASS (copy the JSON above into measurements/ as device evidence;"
  echo "note the recorded unsigned_pd_rc in the same record)"
elif echo "$OUT" | grep -q '"schema":"s23-spike-parity"'; then
  echo
  echo "DEVICE PARITY: FAIL (rc != 0 or reference error) -- do NOT record device-ready"
  exit 4
fi
