#!/usr/bin/env bash
# device_preflight.sh -- READ-ONLY inventory of a device + toolchain, as JSON.
#
#   bash tools/device_preflight.sh [--out FILE] [--adb PATH] [--serial S] [--artifacts P,P]
#
# Records (nothing on the device is modified -- only getprop/ls/df/dumpsys/getenforce
# and read-permission probes; verified by tools/tests/device_preflight_test.sh):
#   - adb serial/state; ro.product.model, ro.soc.model, ro.build.fingerprint, release;
#   - ABI list; free space on /data; battery level/temperature; SELinux mode;
#   - FastRPC device-node visibility/accessibility AS THE ADB SHELL USER (a supported
#     read-only probe). The unsigned-PD / ordinary-app-UID question is answered ONLY by
#     the s23_probe run in deploy_spike.sh -- shell-uid success does NOT imply app-UID
#     success (see DEVICE_READINESS.md).
#   - NDK / Hexagon SDK / QAIC / CMake versions (from env paths when present);
#   - git commit and dirty state;
#   - SHA-256 of every given deployed artifact (--artifacts comma list).
#
# Output: JSON on stdout (and to --out). Exit 0 on success; nonzero if the device is
# unreachable or a required tool is missing. Repeatability: identical inputs ->
# byte-identical JSON modulo the "generated_at" timestamp.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ADB="${ANDROID_ADB:-adb}"
OUT=""
SERIAL=""
ARTIFACTS=""

die() { echo "device_preflight: error: $*" >&2; exit 1; }

while [ $# -gt 0 ]; do
  case "$1" in
    --out) OUT="$2"; shift 2 ;;
    --adb) ADB="$2"; shift 2 ;;
    --serial) SERIAL="$2"; ANDROID_SERIAL="$2"; export ANDROID_SERIAL; shift 2 ;;
    --artifacts) ARTIFACTS="$2"; shift 2 ;;
    *) die "unknown argument: $1" ;;
  esac
done

command -v "$ADB" >/dev/null 2>&1 || die "adb not found at '$ADB' (install platform-tools; exact path via --adb)"
command -v sha256sum >/dev/null 2>&1 || die "sha256sum not found"
command -v python3 >/dev/null 2>&1 || die "python3 not found"

# adb wrapper that records every call for the read-only assertion in the tests
ADB_CALLS=""
adb_() {
  ADB_CALLS="$ADB_CALLS$(printf 'adb %s\n' "$*")"
  "$ADB" ${ANDROID_SERIAL:+-s "$ANDROID_SERIAL"} "$@"
}

STATE=$(adb_ get-state 2>/dev/null) || die "no device (adb get-state failed)"
[ "$STATE" = "device" ] || die "device state is '$STATE', not 'device'"
SERIAL="${SERIAL:-$(adb_ get-serialno 2>/dev/null | tr -d '\r')}"

prop() { adb_ shell getprop "$1" 2>/dev/null | tr -d '\r'; }

MODEL=$(prop ro.product.model)
SOC=$(prop ro.soc.model)
FINGERPRINT=$(prop ro.build.fingerprint)
RELEASE=$(prop ro.build.version.release)
ABIS=$(prop ro.product.cpu.abilist)
[ -n "$ABIS" ] || ABIS="$(prop ro.product.cpu.abi),$(prop ro.product.cpu.abi2)"

DATA_FREE_KB=$(adb_ shell df -k /data 2>/dev/null | tail -1 | awk '{print $4}' | tr -d '\r')
BATT_LEVEL=$(adb_ shell dumpsys battery 2>/dev/null | awk -F': ' '/level:/{print $2}' | tr -d '\r' | head -1)
BATT_TEMP=$(adb_ shell dumpsys battery 2>/dev/null | awk -F': ' '/temperature:/{print $2}' | tr -d '\r' | head -1)
SELINUX=$(adb_ shell getenforce 2>/dev/null | tr -d '\r')

