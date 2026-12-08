#!/usr/bin/env bash
# deploy_spike.sh -- the DEVICE PARITY HARNESS with evidence capture.
#
#   bash deploy_spike.sh                # probe/PING + gemm + gdn checks on the device
#   bash deploy_spike.sh --parity       # full parity battery -> JSON + evidence record
#   bash deploy_spike.sh --adb PATH     # adb binary override (host mock tests)
#   bash deploy_spike.sh --evidence-dir DIR   # evidence output (default under
#                                             measurements/evidence/<utc>-<commit>/)
#
# Prerequisites (each checked with an exact message):
#   - a built spike:   bash build_spike.sh   (needs ANDROID_NDK_HOME + HEXAGON_SDK_ROOT + qaic)
#   - the DSP skel:    bash ../hexagon/build_skel.sh   -> hexagon/build/libs23_skel.so
#   - an authorized adb device
#
# Stages (evidence for each; ANY failure exits nonzero before the next stage):
#   1. artifact gate: the CPU binary must be an AArch64 ELF (x86 refused), the skel must
#      be a Hexagon ELF -- NOT an ARM/x86 ELF (e_machine checks via readelf);
#   2. push CPU binary + skel to REMOTE_DIR (only after the artifact gate);
#   3. run probe/open/PING first with ADSP_LIBRARY_PATH + LD_LIBRARY_PATH set explicitly;
#   4. run GEMM/GDN parity only after PING succeeds;
#   5. capture stdout, stderr, logcat/fastrpc logs and exit codes, then write an
#      evidence JSON: commit, SHA-256 of the pushed artifacts, toolchain versions,
#      device identity, unsigned-PD result, backend, raw results.
#
# "DEVICE PARITY: PASS" is printed ONLY when the device process returned valid JSON
# with rc=0, nonzero cycle counts, and all parity checks passing. We never root/remount
# to hide a policy failure, and adb-shell success does NOT imply an ordinary app UID
# would have the same permission.
set -euo pipefail
cd "$(dirname "$0")"

REMOTE_DIR=/data/local/tmp
ADB=adb
EVIDENCE_DIR=""
MODE=ping

die() { echo "error: $*" >&2; exit 1; }
stage() { echo ">>> $*"; }

while [ $# -gt 0 ]; do
  case "$1" in
    --parity) MODE=parity; shift ;;
    --adb) ADB="$2"; shift 2 ;;
    --evidence-dir) EVIDENCE_DIR="$2"; shift 2 ;;
    *) die "unknown argument: $1" ;;
  esac
done

adb_() { "$ADB" ${ANDROID_SERIAL:+-s "$ANDROID_SERIAL"} "$@"; }

# ---- 0. environment ------------------------------------------------------------
[ -x build/s23_spike ] || die "build/s23_spike not found. Build it first:
  bash android/build_spike.sh        (needs ANDROID_NDK_HOME + HEXAGON_SDK_ROOT + qaic)"
command -v "$ADB" >/dev/null 2>&1 || die "adb not found ('$ADB'; install Android platform-tools)"
command -v readelf >/dev/null 2>&1 || die "readelf not found (binutils)"
[ -f ../hexagon/build/libs23_skel.so ] || die "DSP skel not built: run bash hexagon/build_skel.sh first
  (needs the Hexagon SDK 6.7 + qaic + hexagon-clang; see ../DEVICE_READINESS.md).
  Note the filename is libs23_skel.so -- it must match the generated s23_URI."

COMMIT=$(git rev-parse HEAD 2>/dev/null || echo unknown)
if [ -z "$EVIDENCE_DIR" ]; then
  EVIDENCE_DIR="../measurements/evidence/$(date -u +%Y%m%dT%H%M%SZ)-$(echo "$COMMIT" | cut -c1-7)"
