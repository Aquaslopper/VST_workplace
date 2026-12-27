# Saite — design note

**Concept (the surprise):** an effect that turns any input into tuned,
plucked-string music. The (mono-summed) input continuously excites a bank of
8 feedback comb strings (Karplus-style), each tuned to a note of a chosen
scale. Feed it a kick pattern and it answers with a strummed zither chord in
key; feed it a vocal and a ghost harp shadows it. Vertical "strum" stagger
(deliberate per-string excitation delays up to 250 ms) makes transients
cascade across the strings like a finger strum. Nothing in `plugins/` or
`archive/` does this: the workspace has unpitched reverbs (DeepVerb, PSXVerb),
unpitched multi-tap delay (4delayer), gate (StepGate) and synths — Saite is a
*pitched, scale-quantized resonator bank* driven by the input signal itself.

Engine: `source/SaiteDSP.h` — JUCE-free (stdlib only), `double` state,
templated-free stereo-frame API (the float path converts per sample). Shell:
`source/PluginProcessor.*` — plain `addParameterGroup()` parameters,
**no APVTS** (AGENTS.md caution). Editor: shared `BasePluginEditor`.

## Topology & gain map (audio-safety §2.1/§2.2)

```
inL/inR ─ sanitise ±2.0 ─ mono = ½(L+R) ─► excitation ring (max strum+20 ms)
inL/inR ───────────────────────────────────────────────────────► dry
per string i (mono line, shared write counter):
  read tap (fractional, convex weights w,1−w, sum = 1)
  → in-loop DC blocker (1-pole HP, 15 Hz)          |H| ≤ 1 ∀f
  → in-loop damping (1-pole LP, coeff a∈[0.03,1])  |H| ≤ 1 ∀f
  → × Decay (loop gain, ≤ 0.98) → soft-clip ceiling 0.40  (|out| ≤ |in|, slope ≤ 1)
  → + excitation term: clamp(ExciteGain × excRingTap, ±0.25)
  → sanitise + clamp ±1.0 → write            (construction bound |state| ≤ 0.65)
output tap = damping state; wet = (Σ tapᵢ·panᵢ)/N;  pan = constant-power cos/sin (≤1)
out = OutputGain · ((1−Mix)·dry + Mix·wet)  → sanitise → final clamp [−2, 2]
```

Gain honesty: the only gains > 1 are (a) physical resonant build-up *inside*
the bounded loops — steady state is capped by the 0.40 soft-clip ceiling plus
the 0.25 excitation clamp, never by hidden makeup; worked example, defaults,
sustained sine exactly at string 0: fixed point of
`A = 0.4·tanh(0.85A/0.4) + 0.10` is A ≈ 0.37 — and (b) the explicit Output
knob (±24 dB, default 0 dB). No hidden makeup, AGC, warping or master
saturation. Final clamp is the mandated last-resort guard only.

### Loop-energy argument (audio-safety §1.3)

Per-trip loop magnitude at every frequency and setting:
`|H_tap| = 1` (convex interpolation) × `|H_HP| ≤ 1` × `|H_LP| ≤ 1` × Decay ≤
0.98 × soft-clip slope ≤ 1 ⇒ effective loop gain ≤ 0.98 < 1 everywhere,
including resonant peaks (the one-pole dampener has no resonance), all sample
rates (coefficients derived from physical Hz in `prepare()`), and all
automation endpoints (ramp targets clamped to legal domains in
`setTargets()`). Energy therefore decays after excitation stops; worst-case
tail: lowest string 65.41 Hz (C2, [DEF] MIDI) at Decay 0.98:
t(−60 dB) = ln(1000)/(65.41·|ln 0.98|) ≈ 5.2 s — hence
`getTailLengthSeconds() = 6.0`. DC cannot accumulate (in-loop 15 Hz blocker
per DSP_RULES §3); states are range-guarded each sample (ceiling 2.0,
DSP_RULES §4); no infrasound/ultrasound emphasis (string fundamentals
65 Hz–1.4 kHz, loop damping is lowpass).

## Parameter record (parameter-rules §7) — frozen at v1

All ranges/defaults below are [DESIGN] decisions of this plugin unless tagged
otherwise; they appear here once (engine is source of truth) and are asserted
by the headless suite. XML root tag `"saite"`; IDs version hint 1.

