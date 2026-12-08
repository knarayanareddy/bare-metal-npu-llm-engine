import { useMemo, useState } from 'react'
import { PRESETS, decode, prefill, ttft, sizes, engramIO, vtcm, hitRate, type Params } from '../lib/model'
import { Bars, Card, Chip, Section } from './ui'

type SliderDef = { key: keyof Params; label: string; min: number; max: number; step: number; unit: string; hint: string }
const SLIDERS: SliderDef[] = [
  { key: 'ramBudgetGB', label: 'App RAM budget', min: 2, max: 9, step: 0.25, unit: 'GB', hint: 'What Android lets you keep before lmkd kills you; not the phone RAM' },
  { key: 'bpw', label: 'Bits per weight', min: 3, max: 8, step: 0.25, unit: 'bpw', hint: '4.5 ≈ Q4-class with scales' },
  { key: 'flashGBps', label: 'UFS read, sustained', min: 0.8, max: 4.5, step: 0.1, unit: 'GB/s', hint: 'UFS 4.0 peaks ~4.2 GB/s; thermals and QD cut it' },
  { key: 'dramGBps', label: 'NPU-visible DRAM BW', min: 12, max: 70, step: 1, unit: 'GB/s', hint: 'LPDDR5X-8533 peaks at 68 GB/s; NPU gets a fraction' },
  { key: 'tflops', label: 'Effective NPU prefill', min: 0.5, max: 8, step: 0.1, unit: 'TFLOPS', hint: 'HMX utilisation after dequant + GDN + attention' },
  { key: 'zipf', label: 'Expert routing skew', min: 0, max: 1.5, step: 0.05, unit: 'zipf s', hint: '0 = uniform (worst), ≥1 = very hot experts. MEASURE THIS on real traces' },
  { key: 'overlap', label: 'Flash/compute overlap', min: 0, max: 1, step: 0.05, unit: '', hint: 'How much expert I/O hides under DRAM-bound compute' },
  { key: 'cacheEfficiency', label: 'Cache efficiency (LRU vs oracle)', min: 0.5, max: 1, step: 0.01, unit: '', hint: 'Oracle hit rate x this. 1 = ideal frequency cache; real LRU+pinning scores lower. Calibrate from a routing trace' },
  { key: 'dramFactor', label: 'DRAM traffic factor', min: 1, max: 2.5, step: 0.05, unit: 'x', hint: 'Extra DRAM traffic from mixed-precision quants. Q4_K_M-style moves ~1.7x the nominal 4.5-bpw bytes' },
  { key: 'prefillChunk', label: 'Prefill chunk', min: 64, max: 8192, step: 64, unit: 'tok', hint: 'Bigger chunks amortise expert reads' },
  { key: 'promptTokens', label: 'Prompt length', min: 16, max: 8192, step: 16, unit: 'tok', hint: 'For time-to-first-token' },
  { key: 'ctx', label: 'Context', min: 512, max: 32768, step: 512, unit: 'tok', hint: 'KV cache only for the 10 attention layers' },
]

function Slider({ d, v, on }: { d: SliderDef; v: number; on: (x: number) => void }) {
  return (
    <label className="block">
      <div className="flex items-baseline justify-between">
        <span className="text-sm text-zinc-200">{d.label}</span>
        <span className="font-mono text-sm text-lime-300">{Number.isInteger(d.step) ? v : v.toFixed(2)} <span className="text-zinc-500">{d.unit}</span></span>
      </div>
      <input type="range" min={d.min} max={d.max} step={d.step} value={v} onChange={(e) => on(parseFloat(e.target.value))} className="mt-1 w-full accent-lime-400" />
      <span className="text-[11px] text-zinc-500">{d.hint}</span>
    </label>
  )
}

function LineChart({ pts, xLabel, yLabel, mark }: { pts: { x: number; y: number }[]; xLabel: string; yLabel: string; mark?: number }) {
  const W = 420, H = 190, pad = 34
  const xs = pts.map((p) => p.x), ys = pts.map((p) => p.y)
  const x0 = Math.min(...xs), x1 = Math.max(...xs), y1 = Math.max(...ys, 1) * 1.1
  const X = (x: number) => pad + ((x - x0) / (x1 - x0 || 1)) * (W - pad - 8)
  const Y = (y: number) => H - pad - (y / y1) * (H - pad - 10)
  const path = pts.map((p, i) => `${i ? 'L' : 'M'}${X(p.x).toFixed(1)},${Y(p.y).toFixed(1)}`).join(' ')
  return (
    <svg viewBox={`0 0 ${W} ${H}`} className="w-full">
      {[0, 0.25, 0.5, 0.75, 1].map((t) => (
        <g key={t}>
          <line x1={pad} x2={W - 8} y1={Y(t * y1)} y2={Y(t * y1)} stroke="rgba(255,255,255,.07)" />
          <text x={pad - 5} y={Y(t * y1) + 3} textAnchor="end" className="fill-zinc-500 font-mono text-[9px]">{(t * y1).toFixed(0)}</text>
        </g>
      ))}
      <path d={path} fill="none" stroke="#a3e635" strokeWidth="2" />
      {mark !== undefined && <line x1={X(mark)} x2={X(mark)} y1={10} y2={H - pad} stroke="#38bdf8" strokeDasharray="3 3" />}
      <text x={W / 2} y={H - 8} textAnchor="middle" className="fill-zinc-400 text-[10px]">{xLabel}</text>
      <text x={8} y={12} className="fill-zinc-400 text-[10px]">{yLabel}</text>
      {[x0, (x0 + x1) / 2, x1].map((x) => (
        <text key={x} x={X(x)} y={H - pad + 12} textAnchor="middle" className="fill-zinc-500 font-mono text-[9px]">{x.toFixed(x < 10 ? 1 : 0)}</text>
      ))}
    </svg>
  )
}

