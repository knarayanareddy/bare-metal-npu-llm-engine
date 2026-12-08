// First-principles feasibility model for Qwen4-35B-A3B(+Engram) on a phone NPU with expert streaming.
// All hardware numbers are assumptions you can change in the UI; model constants come from the model card
// (40 layers, d=2048, 256 experts, top-8 + 1 shared, expert FFN 512) and the GGUF Engram layout
// (128-value packed rows: 128 x 160,003,584 = 20.48B values, 16 rows gathered per token).
// See SOURCES.md for every external claim.

export const MODEL = {
  layers: 40,
  experts: 256,
  topk: 8,
  hidden: 2048,
  ffn: 512,
  routedParams: 3 * 2048 * 512 * 256 * 40, // 32.21B
  expertParams: 3 * 2048 * 512, // 3.146M
  denseResidentParams: 3.0e9 + 1.02e9 + 0.13e9, // attn+DeltaNet+misc, embeddings/lm_head, shared experts
  activeDenseParams: 1.9e9,
  activeExpertParams: 1.13e9,
  // Real Engram tensor: 128-value packed rows, 160,003,584 of them = 20.48B values (see SOURCES.md).
  // 16 rows are gathered per token to assemble the 2048-value update.
  engramRows: 160_003_584,
  engramRowDim: 128,
  fullAttnLayers: 10,
  deltaLayers: 30,
  kvBytesPerToken: 20480, // bf16, 10 layers x 2 kv heads x 256 x 2 (K+V)
  deltaStateBytes: 30 * 32 * 128 * 128 * 2, // fp16 state per sequence
  // ~3.32B active matrix weights x 2 FLOPs/weight (public Qwen4 accounting). Uniform 3.0B x 2 was optimistic.
  flopsPerToken: 6.64e9,
  // Share of the non-dominant prefill time that `overlap` does NOT cover. Uncalibrated placeholder:
  // it approximates phase-desync between flash, compute and DRAM inside a chunk. Flagged in the UI.
  prefillResidualFraction: 0.15,
}

export type Params = {
  ramBudgetGB: number // what the app may actually hold (not phone RAM)
  bpw: number // bits per weight for experts + dense (storage)
  engramBpw: number
  flashGBps: number // sustained for ~1.8 MB reads, QD>=4
  flashLatUs: number
  dramGBps: number // bandwidth the NPU can actually pull
  tflops: number // effective prefill TFLOPS on HMX
  zipf: number // routing popularity skew (0 uniform)
  overlap: number // 0..1 how much flash time hides under DRAM/compute
  layerOverheadUs: number // sync/launch overhead per layer
  ctx: number
  engramRowsPerTok: number
  prefillChunk: number
  promptTokens: number
  sessions: number // cDSP sessions (each maps a few GB of VA; see llama.cpp snapdragon docs)
  // Calibrated realism factors (see IMPLEMENTATION_PLAN.md Phase 1):
  cacheEfficiency: number // real LRU+pinning vs the oracle frequency-aware cache (<=1)
  dramFactor: number // extra DRAM traffic from mixed-precision quants (Q4_K_M-style ~1.7)
}

export const gb = (b: number) => b / 1e9

export function sizes(p: Params) {
  const expertBytes = (MODEL.expertParams * p.bpw) / 8
  const routedTotal = expertBytes * MODEL.experts * MODEL.layers
  const dense = (MODEL.denseResidentParams * p.bpw) / 8
  const kv = MODEL.kvBytesPerToken * p.ctx
  const state = MODEL.deltaStateBytes
  const runtime = 0.35e9 // activations, VTCM staging, code, FastRPC buffers
  const engram = (MODEL.engramRows * MODEL.engramRowDim * p.engramBpw) / 8
  const fixed = dense + kv + state + runtime
  const cacheBytes = Math.max(0, p.ramBudgetGB * 1e9 - fixed)
  const cacheExperts = Math.min(MODEL.experts * MODEL.layers, Math.floor(cacheBytes / expertBytes))
  const cacheFrac = cacheExperts / (MODEL.experts * MODEL.layers)
  return { expertBytes, routedTotal, dense, kv, state, runtime, engram, fixed, cacheBytes, cacheExperts, cacheFrac, flashTotal: routedTotal + engram + dense }
}

// Zipf popularity over experts in one layer; returns probabilities (sum 1)
function zipfProbs(n: number, s: number) {
  const w = Array.from({ length: n }, (_, i) => Math.pow(i + 1, -s))
  const z = w.reduce((a, b) => a + b, 0)
  return w.map((x) => x / z)
}

