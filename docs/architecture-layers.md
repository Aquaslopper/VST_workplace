# Architecture layers & header discipline

Adapted from `krate-audio`'s `dsp/CLAUDE.md` (layer model, ODR rule, header
conventions) and Surge XT's JUCE-free engine rule, scaled down to this
repo's three layers. krate's CI lint scripts are not adopted; the include
rules below are enforced by review and by headless-test compilation.

## Layers

| Layer | Folder | May include | Must never include |
|---|---|---|---|
| 0 shared UI | `shared/source` | JUCE GUI/audio, stdlib | `plugins/*`, `tools/*` |
| 1 plugin DSP | `plugins/<Name>/source/*DSP.h` | stdlib; JUCE DSP (existing) or stdlib only (new, see below) | editor/UI headers, other plugins |
| 2 plugin shell | `plugins/<Name>/source/PluginProcessor.*` | layers 0–1, JUCE processors | `tools/*` |
| tests (not shipped) | `tools/headless-test/` | layers 0–2 via stubs | — (never linked into plugins) |

- `shared/` never depends on a plugin. A plugin depends on `shared`
  (`PluginUI`), never the reverse.
- DSP headers never include editor/UI headers. Editor headers are never
  included by DSP.
- Same-layer includes are allowed if they form no cycle. No include cycles,
  ever.
- `tools/headless-test` stubs are test-only; never copy stub code into
  `plugins/`.

## JUCE-free DSP headers (new engines)

- New DSP engines SHOULD live in a JUCE-free header
  (`plugins/<Name>/source/<Name>DSP.h` including only the standard library:
  `<algorithm>`, `<cmath>`, `<cstdint>`, etc.), templated on `float`/`double`
  like `EchoEchoDSP.h`, so headless tests compile with plain `g++`
  (`AGENTS.md` §5, `tools/headless-test/README.md`).
- Existing JUCE-coupled headers (e.g. `EchoEchoDSP.h` includes
  `juce_audio_basics`/`juce_dsp`) are grandfathered; do not refactor them to
  JUCE-free as a drive-by. Refactor only when the issue asks for it.
- The engine is the source of truth: parameter defaults and ranges live
  once in the DSP/processor; the editor reads them. Never duplicate a
  constant (range, default, curve) in editor code. If editor and DSP
  disagree, the DSP wins and the editor is fixed.

## ODR prevention

Two classes with the same name in the same namespace are silent undefined
behaviour (garbage values, mystery test failures). Before creating ANY
class or struct, search first:

```sh
grep -rn "class ClassName\|struct ClassName" plugins/ shared/
```

Also check `shared/source` and `docs/juce-dsp-catalog.md` for an existing
component before adding one. Prefer reusing a `juce::dsp` primitive over a
new class.

## Header discipline

- Small DSP helpers: header-only (templates, inline). Heavy non-template
  bodies: `.cpp`. Prefer adding to a narrow header over a widely-included
  one (rebuild cost).
- Every test executable's `main()` must pin its environment: enable
  FTZ/DAZ (via `juce::ScopedNoDenormals` or the platform equivalent) so
  results do not flip between CI runners and CPUs.
- Scratch buffers: `alignas(32)` for AVX / `alignas(16)` for SSE where
  hand-allocated. Prefer JUCE-owned buffers (`AudioBuffer`, `DelayLine`),
  which handle alignment. Never hand-roll SIMD; no raw intrinsics
  (`agent-workflow.md` §3).
