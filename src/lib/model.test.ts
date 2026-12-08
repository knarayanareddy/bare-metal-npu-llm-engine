import { describe, expect, it } from 'vitest'
import { MODEL, PRESETS, decode, prefill, ttft, sizes, engramIO, vtcm, hitRate, type Params } from './model'

const p: Params = PRESETS.s23_12.p

describe('sizes (memory math)', () => {
  it('matches the reviewed first-principles numbers', () => {
    const s = sizes(p)
    expect(s.expertBytes / 1e6).toBeCloseTo(1.769, 2) // 3.146M params @ 4.5 bpw
    expect(s.routedTotal / 1e9).toBeCloseTo(18.12, 1) // 18.1 GB routed experts
    expect(s.engram / 1e9).toBeCloseTo(11.52, 2) // 20.48B values @ 4.5 bpw
    expect(s.dense / 1e9).toBeCloseTo(2.33, 1)
    // 6 GB budget leaves ~3.2 GB cache = ~18% of the 10,240 experts
    expect(s.cacheBytes / 1e9).toBeCloseTo(3.2, 1)
    expect(s.cacheFrac).toBeGreaterThan(0.15)
    expect(s.cacheFrac).toBeLessThan(0.2)
  })

  it('engram geometry is the real packed-row layout (128-value rows)', () => {
    expect(MODEL.engramRows).toBe(160_003_584)
    expect(MODEL.engramRowDim).toBe(128)
    expect(MODEL.engramRows * MODEL.engramRowDim).toBe(20_480_458_752) // 20.48B values
  })
})

describe('decode', () => {
  it('reproduces the reviewed S23 defaults (~8.6 tok/s, ~59% hit, ~234 MB/tok)', () => {
    // cacheEfficiency default 0.9 derates the oracle; with it at 1 the reviewed numbers return exactly
    const ideal = decode({ ...p, cacheEfficiency: 1 })
    expect(ideal.hit).toBeCloseTo(0.587, 2)
    expect(ideal.tps).toBeCloseTo(8.6, 0)
    expect(ideal.flashMBperTok).toBeCloseTo(234, 0)
    expect(ideal.tps).toBeLessThan(ideal.dramCeilingAllHitTps)
  })

  it('full-miss token is 566 MB and the flash floor is ~4.4 tok/s', () => {
    const s = sizes(p)
    const fullMissMB = (MODEL.layers * MODEL.topk * s.expertBytes) / 1e6
    expect(fullMissMB).toBeCloseTo(566, 0)
    expect((p.flashGBps * 1e9) / (MODEL.layers * MODEL.topk * s.expertBytes)).toBeCloseTo(4.4, 0)
  })

  it('dramCeilingAllHitTps is the true 100%-hit ceiling (~17.1) and exceeds the current-DRAM bound (~15.1)', () => {
    const d = decode({ ...p, cacheEfficiency: 1 })
    expect(d.dramCeilingAllHitTps).toBeCloseTo(17.1, 0)
    expect(d.dramCeilingCurrentTps).toBeCloseTo(15.1, 0)
    expect(d.dramCeilingAllHitTps).toBeGreaterThan(d.dramCeilingCurrentTps)
  })

  it('22 tok/s is impossible on S23 assumptions (DRAM ceiling below target)', () => {
    expect(decode(p).requiredHitFor(22)).toBeNull()
  })

  it('cacheEfficiency derates the oracle hit rate', () => {
    const a = decode({ ...p, cacheEfficiency: 1 })
    const b = decode({ ...p, cacheEfficiency: 0.5 })
    expect(b.hit).toBeCloseTo(a.hit * 0.5, 3)
    expect(b.tps).toBeLessThan(a.tps)
  })

  it('dramFactor increases DRAM time and lowers the ceiling', () => {
    const a = decode(p)
    const b = decode({ ...p, dramFactor: 1.7 }) // Q4_K_M-style traffic
    expect(b.dramCeilingAllHitTps).toBeLessThan(a.dramCeilingAllHitTps)
    expect(b.dramCeilingAllHitTps).toBeCloseTo(a.dramCeilingAllHitTps / 1.7, 0) // ~; layer overhead is not scaled
    expect(b.tps).toBeLessThan(a.tps)
  })

  it('fold8 preset (reverse-engineered) approximately reproduces the quoted 22/520', () => {
    const f = PRESETS.fold8.p
    const d = decode({ ...f, cacheEfficiency: 1 })
    expect(d.tps).toBeGreaterThan(19)
    expect(d.tps).toBeLessThan(26)
    const pf = prefill(f, f.prefillChunk)
    expect(pf.tps).toBeGreaterThan(440)
    expect(pf.tps).toBeLessThan(600)
  })
})