// Oracle frequency-aware cache hit rate, derated by `efficiency` (default 1) to model a real
// LRU + pinning cache. The oracle is an UPPER bound; calibrate `cacheEfficiency` from a real
// routing trace (tools/routing_trace) before trusting the result.
export function hitRate(cacheFrac: number, s: number, efficiency = 1) {
  const n = MODEL.experts
  const c = Math.round(cacheFrac * n)
  const p = zipfProbs(n, s)
  let h = 0
  for (let i = 0; i < c; i++) h += p[i]
  return Math.min(1, h * efficiency)
}

export function decode(p: Params) {
  const sz = sizes(p)
  const hit = hitRate(sz.cacheFrac, p.zipf, p.cacheEfficiency)
  const bytesPerTokExperts = MODEL.layers * MODEL.topk * sz.expertBytes
  const flashBytes = bytesPerTokExperts * (1 - hit)
  const readsPerTok = MODEL.layers * MODEL.topk * (1 - hit)
  // active weights move through DRAM every token (mixed-precision quants move more: `dramFactor`);
  // flash misses are staged through DRAM as well ("misses are written then read").
  const activeDramBytes = ((MODEL.activeDenseParams + MODEL.activeExpertParams) * p.bpw) / 8 * p.dramFactor
  const dramBytes = activeDramBytes + flashBytes
  const tFlash = flashBytes / (p.flashGBps * 1e9) + (readsPerTok * p.flashLatUs * 1e-6) / 8
  const tDram = dramBytes / (p.dramGBps * 1e9)
  const tOver = (MODEL.layers * p.layerOverheadUs) * 1e-6
  const hi = Math.max(tFlash, tDram), lo = Math.min(tFlash, tDram)
  const t = hi + (1 - p.overlap) * lo + tOver
  const tDramAllHit = activeDramBytes / (p.dramGBps * 1e9)
  return {
    tps: 1 / t, hit, flashMBperTok: flashBytes / 1e6, tFlash, tDram, tOver,
    bottleneck: tFlash > tDram ? 'flash (expert misses)' : 'DRAM bandwidth',
    // TRUE ceiling "even at 100% cache hits": DRAM moves only the active weights.
    dramCeilingAllHitTps: 1 / (tDramAllHit + tOver),
    // DRAM-bound rate at the CURRENT hit rate (includes staged miss traffic). Was mislabeled
    // as the 100%-hit ceiling before; kept for the "bound by DRAM" breakdown.
    dramCeilingCurrentTps: 1 / (tDram + tOver),
    requiredHitFor: (target: number) => {
      // smallest hit rate that reaches `target` tok/s
      for (let h = 0; h <= 1.0001; h += 0.005) {
        const fb = bytesPerTokExperts * (1 - h)
        const rp = MODEL.layers * MODEL.topk * (1 - h)
        const tf = fb / (p.flashGBps * 1e9) + (rp * p.flashLatUs * 1e-6) / 8
        const td = (activeDramBytes + fb) / (p.dramGBps * 1e9)
        const tt = Math.max(tf, td) + (1 - p.overlap) * Math.min(tf, td) + tOver
        if (1 / tt >= target) return h
      }
      return null
    },
  }
}

export function prefill(p: Params, T = p.prefillChunk) {
  const sz = sizes(p)
  const n = MODEL.experts
  const probs = zipfProbs(n, p.zipf)
  const cached = Math.round(sz.cacheFrac * n)
  // per-layer: expected distinct experts touched by a chunk, minus those cached
  let flashExperts = 0, touched = 0
  for (let i = 0; i < n; i++) {
    const q = Math.min(1, MODEL.topk * probs[i])
    const pTouch = 1 - Math.pow(1 - q, T)
    touched += pTouch
    if (i >= cached) flashExperts += pTouch
  }
  const flashBytes = flashExperts * MODEL.layers * sz.expertBytes
  const tFlash = flashBytes / (p.flashGBps * 1e9)
  const tCompute = (T * MODEL.flopsPerToken) / (p.tflops * 1e12)
  const dramBytes = ((MODEL.denseResidentParams * p.bpw) / 8) * p.dramFactor + touched * MODEL.layers * sz.expertBytes
  const tDram = dramBytes / (p.dramGBps * 1e9)
  // `overlap` hides the smaller streams under the dominant one; `prefillResidualFraction`
  // (uncalibrated, see MODEL) covers the part of the remainder that still serializes.
  const dominant = Math.max(tFlash, tCompute, tDram)
  const t = dominant + (1 - p.overlap) * (tFlash + tCompute + tDram - dominant) * MODEL.prefillResidualFraction
  const bottleneck = t === 0 ? '' : tFlash >= tCompute && tFlash >= tDram ? 'flash' : tCompute >= tDram ? 'NPU compute' : 'DRAM bandwidth'
  return { tps: T / t, tFlash, tCompute, tDram, bottleneck, flashGB: flashBytes / 1e9, touchedPerLayer: touched }
}

