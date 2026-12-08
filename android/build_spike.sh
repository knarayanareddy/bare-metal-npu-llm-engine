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
[ -n "${HEXAGON_SDK_ROOT:-}" ] || die "HEXAGON_SDK_ROOT is not set. Install the Qualcomm Hexagon SDK 6.7
  https://developer.qualcomm.com/software/hexagon-dsp-sdk  and export HEXAGON_SDK_ROOT=/path/to/sdk
  (libcdsprpc.so + headers are required; the skel needs it too -- see ../hexagon/build_skel.sh)"
command -v cmake >/dev/null 2>&1 || die "cmake not found"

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

cmake -B build -S . \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 \
  -DQAIC_EXECUTABLE="$QAIC"
cmake --build build -j

echo
echo "android build ok:"
echo "  build/s23_spike        (push with deploy_spike.sh)"
echo "  build/libs23_jni.so    (app integration)"
echo "  build/gen/s23_stub.c   (generated; the DSP half is built by ../hexagon/build_skel.sh)"
