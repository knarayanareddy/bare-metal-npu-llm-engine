#!/usr/bin/env python3
"""Regenerate src/data/prototype.ts from prototype/results/*.jsonl + determinism.txt.

The chart data embedded in the web report is generated, never hand-edited:
    python3 tools/gen_web_data.py            # rewrite src/data/prototype.ts

Throughput numbers are host-dependent and illustrative only; the regression tests
assert the host-independent mechanism fields (hashes, hit fractions, bytes read).
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RESULTS = ROOT / "prototype" / "results"
OUT = ROOT / "src" / "data" / "prototype.ts"

CACHE_FIELDS = [
    "cache_mb", "slots", "spec", "prefill_tps", "decode_tps", "decode_hit_rate",
    "decode_ready_frac", "decode_inflight_frac", "decode_demand_frac",
    "decode_expert_mb_per_tok", "spec_issued", "spec_used", "spec_wasted",
    "stall_expert_s", "stall_engram_s", "peak_rss_mb", "weights_on_flash_mb",
]
CHUNK_FIELDS = ["chunk", "prefill_tps", "expert_mb_read", "weights_on_flash_mb", "cache_mb"]


def load_jsonl(path: Path):
    rows = []
    for line in path.read_text().splitlines():
        line = line.strip()
        if line:
            rows.append(json.loads(line))
    return rows


def pick(row: dict, fields):
    out = {}
    for f in fields:
        if f in row:
            out[f] = row[f]
    # the chunk sweep reports the chunk size via the CLI, not JSON: infer from the run args order
    return out


def main() -> int:
    sweep_cache = [pick(r, CACHE_FIELDS) for r in load_jsonl(RESULTS / "sweep_cache.jsonl")]
    chunk_rows = load_jsonl(RESULTS / "sweep_chunk.jsonl")
    # sweep_chunk.jsonl rows don't carry `chunk`; run_demo.sh runs chunks 1 4 16 64 128 in order.
    chunks = [1, 4, 16, 64, 128]
    if len(chunk_rows) != len(chunks):
        print(f"warning: sweep_chunk.jsonl has {len(chunk_rows)} rows, expected {len(chunks)}", file=sys.stderr)
    sweep_chunk = []
    for i, r in enumerate(chunk_rows):
        row = pick(r, CHUNK_FIELDS)
        row["chunk"] = chunks[i] if i < len(chunks) else -1
        sweep_chunk.append(row)

    det = []
    for line in (RESULTS / "determinism.txt").read_text().splitlines():
        m = re.match(r"^(\S.*?)\s+([0-9a-f]{16})\s*$", line)
        if m:
            det.append({"cfg": m.group(1).strip(), "hash": m.group(2)})

    header = (
        "// GENERATED FILE — do not edit. Run `python3 tools/gen_web_data.py` after\n"
        "// `bash prototype/run_demo.sh`. Throughput numbers are host-dependent (this run:\n"
        "// see git history); hashes and mechanism fields are host-independent and\n"
        "// regression-tested in prototype/tests/regression.sh.\n"
    )
    def dump(name, obj):
        return f"export const {name} = {json.dumps(obj, separators=(', ', ': '))}\n"

    OUT.write_text(header + dump("sweepCache", sweep_cache) + dump("sweepChunk", sweep_chunk) + dump("determinism", det))
    print(f"wrote {OUT.relative_to(ROOT)} ({len(sweep_cache)} cache rows, {len(sweep_chunk)} chunk rows, {len(det)} determinism rows)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