# FastRPC nodes: visibility + READ permission probe as the shell user (read-only).
FASTRPC_NODES=""
for n in /dev/adsprpc-smd /dev/cdsprpc-smd /dev/fastrpc-cdsp /dev/fastrpc-cdsp-dsp /dev/fastrpc-sdsp; do
  if adb_ shell "ls -l $n" >/dev/null 2>&1; then
    mode=$(adb_ shell "ls -l $n" 2>/dev/null | head -1 | tr -d '\r')
    access="hidden"
    if adb_ shell "[ -r $n ]" >/dev/null 2>&1; then access="shell-readable"; fi
    if adb_ shell "[ -w $n ]" >/dev/null 2>&1; then access="$access+shell-writable"; fi
    FASTRPC_NODES="$FASTRPC_NODES{\"node\":\"$n\",\"ls\":\"$mode\",\"shell_access\":\"$access\"},"
  fi
done
FASTRPC_NODES="[${FASTRPC_NODES%,}]"

# toolchain versions (from env paths; absent = null -- never guessed)
NDK_VER=""; SDK_VER=""; QAIC_VER=""; CMAKE_VER=""
if [ -n "${ANDROID_NDK_HOME:-}" ] && [ -r "$ANDROID_NDK_HOME/source.properties" ]; then
  NDK_VER=$(awk -F= '/Pkg.Revision/{print $2}' "$ANDROID_NDK_HOME/source.properties" | tr -d ' \r')
fi
if [ -n "${HEXAGON_SDK_ROOT:-}" ]; then
  SDK_VER=$(python3 -c "import json,sys; d=json.load(open(sys.argv[1])); print(d.get('version') or d.get('buildid') or 'unknown')" \
    "$HEXAGON_SDK_ROOT/build/hexagon_sdk.json" 2>/dev/null || echo "unknown (hexagon_sdk.json unreadable)")
fi
if [ -n "${QAIC_BIN:-}" ] && [ -x "${QAIC_BIN}" ]; then
  QAIC_VER=$("$QAIC_BIN" -version 2>/dev/null | head -1 | tr -d '\r' || echo "unknown")
elif command -v qaic >/dev/null 2>&1; then
  QAIC_VER=$(qaic -version 2>/dev/null | head -1 | tr -d '\r' || echo "unknown")
fi
CMAKE_VER=$(cmake --version 2>/dev/null | head -1 | tr -d '\r' || echo "missing")

GIT_COMMIT=$(git -C "$REPO_ROOT" rev-parse HEAD 2>/dev/null || echo "unknown")
GIT_DIRTY=false
[ -n "$(git -C "$REPO_ROOT" status --porcelain 2>/dev/null)" ] && GIT_DIRTY=true

ART_JSON=""
if [ -n "$ARTIFACTS" ]; then
  OLDIFS=$IFS; IFS=','
  for a in $ARTIFACTS; do
    [ -r "$a" ] || die "artifact not readable: $a"
    h=$(sha256sum "$a" | awk '{print $1}')
    ART_JSON="$ART_JSON{\"path\":\"$a\",\"sha256\":\"$h\"},"
  done
  IFS=$OLDIFS
fi
ART_JSON="[${ART_JSON%,}]"

python3 - "$OUT" << EOF
import json, sys, datetime
out = {
  "schema": "device-preflight",
  "generated_at": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"),
  "read_only": True,
  "device": {
    "serial": "$SERIAL", "state": "$STATE", "model": "$MODEL", "soc_model": "$SOC",
    "fingerprint": "$FINGERPRINT", "android_release": "$RELEASE", "abis": "$ABIS",
    "data_free_kb": int("$DATA_FREE_KB") if "$DATA_FREE_KB".isdigit() else None,
    "battery_level": int("$BATT_LEVEL") if "$BATT_LEVEL".isdigit() else None,
    "battery_temp_dC": int("$BATT_TEMP") if "$BATT_TEMP".isdigit() else None,
    "selinux": "$SELINUX",
    "fastrpc_nodes": json.loads('''$FASTRPC_NODES'''),
    "fastrpc_probe_note": "shell-uid probe only; ordinary app-UID access is answered only by the s23_probe (deploy_spike.sh) and must NOT be assumed"
  },
  "toolchain": {"ndk": "$NDK_VER", "hexagon_sdk": "$SDK_VER", "qaic": "$QAIC_VER", "cmake": "$CMAKE_VER"},
  "git": {"commit": "$GIT_COMMIT", "dirty": ("$GIT_DIRTY" == "true")},
  "artifacts": json.loads('''$ART_JSON''')
}
text = json.dumps(out, indent=2)
if "$OUT":
    open("$OUT", "w").write(text + "\n")
print(text)
EOF
