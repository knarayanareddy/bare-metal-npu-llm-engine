#!/usr/bin/env bash
# deploy_app.sh -- build, verify, install and exercise the S23 spike APK with evidence.
#
#   bash deploy_app.sh                 # build + install + launch + selftest + evidence
#   bash deploy_app.sh --adb PATH      # adb override (host mock tests)
#   bash deploy_app.sh --evidence-dir DIR
#
# Stages (any failure exits nonzero):
#   1. gradle build (assembleDebug) -- needs ANDROID_HOME + the NDK + the Hexagon SDK
#      for the FastRPC backend (exact error messages come from gradle/build_spike.sh);
#   2. APK gate: must contain only arm64-v8a native libs, including libs23_jni.so and
#      libcdsprpc.so (an x86 lib or a missing FastRPC runtime is refused here);
#   3. adb install -r + launch with the selftest extra;
#   4. capture logcat (S23App tag) + the app's raw JSON lines;
#   5. write evidence JSON (commit, APK SHA-256, backend state result, raw files) via
#      tools/record_device_evidence.sh.
#
# App-UID honesty: the app runs under the ORDINARY application UID. If the FastRPC
# open is refused there (while adb shell could do it), that RESULT is recorded and the
# supported paths (QNN/llama.cpp Snapdragon backend, or a test device) are pointed at.
# No root / remount / SELinux workaround is ever attempted.
set -euo pipefail
cd "$(dirname "$0")"

ADB=adb
EVIDENCE_DIR=""
while [ $# -gt 0 ]; do
  case "$1" in
    --adb) ADB="$2"; shift 2 ;;
    --evidence-dir) EVIDENCE_DIR="$2"; shift 2 ;;
    *) echo "error: unknown argument: $1" >&2; exit 1 ;;
  esac
done

die() { echo "error: $*" >&2; exit 1; }
stage() { echo ">>> $*"; }

command -v "$ADB" >/dev/null 2>&1 || die "adb not found ('$ADB')"
APK=app/build/outputs/apk/debug/app-debug.apk
COMMIT=$(git rev-parse HEAD 2>/dev/null || echo unknown)
[ -n "$EVIDENCE_DIR" ] || EVIDENCE_DIR="../measurements/evidence/$(date -u +%Y%m%dT%H%M%SZ)-app-$(echo "$COMMIT" | cut -c1-7)"
mkdir -p "$EVIDENCE_DIR"

# ---- 1. build -----------------------------------------------------------------
stage "gradle build (assembleDebug)"
[ -x ./gradlew ] || die "gradlew not found in android/ (the Gradle wrapper is generated with
  'gradle wrapper --gradle-version 8.11.1' on a workstation, or install Gradle 8.11+ and run
  'gradle wrapper'; binaries are not committed)"
out=$(./gradlew assembleDebug 2>&1) || { printf '%s\n' "$out" | tail -25 >&2; exit 2; }
[ -r "$APK" ] || die "APK not produced at $APK"

# ---- 2. APK gate ---------------------------------------------------------------
stage "APK gate (arm64-v8a only; libs23_jni.so + libcdsprpc.so present)"
LIST=$(unzip -l "$APK")
echo "$LIST" | grep -q 'lib/arm64-v8a/libs23_jni.so' || die "APK is missing lib/arm64-v8a/libs23_jni.so"
echo "$LIST" | grep -q 'lib/arm64-v8a/libcdsprpc.so' || die "APK is missing lib/arm64-v8a/libcdsprpc.so
  (the FastRPC runtime must be packaged; set HEXAGON_SDK_ROOT so the stageCdsprpc task can
  copy it from the SDK -- an app UID cannot use /vendor libraries)"
if echo "$LIST" | grep -qE 'lib/(x86|x86_64|armeabi-v7a)/'; then
  die "APK contains non-arm64 native libs; the first spike is arm64-v8a only"
fi
APK_SHA=$(sha256sum "$APK" | awk '{print $1}')

# ---- 3. install + launch -------------------------------------------------------
stage "install + launch (selftest)"
[ "$("$ADB" get-state 2>/dev/null || echo none)" = "device" ] || die "no authorized adb device"
SERIAL=$("$ADB" get-serialno 2>/dev/null | tr -d '\r')
"$ADB" install -r "$APK" >/dev/null || die "adb install failed"
"$ADB" logcat -c || true
"$ADB" shell am start -n com.s23engine.s23/.MainActivity -e selftest 1 >/dev/null

# ---- 4. capture ----------------------------------------------------------------
stage "capture logcat (S23App) + evidence"
sleep 6   # the selftest is a few probe calls; give it time before the snapshot
"$ADB" logcat -d -s S23App:I > "$EVIDENCE_DIR/app_logcat.txt" 2>/dev/null || true
grep '"op"' "$EVIDENCE_DIR/app_logcat.txt" > "$EVIDENCE_DIR/app_results.jsonl" || true

BACKEND_RESULT=unknown
grep -q 'FASTCRPC_READY\|FASTRPC_READY' "$EVIDENCE_DIR/app_logcat.txt" && BACKEND_RESULT=FASTRPC_READY
grep -q 'selftest: open FAILED' "$EVIDENCE_DIR/app_logcat.txt" && BACKEND_RESULT=FASTRPC_UNAVAILABLE_APP_UID
grep -q 'local-reference' "$EVIDENCE_DIR/app_logcat.txt" && [ "$BACKEND_RESULT" = unknown ] && BACKEND_RESULT=LOCAL_REFERENCE

# ---- 5. evidence ---------------------------------------------------------------
bash ../tools/record_device_evidence.sh --evidence-dir "$EVIDENCE_DIR" \
  --commit "$COMMIT" --stage "app-$BACKEND_RESULT" --rc 0 --pass 0 \
  --cpu-sha "$APK_SHA" --skel-sha "apk-internal" --serial "$SERIAL" --unsigned-pd-rc unknown

echo
case "$BACKEND_RESULT" in
  FASTRPC_READY)
    echo "APP-UID FASTRPC: READY (evidence: $EVIDENCE_DIR; raw logcat archived)" ;;
  FASTRPC_UNAVAILABLE_APP_UID)
    echo "APP-UID FASTRPC: UNAVAILABLE -- this is the RESULT for the stock policy."
    echo "Record it. Supported paths: the QNN/llama.cpp Snapdragon backend, or a test"
    echo "device. Do NOT root/remount the phone (DEVICE_READINESS.md, unsigned PD)." ;;
  LOCAL_REFERENCE)
    echo "APP ran the LOCAL_REFERENCE backend (build without the FastRPC SDK) -- not device evidence." ;;
  *)
    echo "APP-UID result: UNKNOWN -- see $EVIDENCE_DIR/app_logcat.txt" ;;
esac
echo "evidence written to $EVIDENCE_DIR/"
