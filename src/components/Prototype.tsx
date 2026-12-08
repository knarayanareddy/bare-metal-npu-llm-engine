import { useState } from 'react'
import { sweepCache, sweepChunk, determinism } from '../data/prototype'
import { Bars, Card, Chip, Section } from './ui'

export default function Prototype() {
  const [spec, setSpec] = useState<0 | 1>(1)
  const rows = sweepCache.filter((r) => r.spec === spec)
  const same = new Set(determinism.map((d) => d.hash)).size === 1
  const wf = sweepCache[0].weights_on_flash_mb
  const expertMB = 163.6
  const engramMB = Math.round(wf - expertMB)

  return (
    <Section id="prototype" eyebrow="04 · working prototype" title="s23engine: the pipeline, running (host C, synthetic weights)">
      <p className="max-w-3xl text-zinc-300">
        A 12-layer <em>mechanism prototype</em> (not structurally faithful Qwen4 — no Hyper-Connections, sparse attention, MTP or vision) with the key mechanisms:
        3:1 gated-DeltaNet : attention, 128-expert top-8 MoE with a shared expert, int4 experts,
        and an Engram layer backed by a {engramMB} MB on-flash table of packed 128-value rows. Experts and Engram rows are read from files with O_DIRECT through a bounded cache and
        async loader, with UFS 4.0 bandwidth and latency emulated. It validates the <em>mechanisms</em>, not phone speed. No Hexagon code has been run.
      </p>

      <div className="mt-6 grid gap-6 lg:grid-cols-3">
        <Card>
          <div className="flex items-center justify-between">
            <h3 className="font-medium text-white">Determinism</h3>
            {same ? <Chip tone="good">identical output</Chip> : <Chip tone="bad">MISMATCH</Chip>}
          </div>
          <p className="mt-2 text-xs text-zinc-400">Same token hash with a 1.7 MB (16-slot floor) or 400 MB expert cache, prefetch on or off, 1, 2 or 4 I/O workers. Streaming does not change the math.</p>
          <div className="mt-3 space-y-1.5">
            {determinism.map((d) => (
              <div key={d.cfg} className="rounded bg-black/30 px-2 py-1.5 font-mono text-[10.5px] text-zinc-300">
                <span className="text-zinc-500">{d.cfg}</span> <span className="text-lime-300">{d.hash}</span>
              </div>
            ))}
          </div>
        </Card>

        <Card className="lg:col-span-2">
          <div className="flex items-center justify-between">
            <h3 className="font-medium text-white">Decode vs expert-cache size ({expertMB} MB of experts on flash)</h3>
            <div className="flex overflow-hidden rounded-lg border border-white/10 text-xs">
              {[0, 1].map((s) => (
                <button key={s} onClick={() => setSpec(s as 0 | 1)} className={`px-3 py-1.5 ${spec === s ? 'bg-lime-400/20 text-lime-300' : 'text-zinc-400'}`}>{s ? 'next-layer prefetch on' : 'off'}</button>
              ))}
            </div>
          </div>
          <div className="mt-4 space-y-1.5">
            {rows.map((r) => (
              <div key={r.cache_mb} className="grid grid-cols-[84px_1fr_150px] items-center gap-3 text-xs">
                <span className="font-mono text-zinc-400">{r.cache_mb.toFixed(0)} MB <span className="text-zinc-600">({Math.min(100, (r.cache_mb / expertMB) * 100).toFixed(0)}%)</span></span>
                <div className="h-5 overflow-hidden rounded bg-white/5"><div className="h-full rounded bg-lime-400/80" style={{ width: `${(r.decode_hit_rate * 100).toFixed(0)}%` }} /></div>
                <span className="font-mono text-zinc-300">{(r.decode_hit_rate * 100).toFixed(0)}% res/flt ({(r.decode_ready_frac * 100).toFixed(0)}% ready) · {r.decode_expert_mb_per_tok.toFixed(1)} MB/tok</span>
              </div>
            ))}
          </div>
          <p className="mt-3 text-[11px] text-zinc-500">
            Bars = share of expert uses that were resident or already in flight (overlapped) — an in-flight entry can still stall briefly, so tracked stall seconds
            (in <span className="font-mono">results/*.jsonl</span>) are the ground truth, not this fraction. Prefetch raises the fraction sharply at small caches but spends extra flash bytes on wrong guesses
            (MB/tok goes up): a trade-off that matters on a flash-limited phone. Skew here is synthetic.
          </p>
        </Card>

        <Card className="lg:col-span-2">
          <h3 className="font-medium text-white">Prefill: expert bytes read vs chunk size (15% resident, 128-token prompt)</h3>
          <div className="mt-4">
            <Bars
              rows={sweepChunk.map((c) => ({ label: `chunk ${c.chunk}`, value: c.expert_mb_read, color: 'bg-amber-400/80' }))}
              fmt={(v) => `${v.toFixed(0)} MB`}
            />
          </div>
          <p className="mt-3 text-xs text-zinc-400">
            Chunk 1 re-reads experts {(sweepChunk[0].expert_mb_read / sweepChunk[4].expert_mb_read).toFixed(1)}× more than chunk 128, and prefill throughput rises{' '}
            {sweepChunk[0].prefill_tps.toFixed(0)} → {sweepChunk[4].prefill_tps.toFixed(0)} tok/s purely from grouping tokens per expert. At real scale this is the difference between ~15 GB per token and ~15 GB per chunk.
          </p>
        </Card>

        <Card>
          <h3 className="font-medium text-white">Engram path</h3>
          <ul className="mt-2 space-y-1.5 text-xs text-zinc-400">
            <li>• {engramMB} MB table, 1M packed rows × 68 B (real 128-value row geometry), never loaded</li>
            <li>• 16 rows/token (2 slices × 4 heads × 2 orders), fetched via the 4 KiB page(s) containing each scattered row</li>
            <li>• issued at token arrival, applied at layer 1 — id-addressed, so fully prefetchable</li>
            <li>• naive scattered reads move ~64 KiB/token (page-granular) vs ~1.1 KiB of useful payload at real bpw: hot-row caching is P5 work</li>
            <li>• peak RSS tracks the cache, {sweepCache[0].peak_rss_mb.toFixed(0)} MB (small cache) → {Math.max(...sweepCache.map((s) => s.peak_rss_mb)).toFixed(0)} MB (everything cached) vs {wf.toFixed(0)} MB of weights on flash</li>
          </ul>
        </Card>
      </div>

      <div className="mt-6 grid gap-6 lg:grid-cols-2">
        <Card>
          <h3 className="font-medium text-white">Run it</h3>
          <pre className="mt-3 overflow-x-auto rounded-lg bg-black/40 p-3 font-mono text-[11.5px] leading-relaxed text-lime-200">{`cd prototype
./run_demo.sh            # build + generate weights + 3 experiments

./s23engine run --dir data --prompt 64 --gen 32 \\
  --cache-mb 40 --flash-mbps 2800 --flash-lat-us 100 \\
  --spec 1 --workers 4 --chunk 64`}</pre>
        </Card>
        <Card>
          <h3 className="font-medium text-white">Files</h3>
          <ul className="mt-2 space-y-1.5 font-mono text-xs text-zinc-300">
            <li><span className="text-lime-300">prototype/s23engine.c</span> <span className="text-zinc-500">engine, loader, cache, engram, weight generator</span></li>
            <li><span className="text-lime-300">prototype/run_demo.sh</span> <span className="text-zinc-500">experiments that produced these charts</span></li>
            <li><span className="text-lime-300">prototype/results/*.jsonl</span> <span className="text-zinc-500">raw measurements</span></li>
            <li><span className="text-lime-300">prototype/README.md</span> <span className="text-zinc-500">what is real, what is not, Hexagon porting map</span></li>
          </ul>
        </Card>
      </div>
    </Section>
  )
}