export default function Calculator() {
  const [preset, setPreset] = useState('s23_12')
  const [p, setP] = useState<Params>(PRESETS.s23_12.p)
  const set = (k: keyof Params) => (v: number) => setP((o) => ({ ...o, [k]: v }))
  const pick = (k: string) => { setPreset(k); setP(PRESETS[k].p) }

  const r = useMemo(() => {
    const s = sizes(p), d = decode(p), pf = prefill(p), t = ttft(p), e = engramIO(p, d.tps), v = vtcm(p)
    const budgetCurve = Array.from({ length: 15 }, (_, i) => { const b = 2.5 + i * 0.5; return { x: b, y: decode({ ...p, ramBudgetGB: b }).tps } })
    const chunkCurve = [64, 128, 256, 512, 1024, 2048, 4096, 8192].map((c) => ({ label: String(c), value: prefill(p, c).tps }))
    const zipfCurve = [0, 0.4, 0.8, 1.0, 1.2].map((z) => ({ label: `s=${z}`, value: decode({ ...p, zipf: z }).tps }))
    return { s, d, pf, t, e, v, budgetCurve, chunkCurve, zipfCurve }
  }, [p])

  const { s, d } = r
  const total = p.ramBudgetGB * 1e9
  const segs = [
    { label: 'dense weights', v: s.dense, c: 'bg-sky-400' },
    { label: 'KV + DeltaNet state', v: s.kv + s.state, c: 'bg-violet-400' },
    { label: 'runtime / VTCM staging', v: s.runtime, c: 'bg-zinc-400' },
    { label: 'expert cache', v: Math.min(s.cacheBytes, total), c: 'bg-lime-400' },
  ]
  const overBudget = s.fixed > total
  const need22 = d.requiredHitFor(22)

  return (
    <Section id="calc" eyebrow="02 · feasibility model" title="Where the tokens per second actually come from">
      <div className="flex flex-wrap gap-2">
        {Object.entries(PRESETS).map(([k, v]) => (
          <button key={k} onClick={() => pick(k)} className={`rounded-lg border px-3 py-2 text-left text-sm transition ${preset === k ? 'border-lime-400 bg-lime-400/10 text-white' : 'border-white/10 text-zinc-300 hover:border-white/30'}`}>
            <span className="block font-medium">{v.label}</span>
            <span className="block text-[11px] text-zinc-500">{v.note}</span>
          </button>
        ))}
      </div>

      <div className="mt-6 grid gap-6 lg:grid-cols-[360px_1fr]">
        <Card className="space-y-4">{SLIDERS.map((d) => <Slider key={d.key} d={d} v={p[d.key]} on={set(d.key)} />)}</Card>

        <div className="space-y-6">
          <Card>
            <div className="flex items-baseline justify-between">
              <h3 className="font-medium text-white">Memory budget · {p.ramBudgetGB.toFixed(1)} GB</h3>
              {overBudget ? <Chip tone="bad">fixed parts exceed budget</Chip> : <Chip tone="info">{(s.cacheFrac * 100).toFixed(1)}% of experts cached</Chip>}
            </div>
            <div className="mt-3 flex h-8 overflow-hidden rounded bg-white/5">
              {segs.map((g) => <div key={g.label} className={g.c} style={{ width: `${(g.v / total) * 100}%` }} title={g.label} />)}
            </div>
            <div className="mt-3 grid grid-cols-2 gap-x-6 gap-y-1 text-xs sm:grid-cols-4">
              {segs.map((g) => (
                <div key={g.label}><span className={`mr-1.5 inline-block h-2 w-2 rounded-sm ${g.c}`} /><span className="text-zinc-400">{g.label}</span><div className="font-mono text-zinc-100">{(g.v / 1e9).toFixed(2)} GB</div></div>
              ))}
            </div>
            <p className="mt-3 text-xs text-zinc-500">On flash: routed experts {(s.routedTotal / 1e9).toFixed(1)} GB · Engram {(s.engram / 1e9).toFixed(1)} GB · dense {(s.dense / 1e9).toFixed(1)} GB · total ≈ {(s.flashTotal / 1e9).toFixed(0)} GB. Each expert is {(s.expertBytes / 1e6).toFixed(2)} MB.</p>
          </Card>

          <div className="grid gap-4 sm:grid-cols-3">
            <Card>
              <p className="font-mono text-[11px] uppercase text-zinc-400">Decode</p>
              <p className="mt-1 font-mono text-3xl text-lime-300">{d.tps.toFixed(1)}<span className="ml-1 text-sm text-zinc-400">tok/s</span></p>
              <p className="mt-2 text-xs text-zinc-400">hit {(d.hit * 100).toFixed(0)}% · {d.flashMBperTok.toFixed(0)} MB/tok from UFS</p>
              <p className="text-xs text-zinc-400">flash {(d.tFlash * 1e3).toFixed(0)} ms · DRAM {(d.tDram * 1e3).toFixed(0)} ms</p>
              <p className="mt-1 text-xs text-amber-300">bound by {d.bottleneck}</p>
            </Card>
            <Card>
              <p className="font-mono text-[11px] uppercase text-zinc-400">Prefill @ chunk {p.prefillChunk}</p>
              <p className="mt-1 font-mono text-3xl text-lime-300">{r.pf.tps.toFixed(0)}<span className="ml-1 text-sm text-zinc-400">tok/s</span></p>
              <p className="mt-2 text-xs text-zinc-400">{r.pf.flashGB.toFixed(1)} GB read per chunk</p>
              <p className="text-xs text-zinc-400">TTFT for {p.promptTokens} tok: {r.t.seconds.toFixed(1)} s</p>
              <p className="text-[10px] text-zinc-500">prefill overlap residual factor is an uncalibrated placeholder</p>
              <p className="mt-1 text-xs text-amber-300">bound by {r.pf.bottleneck}</p>
            </Card>
            <Card>
              <p className="font-mono text-[11px] uppercase text-zinc-400">Engram I/O @ decode</p>
              <p className="mt-1 font-mono text-3xl text-sky-300">{r.e.readsPerSec.toFixed(0)}<span className="ml-1 text-sm text-zinc-400">reads/s</span></p>
              <p className="mt-2 text-xs text-zinc-400">{r.e.perTokKiB.toFixed(0)} KiB moved/token · {r.e.mbPerSec.toFixed(2)} MB/s</p>
              <p className="text-xs text-zinc-400">row {r.e.rowBytes} B (128 packed values) → one 4 KiB page per scattered row</p>
              <p className="mt-1 text-xs text-amber-300">~{r.e.amplification.toFixed(0)}x read amplification ({r.e.usefulPerTokKiB.toFixed(1)} KiB useful/token) — hot-row caching and page coalescing are required</p>
            </Card>
          </div>

          <Card>
            <p className="text-sm text-zinc-200">
              To hit <span className="font-mono text-white">22 tok/s</span> with these settings you would need an expert-cache hit rate of{' '}
              <span className="font-mono text-lime-300">{need22 === null ? 'impossible (DRAM ceiling at 100% hits: ' + d.dramCeilingAllHitTps.toFixed(0) + ' tok/s)' : (need22 * 100).toFixed(0) + '%'}</span>
              {need22 !== null && <> versus <span className="font-mono text-white">{(d.hit * 100).toFixed(0)}%</span> modelled.</>}
            </p>
            <p className="mt-2 text-xs text-zinc-400">
              VTCM check: one layer's 9 experts = {r.v.layerSetMB.toFixed(1)} MB → {r.v.fitsWhole ? 'fits in 8 MB' : 'does NOT fit in 8 MB'}; a 2-expert double buffer = {r.v.doubleBufMB.toFixed(1)} MB →{' '}
              {r.v.fitsStreaming ? 'fits, so stream the layer through VTCM' : 'does not fit'}. Sessions needed for VA window: {Math.ceil((s.dense + s.cacheBytes + s.kv) / 3.5e9)}.
            </p>
          </Card>

          <div className="grid gap-6 md:grid-cols-2">
            <Card>
              <h4 className="mb-2 text-sm font-medium text-white">Decode tok/s vs RAM budget</h4>
              <LineChart pts={r.budgetCurve} xLabel="app RAM budget (GB)" yLabel="tok/s" mark={p.ramBudgetGB} />
            </Card>
            <Card>
              <h4 className="mb-3 text-sm font-medium text-white">Decode tok/s vs routing skew</h4>
              <Bars rows={r.zipfCurve} />
              <p className="mt-3 text-[11px] text-zinc-500">Cache hit at this budget: uniform {(hitRate(s.cacheFrac, 0) * 100).toFixed(0)}% → s=1.2 {(hitRate(s.cacheFrac, 1.2) * 100).toFixed(0)}%. This is the biggest unknown in the whole project.</p>
            </Card>
            <Card className="md:col-span-2">
              <h4 className="mb-3 text-sm font-medium text-white">Prefill tok/s vs chunk size: expert reads are amortised, so small prompts are slow</h4>
              <Bars rows={r.chunkCurve} fmt={(v) => v.toFixed(0)} />
            </Card>
          </div>
        </div>
      </div>
    </Section>
  )
}