fi
mkdir -p "$EVIDENCE_DIR"
EV_REL=${EVIDENCE_DIR#../}

# ---- 1. artifact gate (x86 refused; skel must be Hexagon, not ARM) -------------
stage "artifact gate (AArch64 CPU binary, Hexagon skel)"
cpu_machine=$(readelf -h build/s23_spike | awk '/Machine:/{print $0}' | sed 's/.*Machine:[[:space:]]*//')
case "$cpu_machine" in
  *AArch64*) ;;
  *) die "build/s23_spike is not ARM64 (readelf Machine: ${cpu_machine:-unknown}); refuse to push.
    Rebuild with build_spike.sh (not --host). x86 binaries are never pushed." ;;
esac
skel_machine=$(readelf -h ../hexagon/build/libs23_skel.so | awk '/Machine:/{print $0}' | sed 's/.*Machine:[[:space:]]*//')
case "$skel_machine" in
  *Hexagon*|*HEXAGON*|*hexagon*|*DSP6*|*QUALCOMM*) ;;
  *) die "libs23_skel.so is not a Hexagon ELF (readelf Machine: ${skel_machine:-unknown}); refuse to push.
    An ARM/x86 library would silently never run on the DSP. Rebuild with hexagon/build_skel.sh." ;;
esac
if readelf -A ../hexagon/build/libs23_skel.so 2>/dev/null | grep -qi 'v[0-9]'; then
  readelf -A ../hexagon/build/libs23_skel.so 2>/dev/null | grep -qi 'v73' \
    || echo "warning: skel build attributes do not name v73 (built with -mcpu=v73?)"
fi
CPU_SHA=$(sha256sum build/s23_spike | awk '{print $1}')
SKEL_SHA=$(sha256sum ../hexagon/build/libs23_skel.so | awk '{print $1}')

# ---- 2. deployment -------------------------------------------------------------
stage "device reachability"
[ "$(adb_ get-state 2>/dev/null || echo none)" = "device" ] || die "no authorized adb device (check 'adb devices')"
SERIAL=$(adb_ get-serialno 2>/dev/null | tr -d '\r')

stage "push CPU binary + skel to $REMOTE_DIR"
adb_ push build/s23_spike "$REMOTE_DIR/s23_spike" >/dev/null
adb_ push ../hexagon/build/libs23_skel.so "$REMOTE_DIR/libs23_skel.so" >/dev/null
adb_ shell "chmod 755 $REMOTE_DIR/s23_spike"

# ---- 3. probe/open/PING first --------------------------------------------------
stage "probe/open/PING (stage 1 of 2)"
set +e
adb_ shell "cd $REMOTE_DIR && ADSP_LIBRARY_PATH=$REMOTE_DIR LD_LIBRARY_PATH=/vendor/lib64:$REMOTE_DIR ./s23_spike --fastrpc --ping 50" \
  > "$EVIDENCE_DIR/ping.stdout" 2> "$EVIDENCE_DIR/ping.stderr"
PING_RC=$?
set -e
cat "$EVIDENCE_DIR/ping.stdout"
[ -s "$EVIDENCE_DIR/ping.stderr" ] && { echo "--- ping stderr ---"; cat "$EVIDENCE_DIR/ping.stderr"; }
UNSIGNED_PD_RC=$(grep -oE '"unsigned_pd_rc":[[:space:]]*-?[0-9]+' "$EVIDENCE_DIR/ping.stdout" | head -1 | grep -oE -- '-?[0-9]+')

if grep -qE '"enabled":[[:space:]]*false' "$EVIDENCE_DIR/ping.stdout"; then
  echo
  echo "DEVICE POLICY: unsigned-PD offload was REFUSED (unsigned_pd_rc=${UNSIGNED_PD_RC:-unknown})."
  echo "Record this return code as the FastRPC bring-up result. Do NOT root/remount the"
  echo "phone to hide it -- see DEVICE_READINESS.md (unsigned PD) for the supported paths."
  bash ../tools/record_device_evidence.sh --evidence-dir "$EVIDENCE_DIR" \
    --commit "$COMMIT" --stage ping-refused --rc 5 --parity-rc 99 --pass 0 \
    --cpu-sha "$CPU_SHA" --skel-sha "$SKEL_SHA" --serial "$SERIAL" \
    --unsigned-pd-rc "${UNSIGNED_PD_RC:-unknown}"
  exit 5
