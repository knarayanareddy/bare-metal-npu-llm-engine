import Hero from './components/Hero'
import Claims from './components/Claims'
import Calculator from './components/Calculator'
import Pipeline from './components/Pipeline'
import Prototype from './components/Prototype'
import Roadmap from './components/Roadmap'

const nav = [
  ['claims', 'Claims'],
  ['calc', 'Model'],
  ['pipeline', 'Pipeline'],
  ['prototype', 'Prototype'],
  ['roadmap', 'Roadmap'],
]

export default function App() {
  return (
    <div className="min-h-screen bg-zinc-950 text-zinc-200 antialiased">
      <nav className="sticky top-0 z-20 border-b border-white/10 bg-zinc-950/85 backdrop-blur">
        <div className="mx-auto flex max-w-6xl items-center justify-between px-5 py-3">
          <span className="font-mono text-sm text-lime-300">s23-npu-llm</span>
          <div className="flex gap-4 text-sm text-zinc-400">
            {nav.map(([id, l]) => (
              <a key={id} href={`#${id}`} className="hover:text-white">{l}</a>
            ))}
          </div>
        </div>
      </nav>
      <Hero />
      <Claims />
      <Calculator />
      <Pipeline />
      <Prototype />
      <Roadmap />
      <footer className="border-t border-white/10 py-8 text-center font-mono text-xs text-zinc-600">feasibility study · estimates, not measurements on a phone</footer>
    </div>
  )
}
