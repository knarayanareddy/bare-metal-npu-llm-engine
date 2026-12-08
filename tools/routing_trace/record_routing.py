#!/usr/bin/env python3
"""Record per-token routed-expert ids from a real MoE checkpoint (P1 / review step 4).

This is the device-side input for decisive unknown #2 (expert-cache locality). It is NOT
run in CI: it needs a GPU-class machine and the real checkpoint
(`pip install -r requirements-optional.txt`) and is UNVERIFIED until that run happens.

What it guarantees (see tests/test_record_routing.py for the pure parts):

* remote code is OFF unless --trust-remote-code is passed (we will run third-party code);
* the loaded model must be a Qwen4 architecture (config.architectures / model_type), with
  --allow-any-architecture as a deliberate override for other checkpoints;
* exactly 40 Qwen4 router modules are required (override: --expected-layers), MTP and
  vision router paths are excluded from tracing;
* every traced token is labeled "prefill" (a prompt position) or "decode" (generated),
  with separate --max-prefill-tokens / --max-decode-tokens caps;
* the output carries a metadata row (model id, revision, architecture, layer/expert/topk
  counts) so extract_routing.py can count experts that never appear.

Trace format (JSONL): first row metadata, then one row per traced token:
    {"meta": {"model": ..., "layers": 40, "experts": 256, "topk": 8, ...}}
    {"t": 0, "phase": "prefill", "e": [[expert ids for layer 0], [layer 1], ...]}

Usage:
    python3 record_routing.py --model Qwen/Qwen4-35B-A3B --prompts prompts.txt \
        --out trace.jsonl --revision <pinned> [--trust-remote-code]
"""
from __future__ import annotations

import argparse
import json

# name fragments that must never be traced: MTP (multi-token-prediction) heads and the
# vision tower route through their own gates, which are NOT the 40 decoder routers.
EXCLUDED_NAME_FRAGMENTS = ("mtp", "vision", "visual", "vit", "patch_embed")


def is_router_module(name: str, module) -> bool:
    """A traced router: a decoder-layer gate/router with a weight matrix, outside
    MTP/vision paths. Pure and unit-tested."""
    lname = name.lower()
    if any(frag in lname for frag in EXCLUDED_NAME_FRAGMENTS):
        return False
    if not ("router" in lname or "gate" in lname):
        return False
    return hasattr(module, "weight")


def select_routers(model):
    """Return [(name, module)] for every module matching is_router_module, sorted by name
    so layer order is deterministic."""
    found = [(n, m) for n, m in model.named_modules() if is_router_module(n, m)]
    return sorted(found, key=lambda kv: kv[0])


