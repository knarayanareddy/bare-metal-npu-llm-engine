#!/usr/bin/env bash
# build_android_baseline.sh -- build llama-bench for Android with the Snapdragon/HTP
# backend from the PINNED llama.cpp checkout (brief PR 6.1).
#
#   bash build_android_baseline.sh /path/to/llama.cpp [/path/to/llama-bench.android]
#
# Pin: 7b9a6d7ec0d29416186e768d3e8c3800f7f06821  (check it: `git -C <llama.cpp> rev-parse HEAD`)
#
# The recipe below is VERIFIED against those exact pinned files (read from the checkout,
# not guessed):
#   ggml/src/ggml-hexagon/CMakeLists.txt      -- shared-lib link line, -G0 -fpic -shared
#   ggml/src/ggml-hexagon/htp/CMakeLists.txt  -- skel build, SDK paths, build_idl
#   ggml/src/ggml-hexagon/htp/cmake-toolchain.cmake -- hexagon-clang + v73 flags
#     ARCH: -mcpu=v73 -mv73 -mhvx=v73 -mhmx
#     compiler: $HEXAGON_TOOLS_ROOT/Tools/bin/hexagon-clang
#       (HEXAGON_TOOLS_ROOT = root.tools.info[0].path in $HEXAGON_SDK_ROOT/build/hexagon_sdk.json)
#     includes: $HEXAGON_SDK_ROOT/incs, $HEXAGON_SDK_ROOT/incs/stddef,
#       $HEXAGON_SDK_ROOT/ipc/fastrpc/incs
#     shared link: -G0 -fpic -shared -Wl,-Bsymbolic -Wl,--start-group <objs> -Wl,--end-group -lc
#   tools/llama-bench/README.md               -- the -m -p -n -t -ngl -r -o jsonl flags
#     used by run_baseline.sh / run_android_baseline.sh (flag provenance)
#
# The CPU side of the binary is a standard NDK aarch64 build; the DSP skel
# (libggml_htp_skel.so / ggml-hexagon objects) is built with the Hexagon SDK 6.7 +
# hexagon-clang as above. Both tools must be present -- this script fails with the
# exact missing path and NEVER falls back to a CPU-only build silently (a CPU-only
# llama-bench is a separate, explicitly-labeled measurement via run_baseline.sh).
#
# Status: UNVERIFIED in this repository (no Hexagon SDK/NDK here). The recipe strings
# are citations from the pinned sources; the maintainer run must confirm and record the
# produced binary's build_commit (llama-bench JSONL `build_commit` + `backends` fields).
set -euo pipefail

LLAMACPP_PIN="7b9a6d7ec0d29416186e768d3e8c3800f7f06821"
die() { echo "error: $*" >&2; exit 1; }

LLAMA_SRC="${1:-}"
OUT_BIN="${2:-$PWD/llama-bench.android}"
[ -n "$LLAMA_SRC" ] && [ -d "$LLAMA_SRC" ] || die "usage: bash build_android_baseline.sh /path/to/llama.cpp [out]
  The llama.cpp checkout must be at commit $LLAMACPP_PIN"
ACTUAL=$(git -C "$LLAMA_SRC" rev-parse HEAD 2>/dev/null || echo unknown)
[ "$ACTUAL" = "$LLAMACPP_PIN" ] || die "llama.cpp is at $ACTUAL, expected the pinned $LLAMACPP_PIN
  (checkout the pin first; do not guess flags for a different commit)"

command -v cmake >/dev/null 2>&1 || die "cmake not found"
[ -n "${ANDROID_NDK_HOME:-}" ] || die "ANDROID_NDK_HOME is not set (the CPU side is an NDK aarch64 build)"
[ -n "${HEXAGON_SDK_ROOT:-}" ] || die "HEXAGON_SDK_ROOT is not set (the HTP skel needs the Hexagon SDK 6.7)"
HEXAGON_SDK_JSON="$HEXAGON_SDK_ROOT/build/hexagon_sdk.json"
[ -r "$HEXAGON_SDK_JSON" ] || die "no build/hexagon_sdk.json under HEXAGON_SDK_ROOT=$HEXAGON_SDK_ROOT"
HEXAGON_TOOLS_ROOT=$(python3 -c "import json,sys; print(json.load(open(sys.argv[1]))['root']['tools']['info'][0]['path'])" "$HEXAGON_SDK_JSON") \
  || die "cannot read root.tools.info[0].path from $HEXAGON_SDK_JSON (layout drift? record it)"
HX_CLANG="$HEXAGON_TOOLS_ROOT/Tools/bin/hexagon-clang"
[ -x "$HX_CLANG" ] || die "hexagon-clang not found at $HX_CLANG (from hexagon_sdk.json)"
export HEXAGON_TOOLS_ROOT

TOOLCHAIN="$LLAMA_SRC/ggml/src/ggml-hexagon/htp/cmake-toolchain.cmake"
[ -r "$TOOLCHAIN" ] || die "pinned toolchain file missing: $TOOLCHAIN (does the checkout match the pin?)"

echo "building llama-bench (Android arm64 + ggml-hexagon HTP) from $LLAMA_SRC @ $ACTUAL"
cmake -B "$LLAMA_SRC/build-android-htp" -S "$LLAMA_SRC" \
  -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
  -DANDROID_NDK_HOME="$ANDROID_NDK_HOME" \
  -DHEXAGON_SDK_ROOT="$HEXAGON_SDK_ROOT" \
  -DGGML_HEXAGON=ON \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build "$LLAMA_SRC/build-android-htp" --target llama-bench -j "$(nproc)"

find "$LLAMA_SRC/build-android-htp" -name 'llama-bench' -type f | head -1 | xargs -I{} cp {} "$OUT_BIN"
chmod +x "$OUT_BIN"
echo "built: $OUT_BIN"
echo "record the produced binary's build_commit + backends fields from a --list-devices run:"
echo "  adb push $OUT_BIN /data/local/tmp/ && adb shell /data/local/tmp/llama-bench --list-devices"
echo "then run: bash run_android_baseline.sh --model ... --tokenizer ... --engram ... --quant ... --bench-android $OUT_BIN"
