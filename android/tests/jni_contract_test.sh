#!/usr/bin/env bash
# jni_contract_test.sh -- HOST test: the Kotlin JNI contract and the C++ JNIEXPORT
# symbols must agree exactly (PR 5 acceptance: "JNI method names/signatures resolve;
# no UnsatisfiedLinkError"). Also checks:
#   - the Kotlin file lives in the package path that matches its `package` line;
#   - System.loadLibrary("s23_jni") matches the CMake target name;
#   - applicationId/namespace stay com.s23engine.s23 (the JNI symbol prefix);
#   - every `external fun` name maps to Java_com_s23engine_s23_S23Native_<name> in
#     s23_jni.cpp.
# No NDK/SDK needed. The real link + APK install stay device-side (deploy_app.sh).
set -euo pipefail
cd "$(dirname "$0")/.."    # -> android/

KT=app/src/main/java/com/s23engine/s23/S23Native.kt
CPP=app/src/main/cpp/s23_jni.cpp
GRADLE=app/build.gradle.kts
fail=0
note() { echo "  $*"; }

[ -r "$KT" ] || { echo "missing $KT"; exit 1; }
[ -r "$CPP" ] || { echo "missing $CPP"; exit 1; }

# package path discipline
pkg=$(grep -m1 '^package ' "$KT" | awk '{print $2}')
[ "$pkg" = "com.s23engine.s23" ] && note "ok: package $pkg" || { fail=1; note "FAIL: package is $pkg"; }

# loadLibrary name == CMake target
lib=$(grep -m1 'System.loadLibrary' "$KT" | sed 's/.*loadLibrary("\([^"]*\)").*/\1/')
if grep -q "add_library($lib SHARED" CMakeLists.txt; then
  note "ok: System.loadLibrary(\"$lib\") matches the CMake target"
else
  fail=1; note "FAIL: loadLibrary $lib has no CMake target"
fi

# applicationId + namespace pin (the JNI prefix depends on it)
grep -q 'applicationId = "com.s23engine.s23"' "$GRADLE" && grep -q 'namespace = "com.s23engine.s23"' "$GRADLE" \
  && note "ok: applicationId + namespace pinned to com.s23engine.s23" \
  || { fail=1; note "FAIL: applicationId/namespace drifted in $GRADLE"; }

# every external fun resolves to a JNIEXPORT symbol
exts=$(grep -oE 'external fun [a-zA-Z0-9_]+' "$KT" | awk '{print $3}')
[ -n "$exts" ] || { fail=1; note "FAIL: no external fun found in $KT"; }
for name in $exts; do
  sym="Java_com_s23engine_s23_S23Native_$name"
  if grep -q "$sym" "$CPP"; then
    note "ok: $name -> $sym"
  else
    fail=1; note "FAIL: $name has no JNIEXPORT symbol $sym in s23_jni.cpp"
  fi
done

# the four contract methods from the brief must exist
for must in nativeOpen nativeClose nativeGemm nativeGdnStep; do
  echo "$exts" | grep -qx "$must" || { fail=1; note "FAIL: contract method $must missing from S23Native.kt"; }
done

if [ "$fail" != 0 ]; then echo "jni_contract_test: FAILURES"; exit 1; fi
echo "jni_contract_test: all checks passed (real NDK link + APK install remain device-side)"
