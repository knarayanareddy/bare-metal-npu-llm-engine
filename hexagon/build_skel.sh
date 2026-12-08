#!/usr/bin/env bash
# Build the DSP skel (s23_skel.so) for Hexagon v73 (SM8550 cDSP).
#
#   bash build_skel.sh
#
# Requires the Qualcomm Hexagon SDK 6.7 (clang + qaic-idl + DSP runtime libs). This script
# discovers the toolchain inside $HEXAGON_SDK_ROOT and fails with an exact message when a
# piece is missing. UNVERIFIED: nothing in this repo has been built with the real SDK yet --
# the first successful run of this script + deploy_spike.sh --parity on hardware is the
# FastRPC bring-up evidence (see ../DEVICE_READINESS.md).
set -euo pipefail
cd "$(dirname "$0")"

die() { echo "error: $*" >&2; exit 1; }

SDK="${HEXAGON_SDK_ROOT:-}"
[ -n "$SDK" ] || die "HEXAGON_SDK_ROOT is not set. Install the Qualcomm Hexagon SDK 6.7
  https://developer.qualcomm.com/software/hexagon-dsp-sdk
  export HEXAGON_SDK_ROOT=/path/to/sdk"
[ -d "$SDK/tools" ] || die "HEXAGON_SDK_ROOT=$SDK does not look like a Hexagon SDK (no tools/ dir)"

# discover hexagon-clang anywhere under tools/HEXAGON_Tools/*
CLANG=$(find "$SDK/tools" -name hexagon-clang -type f 2>/dev/null | head -1)
[ -n "$CLANG" ] || die "hexagon-clang not found under $SDK/tools (HEXAGON_Tools missing?)"

QAIC=""
for c in "$SDK"/tools/qaic/*/qaic "$SDK"/ipc/fastrpc/tools/qaic/qaic "$SDK"/tools/bin/qaic; do
  [ -x "$c" ] && QAIC="$c" && break
done

mkdir -p build gen

# ---- optional: IDL-generated glue (s23.idl). The skel entry body lives in s23_skel.c;
# generated glue forwards its buffer to __QAIC_SKEL(s23_invoke).
if [ -n "$QAIC" ]; then
  echo "generating FastRPC glue from skel/s23.idl ..."
  "$QAIC" -mdll -I "$SDK/incs" -o gen skel/s23.idl || die "qaic-idl failed on skel/s23.idl"
  GEN_SKEL=gen/s23_skel.c
else
  echo "warning: qaic not found -- building WITHOUT IDL glue (s23_skel.c exports s23_invoke;"
  echo "         wire the method table manually or install the full SDK). Continuing."
  GEN_SKEL=""
fi

echo "compiling skel for v73 (unsigned PD) with $CLANG"
CFLAGS="-O2 -mv73 -fPIC -shared -DS23_HAVE_QAIC -I skel -I kernels -I $SDK/incs"
[ -n "$GEN_SKEL" ] && CFLAGS="$CFLAGS -I gen"

"$CLANG" $CFLAGS -o build/s23_skel.so skel/s23_skel.c ${GEN_SKEL:+"$GEN_SKEL"} \
  -L "$SDK"/libs/v73/unsigned_PIC 2>/dev/null \
  || "$CLANG" $CFLAGS -o build/s23_skel.so skel/s23_skel.c ${GEN_SKEL:+"$GEN_SKEL"} \
  || die "skel link failed (adjust SDK lib paths in this script to match your SDK layout)"

echo
echo "built hexagon/build/s23_skel.so (v73, unsigned PD)"
echo "next: bash ../android/build_spike.sh && bash ../android/deploy_spike.sh --parity"
