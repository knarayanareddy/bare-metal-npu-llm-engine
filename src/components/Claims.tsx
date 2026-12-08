import { Chip, Section } from './ui'

type Tone = 'good' | 'warn' | 'bad' | 'info'
const rows: { claim: string; verdict: string; tone: Tone; why: string }[] = [
  {
    claim: 'Qwen4-35B-A3B with a 20B Engram table exists',
    verdict: 'consistent',
    tone: 'good',
    why: 'Public analyses show 40 layers, d=2048, 256 experts (8+1 active), and a ~20.48B-value n-gram table (GGUF: packed 128-value rows, 128 x 160,003,584); 56.8B stored, ~3B active. The 11.5 GB table size equals 20.48B values at ~4.5 bits/weight.',
  },
  {
    claim: 'Custom C engine, no llama.cpp / no QNN, on the Hexagon NPU',
    verdict: 'plausible, unmeasured',
    tone: 'good',
    why: 'Hexagon SDK + FastRPC lets you ship your own skel library; ggml-hexagon and htp-ops-lib already run custom HVX/HMX kernels on v73 (SD 8 Gen 2). "Bare-metal" is a stretch: it runs as a process on the DSP\'s QuRT OS behind FastRPC, and HMX is only documented via SDK samples and reverse engineering. Nothing has run on a device yet.',
  },
  {
    claim: 'Hexagon v81',
    verdict: 'S23 Ultra is v73',
    tone: 'warn',
    why: 'SD 8 Gen 2 for Galaxy = v73 (FP16 HMX present). Roughly half the matrix throughput and ~0.6–0.8× the memory bandwidth of the v81 part, so every speed claim scales down. Kernels need retuning (tile shapes, clocks, HMX instruction variants).',
  },
  {
    claim: '"6 GB in a 12 GB phone" for a 35B-total model',
    verdict: 'only with expert streaming',
    tone: 'warn',
    why: 'Routed experts alone are 18 GB at 4.5 bpw. Resident dense weights are ~2.3 GB, so ~3 GB of the 6 GB is an expert cache (~18% of experts). Everything else is read from UFS on demand, so decode speed is a cache hit-rate problem.',
  },
  {
    claim: '~22 tok/s writing',
    verdict: 'not supported by S23 assumptions',
    tone: 'bad',
    why: 'Each token touches ~3B active params (1.7 GB at 4.5 bpw). At ~30 GB/s NPU-visible DRAM bandwidth that is a ~17 tok/s ceiling even at 100% cache hits (~15 at the modelled hit rate). With a ~60% expert hit rate and 2.5 GB/s UFS the model lands near 8-9 tok/s. 22 tok/s needs ≥75% hits and a v81-class memory system.',
  },
  {
    claim: '~520 tok/s reading',
    verdict: 'long prompts only',
    tone: 'warn',
    why: 'That is ~3 TFLOPS effective, fine for v81. But with 6 GB resident, every prefill chunk touches nearly all 256 experts per layer, i.e. ~15 GB over UFS (≈6 s). Speed is only reachable with chunks ≥ 2–4k tokens; a 100-token prompt costs the same ~6 s as a 2k one. On v73 the corrected FLOP count (3.32B active matrix weights) caps nearer ~290 tok/s.',
  },
  {
    claim: 'A whole MoE layer fused inside the NPU\'s 8 MB VTCM',
    verdict: 'as a streaming pipeline',
    tone: 'warn',
    why: 'A layer\'s 8 routed + 1 shared experts are ~15.9 MB, which cannot be resident in 8 MB. It works as a fused, double-buffered pipeline: UDMA streams expert i+1 into VTCM (~3.5 MB for two buffers) while HMX computes expert i. It saves launch overhead and activation traffic, not weight bandwidth.',
  },
  {
    claim: 'Custom Gated DeltaNet matrix-engine kernel',
    verdict: 'feasible',
    tone: 'good',
    why: 'v73 has FP16 HMX, and a chunked GDN kernel (WY form) already exists upstream for it. 30 of 40 layers are DeltaNet with a fixed ~32 MB state, which is the single best property of this model for a phone.',
  },
  {
    claim: 'Engram table streams from UFS and never touches RAM',
    verdict: 'works; tiny bounce buffer',
    tone: 'good',
    why: 'Row addresses depend only on token ids, so reads are issued before layer 0 and consumed at the Engram layer. Cost is ~16 × 4 KiB random reads per token: <1 MB/s at decode, ~10k IOPS at prefill. UFS has no DMA path to the NPU, so rows land in a few MB of DRAM first. The risk is head-of-line blocking behind 1.8 MB expert reads.',
  },
  {
    claim: 'Single process address space',
    verdict: 'needs ≥2 NPU sessions',
    tone: 'warn',
    why: 'The cDSP gives each session ~3.5 GB of virtual address space. 2.3 GB dense + 3 GB cache + KV needs layers split across two sessions (as llama.cpp\'s HTP0/HTP1 devices do), adding a FastRPC hop per half-model.',
  },
]

export default function Claims() {
  return (
    <Section id="claims" eyebrow="01 · claim audit" title="What survives contact with an S23 Ultra">
      <div className="overflow-hidden rounded-xl border border-white/10">
        <table className="w-full text-left text-sm">
          <thead className="bg-white/5 font-mono text-[11px] uppercase tracking-wider text-zinc-400">
            <tr>
              <th className="px-4 py-3">Claim</th>
              <th className="px-4 py-3">Verdict</th>
              <th className="hidden px-4 py-3 md:table-cell">Reasoning</th>
            </tr>
          </thead>
          <tbody className="divide-y divide-white/5">
            {rows.map((r) => (
              <tr key={r.claim} className="align-top">
                <td className="px-4 py-4 text-zinc-100">
                  {r.claim}
                  <p className="mt-2 text-xs leading-relaxed text-zinc-400 md:hidden">{r.why}</p>
                </td>
                <td className="px-4 py-4"><Chip tone={r.tone}>{r.verdict}</Chip></td>
                <td className="hidden px-4 py-4 text-xs leading-relaxed text-zinc-400 md:table-cell">{r.why}</td>
              </tr>
            ))}
          </tbody>
        </table>
      </div>
    </Section>
  )
}
