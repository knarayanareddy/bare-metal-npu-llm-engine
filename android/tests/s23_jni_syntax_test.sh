#!/usr/bin/env bash
# Host syntax check for the JNI bridge (no NDK available in CI). Proves the include-path
# fix and that the translation unit compiles against a minimal JNI surface. Linking
# against the real NDK + libcdsprpc remains device-unverified (see DEVICE_READINESS.md).
set -euo pipefail
cd "$(dirname "$0")/.."    # -> android/

CC="${CXX:-g++}"
echo "syntax-checking app/src/main/cpp/s23_jni.cpp (stub jni.h)..."
$CC -fsyntax-only -Wall -Wextra -Werror -std=c++17 \
    -I tests/jni_stub -I app/src/main/cpp -I ../hexagon/skel \
    app/src/main/cpp/s23_jni.cpp
echo "ok: s23_jni.cpp compiles (stub JNI); real-NDK link is device-unverified"

echo "syntax-checking app/src/main/cpp/s23_spike.cpp..."
$CC -fsyntax-only -Wall -Wextra -Werror -std=c++17 \
    -I app/src/main/cpp -I ../hexagon/skel \
    app/src/main/cpp/s23_spike.cpp
echo "ok: s23_spike.cpp compiles (local dispatch backend)"

echo "building + running the spike end-to-end in --local mode (fixture -> dispatch -> parity)..."
mkdir -p build-host
cc -O2 -Wall -Wextra -Werror -std=gnu11 -DS23_HOST_TEST \
    -I app/src/main/cpp -I ../hexagon/skel \
    -c ../hexagon/skel/s23_impl.c -o build-host/s23_impl.o || die "s23_impl compile"
cc -O2 -Wall -Wextra -Werror -std=gnu11 -DS23_HOST_TEST \
    -I app/src/main/cpp -I ../hexagon/skel \
    -c ../hexagon/kernels/s23_kernel_select.c -o build-host/s23_kernel_select.o || die "kernel_select compile"
cc -O2 -Wall -Wextra -Werror -std=gnu11 \
    -I app/src/main/cpp \
    -c app/src/main/cpp/rpcmem_buffer.c -o build-host/rpcmem_buffer.o
$CC -O2 -Wall -Wextra -Werror -std=c++17 \
    -I app/src/main/cpp -I ../hexagon/skel \
    -o build-host/s23_spike_local \
    app/src/main/cpp/s23_spike.cpp build-host/s23_impl.o build-host/s23_kernel_select.o build-host/rpcmem_buffer.o -lm
./build-host/s23_spike_local --local --parity
./build-host/s23_spike_local --local --ping 20
./build-host/s23_spike_local --local --gemm 12 128 3
./build-host/s23_spike_local --local --gdn 2 8
echo "ok: LOCAL_REFERENCE spike parity passes (device FastRPC path remains UNVERIFIED)"
