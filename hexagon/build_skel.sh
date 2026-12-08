#!/usr/bin/env bash
# Build the DSP skel shared object libs23_skel.so for Hexagon v73 (SM8550 cDSP).
#
#   bash build_skel.sh
#
# Contract (see skel/s23.idl): qaic generates s23.h / s23_stub.c / s23_skel.c into gen/;
# the DSP library = GENERATED s23_skel.c (marshalling + __QAIC_SKEL entry + method table)
# + skel/s23_impl.c (our s23_open/s23_close/s23_invoke bodies) + reference kernels.
# The output filename libs23_skel.so matches the generated s23_URI -- do not rename it.
#
# Requires the Qualcomm Hexagon SDK 6.7 (hexagon-clang + qaic + headers). This script:
#   1. requires HEXAGON_SDK_ROOT and a qaic binary (SDK tools, $QAIC_EXECUTABLE, or one
#      built from https://github.com/qualcomm/QAIC);
#   2. generates the IDL outputs (NEVER checked into git);
#   3. compiles the implementation against the GENERATED s23.h
#      (-DS23_USE_GENERATED_HEADER) so the compiler enforces exact signature match;
#   4. targets v73 explicitly (-mcpu=v73 -mv73 -mhvx=v73 -mhmx);
#   5. links with the documented Hexagon PIC shared-object command (see below), passing
#      any SDK-required QuRT/HAP/FastRPC libraries via SKEL_EXTRA_LIBS;
#   6. produces the UNSIGNED-PD shared object (loading it requires the unsigned-PD
#      request performed by android/deploy_spike.sh / s23_spike --fastrpc).
#
# There is NO silent fallback: a missing toolchain piece, library, or flag fails the
# build with an exact message. A successful fallback without required libraries would
# not be evidence of a loadable skel.
#
# Toolchain/link provenance: the documented Hexagon compiler/linker command used by
# llama.cpp's ggml-hexagon skel build with this SDK generation (docs/backend/snapdragon,
# ggml/src/ggml-hexagon/htp/cmake-toolchain.cmake: ARCH_FLAGS=-mcpu=v73 -mv73 -mhvx=v73
# -mhmx; PIC shared: -G0 -fpic -shared -Wl,-Bsymbolic ... -lc; includes $SDK/incs,
# $SDK/incs/stddef, $SDK/ipc/fastrpc/incs).
#
# UNVERIFIED: nothing in this repo has been built with the real SDK yet -- the first
# successful run of this script + deploy_spike.sh --parity on hardware is the FastRPC
# bring-up evidence (see ../DEVICE_READINESS.md).
set -euo pipefail
cd "$(dirname "$0")"

die() { echo "error: $*" >&2; exit 1; }

SDK="${HEXAGON_SDK_ROOT:-}"
[ -n "$SDK" ] || die "HEXAGON_SDK_ROOT is not set. Install the Qualcomm Hexagon SDK 6.7
  https://developer.qualcomm.com/software/hexagon-dsp-sdk
  export HEXAGON_SDK_ROOT=/path/to/sdk"
[ -d "$SDK/incs" ] || die "HEXAGON_SDK_ROOT=$SDK does not look like a Hexagon SDK (no incs/ dir)"

# ---- hexagon-clang: $HEXAGON_TOOLS_ROOT, hexagon_sdk.json, or bundled tools/ ----
CLANG=""
if [ -n "${HEXAGON_TOOLS_ROOT:-}" ]; then
  [ -x "$HEXAGON_TOOLS_ROOT/Tools/bin/hexagon-clang" ] && CLANG="$HEXAGON_TOOLS_ROOT/Tools/bin/hexagon-clang"
fi
if [ -z "$CLANG" ] && [ -f "$SDK/hexagon_sdk.json" ]; then
  tp=$(python3 -c "import json;print(json.load(open('$SDK/hexagon_sdk.json'))['root']['tools']['info'][0]['path'])" 2>/dev/null || true)
  [ -n "$tp" ] && [ -x "$SDK/$tp/Tools/bin/hexagon-clang" ] && CLANG="$SDK/$tp/Tools/bin/hexagon-clang"
fi
if [ -z "$CLANG" ]; then
  CLANG=$(find "$SDK/tools" -name hexagon-clang -type f 2>/dev/null | head -1)
fi
[ -n "$CLANG" ] && [ -x "$CLANG" ] || die "hexagon-clang not found. Looked in:
  \$HEXAGON_TOOLS_ROOT/Tools/bin/hexagon-clang (HEXAGON_TOOLS_ROOT=$HEXAGON_TOOLS_ROOT)
  \$HEXAGON_SDK_ROOT/<tools path from hexagon_sdk.json>
  \$HEXAGON_SDK_ROOT/tools/**
Install the Hexagon Tools that ship with the SDK, or export HEXAGON_TOOLS_ROOT."

# ---- qaic (IDL compiler): SDK tools, \$QAIC_EXECUTABLE, or PATH ----
QAIC="${QAIC_EXECUTABLE:-}"
if [ -z "$QAIC" ]; then
  for c in "$SDK"/tools/qaic/*/qaic "$SDK"/ipc/fastrpc/tools/qaic/qaic "$SDK"/tools/bin/qaic; do
    [ -x "$c" ] && QAIC="$c" && break
  done
