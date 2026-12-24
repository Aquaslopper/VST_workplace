# External references — what was adopted, adapted, or rejected

Curated index of the DSP agent-rule sources surveyed for this repo. Each
entry records the verdict and where the content landed, so future agents
do not re-research the same list. Verdicts: **Adopted** (taken as-is),
**Adapted** (changed to fit this repo), **Rejected** (deliberately not
taken, with reason).

## Dedicated agent-rule docs

- [`surge-synthesizer/sst-basic-blocks` — `doc/AGENTS-SHARED.md`](https://github.com/surge-synthesizer/sst-basic-blocks/blob/main/doc/AGENTS-SHARED.md)
  — **Adapted** → `agent-workflow.md` §§1–4, 6 and the per-block hoisting
  rule in `realtime-safety-rules.md`. Not adopted: `#ifndef` guards (repo
  uses `#pragma once`), `clang-format` in CI (no `.clang-format` yet;
  style rules adopted, formatter deferred), gcc-12 ceiling (repo builds
  MSVC/Windows; the C++20 floor is adopted).
- [`surge-synthesizer/surge` — `AGENTS.md`](https://github.com/surge-synthesizer/surge/blob/main/AGENTS.md)
  — **Adapted** → `architecture-layers.md` (JUCE-free engine),
  `agent-workflow.md` §4 and `parameter-rules.md` §2.3 (`ff_revision` →
  APVTS state versioning; ranges/skews/defaults/choice order freeze with
  the parameter set). Not adopted: fixed parameter set for 1.x (this repo
  allows new parameters in feature PRs, just not in fix PRs);
  warnings-as-errors in CMake (adopted as "no new warnings"; CMake
  `Werror` deferred — MSVC warning-churn risk).
- [`cmajor-lang/cmajor` — `AGENTS.md`](https://github.com/cmajor-lang/cmajor/blob/main/AGENTS.md)
  — **Adapted** → `agent-workflow.md` §1 (generated files). Rejected: CHOC
  style, COM symbol versioning (no COM API here).

## Path-scoped DSP rules

- [`rolandzwaga/krate-audio` — `dsp/CLAUDE.md`](https://github.com/rolandzwaga/krate-audio/blob/main/dsp/CLAUDE.md)
  — **Adapted** → `architecture-layers.md` (layers, ODR, headers),
  `realtime-safety-rules.md` (audit bars B1–B4, recursive-state precision,
  control-rate phase, FTZ/DAZ pinning) and `parameter-rules.md` (physical
  units at every sample rate; exact neutral/endpoint values by branch or
  clamp, not cancelling arithmetic). Not adopted: the 5-layer tree
  verbatim (this repo has 3 layers), Highway/pffft (JUCE DSP instead),
  lint scripts (review-enforced for now).

## Workflow / rule packages

- [`lesliecharlesmusic/plugin-workflow`](https://github.com/lesliecharlesmusic/plugin-workflow)
  — **Adapted** → `agent-workflow.md` §5 (design gate, phase roadmap),
  `DSP_RULES.md` §8 (golden-reference regression) and
  `parameter-rules.md` §2.2 (every automatable parameter smoothed —
  corrected to continuous-per-sample smoothing plus discrete
  crossfading). Not adopted: the 10-skill ceremony and the full
  Implementation-doc gate for fixes.
- [`iPlug3/audio-plugin-dev-skills`](https://github.com/iPlug3/audio-plugin-dev-skills)
  — Reference only. A skill marketplace; the mandatory docs in
  `docs/README.md` remain the source of truth.
- [`orizonaudio/Sineless` agent-guidance PR](https://github.com/orizonaudio/Sineless/pull/1)
  — **Adapted** → `agent-workflow.md` §1 (no push to `main`),
  `architecture-layers.md` (engine as source of truth), `agent-roles.md`
  (reviewer) and `parameter-rules.md` §2.1 (shared numbers defined once;
  levels through shared helpers; "no value" kept distinct from a real
  0). Rejected: NaN-for-no-value as a sentinel (conflicts with
  `/fp:fast`; this repo uses bitwise finite checks), path rules in
  `.claude/rules/` (covered by `architecture-layers.md` + `AGENTS.md`;
  no separate rules dir).
- [`maxbonifacio/Musicable` agent-guidance PR](https://github.com/maxbonifacio/Musicable/pull/80)
  — **Adapted** as a principle: use the repo toolkit (JUCE audio formats,
  headless harness) instead of improvising with ffmpeg/sox. No doc section
  needed beyond this note.
- [`bkohagen/Audio` — `.claude/skills/audio-plugin`](https://github.com/bkohagen/Audio)
  — **Adapted** → `realtime-safety-rules.md` (allocation-trap test) and
  `parameter-rules.md` (stepped controls → `AudioParameterChoice`,
  continuous → `NormalisableRange` with skew/interval/text functions;
  switches/bypass crossfaded bit-exact; 0 % saturation exactly linear
  where clean-at-0 is the design; never change a parameter ID after
  release; lookahead/oversampling latency reporting). Not adopted: its
  "no APVTS" rule — this repo standardises on APVTS (`AGENTS.md` §§4–5);
  its measured allocation/lock warning is recorded in
  `realtime-safety-rules.md`. The skill file itself is not vendored.

## Rule files inside DSP projects

- [`Tracktion/pluginval` — `CLAUDE.md`](https://github.com/Tracktion/pluginval/blob/main/CLAUDE.md)
  — **Adapted** → `realtime-safety-rules.md` and `parameter-rules.md`
  §§2.4, 9 (parameter fuzzing at min/max/default under automation,
  following upstream `ParameterFuzzTests`; CI runs pluginval strictness
  10 on Windows). Corrected overclaim: upstream rtcheck is macOS-only,
  so it is **not** recorded as a CI gate in this repo.
- [`christophhart/HISE` — `CLAUDE.md`](https://github.com/christophhart/HISE)
  and the other real-time-safety `CLAUDE.md` files (`eyalamirmusic/cpp_data_structures`,
  `eyalamirmusic/ScopedMemoryAllocations`, `lfnoise/tzpl`, `moonlitt/engine`,
  `mturnbo/neon-spectrum`, `exterminathan/JUCE-VST-Template`,
  `deadjoe/lunar24`, `felixgeelhaar/resonance`, `blablack/nine-strip`,
  `OpenSauce/nam-rs`, `Taikakim/spectral-forge`, `drewster99/drews-vocoder-toy`)
  — Already covered by `AGENTS.md` §3 + `realtime-safety-rules.md`. No new
  content.

## Parameter-standard provenance

- **JUCE pinned source (tag `8.0.18-security`)** — `juce_NormalisableRange.h`,
  `juce_RangedAudioParameter.h`, `juce_AudioParameter{Float,Int,Bool,Choice}.h`,
  `juce_dsp::Panner`, `juce_dsp::StateVariableTPTFilter` — **Adopted** →
  `parameter-rules.md` §3 (skew power law, symmetric skew, interval
  snapping, custom remap functions, parameter types/attributes) and the
  Q=1/sqrt(2) / pan-rule facts in §4. JUCE fixes mechanics only; no
  musical range or default was taken from it.
- Sources checked for the `parameter-rules.md` rewrite that contain **no**
  numeric parameter standards, so nothing was taken from them for values:
  `cmajor-lang/cmajor` `AGENTS.md`, `christophhart/HISE` `CLAUDE.md`
  (above), `maxbonifacio/Musicable` PR #80 (agent toolkit guidance),
  `iPlug3/audio-plugin-dev-skills` (validator skills), and the
  subagent/skill collections below. `parameter-rules.md` Appendix B is
  the per-source record.

## Agents & skill collections

- `dsp-engineer` / `audio-dsp-engineer` subagents (MultiScoper, timbrex,
  KicksMachine, diapason-tuner-app, ToneForge, daw-pro, ai-mastering,
  CounterVision) — **Adapted** → `agent-roles.md` +
  `.claude/agents/dsp-engineer.md`.
- Skill collections (`the-vibey-project/vibey` `dsp-*`, `mcorbett51090/RavenClaude`
  `audio-dsp-engineering`, ZxWyvern/Rustune, `trak3r-os/track3r-os`
  `rt-optimize`, `kosif199022-jpg/kosif-atlas`) — Reference only; see
  `agent-roles.md`.
- DAW-driving agents (`wretcher207/reaper-daemon`, `descriptinc/descript-mcp`,
  `Audio-Launch/audiolab-claude-plugin`) — Adjacent; see `agent-roles.md`.
  Not adopted as core workflow.
