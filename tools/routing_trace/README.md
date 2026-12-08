# routing_trace — P1 decisive-unknown #2: expert-routing locality

The biggest single lever on decode tok/s is the expert-cache hit rate. The web calculator's
`zipf` and `cacheEfficiency` sliders are the two knobs that describe it — and right now they
are guesses. This tool turns a **real routing trace** from the checkpoint into measured values.

## Pipeline

```bash
# 1. record (GPU box, real checkpoint; remote code is OFF unless you pass --trust-remote-code)
pip install -r requirements-optional.txt
python3 record_routing.py --model Qwen/Qwen4-35B-A3B --revision <pinned-rev> \
    --prompts prompts.txt --out trace.jsonl

# 2. analyze (pure stdlib, runs anywhere / in CI)
python3 extract_routing.py trace.jsonl --out routing_curve.json
```

`record_routing.py` verifies the checkpoint is a Qwen4 architecture (override:
`--allow-any-architecture`), requires exactly 40 router modules (override:
`--expected-layers`), never traces MTP/vision gates, labels every traced token
`prefill` or `decode` (caps: `--max-prefill-tokens`, `--max-decode-tokens`), and writes a
metadata row with the model id/revision and the true expert count (so experts that never
appear are still counted). The recording run itself is UNVERIFIED until it has been
executed on a GPU box with the real checkpoint.

## Output

```json
{
  "tokens": 2000, "layers": 40, "experts": 256, "topk": 8.0,
  "fit": {
    "zipf_s": 0.83,                       <- calculator "Expert routing skew"
    "cache_frac_reported": 0.177,
    "oracle_hit_at_cache": 0.61,          <- ideal frequency-aware cache (upper bound)
    "lru_hit_at_cache": 0.55,             <- real global LRU simulation on the trace
    "cache_efficiency": 0.90,             <- calculator "Cache efficiency (LRU vs oracle)"
    "curve": [ {"cache_frac": ..., "oracle_hit": ..., "lru_hit": ...}, ... ]
  }
}
```

`curve` is the measured hit-rate-vs-cache-size curve the roadmap calls for (P1): if
`lru_hit` at a 3 GB cache fraction is below ~0.4, Gate A in `IMPLEMENTATION_PLAN.md` fails.

## Trace format

JSONL. The first row is metadata (`{"meta": {"layers": 40, "experts": 256, "topk": 8,
"model": ..., "revision": ...}}`); every other row is one token:
`{"t": <idx>, "phase": "prefill"|"decode", "e": [[topk expert ids] per layer]}` with
variable top-k allowed. `extract_routing.py` rejects malformed rows, empty traces and
non-40-layer traces (override: `--expected-layers`), and fits Zipf on **counts sorted by
popularity** — expert IDs are labels, not ranks, so the fit is invariant to ID shuffling.

## Tests

```bash
python3 -m unittest discover -s tests -v    # 18 synthetic-trace + matcher tests, runs in CI
```
