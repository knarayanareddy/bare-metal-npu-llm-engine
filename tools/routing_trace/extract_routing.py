#!/usr/bin/env python3
"""Extract the expert-routing locality curve from a recorded trace.

This is decisive unknown #2: the expert-cache hit rate (and therefore decode tok/s) is set by
how skewed real routing is and how well a real LRU cache exploits it. Feed the output into the
web calculator:

* `fit.zipf_s`        -> the "Expert routing skew" slider
* `fit.cache_efficiency` (at your cache fraction) -> the "Cache efficiency" slider

Trace format (JSONL, one object per decoded/prefilled token):
    {"t": 0, "e": [[3, 17, 41, ...], ...]}
where `e[layer]` is the list of routed expert ids for that token at that layer
(record_routing.py produces this from a real checkpoint).

Usage:
    python3 extract_routing.py trace.jsonl --out routing_curve.json
"""
from __future__ import annotations

import argparse
import json
import math
import sys
from collections import OrderedDict, Counter


def load_trace(path):
    """Load a JSONL trace. The optional first row is a metadata row:

        {"meta": {"layers": 40, "experts": 256, "topk": 8, "model": "...", ...}}

    Every other row is one token: {"t": 0, "e": [[...], ...]} with `e[layer]` the routed
    expert IDs (list length = top-k for that token/layer; variable top-k is allowed).
    Malformed rows fail loudly with their line number; an empty trace is an error.
    """
    tokens, meta = [], None
    with open(path) as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line:
                continue
            try:
                row = json.loads(line)
            except json.JSONDecodeError as e:
                raise SystemExit(f"{path}:{lineno}: malformed JSON: {e}")
            if not isinstance(row, dict):
                raise SystemExit(f"{path}:{lineno}: row is not a JSON object")
            if "meta" in row:
                if tokens:
                    raise SystemExit(f"{path}:{lineno}: metadata row must come first")
                meta = row["meta"]
                continue
            if "e" not in row or not isinstance(row["e"], list) or not row["e"]:
                raise SystemExit(f"{path}:{lineno}: token row must contain a non-empty 'e' list")
            for l, lay in enumerate(row["e"]):
                if not isinstance(lay, list) or any(not isinstance(e, int) or e < 0 for e in lay):
                    raise SystemExit(f"{path}:{lineno}: 'e[{l}]' must be a list of non-negative ints")
            tokens.append(row)
    if not tokens:
        raise SystemExit(f"empty trace (no token rows): {path}")
    layer_counts = {len(t["e"]) for t in tokens}
    if len(layer_counts) != 1:
        raise SystemExit(f"inconsistent layer counts across tokens: {sorted(layer_counts)}")
    return tokens, meta


def fit_zipf(counts: list[int], grid_step: float = 0.02) -> float:
    """MLE fit of a Zipf(s) popularity over `n` experts from observed counts.

    Expert IDs are labels, NOT ranks: a Zipf rank-size law assumes the probabilities
    decrease with rank, so the counts are sorted descending before fitting. Without the
    sort, a trace whose popular experts happen to have low IDs (or any shuffled labeling)
    silently corrupts `s`. The fit is invariant to any permutation of expert IDs.
    """
    n = len(counts)
    total = sum(counts)
    if total == 0:
        return 0.0
    ranked = sorted(counts, reverse=True)   # rank 1 = most popular expert
    best_s, best_ll = 0.0, -math.inf
    s = 0.0
    while s <= 2.0001:
        w = [(i + 1) ** (-s) for i in range(n)]
        z = sum(w)
        ll = 0.0
        for c, wi in zip(ranked, w):
            if c:
                ll += c * math.log(wi / z)
        if ll > best_ll:
            best_ll, best_s = ll, s
        s += grid_step
    assert best_s >= 0.0, "Zipf exponent must be non-negative"
    return round(best_s, 3)


def lru_hit_rate(keys_per_token: list[list[tuple[int, int]]], capacity: int) -> float:
    cache: OrderedDict = OrderedDict()
    hits = total = 0
    for keys in keys_per_token:
        for k in keys:
            total += 1
            if k in cache:
                hits += 1
                cache.move_to_end(k)
            else:
                if len(cache) >= capacity:
                    cache.popitem(last=False)
                cache[k] = None
    return hits / total if total else 0.0