export function ttft(p: Params) {
  // Cost each chunk at its REAL size — a final partial chunk is cheaper than a full one.
  const chunk = p.prefillChunk
  let remaining = p.promptTokens
  let seconds = 0
  while (remaining > 0) {
    const n = Math.min(chunk, remaining)
    seconds += n / prefill(p, n).tps
    remaining -= n
  }
  return { seconds, tps: seconds > 0 ? p.promptTokens / seconds : 0 }
}

// Engram rows are 128-value packed rows (72 B at 4.5 bpw). Rows are scattered over ~11.5 GB,
// so a naive reader moves one 4 KiB page per row: ~57x read amplification at 4.5 bpw.
// A hot-row cache and page coalescing cut this; `hotRowHit` models that (0 = naive).
export function engramIO(p: Params, tokPerSec: number, hotRowHit = 0) {
  const rowBytes = (MODEL.engramRowDim * p.engramBpw) / 8
  const rowsPerSec = tokPerSec * p.engramRowsPerTok
  const usefulPerTok = p.engramRowsPerTok * rowBytes
  const movedPerTok = p.engramRowsPerTok * 4096 * (1 - hotRowHit)
  return {
    rowBytes,
    rowsPerSec,
    readsPerSec: rowsPerSec * (1 - hotRowHit),
    mbPerSec: (rowsPerSec * 4096 * (1 - hotRowHit)) / 1e6,
    usefulPerTokKiB: usefulPerTok / 1024,
    perTokKiB: movedPerTok / 1024,
    amplification: usefulPerTok > 0 ? movedPerTok / usefulPerTok : 0,
  }
}

export function vtcm(p: Params, vtcmMB = 8) {
  const expertBytes = (MODEL.expertParams * p.bpw) / 8
  const layerSet = expertBytes * (MODEL.topk + 1)
  const doubleBuf = 2 * expertBytes
  return { expertMB: expertBytes / 1e6, layerSetMB: layerSet / 1e6, doubleBufMB: doubleBuf / 1e6, fitsWhole: layerSet <= vtcmMB * 1e6, fitsStreaming: doubleBuf + 1.5e6 <= vtcmMB * 1e6 }
}

const CAL = { cacheEfficiency: 0.9, dramFactor: 1.0 } // realism derates; see Params docs

export const PRESETS: Record<string, { label: string; note: string; p: Params }> = {
  s23_12: {
    label: 'Galaxy S23 Ultra 12 GB',
    note: 'SD 8 Gen 2 for Galaxy · Hexagon v73 · LPDDR5X-8533 · UFS 4.0',
    p: { ramBudgetGB: 6, bpw: 4.5, engramBpw: 4.5, flashGBps: 2.5, flashLatUs: 120, dramGBps: 30, tflops: 2, zipf: 0.8, overlap: 0.7, layerOverheadUs: 40, ctx: 4096, engramRowsPerTok: 16, prefillChunk: 2048, promptTokens: 1000, sessions: 2, ...CAL },
  },
  s23_8: {
    label: 'Galaxy S23 Ultra 8 GB',
    note: 'Same chip, but Android leaves the app only ~3.5 GB',
    p: { ramBudgetGB: 3.5, bpw: 4.5, engramBpw: 4.5, flashGBps: 2.5, flashLatUs: 120, dramGBps: 30, tflops: 2, zipf: 0.8, overlap: 0.7, layerOverheadUs: 40, ctx: 4096, engramRowsPerTok: 16, prefillChunk: 2048, promptTokens: 1000, sessions: 2, ...CAL },
  },
  fold8: {
    label: 'Your Fold 8 claim (v81)',
    note: 'Reverse-engineered from the quoted 520 / 22 tok/s — not an S23 result, not validation',
    p: { ramBudgetGB: 6, bpw: 4.5, engramBpw: 4.5, flashGBps: 4.0, flashLatUs: 100, dramGBps: 50, tflops: 3.3, zipf: 1.15, overlap: 0.85, layerOverheadUs: 20, ctx: 4096, engramRowsPerTok: 16, prefillChunk: 4096, promptTokens: 4000, sessions: 2, ...CAL },
  },
}