def verify_qwen4(config, allow_any: bool) -> list[str]:
    """Check the model config is a Qwen4 architecture; return its architectures list."""
    archs = list(getattr(config, "architectures", None) or [])
    model_type = str(getattr(config, "model_type", "") or "")
    is_qwen4 = any("qwen4" in a.lower() for a in archs) or "qwen4" in model_type.lower()
    if not is_qwen4 and not allow_any:
        raise SystemExit(
            f"refusing to record: this does not look like Qwen4 "
            f"(architectures={archs or ['<none>']}, model_type={model_type or '<none>'}). "
            f"Pass --allow-any-architecture to record a different model deliberately "
            f"(you must then also set --expected-layers).")
    return archs


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--model", required=True, help="HF checkpoint id or local path")
    ap.add_argument("--revision", default="main", help="pinned HF revision (recorded in the manifest)")
    ap.add_argument("--prompts", required=True, help="text file, one prompt per line")
    ap.add_argument("--out", required=True, help="output JSONL trace")
    ap.add_argument("--max-prefill-tokens", type=int, default=512,
                    help="max prompt positions to trace per prompt (prefill phase; default 512)")
    ap.add_argument("--max-decode-tokens", type=int, default=2000,
                    help="max generated tokens to trace per prompt (decode phase; default 2000)")
    ap.add_argument("--expected-layers", type=int, default=40,
                    help="require exactly this many router modules (default 40, the Qwen4 router depth)")
    ap.add_argument("--trust-remote-code", action="store_true",
                    help="allow the checkpoint's custom modeling code (OFF by default)")
    ap.add_argument("--allow-any-architecture", action="store_true",
                    help="allow non-Qwen4 checkpoints (also set --expected-layers)")
    ap.add_argument("--device", default="cuda")
    args = ap.parse_args()

    if args.max_prefill_tokens < 1 or args.max_decode_tokens < 1:
        raise SystemExit("--max-prefill-tokens and --max-decode-tokens must be >= 1")

    try:
        import torch
        from transformers import AutoConfig, AutoModelForCausalLM, AutoTokenizer
    except ImportError:
        raise SystemExit("record_routing.py needs torch + transformers: pip install -r requirements-optional.txt")

    config = AutoConfig.from_pretrained(args.model, revision=args.revision,
                                       trust_remote_code=args.trust_remote_code)
    archs = verify_qwen4(config, args.allow_any_architecture)

    tok = AutoTokenizer.from_pretrained(args.model, revision=args.revision,
                                        trust_remote_code=args.trust_remote_code)
    model = AutoModelForCausalLM.from_pretrained(args.model, revision=args.revision,
                                                 trust_remote_code=args.trust_remote_code,
                                                 torch_dtype="auto", device_map=args.device)
    model.eval()

    # ---- hook every decoder router: capture top-k expert ids per position ----
    routers = select_routers(model)
    if not routers:
        raise SystemExit(f"no router/gate modules found in {args.model}; adapt is_router_module()")
    n_layers = len(routers)
    if args.expected_layers and n_layers != args.expected_layers:
        names = ", ".join(n for n, _ in routers[:6]) + ("..." if n_layers > 6 else "")
        raise SystemExit(
            f"found {n_layers} router modules (expected {args.expected_layers}).\n"
            f"  matched: {names}\n"
            f"If this checkpoint is deliberately a different depth, pass --expected-layers {n_layers}.")

    state = {"topk": 8}
    per_forward: dict[int, list[list[int]]] = {}   # layer_idx -> [position] -> top-k ids
    handles = []

    def make_hook(layer_idx: int):
        def hook(_module, _inp, out):
            logits = out[0] if isinstance(out, tuple) else out   # [batch, seq, n_experts]
            probs = logits[0]                                    # [seq, n_experts]
            k = min(state["topk"], probs.shape[-1])
            per_forward[layer_idx] = probs.topk(k).indices.tolist()   # per position
        return hook

    for layer_idx, (name, mod) in enumerate(routers):
        state["topk"] = int(getattr(mod, "topk", getattr(mod, "num_experts_per_tok", 8)) or 8)
        handles.append(mod.register_forward_hook(make_hook(layer_idx)))

    n_experts = int(getattr(config, "num_experts",
                            getattr(config, "n_routed_experts",
                                    getattr(routers[0][1].weight, "shape", [0])[0])) or 0)

    prompts = [l.strip() for l in open(args.prompts) if l.strip()]
    if not prompts:
        raise SystemExit(f"no prompts in {args.prompts}")
    traced = 0
    with open(args.out, "w") as outf, torch.no_grad():
        manifest = {"meta": {
            "model": args.model, "revision": args.revision,
            "architectures": archs,
            "model_type": getattr(config, "model_type", None),
            "trust_remote_code": bool(args.trust_remote_code),
            "layers": n_layers, "experts": n_experts, "topk": state["topk"],
            "router_modules": [n for n, _ in routers],
            "max_prefill_tokens": args.max_prefill_tokens,
            "max_decode_tokens": args.max_decode_tokens,
        }}
        outf.write(json.dumps(manifest) + "\n")

        def row(t, phase, entry):
            outf.write(json.dumps({"t": t, "phase": phase, "e": entry}) + "\n")

        for prompt in prompts:
            ids = tok(prompt, return_tensors="pt").to(args.device)["input_ids"]
            # ---- prefill: this forward routes every prompt position ----
            per_forward.clear()
            logits = model(input_ids=ids).logits
            n_prompt = ids.shape[1]
            for pos in range(min(n_prompt, args.max_prefill_tokens)):
                entry = [per_forward.get(l, [[]] * n_prompt)[pos] for l in range(n_layers)]
                row(traced, "prefill", entry)
                traced += 1
            # ---- decode: one generated token per forward, labeled "decode" ----
            for _ in range(args.max_decode_tokens):
                next_id = logits[0, -1].argmax().unsqueeze(0).unsqueeze(0)
                ids = torch.cat([ids, next_id], dim=-1)
                per_forward.clear()
                logits = model(input_ids=ids).logits
                pos = ids.shape[1] - 1
                entry = [per_forward.get(l, [[]] * ids.shape[1])[pos] for l in range(n_layers)]
                row(traced, "decode", entry)
                traced += 1
            print(f"prompt done, total tokens traced: {traced}")

    for h in handles:
        h.remove()
    print(f"wrote {args.out} ({traced} tokens) -> now run: python3 extract_routing.py {args.out}")


if __name__ == "__main__":
    main()
