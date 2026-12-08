import { Card, Section } from './ui'

const Box = ({ t, s, c }: { t: string; s: string; c: string }) => (
  <div className={`rounded-lg border p-3 ${c}`}>
    <p className="text-sm font-medium text-white">{t}</p>
    <p className="mt-1 text-[11px] leading-snug text-zinc-400">{s}</p>
  </div>
)

export default function Pipeline() {
  return (
    <Section id="pipeline" eyebrow="03 · target pipeline" title="One token, end to end, on the S23 Ultra">
      <div className="grid gap-4 lg:grid-cols-[1fr_auto_1.4fr_auto_1fr] lg:items-stretch">
        <div className="space-y-3">
          <p className="font-mono text-[11px] uppercase tracking-wider text-sky-300">CPU · I/O thread</p>
          <Box c="border-sky-400/30 bg-sky-400/5" t="1 · sample → token id" s="Token id known ⇒ n-gram hashes are known. Nothing else is needed to fetch Engram rows." />
          <Box c="border-sky-400/30 bg-sky-400/5" t="2 · Engram gather" s="16 × O_DIRECT 4 KiB reads issued first, ahead of expert reads, into a small DRAM ring. Hot rows live in a ~64 MB Zipf cache." />
          <Box c="border-sky-400/30 bg-sky-400/5" t="3 · expert loader" s="io_uring/O_DIRECT reads of 1.77 MB experts into rpcmem slots (LRU+pin). Low-priority queue for speculative next-layer prefetch." />
        </div>
        <div className="hidden items-center text-2xl text-zinc-600 lg:flex">⇄</div>
        <div className="space-y-3">
          <p className="font-mono text-[11px] uppercase tracking-wider text-lime-300">Hexagon v73 · 2 FastRPC sessions (layers 0–19 / 20–39)</p>
          <div className="grid gap-3 sm:grid-cols-2">
            <Box c="border-lime-400/30 bg-lime-400/5" t="Layer type A (×30)" s="Gated DeltaNet: decode = HVX AXPY over a 32×128×128 state; prefill = chunked WY form on HMX FP16." />
            <Box c="border-lime-400/30 bg-lime-400/5" t="Layer type B (×10)" s="Gated attention, 16 Q / 2 KV heads, head dim 256. KV in DRAM; flash-attention tiles through VTCM." />
          </div>
          <Box c="border-lime-400/30 bg-lime-400/5" t="Engram layer" s="Gather rows → dequant → context gate → add to hidden. Consumes data fetched ≥1 layer earlier." />
          <Box c="border-lime-400/30 bg-lime-400/5" t="Fused MoE (per layer)" s="Router → top-8 → check cache. Shared expert computes while misses load. UDMA double-buffers experts into 8 MB VTCM (2 × 1.77 MB + activations): HMX on expert i, DMA of i+1." />
          <Box c="border-lime-400/30 bg-lime-400/5" t="LM head + sampling" s="0.5B-param head read once per token. Top-k on HVX, id returns to the CPU." />
        </div>
        <div className="hidden items-center text-2xl text-zinc-600 lg:flex">⇄</div>
        <div className="space-y-3">
          <p className="font-mono text-[11px] uppercase tracking-wider text-amber-300">Memory hierarchy</p>
          <Box c="border-amber-400/30 bg-amber-400/5" t="VTCM · 8 MB" s="Tiles, activations, 2 expert buffers. ~TB/s class." />
          <Box c="border-amber-400/30 bg-amber-400/5" t="DRAM · ~3.2 GB experts + 2.3 GB dense" s="LPDDR5X, ~30 GB/s usable by the NPU. This is the decode ceiling (~15 tok/s)." />
          <Box c="border-amber-400/30 bg-amber-400/5" t="UFS 4.0 · 32 GB model" s="18.1 GB experts, 11.5 GB Engram, dense copy. ~2.5 GB/s sustained ⇒ 400+ ms per fully-missed token." />
        </div>
      </div>

      <div className="mt-6 grid gap-4 md:grid-cols-3">
        <Card>
          <h4 className="font-medium text-white">Why decode is a cache problem</h4>
          <p className="mt-2 text-sm text-zinc-400">A token reads 320 experts (40 × 8) = 566 MB. UFS at 2.5 GB/s moves that in 226 ms (4.4 tok/s) if nothing is cached. Every point of hit rate removes ~2.3 ms.</p>
        </Card>
        <Card>
          <h4 className="font-medium text-white">Why prefill wants big chunks</h4>
          <p className="mt-2 text-sm text-zinc-400">A 512-token chunk routes 4096 expert slots per layer over 256 experts: virtually all are touched. Group tokens by expert, read each once per chunk, and make chunks ≥2k.</p>
        </Card>
        <Card>
          <h4 className="font-medium text-white">Why Engram is the easy part</h4>
          <p className="mt-2 text-sm text-zinc-400">Addresses come from token ids, not hidden states, so reads are prefetchable by a whole layer and total &lt;1 MB/s. Protect it from head-of-line blocking with its own queue.</p>
        </Card>
      </div>
    </Section>
  )
}
