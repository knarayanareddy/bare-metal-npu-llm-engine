# routing_trace — P1 decisive-unknown #2: expert-routing locality

The biggest single lever on decode tok/s is the expert-cache hit rate. The web calculator's
`zipf` and `cacheEfficiency` sliders are the two knobs that describe it — and right now they
are guesses. This tool turns a **real routing trace** from the checkpoint into measured values.

## Pipeline

```bash
# 1. record (GPU box, real checkpoint; sketch — adapt the gate matcher to your checkpoint)
pip install -r requirements-optional.txt
python3 record_routing.py --model Qwen/Qwen4-35B-A3B --prompts prompts.txt --out trace.jsonl

# 2. analyze (pure stdlib, runs anywhere / in CI)
python3 extract_routing.py trace.jsonl --out routing_curve.json
```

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

JSONL, one object per token: `{"t": <idx>, "e": [[topk expert ids] per layer]}`.

## Tests

```bash
python3 -m unittest discover -s tests -v    # synthetic-trace tests, runs in CI
```
