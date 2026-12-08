"""Tests for record_routing.py's pure helpers (no torch needed; runs in CI).

The actual recording run needs a GPU + checkpoint and is UNVERIFIED; these tests cover the
selection/verification logic the review demanded: MTP/vision routers must never be traced,
router matching must be shape-based and deterministic, and non-Qwen4 models are refused.
"""
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace

TOOLS = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(TOOLS))
import record_routing as rr  # noqa: E402


class StubModule(SimpleNamespace):
    """A module with a .weight attribute, enough for is_router_module."""
    def __init__(self, has_weight=True):
        super().__init__(weight=object() if has_weight else None)
        if not has_weight:
            del self.weight


class RouterSelection(unittest.TestCase):
    def test_decoder_routers_selected(self):
        for name in ("model.layers.0.mlp.router", "model.layers.39.mlp.gate",
                     "transformer.h.5.mlp.gate", "model.layers.7.mlp.experts.gate_proj.router"):
            self.assertTrue(rr.is_router_module(name, StubModule()), name)

    def test_mtp_and_vision_never_traced(self):
        for name in ("model.layers.0.mtp.router", "model.mtp.layers.1.mlp.gate",
                     "model.visual.blocks.3.mlp.gate", "model.vision.encoder.0.gate",
                     "model.layers.0.vit.router", "model.embed_tokens.patch_embed.gate"):
            self.assertFalse(rr.is_router_module(name, StubModule()), name)

    def test_non_routers_rejected(self):
        for name in ("model.layers.0.self_attn.q_proj", "model.layers.0.mlp.up_proj",
                     "model.norm", "lm_head"):
            self.assertFalse(rr.is_router_module(name, StubModule()), name)
        # name matches but no weight matrix -> not a router gate
        self.assertFalse(rr.is_router_module("model.layers.0.mlp.router", StubModule(has_weight=False)))

    def test_select_routers_deterministic_order(self):
        class FakeModel:
            def named_modules(self):
                # deliberately out of order; select_routers must sort
                return [("model.layers.1.mlp.router", StubModule()),
                        ("model.layers.0.mlp.router", StubModule()),
                        ("model.layers.0.mtp.gate", StubModule())]
        got = [n for n, _ in rr.select_routers(FakeModel())]
        self.assertEqual(got, ["model.layers.0.mlp.router", "model.layers.1.mlp.router"])


class Qwen4Verification(unittest.TestCase):
    def test_qwen4_architectures_accepted(self):
        cfg = SimpleNamespace(architectures=["Qwen4ForCausalLM"], model_type="qwen4")
        self.assertEqual(rr.verify_qwen4(cfg, allow_any=False), ["Qwen4ForCausalLM"])

    def test_other_models_refused(self):
        cfg = SimpleNamespace(architectures=["LlamaForCausalLM"], model_type="llama")
        with self.assertRaises(SystemExit) as cm:
            rr.verify_qwen4(cfg, allow_any=False)
        self.assertIn("Qwen4", str(cm.exception))
        self.assertIn("--allow-any-architecture", str(cm.exception))
        # override works
        self.assertEqual(rr.verify_qwen4(cfg, allow_any=True), ["LlamaForCausalLM"])

    def test_missing_config_fields_refused(self):
        with self.assertRaises(SystemExit):
            rr.verify_qwen4(SimpleNamespace(), allow_any=False)


if __name__ == "__main__":
    unittest.main()
