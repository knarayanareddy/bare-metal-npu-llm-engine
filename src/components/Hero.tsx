import { PRESETS, decode, prefill, ttft, sizes } from '../lib/model'
import { Stat, Chip } from './ui'

export default function Hero() {
  const p = PRESETS.s23_12.p
  const d = decode(p), pf = prefill(p), t = ttft(p), s = sizes(p)
  const p8 = PRESETS.s23_8.p
  const d8 = decode(p8)

  return (
    <header className="relative overflow-hidden">
      <div className="pointer-events-none absolute inset-0 opacity-40 [background:radial-gradient(60%_50%_at_20%_0%,rgba(163,230,53,.18),transparent),radial-gradient(40%_40%_at_90%_10%,rgba(56,189,248,.14),transparent)]" />
      <div className="relative mx-auto max-w-6xl px-5 pb-16 pt-14">
        <div className="flex flex-wrap items-center gap-2">
          <Chip tone="info">feasibility study + working prototype</Chip>
          <Chip tone="info">Galaxy S23 Ultra · SD 8 Gen 2 · Hexagon v73</Chip>
        </div>
        <h1 className="mt-5 max-w-4xl text-4xl font-semibold leading-tight tracking-tight text-white sm:text-5xl">
          Qwen4-35B-A3B + Engram on a Galaxy S23&nbsp;Ultra:
          <span className="text-lime-300"> the design ports, the claimed numbers need v81-class hardware.</span>
        </h1>
        <p className="mt-5 max-w-3xl text-lg text-zinc-300">
          A custom Hexagon engine for this model is a real, buildable thing on the S23 Ultra's v73 NPU. But a 6&nbsp;GB footprint means the
          18&nbsp;GB of routed experts are <em>streamed from flash</em>, and that, not NPU math, sets your speed. This model predicts roughly
          <strong className="text-white"> {d.tps.toFixed(0)} tok/s writing</strong> and
          <strong className="text-white"> {pf.tps.toFixed(0)} tok/s reading on long prompts</strong>
          . The quoted 22 / 520 tok/s are <strong className="text-white">not supported by this assumption set</strong> — they need a v81-class memory system.
        </p>

        <div className="mt-8 grid gap-4 sm:grid-cols-2 lg:grid-cols-4">
          <Stat label="Decode · S23 Ultra 12 GB" value={d.tps.toFixed(1)} unit="tok/s" sub={`hit rate ${(d.hit * 100).toFixed(0)}% · bound by ${d.bottleneck}`} tone="text-lime-300" />
          <Stat label="Prefill · chunk 2048" value={pf.tps.toFixed(0)} unit="tok/s" sub={`bound by ${pf.bottleneck}; short prompts are slower`} tone="text-lime-300" />
          <Stat label="Time to first token · 1k prompt" value={t.seconds.toFixed(1)} unit="s" sub={`floor: ${pf.flashGB.toFixed(0)} GB of experts must cross UFS`} tone="text-amber-300" />
          <Stat label="Hard ceiling for decode" value={d.dramCeilingAllHitTps.toFixed(0)} unit="tok/s" sub={`even at 100% cache hits (DRAM ${p.dramGBps} GB/s)`} tone="text-rose-300" />
        </div>

        <div className="mt-4 grid gap-4 sm:grid-cols-3">
          <Stat label="Routed experts @ 4.5 bpw" value={(s.routedTotal / 1e9).toFixed(1)} unit="GB" sub="cannot live in RAM; stay on UFS" />
          <Stat label="Engram table @ 4.5 bpw" value={(s.engram / 1e9).toFixed(1)} unit="GB" sub="cheap: ~16 random 4 KiB reads/token" tone="text-sky-300" />
          <Stat label="8 GB S23 Ultra variant" value={d8.tps.toFixed(1)} unit="tok/s" sub="only ~0.7 GB left for an expert cache: not recommended" tone="text-rose-300" />
        </div>
        <p className="mt-6 font-mono text-xs text-zinc-500">
          Estimates come from the first-principles model below (adjustable). Assumptions are labelled; nothing here was measured on a phone.
        </p>
      </div>
    </header>
  )
}