fi
if [ "$PING_RC" != 0 ] || ! grep -qE '"rc":[[:space:]]*0[,}]' "$EVIDENCE_DIR/ping.stdout"; then
  echo "DEVICE PING FAILED (exit $PING_RC) -- GEMM/GDN parity will NOT run."
  bash ../tools/record_device_evidence.sh --evidence-dir "$EVIDENCE_DIR" \
    --commit "$COMMIT" --stage ping-failed --rc 3 --parity-rc 99 --pass 0 \
    --cpu-sha "$CPU_SHA" --skel-sha "$SKEL_SHA" --serial "$SERIAL" \
    --unsigned-pd-rc "${UNSIGNED_PD_RC:-unknown}"
  exit 3
fi
echo "ok: probe/open/PING succeeded"

# ---- 4. parity only after PING -------------------------------------------------
if [ "$MODE" = "parity" ]; then
  stage "GEMM/GDN parity (stage 2 of 2)"
  set +e
  adb_ shell "cd $REMOTE_DIR && ADSP_LIBRARY_PATH=$REMOTE_DIR LD_LIBRARY_PATH=/vendor/lib64:$REMOTE_DIR ./s23_spike --fastrpc --parity" \
    > "$EVIDENCE_DIR/parity.stdout" 2> "$EVIDENCE_DIR/parity.stderr"
  PARITY_RC=$?
  set -e
  cat "$EVIDENCE_DIR/parity.stdout"
  [ -s "$EVIDENCE_DIR/parity.stderr" ] && { echo "--- parity stderr ---"; cat "$EVIDENCE_DIR/parity.stderr"; }

  # strict PASS gate: valid JSON, rc=0, nonzero cycles, parity errors within threshold
  PASS=0
  if python3 ../tools/strict_parity_gate.py "$EVIDENCE_DIR/parity.stdout"; then PASS=1; fi
  bash ../tools/record_device_evidence.sh --evidence-dir "$EVIDENCE_DIR" \
    --commit "$COMMIT" --stage parity --rc "$PARITY_RC" --parity-rc "$PARITY_RC" --pass "$PASS" \
    --cpu-sha "$CPU_SHA" --skel-sha "$SKEL_SHA" --serial "$SERIAL" \
    --unsigned-pd-rc "${UNSIGNED_PD_RC:-unknown}"
  if [ "$PASS" = 1 ]; then
    echo
    echo "DEVICE PARITY: PASS (evidence: $EV_REL/evidence.json; copy the JSON above into"
    echo "measurements/ as device evidence; note the recorded unsigned_pd_rc in the same record)"
  else
    echo
    echo "DEVICE PARITY: FAIL (rc != 0, zero cycles, or parity error) -- do NOT record device-ready"
    exit 4
  fi
else
  bash ../tools/record_device_evidence.sh --evidence-dir "$EVIDENCE_DIR" \
    --commit "$COMMIT" --stage ping-ok --rc 0 --parity-rc 0 --pass 0 \
    --cpu-sha "$CPU_SHA" --skel-sha "$SKEL_SHA" --serial "$SERIAL" \
    --unsigned-pd-rc "${UNSIGNED_PD_RC:-unknown}"
fi

# ---- logcat/fastrpc capture (best effort, read-only) ---------------------------
adb_ logcat -d -t 200 2>/dev/null | grep -iE 'fastrpc|adsprpc|cdsprpc|s23' > "$EVIDENCE_DIR/logcat.tail" || true
echo "evidence written to $EVIDENCE_DIR/"
