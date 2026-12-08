#!/usr/bin/env bash
# Source-level regression: the hand-written FastRPC ABI must never come back.
#
# The wire ABI is generated from hexagon/skel/s23.idl by qaic (s23.h / s23_stub.c /
# s23_skel.c). Production CPU-side code must use the generated wrappers only. This test
# FAILS if any of the banned hand-rolled patterns reappear in CPU/DSP source:
#   - remote_handle64_invoke (manual method dispatch)
#   - remote_arg args[ (manual argument marshalling)
#   - scalar packing constants like 0x00010001
#   - the manual URI form "file://<so>:/<symbol>" (e.g. ":/s23_invoke") or the old
#     s23_skel.so filename (the generated URI names libs23_skel.so)
#   - manual __QAIC_SKEL(...) definitions (the generated skel owns that entry point)
#   - manual remote_handle64_open / remote_handle64_close calls (generated s23_open/close)
#
# Scope: production CPU code (android/app/src/main/cpp) and the DSP implementation
# (hexagon/skel) EXCLUDING s23_idl_api.h, which deliberately names the generated contract.
set -euo pipefail
cd "$(dirname "$0")/../.."    # -> repo root

FILES=$(git ls-files 'android/app/src/main/cpp/*' 'hexagon/skel/*.c' 'hexagon/skel/*.h' | grep -v 's23_idl_api\.h' || true)
[ -n "$FILES" ] || { echo "error: no production sources matched"; exit 1; }

fail=0
check() {  # check <regex> <label>  (comment lines are exempt: docs may name the patterns)
  local re="$1" label="$2" hits
  hits=$(grep -nE "$re" $FILES 2>/dev/null | grep -vE '^[^:]+:[0-9]+:[[:space:]]*(//|\*|/\*)' || true)
  if [ -n "$hits" ]; then
    echo "FAIL: $label reappeared in production code:"
    echo "$hits"
    fail=1
  fi
}

check 'remote_handle64_invoke'      'manual FastRPC method dispatch'
check 'remote_arg[[:space:]]+args'  'manual remote_arg marshalling'
check '0x00010001'                  'manual scalar packing constant'
check ':/s23_invoke|file://s23_skel\.so' 'hand-written URI / old skel filename (use s23_URI)'
check '__QAIC_SKEL[[:space:]]*\('   'manual __QAIC_SKEL implementation (generated skel owns it)'
check 'remote_handle64_open|remote_handle64_close' 'manual open/close (use generated s23_open/s23_close)'

# the IDL must be the inrout + remote_handle64 form (QAIC's supported syntax)
grep -q 'interface s23 : remote_handle64' hexagon/skel/s23.idl || { echo "FAIL: s23.idl lost the remote_handle64 interface"; fail=1; }
grep -q 'inrout sequence<octet>' hexagon/skel/s23.idl || { echo "FAIL: s23.idl lost the inrout sequence<octet> form"; fail=1; }

[ "$fail" = 0 ] && echo "no_manual_abi_test: clean (generated-ABI-only policy holds)"
exit "$fail"
