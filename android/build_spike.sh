#!/usr/bin/env bash
# Build the s23 spike (CLI probe + JNI lib).
#
#   bash build_spike.sh            # Android ARM64 via the NDK (default)
#   bash build_spike.sh --host     # host local-dispatch build (CI-verifiable)
#
# Missing-dependency errors are exact: this script tells you what is unset and where to get
# it instead of failing mid-build. Device builds are UNVERIFIED until run on hardware.
set -euo pipefail
cd "$(dirname "$0")"

MODE=android
[ "${1:-}" = "--host" ] && MODE=host

die() { echo "error: $*" >&2; exit 1; }

if [ "$MODE" = "host" ]; then
  command -v cmake >/dev/null 2>&1 || die "cmake not found (apt install cmake / brew install cmake)"
  cmake -B build-host -S . -DCMAKE_BUILD_TYPE=Release
  cmake --build build-host --target s23_spike -j
  echo
  echo "host build ok: android/build-host/s23_spike (local dispatch; run:"
  echo "  ./build-host/s23_spike --local --parity )"
  exit 0
fi

# ---- Android device build ----
NDK="${ANDROID_NDK_HOME:-}"
[ -n "$NDK" ] || die "ANDROID_NDK_HOME is not set. Install the Android NDK (r28b recommended)
  https://developer.android.com/ndk/downloads  and export ANDROID_NDK_HOME=/path/to/ndk"
[ -f "$NDK/build/cmake/android.toolchain.cmake" ] || die "no android.toolchain.cmake under \$ANDROID_NDK_HOME=$NDK (is this really an NDK?)"
command -v cmake >/dev/null 2>&1 || die "cmake not found"

# The Hexagon SDK + qaic are required ONLY for the generated-IDL FastRPC mode (the
# default). The local-reference mode is host-style dispatch cross-compiled for
# AArch64 -- it never touches FastRPC and needs no licensed SDK. This lets ordinary
# CI prove "Android built (AArch64)" without pretending device readiness.
S23_FASTRPC_MODE="${S23_FASTRPC_MODE:-generated-idl}"
if [ "$S23_FASTRPC_MODE" = "generated-idl" ]; then
[ -n "${HEXAGON_SDK_ROOT:-}" ] || die "HEXAGON_SDK_ROOT is not set. Install the Qualcomm Hexagon SDK 6.7
  https://developer.qualcomm.com/software/hexagon-dsp-sdk  and export HEXAGON_SDK_ROOT=/path/to/sdk
  (libcdsprpc.so + headers are required; the skel needs it too -- see ../hexagon/build_skel.sh)"

# qaic (the IDL compiler) generates s23.h/s23_stub.c/s23_skel.c -- the device build
# compiles the GENERATED stub and nothing else (see ../hexagon/skel/s23.idl).
QAIC="${QAIC_EXECUTABLE:-}"
if [ -z "$QAIC" ]; then
  for c in "$HEXAGON_SDK_ROOT"/tools/qaic/*/qaic "$HEXAGON_SDK_ROOT"/ipc/fastrpc/tools/qaic/qaic "$HEXAGON_SDK_ROOT"/tools/bin/qaic; do
    [ -x "$c" ] && QAIC="$c" && break
  done
fi
[ -n "$QAIC" ] && [ -x "$QAIC" ] || die "qaic not found (looked in \$QAIC_EXECUTABLE and the SDK tools/ tree).
The device build compiles the QAIC-GENERATED CPU stub from s23.idl; it will not fall
back to a hand-written ABI. Use the SDK's qaic or build it from github.com/qualcomm/QAIC."
QAIC_CMAKE_ARG="-DQAIC_EXECUTABLE=$QAIC"
else
  echo "note: S23_FASTRPC_MODE=local-reference -- building the AArch64 CLI with the in-process"
  echo "      dispatch backend ONLY (no FastRPC). This is NOT device evidence."
  QAIC_CMAKE_ARG=""
fi

echo "cmake configure (mode: $S23_FASTRPC_MODE) ..."
cmake -B build -S . \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
  $QAIC_CMAKE_ARG
JOBS=$(nproc 2>/dev/null || echo 4)
[ "$JOBS" -gt 8 ] && JOBS=8
echo "cmake build -j$JOBS ..."
cmake --build build -j "$JOBS"

echo
echo "android build ok (mode: $S23_FASTRPC_MODE):"
echo "  build/s23_spike        (push with deploy_spike.sh)"
echo "  build/libs23_jni.so    (app integration)"
if [ "$S23_FASTRPC_MODE" = "generated-idl" ]; then
  echo "  build/gen/s23_stub.c   (generated; the DSP half is built by ../hexagon/build_skel.sh)"
fi
