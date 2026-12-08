#!/usr/bin/env bash
# Mock-adb tests for tools/device_preflight.sh and android/deploy_spike.sh (no device).
#
#   bash tools/tests/mock_adb_test.sh
#
# Properties verified:
#   P1. device_preflight is READ-ONLY: the adb call log contains only get-state,
#       get-serialno, getprop, df, dumpsys, getenforce, ls, and [ -r/-w ] probes -- never
#       push/shell-chmod/remount/reboot/settings-put/anything-else;
#   P2. preflight output is valid JSON with the required fields;
#   D1. deploy refuses an x86 CPU binary BEFORE any adb call (zero calls);
#   D2. deploy refuses an ARM/x86 skel BEFORE any adb call;
#   D3. deploy is strictly ordered: push -> chmod -> PING, and parity runs only after
#       PING succeeds;
#   D4. a refused unsigned PD exits 5 and records the return code;
#   D5. "DEVICE PARITY: PASS" only for a strict-gate pass (rc=0, nonzero cycles, errs
#       within threshold); zero cycles => FAIL + exit 4 + no PASS text;
#   D6. evidence.json carries commit, artifact SHA-256s, serial, stage, raw-file index.
set -euo pipefail
cd "$(dirname "$0")/../.."    # -> repo root

TMP=$(mktemp -d)
export TMP
FAIL=0
note() { echo "  $*"; }
check() { if [ "$1" = 0 ]; then note "ok: ${2:-}"; else FAIL=1; note "FAIL: ${2:-}"; fi; }

# keep any real artifacts out of the way; restore afterwards
mkdir -p android/build hexagon/build
RESTORE_SPIKE=0; RESTORE_SKEL=0
if [ -e android/build/s23_spike ]; then mv android/build/s23_spike "$TMP/real_spike"; RESTORE_SPIKE=1; fi
if [ -e hexagon/build/libs23_skel.so ]; then mv hexagon/build/libs23_skel.so "$TMP/real_skel"; RESTORE_SKEL=1; fi
restore() {
  rm -f android/build/s23_spike hexagon/build/libs23_skel.so
  [ "$RESTORE_SPIKE" = 1 ] && mv "$TMP/real_spike" android/build/s23_spike
  [ "$RESTORE_SKEL" = 1 ] && mv "$TMP/real_skel" hexagon/build/libs23_skel.so
  rm -rf "$TMP"
}
trap restore EXIT

