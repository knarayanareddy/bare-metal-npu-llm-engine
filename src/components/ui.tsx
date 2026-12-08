import type { ReactNode } from 'react'

export function Section({ id, eyebrow, title, children }: { id: string; eyebrow: string; title: string; children: ReactNode }) {
  return (
    <section id={id} className="scroll-mt-16 border-t border-white/10 py-16">
      <div className="mx-auto max-w-6xl px-5">
        <p className="font-mono text-xs uppercase tracking-[0.2em] text-lime-300">{eyebrow}</p>
        <h2 className="mt-2 text-2xl font-semibold tracking-tight text-white sm:text-3xl">{title}</h2>
        <div className="mt-8">{children}</div>
      </div>
    </section>
  )
}

export function Chip({ tone, children }: { tone: 'good' | 'warn' | 'bad' | 'info'; children: ReactNode }) {
  const c = {
    good: 'border-lime-400/40 bg-lime-400/10 text-lime-300',
    warn: 'border-amber-400/40 bg-amber-400/10 text-amber-300',
    bad: 'border-rose-400/40 bg-rose-400/10 text-rose-300',
    info: 'border-sky-400/40 bg-sky-400/10 text-sky-300',
  }[tone]
  return <span className={`inline-block whitespace-nowrap rounded-full border px-2.5 py-0.5 font-mono text-[11px] ${c}`}>{children}</span>
}

export function Card({ children, className = '' }: { children: ReactNode; className?: string }) {
  return <div className={`rounded-xl border border-white/10 bg-white/[0.03] p-5 ${className}`}>{children}</div>
}

export function Stat({ label, value, unit, sub, tone = 'text-white' }: { label: string; value: string; unit?: string; sub?: string; tone?: string }) {
  return (
    <Card>
      <p className="font-mono text-[11px] uppercase tracking-wider text-zinc-400">{label}</p>
      <p className={`mt-2 font-mono text-3xl font-semibold ${tone}`}>
        {value}
        {unit && <span className="ml-1 text-sm font-normal text-zinc-400">{unit}</span>}
      </p>
      {sub && <p className="mt-1 text-xs text-zinc-400">{sub}</p>}
    </Card>
  )
}

export function Bars({ rows, max, fmt }: { rows: { label: string; value: number; color?: string; note?: string }[]; max?: number; fmt?: (v: number) => string }) {
  const m = max ?? Math.max(...rows.map((r) => r.value), 1e-9)
  return (
    <div className="space-y-2">
      {rows.map((r, i) => (
        <div key={i} className="grid grid-cols-[88px_1fr_70px] items-center gap-3 text-xs">
          <span className="font-mono text-zinc-400">{r.label}</span>
          <div className="h-5 overflow-hidden rounded bg-white/5">
            <div className={`h-full rounded ${r.color ?? 'bg-lime-400/80'}`} style={{ width: `${Math.max(1, (r.value / m) * 100)}%` }} />
          </div>
          <span className="text-right font-mono text-zinc-200">{fmt ? fmt(r.value) : r.value.toFixed(1)}</span>
        </div>
      ))}
    </div>
  )
}