fi
[ -z "$QAIC" ] && command -v qaic >/dev/null 2>&1 && QAIC=$(command -v qaic)
[ -n "$QAIC" ] && [ -x "$QAIC" ] || die "qaic (the IDL compiler) not found. Looked in:
  \$QAIC_EXECUTABLE, the SDK tools/ tree, and PATH.
Use the SDK's qaic, or build it from https://github.com/qualcomm/QAIC (Haskell: cabal build).
Without qaic there is no generated ABI and this script will not improvise one."

# ---- IDL include dir (AEEStdDef.idl + remote.idl) ----
IDLINC=""
for d in "$SDK/incs" "$SDK/ipc/fastrpc/incs" "$SDK/ipc/fastrpc/idl"; do
  [ -f "$d/AEEStdDef.idl" ] && [ -f "$d/remote.idl" ] && IDLINC="$d" && break
done
[ -n "$IDLINC" ] || die "AEEStdDef.idl / remote.idl not found under \$HEXAGON_SDK_ROOT (checked incs/, ipc/fastrpc/incs/, ipc/fastrpc/idl/)."

# ---- C include dirs for the generated code + implementation ----
INCFLAGS=(-I gen -I skel -I kernels -I "$SDK/incs" -I "$SDK/incs/stddef")
for d in "$SDK/ipc/fastrpc/incs" "$SDK/ipc/fastrpc/inc"; do
  [ -f "$d/AEEStdDef.h" ] && INCFLAGS+=(-I "$d") && break
done

mkdir -p build gen

echo "generating FastRPC glue from skel/s23.idl with $QAIC ..."
"$QAIC" -mdll -I "$IDLINC" -o gen skel/s23.idl || die "qaic failed on skel/s23.idl"
for f in gen/s23.h gen/s23_stub.c gen/s23_skel.c; do
  [ -s "$f" ] || die "qaic did not produce $f (unexpected generator output layout)"
done
echo "  generated: gen/s23.h gen/s23_stub.c gen/s23_skel.c (never committed)"

echo "compiling skel for v73 (unsigned PD) with $CLANG"
ARCHFLAGS="-mcpu=v73 -mv73 -mhvx=v73 -mhmx"
# documented Hexagon PIC shared-object flags (see provenance note above). SKEL_EXTRA_LIBS
# carries SDK-required QuRT/HAP/FastRPC libraries for the installed SDK version, e.g.
#   SKEL_EXTRA_LIBS="-L $SDK/libs/v73/unsigned_PIC -l<your-SDK-skel-libs>"
LINKLIBS=(-lc)
[ -n "${SKEL_EXTRA_LIBS:-}" ] && read -r -a LINKLIBS <<< "$SKEL_EXTRA_LIBS -lc"

# the implementation compiles against the GENERATED header: exact signature match is
# enforced by the compiler (acceptance criterion for this phase)
"$CLANG" $ARCHFLAGS -O2 -G0 -fpic -fdata-sections -DS23_HAVE_QAIC -DS23_USE_GENERATED_HEADER \
  "${INCFLAGS[@]}" -c gen/s23_skel.c -o build/s23_skel_gen.o \
  || die "compile failed: generated s23_skel.c"
"$CLANG" $ARCHFLAGS -O2 -G0 -fpic -fdata-sections -DS23_HAVE_QAIC -DS23_USE_GENERATED_HEADER \
  "${INCFLAGS[@]}" -c skel/s23_impl.c -o build/s23_impl.o \
  || die "compile failed: skel/s23_impl.c against the generated s23.h (signature mismatch?)"
"$CLANG" $ARCHFLAGS -O2 -G0 -fpic -fdata-sections -DS23_HAVE_QAIC -DS23_USE_GENERATED_HEADER \
  "${INCFLAGS[@]}" -c kernels/s23_kernel_select.c -o build/s23_kernel_select.o \
  || die "compile failed: kernels/s23_kernel_select.c"

"$CLANG" $ARCHFLAGS -G0 -fpic -shared -Wl,-Bsymbolic \
  -o build/libs23_skel.so build/s23_skel_gen.o build/s23_impl.o build/s23_kernel_select.o \
  -Wl,--start-group "${LINKLIBS[@]}" -Wl,--end-group \
  || die "skel link failed. If your SDK layout requires explicit QuRT/HAP/FastRPC libraries,
pass them explicitly (no silent fallback is attempted):
  SKEL_EXTRA_LIBS=\"-L \\$HEXAGON_SDK_ROOT/libs/v73/unsigned_PIC -l<libs from your SDK skel example>\" bash build_skel.sh"

echo
echo "built hexagon/build/libs23_skel.so (v73, unsigned PD -- loading it requires the"
echo "unsigned-PD request that deploy_spike.sh/s23_spike --fastrpc performs and records)"
echo "next: bash ../android/build_spike.sh && bash ../android/deploy_spike.sh --parity"