def oracle_hit_rate(key_counts: Counter, capacity: int) -> float:
    total = sum(key_counts.values())
    top = key_counts.most_common(capacity)
    return sum(c for _, c in top) / total if total else 0.0


def analyze(tokens, cache_fracs, meta=None):
    meta = meta or {}
    layers = len(tokens[0]["e"])
    max_seen = max((e for t in tokens for lay in t["e"] for e in lay), default=0)
    # the true expert count comes from the recorder metadata when available: experts that
    # never appear in the trace still occupy cache/model space and must be counted
    experts = int(meta.get("experts", 0)) or (1 + max_seen)
    if experts <= max_seen:
        raise SystemExit(f"metadata experts={experts} contradicts observed expert ID {max_seen}")
    topk = sum(len(lay) for t in tokens for lay in t["e"]) / (len(tokens) * layers)  # mean; variable top-k ok

    per_layer_counts = [Counter() for _ in range(layers)]
    key_counts: Counter = Counter()
    keys_per_token: list[list[tuple[int, int]]] = []
    for t in tokens:
        keys = []
        for l, lay in enumerate(t["e"]):
            for e in lay:
                per_layer_counts[l][e] += 1
                key_counts[(l, e)] += 1
                keys.append((l, e))
        keys_per_token.append(keys)

    # pooled popularity across layers, ranked -> zipf fit (the calculator's `zipf` slider)
    pooled = Counter()
    for c in per_layer_counts:
        pooled.update(c)
    counts = [pooled.get(i, 0) for i in range(experts)]
    zipf_s = fit_zipf(counts)

    n_keys = layers * experts
    curve = []
    for f in cache_fracs:
        cap = max(1, int(round(f * n_keys)))
        curve.append({
            "cache_frac": f,
            "oracle_hit": round(oracle_hit_rate(key_counts, cap), 4),
            "lru_hit": round(lru_hit_rate(keys_per_token, cap), 4),
        })
    return {
        "tokens": len(tokens),
        "layers": layers,
        "experts": experts,
        "topk": round(topk, 2),
        "fit": {"zipf_s": zipf_s, "curve": curve},
    }


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("trace", help="JSONL trace from record_routing.py")
    ap.add_argument("--out", help="write analysis JSON here (default: stdout)")
    ap.add_argument("--cache-frac", type=float, default=0.177,
                    help="cache fraction to report efficiency for (default 0.177 = the S23 12 GB model)")
    ap.add_argument("--expected-layers", type=int, default=40,
                    help="require the trace to have exactly this many router layers (default 40, "
                         "the Qwen4 router depth); pass 0 to skip the check")
    args = ap.parse_args(argv)

    tokens, meta = load_trace(args.trace)
    if args.expected_layers and len(tokens[0]["e"]) != args.expected_layers:
        raise SystemExit(
            f"trace has {len(tokens[0]['e'])} router layers, expected {args.expected_layers} "
            f"(the Qwen4 router depth). If this trace is deliberately from another model, "
            f"pass --expected-layers {len(tokens[0]['e'])} or --expected-layers 0.")
    fracs = sorted({0.02, 0.05, 0.1, 0.15, 0.177, 0.25, 0.4, 0.6, 0.8, args.cache_frac})
    out = analyze(tokens, fracs, meta)

    target = next(c for c in out["fit"]["curve"] if abs(c["cache_frac"] - args.cache_frac) < 1e-9)
    out["fit"]["cache_frac_reported"] = args.cache_frac
    out["fit"]["oracle_hit_at_cache"] = target["oracle_hit"]
    out["fit"]["lru_hit_at_cache"] = target["lru_hit"]
    out["fit"]["cache_efficiency"] = round(target["lru_hit"] / target["oracle_hit"], 3) if target["oracle_hit"] > 0 else 1.0

    text = json.dumps(out, indent=2)
    if args.out:
        with open(args.out, "w") as f:
            f.write(text + "\n")
        print(f"wrote {args.out}: zipf_s={out['fit']['zipf_s']} "
              f"lru_hit@{args.cache_frac}={target['lru_hit']} efficiency={out['fit']['cache_efficiency']}")
    else:
        print(text)


if __name__ == "__main__":
    main()