describe('prefill', () => {
  it('~288 tok/s at 2048-token chunks with ~14.9 GB expert reads (review said 318 with the pre-fix 6.0 GFLOP constant)', () => {
    const pf = prefill({ ...p, cacheEfficiency: 1 }, 2048)
    expect(pf.tps).toBeCloseTo(288, -1)
    expect(pf.flashGB).toBeCloseTo(14.9, 0)
  })

  it('grouping tokens per expert amortises reads: bigger chunks read far fewer bytes per token', () => {
    const small = prefill(p, 64)
    const big = prefill(p, 2048)
    const smallPerTok = small.flashGB / 64
    const bigPerTok = big.flashGB / 2048
    expect(bigPerTok).toBeLessThan(smallPerTok / 4)
    expect(big.tps).toBeGreaterThan(small.tps)
  })
})

describe('ttft (regression: final partial chunk must be costed at its real size)', () => {
  it('a prompt of chunk+10 costs barely more than one full chunk, not two', () => {
    const full = ttft({ ...p, promptTokens: 2048 })
    const partial = ttft({ ...p, promptTokens: 2058 })
    expect(partial.seconds).toBeGreaterThan(full.seconds)
    // old bug: ceil(2058/2048)=2 full chunks => ~2x full.seconds
    expect(partial.seconds).toBeLessThan(full.seconds * 1.2)
  })

  it('1k prompt on S23 defaults is ~6.1 s', () => {
    const t = ttft({ ...p, cacheEfficiency: 1 })
    expect(t.seconds).toBeCloseTo(6.1, 0)
  })
})

describe('engramIO (real 128-value packed rows)', () => {
  it('reports ~57x naive read amplification at 4.5 bpw', () => {
    const e = engramIO(p, 8.6)
    expect(e.rowBytes).toBeCloseTo(72, 0) // 128 values @ 4.5 bpw
    expect(e.usefulPerTokKiB).toBeCloseTo(16 * 72 / 1024, 2) // ~1.13 KiB useful
    expect(e.perTokKiB).toBeCloseTo(64, 0) // 16 x 4 KiB pages
    expect(e.amplification).toBeGreaterThan(50)
    expect(e.amplification).toBeLessThan(60)
  })

  it('hot-row caching reduces moved bytes', () => {
    const naive = engramIO(p, 8.6, 0)
    const cached = engramIO(p, 8.6, 0.5)
    expect(cached.perTokKiB).toBeCloseTo(naive.perTokKiB / 2, 1)
  })
})

describe('hitRate', () => {
  it('oracle cache is an upper bound; uniform routing is worst-case', () => {
    const s = sizes(p)
    expect(hitRate(s.cacheFrac, 0)).toBeCloseTo(s.cacheFrac, 1) // uniform: hit == capacity
    expect(hitRate(s.cacheFrac, 1.2)).toBeGreaterThan(hitRate(s.cacheFrac, 0))
    expect(hitRate(1, 0.8)).toBeCloseTo(1, 5) // full cache always hits
    expect(hitRate(s.cacheFrac, 0.8, 0.5)).toBeCloseTo(hitRate(s.cacheFrac, 0.8) * 0.5, 3)
  })
})

describe('vtcm', () => {
  it('a layer set of 9 experts does not fit 8 MB but a double-buffered stream does', () => {
    const v = vtcm(p)
    expect(v.fitsWhole).toBe(false)
    expect(v.fitsStreaming).toBe(true)
  })
})
