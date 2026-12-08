#!/usr/bin/env python3
"""strict_parity_gate.py -- the ONLY gate that may produce "DEVICE PARITY: PASS".

Reads the device process's captured stdout (a file of JSON lines). Passes ONLY when:
  - a s23-spike-parity record exists and parses as JSON;
  - rc == 0;
  - ping/gemm/gdn cycle counts are all present and NONZERO (a zeroed cycle count is a
    suspicious response and never evidence);
  - gemm_max_abs_err <= 1e-5 and gdn_max_abs_err <= 1e-5 (float32 parity threshold);
  - ping_rtt_ms > 0.
Exit 0 = pass, 1 = fail, 2 = usage/no input. Prints the reason on failure.
"""
import json
import sys


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: strict_parity_gate.py <captured-stdout-file>", file=sys.stderr)
        return 2
    try:
        lines = open(sys.argv[1]).read().splitlines()
    except OSError as e:
        print(f"gate: cannot read {sys.argv[1]}: {e}", file=sys.stderr)
        return 1
    rec = None
    for line in lines:
        line = line.strip()
        if line.startswith("{") and '"s23-spike-parity"' in line:
            try:
                rec = json.loads(line)
            except json.JSONDecodeError as e:
                print(f"gate: parity record is not valid JSON: {e}", file=sys.stderr)
                return 1
    if rec is None:
        print("gate: no s23-spike-parity record in the captured output", file=sys.stderr)
        return 1
    if rec.get("rc") != 0:
        print(f"gate: rc = {rec.get('rc')} (must be 0)", file=sys.stderr)
        return 1
    for key in ("ping_cycles", "gemm_cycles", "gdn_cycles"):
        v = rec.get(key)
        if not isinstance(v, int) or v <= 0:
            print(f"gate: {key} = {v!r} (must be a nonzero integer)", file=sys.stderr)
            return 1
    if not isinstance(rec.get("ping_rtt_ms"), (int, float)) or rec["ping_rtt_ms"] <= 0:
        print(f"gate: ping_rtt_ms = {rec.get('ping_rtt_ms')!r} (must be > 0)", file=sys.stderr)
        return 1
    for key in ("gemm_max_abs_err", "gdn_max_abs_err"):
        v = rec.get(key)
        if not isinstance(v, (int, float)) or v != v or v > 1e-5:
            print(f"gate: {key} = {v!r} (must be <= 1e-5)", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
