#!/usr/bin/env bash
# Mock tests for run_baseline.sh (no GPU/checkpoint needed): CPU-fallback detection must
# refuse a GPU request that lands on CPU; metadata must be recorded; argument errors are
# exact. A canned llama-bench stands in for the real binary.
set -euo pipefail
cd "$(dirname "$0")/.."    # -> tools/llama_baseline

TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
FAIL=0

# a model file the runner will accept (never downloaded: we create it ourselves)
printf 'GGUF mock model bytes' > "$TMP/model.gguf"

# canned llama-bench: --list-devices lists Vulkan; runs emit JSONL with the requested shape
cat > "$TMP/llama-bench" << 'FAKE'
#!/usr/bin/env bash
if [ "$1" = "--list-devices" ]; then
  echo "Available devices:"
  echo "  CPU: ..."
  echo "  Vulkan0: mock GPU"
  exit 0
fi
BACKEND="${MOCK_BACKEND:-CPU}"
for n in 1 2 3; do :; done
cat << JSON
{"build_commit": "7b9a6d7", "build_number": 1, "cpu_info": "mock", "gpu_info": "mock", "backends": "$BACKEND", "model_filename": "model.gguf", "model_type": "mock 1B", "model_size": 20, "model_n_params": 1000000, "n_threads": 4, "n_gpu_layers": 0, "n_prompt": 2048, "n_gen": 0, "avg_ts": 100.0, "stddev_ts": 1.0}
{"build_commit": "7b9a6d7", "build_number": 1, "cpu_info": "mock", "gpu_info": "mock", "backends": "$BACKEND", "model_filename": "model.gguf", "model_type": "mock 1B", "model_size": 20, "model_n_params": 1000000, "n_threads": 4, "n_gpu_layers": 0, "n_prompt": 0, "n_gen": 256, "avg_ts": 9.5, "stddev_ts": 0.2}
JSON
FAKE
chmod +x "$TMP/llama-bench"

echo "A: CPU fallback on a GPU request is refused"
if bash run_baseline.sh --model "$TMP/model.gguf" --bench "$TMP/llama-bench" \
     --backend vulkan --out "$TMP/a.json" > "$TMP/a.log" 2>&1; then
  echo "  FAIL: fallback was accepted"; FAIL=1
else
  grep -q "CPU-FALLBACK DETECTED" "$TMP/a.log" || { echo "  FAIL: missing fallback message"; cat "$TMP/a.log"; FAIL=1; }
  [ ! -f "$TMP/a.json" ] || { echo "  FAIL: fallback run must not record results"; FAIL=1; }
  [ "$FAIL" = 0 ] && echo "  ok: refused, nothing recorded"
fi

echo "B: labeled fallback recording with --allow-cpu-fallback"
if bash run_baseline.sh --model "$TMP/model.gguf" --bench "$TMP/llama-bench" \
     --backend vulkan --allow-cpu-fallback --out "$TMP/b.json" > "$TMP/b.log" 2>&1; then
  python3 - "$TMP/b.json" << 'EOF' || FAIL=1
import json, sys
d = json.load(open(sys.argv[1]))
assert d["meta"]["fallback_detected"] is True, d["meta"]
assert d["meta"]["requested_backend"] == "vulkan", d["meta"]
assert d["meta"]["llamacpp_pin"].startswith("7b9a6d7"), d["meta"]
assert len(d["results"]) == 2, d["results"]
print("  ok: recorded with fallback_detected=true")
EOF
else
  echo "  FAIL: --allow-cpu-fallback run failed"; cat "$TMP/b.log"; FAIL=1
fi

echo "C: honest CPU run records metadata"
if MOCK_BACKEND=CPU bash run_baseline.sh --model "$TMP/model.gguf" --bench "$TMP/llama-bench" \
     --backend cpu --threads 4 --out "$TMP/c.json" > "$TMP/c.log" 2>&1; then
  python3 - "$TMP/c.json" "$TMP/model.gguf" << 'EOF' || FAIL=1
import json, os, sys
d = json.load(open(sys.argv[1]))
m = d["meta"]
assert m["fallback_detected"] is False, m
assert m["model_bytes"] == os.path.getsize(sys.argv[2]), m
assert m["workload"] == {"n_prompt": 2048, "n_gen": 256}, m
assert "Vulkan0" in m["device_list"], m
assert m["flags_verified_against"].startswith("tools/llama-bench/README.md@"), m
print("  ok: metadata + results recorded")
EOF
else
  echo "  FAIL: CPU run failed"; cat "$TMP/c.log"; FAIL=1
fi

echo "D: GPU run matching the backend is accepted"
if MOCK_BACKEND=Vulkan bash run_baseline.sh --model "$TMP/model.gguf" --bench "$TMP/llama-bench" \
     --backend vulkan --out "$TMP/d.json" > "$TMP/d.log" 2>&1; then
  python3 -c "import json; d=json.load(open('$TMP/d.json')); assert d['meta']['fallback_detected'] is False" && echo "  ok: recorded as a real Vulkan run"
else
  echo "  FAIL: matching GPU run was rejected"; cat "$TMP/d.log"; FAIL=1
fi

echo "E: exact argument errors"
msg=$(bash run_baseline.sh --bench "$TMP/llama-bench" 2>&1 || true)
echo "$msg" | grep -q -- "--model is required" || { echo "  FAIL: missing --model message"; FAIL=1; }
msg=$(bash run_baseline.sh --model "$TMP/nope.gguf" --bench "$TMP/llama-bench" 2>&1 || true)
echo "$msg" | grep -q "model file not found" || { echo "  FAIL: missing model-file message"; FAIL=1; }
[ "$FAIL" = 0 ] && echo "  ok"

echo "F: provenance fields (quant/tokenizer/ctx/sessions)"
printf 'tokdata' > "$TMP/tok.gguf"
bash run_baseline.sh --model "$TMP/model.gguf" --bench "$TMP/llama-bench" --threads 2 \
  --quant Q4_K_M --tokenizer "$TMP/tok.gguf" --ctx 4096 --sessions 2 --out "$TMP/f.json" >/dev/null
python3 - "$TMP/f.json" << 'EOF'
import json, sys, hashlib
d = json.load(open(sys.argv[1]))
m = d["meta"]
assert m["quantization"] == "Q4_K_M", m
assert m["ctx_size"] == 4096 and m["sessions"] == 2, m
tok_sha = hashlib.sha256(open(sys.argv[1].replace("f.json", "tok.gguf"), "rb").read()).hexdigest()
assert m["tokenizer_sha256"] == tok_sha, m
EOF
[ "$?" = 0 ] && echo "  ok" || { echo "  FAIL: provenance fields not recorded"; FAIL=1; }

[ "$FAIL" = 0 ] && echo "llama_baseline mock tests: all passed" || { echo "llama_baseline mock tests: FAILED"; exit 1; }
