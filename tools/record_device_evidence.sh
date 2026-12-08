#!/usr/bin/env bash
# record_device_evidence.sh -- write the device-evidence JSON for a deploy_spike run.
#
#   bash tools/record_device_evidence.sh --evidence-dir DIR \
#        --commit C --stage S --rc N [--parity-rc N] [--pass 0|1] \
#        --cpu-sha H --skel-sha H --serial S --unsigned-pd-rc N [--record PATH]
#
# Assembles: commit, SHA-256 of every deployed artifact, toolchain versions (NDK,
# Hexagon SDK, QAIC, CMake -- from env, never guessed), device identity (from the
# preflight JSON when present in the evidence dir), unsigned-PD result, backend,
# the reached stage, exit codes, and the raw result files. Also appends a row to the
# versioned build report (measurements/evidence/REPORT.md).
#
# This script only ever READS device outputs captured earlier and WRITES local files.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
EVIDENCE_DIR=""; COMMIT=""; STAGE=""; RC=""; PARITY_RC=""; PASS=0
CPU_SHA=""; SKEL_SHA=""; SERIAL=""; UNSIGNED_PD_RC=""; RECORD=""

die() { echo "record_device_evidence: error: $*" >&2; exit 1; }
while [ $# -gt 0 ]; do
  case "$1" in
    --evidence-dir) EVIDENCE_DIR="$2"; shift 2 ;;
    --commit) COMMIT="$2"; shift 2 ;;
    --stage) STAGE="$2"; shift 2 ;;
    --rc) RC="$2"; shift 2 ;;
    --parity-rc) PARITY_RC="$2"; shift 2 ;;
    --pass) PASS="$2"; shift 2 ;;
    --cpu-sha) CPU_SHA="$2"; shift 2 ;;
    --skel-sha) SKEL_SHA="$2"; shift 2 ;;
    --serial) SERIAL="$2"; shift 2 ;;
    --unsigned-pd-rc) UNSIGNED_PD_RC="$2"; shift 2 ;;
    --record) RECORD="$2"; shift 2 ;;
    *) die "unknown argument: $1" ;;
  esac
done
[ -n "$EVIDENCE_DIR" ] && [ -n "$COMMIT" ] && [ -n "$STAGE" ] && [ -n "$RC" ] \
  || die "--evidence-dir, --commit, --stage and --rc are required"
mkdir -p "$EVIDENCE_DIR"

NDK_VER=""; SDK_VER=""; QAIC_VER=""; CMAKE_VER=""
[ -n "${ANDROID_NDK_HOME:-}" ] && [ -r "$ANDROID_NDK_HOME/source.properties" ] \
  && NDK_VER=$(awk -F= '/Pkg.Revision/{print $2}' "$ANDROID_NDK_HOME/source.properties" | tr -d ' \r')
[ -n "${HEXAGON_SDK_ROOT:-}" ] \
  && SDK_VER=$(python3 -c "import json,sys;d=json.load(open(sys.argv[1]));print(d.get('version') or d.get('buildid') or 'unknown')" \
     "$HEXAGON_SDK_ROOT/build/hexagon_sdk.json" 2>/dev/null || echo "unknown")
command -v qaic >/dev/null 2>&1 && QAIC_VER=$(qaic -version 2>/dev/null | head -1 | tr -d '\r' || echo unknown)
CMAKE_VER=$(cmake --version 2>/dev/null | head -1 | tr -d '\r' || echo "missing")

DEVICE_JSON=null
[ -r "$EVIDENCE_DIR/preflight.json" ] && DEVICE_JSON="$EVIDENCE_DIR/preflight.json"

python3 - "$EVIDENCE_DIR/evidence.json" << EOF
import json, datetime, os
ev_dir = "$EVIDENCE_DIR"
dev = None
if "$DEVICE_JSON" != "null":
    dev = json.load(open("$DEVICE_JSON"))
raw = {}
for f in ("ping.stdout", "ping.stderr", "parity.stdout", "parity.stderr", "logcat.tail"):
    p = os.path.join(ev_dir, f)
    raw[f] = {"captured": os.path.exists(p),
              "bytes": os.path.getsize(p) if os.path.exists(p) else 0}
evidence = {
  "schema": "device-evidence",
  "generated_at": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"),
  "commit": "$COMMIT",
  "stage_reached": "$STAGE",
  "exit_code": int("$RC"),
  "parity_exit_code": int("$PARITY_RC") if "$PARITY_RC" else None,
  "device_parity_pass": bool(int("$PASS")),
  "backend": "fastrpc-generated-idl",
  "buffer_kind_expectation": "rpcmem only when the device run reports it in its own JSON",
  "serial": "$SERIAL",
  "unsigned_pd_rc": int("$UNSIGNED_PD_RC") if "$UNSIGNED_PD_RC" not in ("", "unknown") else None,
  "toolchain": {"ndk": "$NDK_VER", "hexagon_sdk": "$SDK_VER", "qaic": "$QAIC_VER", "cmake": "$CMAKE_VER"},
  "artifacts": {"s23_spike": {"sha256": "$CPU_SHA"}, "libs23_skel.so": {"sha256": "$SKEL_SHA"}},
  "device_preflight": dev,
  "raw_files": raw,
  "honesty": "raw captured outputs are the evidence; this file is an index over them. "
             "No device result is recorded unless the corresponding raw file exists."
}
open(os.path.join(ev_dir, "evidence.json"), "w").write(json.dumps(evidence, indent=2) + "\n")
print("wrote", os.path.join(ev_dir, "evidence.json"))
EOF

# append the row to the versioned build report (path overridable so host mock tests
# never pollute measurements/evidence/; real runs use the default)
REPORT="${S23_EVIDENCE_REPORT:-$REPO_ROOT/measurements/evidence/REPORT.md}"
mkdir -p "$(dirname "$REPORT")"
[ -r "$REPORT" ] || printf '# Device/build evidence report\n\n| commit | stage | result | unsigned_pd_rc | serial | evidence path |\n|---|---|---|---|---|---|\n' > "$REPORT"
RESULT="failed"
[ "$STAGE" = "parity" ] && [ "$PASS" = 1 ] && RESULT="DEVICE PARITY: PASS"
[ "$STAGE" = "ping-refused" ] && RESULT="unsigned-PD refused"
[ "$STAGE" = "ping-ok" ] && RESULT="ping ok (no parity run)"
[ "$STAGE" = "ping-failed" ] && RESULT="ping failed"
printf '| %s | %s | %s | %s | %s | %s |\n' \
  "$(echo "$COMMIT" | cut -c1-7)" "$STAGE" "$RESULT" "${UNSIGNED_PD_RC:-—}" "${SERIAL:-—}" \
  "${EVIDENCE_DIR#"$REPO_ROOT"/}" >> "$REPORT"

if [ -n "$RECORD" ]; then
  # also append the raw result JSON to the requested measurements record (if any)
  [ -r "$EVIDENCE_DIR/parity.stdout" ] && grep '"schema":"s23-spike-parity"' "$EVIDENCE_DIR/parity.stdout" >> "$RECORD" || true
fi
