# Agent roles & review checklist

Adapted from the `dsp-engineer` / `audio-dsp-engineer` subagents found
across MultiScoper, timbrex, KicksMachine, ToneForge, daw-pro,
ai-mastering, and CounterVision, plus the reviewer subagent in the Sineless
agent-guidance PR. This repo ships one agent definition
(`.claude/agents/dsp-engineer.md`); this file is the human-readable
contract behind it.

External skill packs (`vibey` `dsp-*`, RavenClaude `audio-dsp-engineering`,
Rustune `implement-and-optimize-realtime-audio`, track3r-os `rt-optimize`,
kosif-atlas `2238-audio-dsp-engineering`, iPlug3 `audio-plugin-dev-skills`,
bkohagen `audio-plugin`) are references only — do not vendor them. The
mandatory docs in `docs/README.md` are the source of truth.

## dsp-engineer (default DSP agent)

Use for any change touching `processBlock`, DSP headers, filters, delays,
oscillators, envelopes, or modulation.

Must: read `DSP_RULES.md`, `realtime-safety-rules.md`, and
`juce-dsp-catalog.md` before writing code; run the headless suite and the
CMake build before finishing; report coverage gaps honestly
(`AGENTS.md` §5).

## audio-dsp-engineer (alias)

Same contract as `dsp-engineer`. The alias exists because external repos
use both names; treat them as identical. Do not maintain two divergent
definitions.

## Reviewer checklist (reviewer subagent contract)

Before approving a DSP PR, verify:

1. **Real-time safety:** no alloc/lock/I/O/throw on the audio thread;
   `ScopedNoDenormals` present; buses checked
   (`realtime-safety-rules.md`).
2. **Sound unchanged** (unless the issue says otherwise):
   golden-reference render compared; no loosened thresholds
   (`DSP_RULES.md` §§6, 9).
3. **State compatible:** parameter IDs / XML tag stable, or versioned
   migration plus old-state test (`agent-workflow.md` §4).
4. **Block/rate audit:** changed block path has a partition-invariance
   case; changed `prepare()`/`reset()` has a reset-equals-fresh case
   (`realtime-safety-rules.md` audit bars).
5. **Scope:** one issue / one PR, no drive-by refactors, no new warnings
   (`agent-workflow.md` §§1–3).
6. **Layers:** no upward includes, no ODR duplicates, engine is the source
   of truth (`architecture-layers.md`).

## Adjacent tooling (not core)

REAPER MCP (`reaper-daemon`), Descript MCP, and the audiolab
loudness/spectrum skill are useful for host-driven testing and analysis,
but they are not part of this repo's workflow. Do not add MCP
dependencies without discussion.