| ID | Name / unit | Type | Range + step | Default | Mapping / DSP meaning | Smoothing |
|---|---|---|---|---|---|---|
| `root` | Root (note name) | Int | 36–72 (MIDI), step 1 | 48 = C3 [DEF] | String 0 pitch; strings ascend by Scale. Displayed as note name (C3, F#2…) | Discrete; retune dip (below) |
| `scale` | Scale | Choice | Major, Minor, Pentatonic Maj, Pentatonic Min, Harmonic Min, Whole Tone, Chromatic (order frozen) | Major | Semitone tables in `SaiteDSP.h`; string i = `deg[i%len] + 12·(i/len)` | Discrete; retune dip |
| `strings` | Strings | Int | 1–8, step 1 | 8 | Active string count; wet normalised by 1/N. Newly active lines zeroed | Discrete; retune dip |
| `decay` | Decay % | Float | 0–0.98 internal (= loop gain as given), continuous, displayed % | 0.85 | Physical loop gain, used verbatim (DSP_RULES §2/§7 analog for resonators; cap is [DESIGN] 0.98). No warping | Linear ramp 20 ms |
| `bright` | Bright % | Float | 0–1 internal, displayed % | 0.50 | Damping coeff a = 0.03^(1−b) ∈ [0.03, 1], geometric [DESIGN]; b=1 ⇒ a=1 exactly (no damping) | Linear ramp 20 ms |
| `excite` | Excite % | Float | 0–1 internal, displayed % | 0.40 | Excitation gain = v × 0.25 [DESIGN max]; term additionally clamped ±0.25 (narrower internal clamp, §2.4 — documented here) | Linear ramp 20 ms |
| `strum` | Strum % | Float | 0–1 internal, displayed % | 0.30 | Total excitation stagger = v × 0.25 s [DESIGN max]; string i delayed by i/(N−1) of it (0 if N=1) | Linear ramp 20 ms |
| `spread` | Spread % | Float | 0–1 internal, displayed % | 0.70 | Pan excursion scale; string i at ±spread across field, constant-power law | Linear ramp 20 ms |
| `mix` | Mix % | Float | 0–1 internal, displayed % | 0.35 | Parallel by design (dry + halo) — deliberate exception to insert-100 % default (§8 record). Exact ends by branch (0 ⇒ dry×Output bit-exact pre-clamp; 1 ⇒ wet) | Linear ramp 20 ms |
| `output` | Output dB | Float | −24…+24 dB, interval 0.01 dB | 0 dB = unity [DEF] | Master trim after mix; dB→gain single helper in DSP header | Linear ramp 20 ms |

No skews: % parameters are linear-in-% (resolution argument recorded:
Decay's musically sensitive region is its top 15 %, reachable — a centre skew
for Decay was rejected to keep "the parameter means what it says" obvious and
testable). No custom remaps. Filter cutoffs: none exposed; the in-loop DNS
blocker (15 Hz) and damping are internal, derived from physical Hz at
`prepare()`, always ≤ 0.45·SR (highest string ≈ 1.4 kHz ≪ limit; damping is
a coefficient, not a cutoff).

Discrete changes (Root/Scale/Strings) apply at the next block boundary with
a 10 ms wet-output triangle dip (5 ms down, 5 ms up, exact 0 at centre,
exact 1 at ends) so retuning a ringing bank cannot click; newly activated
string lines are zero-filled first (bounded work: ≤ 8 lines, only on the
change block). `snapToTargets()` (prepare/state-load path) cancels any
pending dip together with the ramps, so a freshly loaded engine is
bit-identical to a constructed one at the same targets.

## Real-time argument

No allocation/lock/IO/syscall in `processBlock()`: all lines allocated in
`prepare()`; per-block snapshot is a POD `Params` read from cached parameter
atomics (`get()`/`getIndex()` loads, once per block); ramps advance once per
sample (not per channel/string); per-string trig (`cos`/`sin` pan, one
`tanh` soft-clip) is bounded fixed work (≤ 8 strings). Block-size invariance
(B1): `Ramp::setTarget` is a no-op for an unchanged target, so per-block
snapshots with constant parameters render identically at any block size.
Zero latency (no lookahead/oversampling); zero-length and oversized blocks
are no-ops/chunk-free loops (B4). Both float and double paths run the same
`double`-state engine (float converts at the edges), satisfying the
double-state rule.

## Assumptions & worst cases (audio-safety §2.3–2.4)

- Input assumed finite-ish hostile: non-finite or |x| ≥ 128 enters sanitised
  to 0 (bitwise exponent test, `/fp:fast`-safe); large finite input is
  clamped ±2.0 before excitation and by the final guard at output.
- Rates 44.1–192 kHz (engine guards degenerate rates to 44.1 kHz), mono or
  stereo buses (mono duplicated into the stereo frame), any block size.
- Downstream gain (monitor/PA, headphones) is outside plugin control; the
  plugin guarantees only the digital bounds proven here: state ≤ 0.65 by
  construction, wet (pre-Output, Mix=1) steady-state RMS ≤ 0.65, final
  |out| ≤ 2.0, decay to silence after excitation ends.
- Worst cases measured: defaults; Decay/Excite/Bright/max-Output endpoints;
  sustained sine exactly at a string fundamental at max settings (pre-
  registered bound: steady RMS ≤ 0.70 pre-Output, then decay ≥ 50 dB in the
  following 7 s of silence); impulse + long silence at Decay 0.98 / Root 36
  (tail < −50 dB within 7 s, output DC ≈ 0); hostile fuzz (random params per
  block, ±100 / NaN / Inf inputs, block sizes 1…4097, rates 44.1k–192k);
  retune click (max per-sample |Δ| < 0.02 at Mix 100 %); corrupted state
  (processor clamps normalised values via `isSane` + [0,1] before applying).

## Test plan

`tools/headless-test/plugins/Saite/tests.cpp` — standalone JUCE-free suite
(Prophet5 pattern, AGENTS.md §5) asserting the record above: endpoints/
defaults/scale maths, silence→silence, Mix=0 exact dry, decay gate, DC≈0,
subsonic/ultrasonic band energies < −40 dB rel. the fundamental (Hann-
windowed Goertzel band sums in a steady-state window; tail levels are
bounded by the decay gate),
block-size invariance (bit-exact), reset-equals-fresh, rate behaviour (string
fundamental tracked within 3 % at 44.1 kHz and 192 kHz), strum stagger,
hostile-input fuzz. The APVTS-free processor shell is additionally compiled
by the CMake build; host/VST3 validation remains pluginval's job in CI.
