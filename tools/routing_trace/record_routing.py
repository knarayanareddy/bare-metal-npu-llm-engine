#!/usr/bin/env python3
"""Record per-token routed-expert ids from a real MoE checkpoint (P1 / review step 4).

SKETCH — needs a GPU-class machine and the real checkpoint (`pip install -r
requirements-optional.txt`); it is not run in CI. Adapt the router-module matcher and the
top-k extraction to the checkpoint's gate implementation (Qwen4 MoE gate / `router` modules).

It runs greedy decode one token per forward (simple and unambiguous for tracing), hooks every
router/gate module, and writes the trace format consumed by extract_routing.py:

    {"t": 0, "e": [[expert ids for layer 0], [layer 1], ...]}

Usage:
    python3 record_routing.py --model Qwen/Qwen4-35B-A3B --prompts prompts.txt \
        --out trace.jsonl --max-tokens 2000
"""
from __future__ import annotations

import argparse
import json


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--model", required=True, help="HF checkpoint id or local path")
    ap.add_argument("--prompts", required=True, help="text file, one prompt per line")
    ap.add_argument("--out", required=True, help="output JSONL trace")
    ap.add_argument("--max-tokens", type=int, default=2000, help="max tokens to trace per prompt")
    ap.add_argument("--device", default="cuda")
    args = ap.parse_args()

    try:
        import torch
        from transformers import AutoModelForCausalLM, AutoTokenizer
    except ImportError:
        raise SystemExit("record_routing.py needs torch + transformers: pip install -r requirements-optional.txt")

    tok = AutoTokenizer.from_pretrained(args.model)
    model = AutoModelForCausalLM.from_pretrained(args.model, torch_dtype="auto", device_map=args.device)
    model.eval()

    # ---- hook every router/gate: capture top-k expert ids of the LAST position per forward ----
    per_forward: dict[int, list[int]] = {}   # layer_idx -> top-k ids for this forward
    handles = []
    state = {"topk": 8}

    def make_hook(layer_idx: int):
        def hook(_module, _inp, out):
            logits = out[0] if isinstance(out, tuple) else out   # [batch, seq, n_experts]
            last = logits[0, -1]                                   # last position, batch 0
            k = min(state["topk"], last.shape[-1])
            per_forward[layer_idx] = last.topk(k).indices.tolist()
        return hook

    layer_idx = 0
    for name, mod in model.named_modules():
        lname = name.lower()
        if ("router" in lname or "gate" in lname) and hasattr(mod, "weight"):
            state["topk"] = int(getattr(mod, "topk", getattr(mod, "num_experts_per_tok", 8)) or 8)
            handles.append(mod.register_forward_hook(make_hook(layer_idx)))
            layer_idx += 1
    if not handles:
        raise SystemExit(f"no router/gate modules found in {args.model}; adapt the matcher in this script")
    n_layers = layer_idx

    prompts = [l.strip() for l in open(args.prompts) if l.strip()]
    traced = 0
    with open(args.out, "w") as outf, torch.no_grad():
        for prompt in prompts:
            ids = tok(prompt, return_tensors="pt").to(args.device)["input_ids"]
            for _ in range(args.max_tokens):
                per_forward.clear()
                logits = model(input_ids=ids).logits
                # one traced entry per consumed position: here we trace the routing of the
                # token just predicted (the next forward consumes it) -- record the routing of
                # the LAST input token, which is what this forward just routed.
                entry = [per_forward.get(l, []) for l in range(n_layers)]
                outf.write(json.dumps({"t": traced, "e": entry}) + "\n")
                traced += 1
                next_id = logits[0, -1].argmax().unsqueeze(0).unsqueeze(0)
                ids = torch.cat([ids, next_id], dim=-1)
            print(f"prompt done, total tokens traced: {traced}")

    for h in handles:
        h.remove()
    print(f"wrote {args.out} ({traced} tokens) -> now run: python3 extract_routing.py {args.out}")


if __name__ == "__main__":
    main()
