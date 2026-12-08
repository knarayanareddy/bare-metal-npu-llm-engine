import { Card, Chip, Section } from './ui'

const phases = [
  { n: 'P0', t: 'Host prototype', d: 'Streaming cache, Engram I/O, chunked MoE grouping, determinism. Done in this repo.', s: 'done', tone: 'good' as const },
  { n: 'P1', t: 'Measure the unknowns', d: 'UFS 1.8 MB O_DIRECT read sweep (QD 1–16, hot and thermally throttled). NPU-visible DRAM bandwidth via UDMA. Real routing trace from the checkpoint → true hit-rate curve.', s: 'next', tone: 'warn' as const },
  { n: 'P2', t: 'FastRPC skeleton', d: 'Hexagon SDK, unsigned PD, two sessions with rpcmem/dmabuf buffers, VTCM acquire, 8 MB budget. Hello-world HVX + HMX tile on v73.', s: 'todo', tone: 'info' as const },
  { n: 'P3', t: 'Dense kernels', d: 'int4→HMX GEMM (FP16 or integer HMX), GDN decode (HVX) and chunked prefill (HMX), attention. Validate each against the host code bit-for-bit within tolerance.', s: 'todo', tone: 'info' as const },
  { n: 'P4', t: 'Streaming MoE', d: 'UDMA double-buffered experts through VTCM, shared expert overlap, speculative next-layer prefetch with a budget on wasted bytes.', s: 'todo', tone: 'info' as const },
  { n: 'P5', t: 'Engram + scheduler', d: 'Separate high-priority I/O queue for Engram rows, hot-row cache, expert-affinity prefill chunking, thermal governor.', s: 'todo', tone: 'info' as const },
]

const risks = [
  ['Routing locality unknown', 'Hit rate swings decode from ~5 to ~14 tok/s at the same RAM. Measure first (P1).', 'bad'],
  ['Android memory pressure', 'A 6 GB app on a 12 GB phone may be killed under load; the 8 GB model is effectively out.', 'bad'],
  ['Sustained UFS throughput', 'Datasheet 4.2 GB/s; review measurements of S23 Ultra storage were lower, and heat cuts it further.', 'warn'],
  ['HMX documentation', 'Kernel work depends on SDK samples and community reverse engineering; v73 and v81 differ.', 'warn'],
  ['Flash wear / heat', 'Reads only, so wear is not a concern, but 2+ GB/s of reads plus NPU load will throttle.', 'warn'],
  ['Quantisation quality', '4.5 bpw on experts and a streamed Engram table need perplexity checks against bf16.', 'warn'],
] as const

export default function Roadmap() {
  return (
    <Section id="roadmap" eyebrow="05 · build plan" title="How to turn the prototype into an S23 Ultra engine">
      <div className="grid gap-3 md:grid-cols-2 lg:grid-cols-3">
        {phases.map((p) => (
          <Card key={p.n}>
            <div className="flex items-center justify-between">
              <span className="font-mono text-sm text-lime-300">{p.n}</span>
              <Chip tone={p.tone}>{p.s}</Chip>
            </div>
            <h4 className="mt-2 font-medium text-white">{p.t}</h4>
            <p className="mt-1 text-sm text-zinc-400">{p.d}</p>
          </Card>
        ))}
      </div>

      <h3 className="mt-12 text-lg font-semibold text-white">Risks, ranked</h3>
      <div className="mt-4 divide-y divide-white/5 overflow-hidden rounded-xl border border-white/10">
        {risks.map(([t, d, tone]) => (
          <div key={t} className="flex flex-col gap-1 px-4 py-3 sm:flex-row sm:items-center sm:gap-4">
            <div className="w-56 shrink-0"><Chip tone={tone}>{t}</Chip></div>
            <p className="text-sm text-zinc-400">{d}</p>
          </div>
        ))}
      </div>

      <h3 className="mt-12 text-lg font-semibold text-white">If you only change one thing</h3>
      <p className="mt-2 max-w-3xl text-zinc-300">
        Tell the engine about routing locality. Batch-aware expert scheduling, pinning the hottest experts per layer, and drafting with the MTP head (several tokens verified per expert read)
        all attack the same bottleneck: bytes per token from flash. They are worth more than any NPU kernel optimisation on this phone.
      </p>

      <div className="mt-10 rounded-xl border border-white/10 bg-white/[0.02] p-5 text-xs leading-relaxed text-zinc-500">
        <p className="font-medium text-zinc-300">Sources and caveats</p>
        <p className="mt-1">
          Model dimensions: Qwen3.5-35B-A3B model card and public Qwen4-35B-A3B size analyses. Hexagon facts: Qualcomm AI Hub HMX-FP16 table (8 Gen 2 = v73, 8 Elite Gen 5 = v81), llama.cpp ggml-hexagon docs (~3.5 GB per session, VTCM roles),
          haozixu/htp-ops-lib. Engram: DeepSeek paper and vLLM/SemiAnalysis offload write-ups. S23 Ultra: LPDDR5X-8533, UFS 4.0 (up to 4.2 GB/s sequential per vendor spec).
          Effective NPU TFLOPS, NPU-visible DRAM bandwidth, sustained UFS rate and routing skew are assumptions. Treat every throughput number as a hypothesis until P1 measurements exist.
        </p>
      </div>
    </Section>
  )
}
