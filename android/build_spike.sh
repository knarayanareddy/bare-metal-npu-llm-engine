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

cmake -B build -S . \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28
cmake --build build -j

echo
echo "android build ok:"
echo "  build/s23_spike        (push with deploy_spike.sh)"
echo "  build/libs23_jni.so    (app integration)"
