"""Tests for extract_routing.py (pure stdlib; runs in CI)."""
import json
import random
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(TOOLS))
import extract_routing as er  # noqa: E402


def make_trace(path, n_tokens=4000, n_layers=4, n_experts=32, topk=2, s=0.9, seed=7):
    rng = random.Random(seed)
    w = [(i + 1) ** (-s) for i in range(n_experts)]
    cum, acc = [], 0.0
    for x in w:
        acc += x
        cum.append(acc)
    def sample():
        r = rng.random() * acc
        lo, hi = 0, n_experts - 1
        while lo < hi:
            mid = (lo + hi) // 2
            if cum[mid] < r:
                lo = mid + 1
            else:
                hi = mid
        return lo
    with open(path, "w") as f:
        for t in range(n_tokens):
            e = [[sample() for _ in range(topk)] for _ in range(n_layers)]
            f.write(json.dumps({"t": t, "e": e}) + "\n")


class ExtractRouting(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.trace = Path(self.tmp.name) / "trace.jsonl"
        make_trace(self.trace)

    def tearDown(self):
        self.tmp.cleanup()

    def test_zipf_fit_recovers_ground_truth(self):
        tokens = er.load_trace(self.trace)
        out = er.analyze(tokens, [0.1, 0.2])
        self.assertAlmostEqual(out["fit"]["zipf_s"], 0.9, delta=0.15)
        self.assertEqual(out["layers"], 4)
        self.assertEqual(out["experts"], 32)
        self.assertEqual(out["topk"], 2.0)

    def test_lru_never_beats_oracle_and_curves_monotone(self):
        tokens = er.load_trace(self.trace)
        out = er.analyze(tokens, [0.05, 0.1, 0.2, 0.4, 0.8])
        curve = out["fit"]["curve"]
        for row in curve:
            self.assertLessEqual(row["lru_hit"], row["oracle_hit"] + 1e-9)
        for a, b in zip(curve, curve[1:]):
            self.assertLessEqual(a["oracle_hit"], b["oracle_hit"] + 1e-9)
            self.assertLessEqual(a["lru_hit"], b["lru_hit"] + 1e-9)

    def test_cli_writes_schema_fields(self):
        out = Path(self.tmp.name) / "curve.json"
        subprocess.run([sys.executable, str(TOOLS / "extract_routing.py"), str(self.trace),
                        "--out", str(out), "--cache-frac", "0.177"], check=True, capture_output=True)
        data = json.loads(out.read_text())
        for key in ("zipf_s", "cache_efficiency", "oracle_hit_at_cache", "lru_hit_at_cache"):
            self.assertIn(key, data["fit"])
        self.assertGreater(data["fit"]["cache_efficiency"], 0.5)
        self.assertLessEqual(data["fit"]["cache_efficiency"], 1.0)

    def test_uniform_routing_has_flat_hit_rate(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "u.jsonl"
            rng = random.Random(1)
            with open(p, "w") as f:
                for t in range(1500):
                    e = [[rng.randrange(32) for _ in range(2)] for _ in range(2)]
                    f.write(json.dumps({"t": t, "e": e}) + "\n")
            out = er.analyze(er.load_trace(p), [0.177])
            self.assertLess(out["fit"]["zipf_s"], 0.35)  # ~uniform
            row = out["fit"]["curve"][0]
            self.assertAlmostEqual(row["oracle_hit"], 0.177, delta=0.05)


if __name__ == "__main__":
    unittest.main()
