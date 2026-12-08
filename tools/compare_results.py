#!/usr/bin/env python3
"""Compare two prototype results directories on DETERMINISTIC fields only.

Used by reproduce.sh to verify that a fresh scratch run matches the tracked snapshots
without touching them. Throughput (tok/s), stall seconds, peak RSS and the ready/in-flight
split are timing- or host-dependent and are deliberately not compared; see
prototype/tests/regression.sh for what "deterministic" means here.

    python3 tools/compare_results.py prototype/results-scratch prototype/results
"""
import json
import sys
from pathlib import Path

# exact-match fields (host-independent, deterministic given the canonical build)
EXACT = [
    "cache_mb", "slots", "spec", "skew", "flash_mbps", "lat_us", "direct_io",
    "decode_expert_mb_per_tok", "expert_mb_read",
    "engram_mb_read", "engram_reads", "spec_issued", "resident_mb",
    "weights_on_flash_mb", "token_hash",
]
# tolerant fields (speculative prefetch makes eviction order timing-sensitive on spec rows)
TOL = {"decode_hit_rate": 0.02, "decode_demand_frac": 0.02, "decode_expert_mb_per_tok": 0.2}
# fields that are only allowed to drift on rows with spec=1
SPEC_TOL_FIELDS = {"decode_hit_rate", "decode_demand_frac", "decode_expert_mb_per_tok"}


def fail(msg):
    print(f"MISMATCH: {msg}", file=sys.stderr)
    return 1


def cmp_row(a, b, label):
    rc = 0
    for f in EXACT:
        if f not in a and f not in b:
            continue
        if f in SPEC_TOL_FIELDS:
            continue
        if a.get(f) != b.get(f):
            rc |= fail(f"{label}: {f}: scratch={a.get(f)!r} tracked={b.get(f)!r}")
    spec = a.get("spec", b.get("spec", 0))
    for f, tol in TOL.items():
        if f not in a and f not in b:
            continue
        if spec and f in SPEC_TOL_FIELDS:
            if abs(float(a.get(f, 0)) - float(b.get(f, 0))) > tol:
                rc |= fail(f"{label}: {f}: scratch={a.get(f)!r} tracked={b.get(f)!r} (tol {tol})")
        elif a.get(f) != b.get(f):
            rc |= fail(f"{label}: {f}: scratch={a.get(f)!r} tracked={b.get(f)!r}")
    return rc


def main(argv):
    if len(argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    scratch, tracked = Path(argv[1]), Path(argv[2])
    rc = 0

    sd, td = (scratch / "determinism.txt").read_text(), (tracked / "determinism.txt").read_text()
    if sd != td:
        rc |= fail(f"determinism.txt differs:\n--- scratch ---\n{sd}\n--- tracked ---\n{td}")

    for name in ("sweep_cache.jsonl", "sweep_chunk.jsonl"):
        srows = [json.loads(l) for l in (scratch / name).read_text().splitlines() if l.strip()]
        trows = [json.loads(l) for l in (tracked / name).read_text().splitlines() if l.strip()]
        if len(srows) != len(trows):
            rc |= fail(f"{name}: row count scratch={len(srows)} tracked={len(trows)}")
            continue
        for i, (a, b) in enumerate(zip(srows, trows)):
            rc |= cmp_row(a, b, f"{name}[{i}]")

    if rc == 0:
        print(f"compare ok: {scratch} matches {tracked} on deterministic fields")
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv))
