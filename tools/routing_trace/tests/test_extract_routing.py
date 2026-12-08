"""Tests for extract_routing.py (pure stdlib; runs in CI).

Covers the Phase 2 review fixes: Zipf fit must be invariant to expert-ID shuffling
(expert IDs are labels, not ranks), never-appearing experts are counted from metadata,
malformed/empty traces fail loudly, variable top-k is accepted, and a trace that is not
Qwen4's 40 router layers is refused unless explicitly overridden.
"""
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


def make_trace(path, n_tokens=4000, n_layers=4, n_experts=32, topk=2, s=0.9, seed=7, meta=True,
               sample_fn=None):
    rng = random.Random(seed)
    w = [(i + 1) ** (-s) for i in range(n_experts)]
    cum, acc = [], 0.0
    for x in w:
        acc += x
        cum.append(acc)
    def sample():
        if sample_fn:
            return sample_fn(rng)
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
        if meta:
            f.write(json.dumps({"meta": {"layers": n_layers, "experts": n_experts,
                                         "topk": topk, "model": "test"}}) + "\n")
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

    def load(self):
        return er.load_trace(self.trace)

    def test_zipf_fit_recovers_ground_truth(self):
        tokens, meta = self.load()
        out = er.analyze(tokens, [0.1, 0.2], meta)
        self.assertAlmostEqual(out["fit"]["zipf_s"], 0.9, delta=0.15)
        self.assertEqual(out["layers"], 4)
        self.assertEqual(out["experts"], 32)
        self.assertEqual(out["topk"], 2.0)

    def test_lru_never_beats_oracle_and_curves_monotone(self):
        tokens, meta = self.load()
        out = er.analyze(tokens, [0.05, 0.1, 0.2, 0.4, 0.8], meta)
        curve = out["fit"]["curve"]
        for row in curve:
            self.assertLessEqual(row["lru_hit"], row["oracle_hit"] + 1e-9)
        for a, b in zip(curve, curve[1:]):
            self.assertLessEqual(a["oracle_hit"], b["oracle_hit"] + 1e-9)
            self.assertLessEqual(a["lru_hit"], b["lru_hit"] + 1e-9)

    def test_cli_writes_schema_fields(self):
        out = Path(self.tmp.name) / "curve.json"
        subprocess.run([sys.executable, str(TOOLS / "extract_routing.py"), str(self.trace),
                        "--out", str(out), "--cache-frac", "0.177", "--expected-layers", "4"],
                       check=True, capture_output=True)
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
            tokens, meta = er.load_trace(p)
            out = er.analyze(tokens, [0.177], meta)
            self.assertLess(out["fit"]["zipf_s"], 0.35)  # ~uniform
            row = out["fit"]["curve"][0]
            self.assertAlmostEqual(row["oracle_hit"], 0.177, delta=0.05)

    # ---- Phase 2: Zipf is a rank law; expert IDs are labels ----

    def test_zipf_permutation_invariance(self):
        """Shuffling expert-ID labels must not change the fitted exponent (IDs != ranks)."""
        with tempfile.TemporaryDirectory() as d:
            a, b = Path(d) / "a.jsonl", Path(d) / "b.jsonl"
            make_trace(a, n_tokens=2000, n_layers=3, n_experts=16, topk=2, s=1.2, seed=3)
            # same counts, relabeled: expert i -> (7*i) % 16 (a permutation of the labels)
            perm = [(7 * i) % 16 for i in range(16)]
            with open(a) as fin, open(b, "w") as fout:
                for line in fin:
                    row = json.loads(line)
                    if "meta" in row:
                        fout.write(line)
                        continue
                    row["e"] = [[perm[e] for e in lay] for lay in row["e"]]
                    fout.write(json.dumps(row) + "\n")
            ta, ma = er.load_trace(a)
            tb, mb = er.load_trace(b)
            sa = er.analyze(ta, [0.177], ma)["fit"]["zipf_s"]
            sb = er.analyze(tb, [0.177], mb)["fit"]["zipf_s"]
            self.assertEqual(sa, sb, "zipf fit changed under a permutation of expert IDs")

    def test_zipf_popular_low_ids_regression(self):
        """Pre-fix regression: popular experts with LOW IDs must still fit near truth.

        The old implementation assumed counts[i] pairs with rank i+1; when popularity was
        anti-correlated with ID it fitted s ~= 0 for a strongly skewed trace.
        """
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "rev.jsonl"
            # popularity is Zipf over RANK; rank r is assigned expert ID (n-1-r): highest
            # popularity sits at the HIGHEST id, reversing the old implicit assumption.
            n_experts = 16
            def sample(rng):
                w = [(r + 1) ** (-1.2) for r in range(n_experts)]
                acc = sum(w)
                r = rng.random() * acc
                for i, x in enumerate(w):
                    r -= x
                    if r <= 0:
                        return n_experts - 1 - i
                return 0
            make_trace(p, n_tokens=3000, n_layers=3, n_experts=n_experts, topk=2,
                       sample_fn=sample, seed=11)
            tokens, meta = er.load_trace(p)
            s = er.analyze(tokens, [0.177], meta)["fit"]["zipf_s"]
            self.assertAlmostEqual(s, 1.2, delta=0.2, msg="old ID-as-rank bug has returned")

    # ---- Phase 2: metadata, malformed input, variable top-k, layer guard ----

    def test_never_appearing_experts_are_counted(self):
        """Experts that never fire still occupy model/cache space; meta.experts wins."""
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "t.jsonl"
            with open(p, "w") as f:
                f.write(json.dumps({"meta": {"layers": 2, "experts": 64, "topk": 1}}) + "\n")
                for t in range(50):
                    f.write(json.dumps({"t": t, "e": [[t % 3], [(t + 1) % 3]]}) + "\n")
            tokens, meta = er.load_trace(p)
            out = er.analyze(tokens, [0.177], meta)
            self.assertEqual(out["experts"], 64)          # not 3
            self.assertEqual(out["layers"], 2)

    def test_variable_topk_accepted(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "v.jsonl"
            with open(p, "w") as f:
                for t in range(100):
                    e = [[0, 1, 2], [3], [4, 5] if t % 2 else [6, 7, 8, 9]]  # k varies
                    f.write(json.dumps({"t": t, "e": e}) + "\n")
            tokens, meta = er.load_trace(p)
            out = er.analyze(tokens, [0.177], meta)
            self.assertEqual(out["layers"], 3)
            self.assertGreater(out["topk"], 1.0)
            self.assertLess(out["topk"], 3.0)

    def test_malformed_rows_rejected(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "bad.jsonl"
            p.write_text('{"t": 0, "e": [[1]]}\nnot json\n')
            with self.assertRaises(SystemExit) as cm:
                er.load_trace(p)
            self.assertIn(":2:", str(cm.exception))
            p.write_text('{"t": 0}\n')   # missing 'e'
            with self.assertRaises(SystemExit):
                er.load_trace(p)
            p.write_text('{"t": 0, "e": [["a"]]}\n')   # non-int expert
            with self.assertRaises(SystemExit):
                er.load_trace(p)
            p.write_text('{"t": 0, "e": [[1]]}\n{"t": 1, "e": [[1], [2]]}\n')  # inconsistent layers
            with self.assertRaises(SystemExit):
                er.load_trace(p)

    def test_empty_trace_rejected(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "empty.jsonl"
            p.write_text("")
            with self.assertRaises(SystemExit):
                er.load_trace(p)
            p.write_text('{"meta": {"experts": 8}}\n')   # metadata only
            with self.assertRaises(SystemExit):
                er.load_trace(p)

    def test_layer_count_guard_and_override(self):
        """A non-40-layer trace is refused by default (Qwen4 = 40) unless overridden."""
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "s.jsonl"
            make_trace(p, n_tokens=20, n_layers=38, n_experts=8, topk=1, seed=2)
            r = subprocess.run([sys.executable, str(TOOLS / "extract_routing.py"), str(p)],
                               capture_output=True, text=True)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("38 router layers", r.stderr)
            self.assertIn("--expected-layers", r.stderr)
            # explicit override works
            r = subprocess.run([sys.executable, str(TOOLS / "extract_routing.py"), str(p),
                                "--expected-layers", "38"], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            # --expected-layers 0 skips the check
            r = subprocess.run([sys.executable, str(TOOLS / "extract_routing.py"), str(p),
                                "--expected-layers", "0"], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            # the canonical 40-layer shape passes the default
            p2 = Path(d) / "q4.jsonl"
            make_trace(p2, n_tokens=20, n_layers=40, n_experts=8, topk=1, seed=2)
            r = subprocess.run([sys.executable, str(TOOLS / "extract_routing.py"), str(p2)],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)


if __name__ == "__main__":
    unittest.main()