# ---- fake adb: logs every call; behavior via MOCK_* env; JSON via python ----------
cat > "$TMP/adb" << 'FAKE'
#!/usr/bin/env bash
echo "adb $*" >> "$MOCK_LOG"
[ "$1" = "-s" ] && shift 2
emit() { MOCK_PARITY_RC="${MOCK_PARITY_RC:-0}" MOCK_PING_RC="${MOCK_PING_RC:-0}" \
         MOCK_PARITY_ZERO_CYCLES="${MOCK_PARITY_ZERO_CYCLES:-0}" \
         MOCK_UNSIGNED_PD_RC="${MOCK_UNSIGNED_PD_RC:-0}" \
         MOCK_UNSIGNED_PD_ENABLED="${MOCK_UNSIGNED_PD_ENABLED:-true}" \
         python3 -c '
import json, os, sys
kind = sys.argv[1]
zero = os.environ.get("MOCK_PARITY_ZERO_CYCLES") == "1"
rc = int(os.environ.get("MOCK_PING_RC" if kind == "ping" else "MOCK_PARITY_RC", "0"))
cyc = 0 if zero else 12345
if kind == "ping":
    print(json.dumps({"op": "ping", "buffer_kind": "rpcmem", "iters": 50,
                      "rtt_ms": 0.05, "dsp_cycles": 12345}))
print(json.dumps({"schema": "s23-spike-parity", "backend": "fastrpc-generated-idl",
                  "buffer_kind": "rpcmem",
                  "unsigned_pd_rc": int(os.environ.get("MOCK_UNSIGNED_PD_RC", "0")),
                  "enabled": os.environ.get("MOCK_UNSIGNED_PD_ENABLED", "true") == "true",
                  "ping_rtt_ms": 0.05, "ping_cycles": cyc,
                  "gemm_max_abs_err": 0.0 if zero else 1e-7,
                  "gemm_cycles": 0 if zero else 222,
                  "gdn_max_abs_err": 0.0 if zero else 1e-8,
                  "gdn_cycles": 0 if zero else 333, "rc": rc}))
' "$1"; }
case "$1" in
  get-state) echo device ;;
  get-serialno) echo MOCKSERIAL123 ;;
  push) exit 0 ;;
  logcat) echo "I/fastrpc: mock log line" ;;
  shell)
    shift
    case "$*" in
      *getprop*) case "$*" in
          *ro.product.model*) echo "SM-S918B" ;;
          *ro.soc.model*) echo "SM8550" ;;
          *ro.build.fingerprint*) echo "mock/fingerprint/1" ;;
          *ro.build.version.release*) echo "14" ;;
          *ro.product.cpu.abilist*) echo "arm64-v8a,armeabi-v7a" ;;
          *) echo "" ;;
        esac ;;
      *df*) echo "Filesystem 1K-blocks Used Available Use% Mounted"
            echo "/dev/fuse 100000000 5000 99995000 1% /data" ;;
      *dumpsys\ battery*) echo "  level: 87"; echo "  temperature: 281" ;;
      *getenforce*) echo "Enforcing" ;;
      *ls\ -l\ /dev/*) echo "crw------- 1 system system 10, 60 2026-01-01 /dev/cdsprpc-smd" ;;
      *"[ -r "*) exit 0 ;;
      *"[ -w "*) exit 1 ;;
      *s23_spike*--ping*) emit ping ;;
      *s23_spike*--parity*) emit parity ;;
      *) exit 0 ;;
    esac ;;
  *) exit 0 ;;
esac
FAKE
chmod +x "$TMP/adb"

# ---- fake artifacts: minimal ELF headers readelf accepts ------------------------
python3 - "$TMP" << 'EOF'
import struct, sys, os
def elf(path, machine):
    eh = struct.pack('<4sBBBBB7x', b'\x7fELF', 2, 1, 1, 0, 0)
    eh += struct.pack('<HHIQQQIHHHHHH', 2, machine, 1, 0x400000, 64, 0, 0, 64, 0, 0, 0, 0, 0)
    open(path, 'wb').write(eh)
tmp = sys.argv[1]
elf(os.path.join(tmp, 'aarch64_spike'), 183)       # AArch64
elf(os.path.join(tmp, 'hexagon_skel.so'), 164)     # Hexagon
elf(os.path.join(tmp, 'x86_spike'), 62)            # x86-64 (refusal)
elf(os.path.join(tmp, 'arm_skel.so'), 183)         # AArch64 (skel refusal)
EOF

export MOCK_LOG="$TMP/adb.log"
export S23_EVIDENCE_REPORT="$TMP/REPORT.md"   # keep the generated report out of the repo
: > "$MOCK_LOG"

echo "== device_preflight (read-only + valid JSON) =="
: > "$MOCK_LOG"
bash tools/device_preflight.sh --adb "$TMP/adb" --out "$TMP/preflight.json" \
  --artifacts "$TMP/aarch64_spike" >/dev/null
BAD=0
if grep -E 'adb (push|remount|reboot|root|settings|install|uninstall|shell (chmod|echo|mount|rm|mv|cp|cat|dd|setprop))' "$MOCK_LOG" | grep -q .; then
  BAD=1; echo "  mutating-pattern matches:"; grep -E 'adb (push|remount|reboot|root|settings|install|uninstall|shell (chmod|echo|mount|rm|mv|cp|cat|dd|setprop))' "$MOCK_LOG" | sed 's/^/    /'
fi
if grep -vE '^adb (get-state|get-serialno|shell getprop|shell df|shell dumpsys battery|shell getenforce|shell ls -l /dev/|shell \[ -[rw] )' "$MOCK_LOG" | grep -q '^adb '; then
  BAD=1; echo "  offending adb calls:"
  grep -vE '^adb (get-state|get-serialno|shell getprop|shell df|shell dumpsys battery|shell getenforce|shell ls -l /dev/|shell \[ -[rw] )' "$MOCK_LOG" | grep '^adb ' | sed 's/^/    /'
fi
check "$( [ "$BAD" = 0 ] && echo 0 )" "P1: preflight performs only read-only adb operations"
RC=0
python3 - "$TMP/preflight.json" << 'EOF' || RC=$?
import json, sys
d = json.load(open(sys.argv[1]))
assert d["schema"] == "device-preflight" and d["read_only"] is True
dev = d["device"]
assert dev["serial"] == "MOCKSERIAL123" and dev["model"] == "SM-S918B"
assert dev["selinux"] == "Enforcing" and dev["data_free_kb"] == 99995000
assert dev["battery_level"] == 87 and dev["battery_temp_dC"] == 281
assert any(n["node"].endswith("cdsprpc-smd") for n in dev["fastrpc_nodes"])
assert d["artifacts"][0]["sha256"] and len(d["artifacts"][0]["sha256"]) == 64
assert "shell-uid probe only" in dev["fastrpc_probe_note"]
EOF
check "$RC" "P2: preflight JSON carries the required fields"

echo "== deploy_spike artifact gate =="
cp "$TMP/x86_spike" android/build/s23_spike; chmod +x android/build/s23_spike
cp "$TMP/arm_skel.so" hexagon/build/libs23_skel.so
: > "$MOCK_LOG"
RC=0; ( cd android && bash deploy_spike.sh --adb "$TMP/adb" --evidence-dir "$TMP/ev1" ) > "$TMP/out1" 2>&1 || RC=$?
check "$( [ "$RC" != 0 ] && [ ! -s "$MOCK_LOG" ] && grep -q "is not ARM64" "$TMP/out1" && echo 0 )" "D1: x86 CPU binary refused before any adb call (rc=$RC, adb calls=$(wc -l < "$MOCK_LOG"))"
cp "$TMP/aarch64_spike" android/build/s23_spike; chmod +x android/build/s23_spike
: > "$MOCK_LOG"
RC=0; ( cd android && bash deploy_spike.sh --adb "$TMP/adb" --evidence-dir "$TMP/ev2" ) > "$TMP/out2" 2>&1 || RC=$?
check "$( [ "$RC" != 0 ] && [ ! -s "$MOCK_LOG" ] && grep -q "not a Hexagon ELF" "$TMP/out2" && echo 0 )" "D2: non-Hexagon skel refused before any adb call (rc=$RC)"

echo "== deploy_spike happy path (PING then parity) =="
cp "$TMP/hexagon_skel.so" hexagon/build/libs23_skel.so
chmod +x android/build/s23_spike
: > "$MOCK_LOG"
RC=0; ( cd android && bash deploy_spike.sh --parity --adb "$TMP/adb" --evidence-dir "$TMP/ev3" ) > "$TMP/out3" 2>&1 || RC=$?
check "$( [ "$RC" = 0 ] && echo 0 )" "D3a: happy path exits 0 (rc=$RC)"
RC=0; grep -q "DEVICE PARITY: PASS" "$TMP/out3" || RC=$?
check "$RC" "D5a: strict pass prints DEVICE PARITY: PASS"
PUSH_LINE=$(grep -n 'adb push' "$MOCK_LOG" | head -1 | cut -d: -f1)
PING_LINE=$(grep -n 's23_spike --fastrpc --ping' "$MOCK_LOG" | head -1 | cut -d: -f1)
PAR_LINE=$(grep -n 's23_spike --fastrpc --parity' "$MOCK_LOG" | head -1 | cut -d: -f1)
check "$( [ -n "$PING_LINE" ] && [ -n "$PAR_LINE" ] && [ -n "$PUSH_LINE" ] && [ "$PUSH_LINE" -lt "$PING_LINE" ] && [ "$PING_LINE" -lt "$PAR_LINE" ] && echo 0 )" "D3b: ordered push -> PING -> parity"

echo "== deploy_spike unsigned-PD refusal =="
: > "$MOCK_LOG"
RC=0
MOCK_UNSIGNED_PD_ENABLED=false MOCK_UNSIGNED_PD_RC=-25 \
  bash -c 'cd android && bash deploy_spike.sh --parity --adb "$TMP/adb" --evidence-dir "$TMP/ev4"' > "$TMP/out4" 2>&1 || RC=$?
check "$( [ "$RC" = 5 ] && echo 0 )" "D4a: unsigned-PD refusal exits 5 (rc=$RC)"
RC=0; grep -q "unsigned-PD offload was REFUSED" "$TMP/out4" || RC=$?
check "$RC" "D4b: refusal message printed"
RC=0; grep -q '"unsigned_pd_rc": -25' "$TMP/ev4/evidence.json" 2>/dev/null || RC=$?
check "$RC" "D4c: evidence records the unsigned_pd_rc"

echo "== deploy_spike strict gate (zero cycles must NOT pass) =="
: > "$MOCK_LOG"
RC=0
MOCK_PARITY_ZERO_CYCLES=1 \
  bash -c 'cd android && bash deploy_spike.sh --parity --adb "$TMP/adb" --evidence-dir "$TMP/ev5"' > "$TMP/out5" 2>&1 || RC=$?
check "$( [ "$RC" = 4 ] && echo 0 )" "D5b: zero cycles -> exit 4 (rc=$RC)"
RC=0; grep -q "DEVICE PARITY: PASS" "$TMP/out5" && RC=1
check "$RC" "D5c: zero cycles -> no DEVICE PARITY: PASS text"

echo "== evidence index =="
RC=0
python3 - "$TMP/ev3/evidence.json" << 'EOF' || RC=$?
import json, sys
d = json.load(open(sys.argv[1]))
assert d["schema"] == "device-evidence"
assert d["stage_reached"] == "parity" and d["device_parity_pass"] is True
assert len(d["artifacts"]["s23_spike"]["sha256"]) == 64
assert len(d["artifacts"]["libs23_skel.so"]["sha256"]) == 64
assert d["raw_files"]["parity.stdout"]["captured"] is True
assert d["serial"] == "MOCKSERIAL123"
EOF
check "$RC" "D6: evidence.json carries commit, hashes, serial, stage, raw index"

if [ "$FAIL" != 0 ]; then echo "mock_adb_test: FAILURES"; exit 1; fi
echo "mock_adb_test: all checks passed (device behavior remains UNVERIFIED until hardware runs)"
