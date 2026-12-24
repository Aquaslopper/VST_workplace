# Parameter Rules — general parameter standard

This is the general parameter standard for every plugin in this
repository. It defines how parameter types are ranged, defaulted,
skewed and mapped, so that no plugin invents its own conventions —
and, just as importantly, so that no value is presented as a
standard when no source actually fixes it.

> **Status:** this revision replaces the previous version of this
> file in full. The previous numeric table is withdrawn. Its ranges,
> defaults, skew centres and formulas were copied from a single
> in-development plugin's parameter layout and re-labelled as
> general "convention" / "practice" / "manual + code". None of those
> numbers is a standard, and none of them is carried over below
> unless a source in §1 independently supports it. Appendix A lists
> each withdrawn claim and why it was wrong.

## 1. Sources and basis tags

Every statement and value in this file carries a basis. If a value
has no basis, it does not belong in a plugin either.

| Tag | Meaning |
|---|---|
| **[JUCE]** | Verified in the JUCE source this repo pins (`8.0.18-security`; see `tools/headless-test/README.md`): `juce_NormalisableRange.h`, `juce_RangedAudioParameter.h`, `juce_AudioParameter{Float,Int,Bool,Choice}.h`, `juce_dsp::Panner`, `juce_dsp::StateVariableTPTFilter`. JUCE fixes mechanics only — never a musical range or default. |
| **[DEF]** | Definitional mathematics: dB, %, ratios, semitone/cent, note-value fractions, Nyquist, geometric mean. |
| **[REPO]** | A rule already adopted in this repo: `AGENTS.md` §6 (labels/units) and §7 (safety), `docs/DSP_RULES.md`, `docs/realtime-safety-rules.md`, `docs/agent-workflow.md` §4. Repo rules bind this repo; they are not claimed as industry law. |
| **[SRC]** | An external source named inline (Surge shared rules, krate-audio, bkohagen `audio-plugin` skill, plugin-workflow, Sineless, pluginval). Full provenance: `docs/external-references.md`. |
| **[DESIGN]** | No source fixes the value. It is a per-plugin design decision that **must** be recorded, with a reason, in the plugin's parameter record (§7). Presenting a DESIGN value as a universal standard is the failure this revision exists to remove. |

Authority order for a parameter value: the plugin's own design
record (for DESIGN values) → this file → the tagged source. JUCE
mechanics always win over memory: re-read the pinned
`juce_NormalisableRange.h` before using skew, symmetric skew,
interval snapping or custom remap functions.

Out-of-scope sources, checked for this revision and containing **no**
numeric parameter standards (nothing was taken from them):
CMajor `AGENTS.md`, HISE `CLAUDE.md`, the Musicable agent-guidance
PR (it points agents at an audio toolkit), the iPlug3 validator
skill marketplace, and the subagent/skill collections listed in
`docs/agent-roles.md`. See Appendix B.

## 2. Universal rules (all parameters)

### 2.1 One definition, physical units, exact neutrals

- A shared number is defined **once**, with a comment saying what it
  measures and why it has its value; help text, editor and DSP read
  that one definition [SRC: Sineless `CLAUDE.md` — "numbers the engine
  and UI share are defined once"; the engine is the source of truth].
  Range, default, curve and unit conversion live in one place
  (processor/DSP); the editor never duplicates a constant
  [REPO: `architecture-layers.md`].
- Parameter values are in **physical units** (Hz, ms, dB, ratios,
  notes) at every sample rate 44.1–192 kHz. Never define a parameter
  in samples or per-sample constants; derive sample-domain values
  from the physical value in `prepare()` [SRC: krate-audio
  `dsp/CLAUDE.md`, bar B2]. The exceptions are values the host itself
  defines in samples (reported latency, §4 "Lookahead").
- Level conversions (dB↔gain, %↔unit, floors, formatting) go through
  one shared helper per plugin, not ad-hoc `log10`/divisions at each
  call site [SRC: Sineless]. In this repo that is e.g.
  `juce::Decibels::decibelsToGain` in the template plugin [REPO:
  `plugins/PassThrough`].
- A value that must be exact at a neutral point or an endpoint
  (0 %, 0 dB, centre, mix ends, bypass) is produced by a **branch or
  clamp**, never by arithmetic that cancels in IEEE floating point
  [SRC: krate-audio `dsp/CLAUDE.md`, fast-math table — under
  reassociation/FMA the cancelling form is off by ~1e-8 at exactly
  the point the user expects silence/unity].
- Do not use 0 as a "no value" sentinel inside DSP state. "No
  measured value" is a distinct state from a real 0 (0 dB, 0 amount)
  [SRC: Sineless — NaN-for-no-value **rejected for this repo**
  because Release uses `/fp:fast` (`AGENTS.md` §7); keep the
  distinction, use an explicit validity flag/state instead].

### 2.2 Reading, smoothing, crossfading

- Read each parameter **once per block** via the cached raw atomic
  pointer (`getRawParameterValue`), relaxed load for independent
  scalars; never a string lookup or a ValueTree read on the audio
  thread [REPO: `realtime-safety-rules.md`; SRC: bkohagen —
  "parameters are read once per block via atomic loads"].
- Every **continuous, audible** parameter is smoothed per sample
  (`juce::SmoothedValue`, `dsp::Gain` ramps, or processor-internal
  ramps): `setTargetValue()` once per block, `getNextValue()` per
  sample, and the returned value is actually used in the DSP. A
  declared smoother that is never advanced is a dead parameter, not
  smoothing [SRC: plugin-workflow — "every automatable parameter is
  smoothed", corrected here: see next bullet; SRC: bkohagen].
- **Discrete** parameters (bool, choice, stepped int) are not
  smoothed with a `SmoothedValue` (a half-way ramp value is not a
  legal state). Switches and mode changes are **crossfaded** over a
  short, design-chosen time, and bypass must settle bit-exact to the
  (latency-aligned) dry signal — use an exact-at-the-ends crossfade,
  not `out + b*(dry-out)` [SRC: bkohagen]. Keep filters/detectors
  running while their feature is off so re-enabling does not glitch
  [SRC: bkohagen].
- Ramp/smoother *state* that updates from its own previous value
  every sample is `double` where the API allows
  (`SmoothedValue<double>`): the per-sample step shrinks ~4× from
  44.1 kHz to 192 kHz and falls below `float` resolution otherwise
  [SRC: krate-audio; REPO: `realtime-safety-rules.md`].
- Ramp durations are [DESIGN] (record them). A ramp that is too slow
  makes a knob feel laggy; too fast reintroduces zipper noise. The
  template plugin's verified instance is in §8.
- A parameter change must not restart control-rate phase at block
  boundaries: LFO/modulation clocks tick at the same absolute sample
  whatever the host block size [REPO: `realtime-safety-rules.md`
  bar B1, from krate-audio].

### 2.3 Compatibility: the parameter set is frozen once shipped

Adapted from Surge (`AGENTS.md` + `sst-basic-blocks/doc/AGENTS-SHARED.md`) [SRC]:

- Old sessions/presets must keep loading **and sounding the same**.
  Parameter IDs, the XML root tag, **ranges, skews/mappings,
  defaults, choice lists and their order, and units** are all part
  of saved state: the host stores the normalised value, so changing
  any of them changes what an old session sounds like at the same
  stored position.
- Do not add, remove or reorder parameters — or change a range,
  skew, default or choice order — in a fix PR. This repo allows new
  parameters in a *feature* PR (unlike Surge XT 1.x, which freezes
  its set entirely); a shipped plugin's set still never changes
  silently [REPO: `agent-workflow.md` §4].
- A change to saved state needs a version bump, a migration/load
  path for the old form, and a test that loads the old form
  [SRC: Surge `ff_revision` discipline, adapted to APVTS state +
  `ParameterID` version hints; REPO: `DSP_RULES.md` §8,
  `agent-workflow.md` §4]. ID changes are never a drive-by.
- Do not change the sound of existing patches unless that is the
  point of the issue; bugfix PRs must be golden-reference clean
  [SRC: Surge shared rules; REPO: `DSP_RULES.md` §8].

### 2.4 Ranges are user limits; safety bounds are separate

- The parameter range is what the host/UI may legitimately request.
  Range maxima are hard limits: `convertTo0to1` clamps out-of-range
  input to `[0,1]` [JUCE] — so a too-narrow range silently truncates
  automation, and a too-wide range must be made safe inside the DSP.
- Inside the DSP, clamp to the design's legal/physical domain:
  finite checks and magnitude clamps, not `std::isnan`/`isinf` under
  `/fp:fast`; filter cutoff strictly below Nyquist (`<= sampleRate *
  0.45`) [REPO: `AGENTS.md` §7]. If an internal clamp is narrower
  than the parameter range, that clamp *is* part of the mapping —
  document it in the parameter record; do not let it silently
  redefine an endpoint.
- Every parameter, at min/max/default and under random host
  automation, must produce finite, bounded output (the final
  `[-2.0, 2.0]` safety clamp is [REPO: `AGENTS.md` §7], not a
  substitute for per-parameter sanity). Parameter fuzzing is an
  upstream pluginval test category [SRC: pluginval
  `ParameterFuzzTests`]; replicate the endpoint cases in the
  plugin's headless suite [REPO: `tools/headless-test/README.md`].
- There is **no universal rule that feedback-like controls stop at
  100 %.** Self-oscillation (delays run to/over unity, resonant
  filters) is a legitimate, widely used design point. What is
  mandatory everywhere is a *bounded loop* (soft-clip/limit inside
  the loop, state sanitisation, output safety clamp). The one
  narrower rule in this repo is scoped: **feedback-delay** plugins
  follow `DSP_RULES.md` rules 2 and 7 (feedback parameter stops at
  unity; loop bounded by the feedback-product soft-clipper)
  [REPO]. Other feedback/resonance parameters state their own bound
  and protection in the parameter record [DESIGN].

### 2.5 Labels, units, text conversion

[REPO: `AGENTS.md` §6, kept; JUCE attributes via [JUCE] below]

- Level/gain/threshold/ceiling: `dB` (never `dBFS`, never raw linear
  0.0–1.0 unless the parameter *is* a percentage/ratio).
- Frequency: `Hz`, switching cleanly to `kHz` above 1000 Hz or kept
  consistently in Hz with proper formatting.
- Time: `ms` (or `s` above 1000 ms).
- Ratio: `X:1` (`Inf:1` for limiting).
- Mix/depth: `%`. Q/bandwidth: `Q` dimensionless. Width: `%`.
  Pan: `L`/`C`/`R` (`50L`, `C`, `50R`).
- Names: short, classic-hardware/DAW words (`Threshold`, `Ratio`,
  `Attack`, `Release`, `Makeup`, `Drive`, `Mix`, `Ceiling`, `HPF`,
  `LPF`). No DSP jargon in user-facing labels.
- Provide `withStringFromValueFunction` / `withValueFromStringFunction`
  and `withLabel(displayUnit)` so hosts show and parse the same text
  the editor shows [JUCE: `RangedAudioParameterAttributes`]. A
  display-only readout is **not** a parameter: publish it to the UI
  via atomics/FIFO, never as an automatable parameter
  [REPO: `realtime-safety-rules.md`].

## 3. JUCE mechanics (verified against pinned source)

All of §3 is [JUCE] `juce_NormalisableRange.h` (tag
`8.0.18-security`) unless stated otherwise. Read it before relying
on memory.

### 3.1 The skew mapping is a power law — it is **not** a logarithmic taper

Non-symmetric skew, no custom remap functions (the common case):

```
convertFrom0to1(x):  p = clamp(x, 0, 1)
                     if skew != 1 && p > 0: p = exp(log(p) / skew)
                     return start + (end - start) * p
convertTo0to1(v):    p = clamp((v - start) / (end - start), 0, 1)
                     return skew == 1 ? p : pow(p, skew)
setSkewForCentre(c): skew = log(0.5) / log((c - start) / (end - start))
                     // jasserts start < c < end; sets symmetricSkew = false
```

Consequences:

- `convertFrom0to1(0.5) == centre` by construction. A centre at the
  arithmetic midpoint gives `skew == 1` (exactly linear — calling
  `setSkewForCentre(midpoint)` is a no-op and documents nothing).
- Centre below midpoint ⇒ `skew < 1`: the low end gets more knob
  travel (finer resolution low, coarser high). Above midpoint,
  the reverse [JUCE doc comment].
- **Correction of the previous version:** a skewed
  `NormalisableRange` does **not** give equal knob steps = equal
  ratios. It is a power curve in normalised space. Arithmetic
  illustration (not a prescribed range): range 1–1000, centre 100
  ⇒ skew ≈ 0.30, and ten equal knob steps give ratios
  ≈ 1.5, 3.9, 3.4, 2.5, 2.1, 1.8, 1.7, 1.6, 1.5, 1.4 — nowhere near
  equal. The previous version's old frequency example was not even
  at its own claimed centre: the geometric centre of 100–12000 Hz
  is √120000 ≈ 1095 Hz, not 1000 Hz [DEF].
- If a control genuinely needs equal-per-octave/decade travel
  (true logarithmic taper for frequency/time), skew alone cannot
  provide it. Use JUCE custom remap functions
  (`convertFrom0To1Function` / `convertTo0To1Function`, which then
  *replace* the skew formula entirely), accepting that host
  automation resolution follows your function [JUCE]. Or use a
  power skew knowingly and record it as a power skew [DESIGN].

### 3.2 Symmetric skew, interval, custom functions

- `symmetricSkew` applies the skew from the middle of the range to
  each end [JUCE]. It is the tool for resolution around a centre
  value (bipolar controls, gain around 0 dB). `setSkewForCentre`
  forces it off, so symmetric skew must be set via the `skew` +
  `symmetricSkew` fields/constructor. The previous version never
  mentioned it and wrongly stated bipolar controls have "no skew".
- `interval` snaps raw values: `snapToLegalValue` rounds to
  `start + interval * floor((v-start)/interval + 0.5)`, clamped to
  `[start, end]` [JUCE]. `getNumSteps()` derives from the interval
  [JUCE: `RangedAudioParameter`]. Record the step for every
  parameter (§7); the previous version omitted steps entirely.
- Custom remap/snap lambdas override skew and interval
  respectively [JUCE]. Changing any mapping function after release
  is a §2.3 state change.
- A skew centre must be strictly interior. JUCE expresses this as
  `jassert` (debug-build only): in Release an endpoint centre is
  not "rejected", it computes `log(0)`/division by zero into
  garbage. Treat interior as a hard design rule, and test it —
  releases do not assert for you.

### 3.3 The four JUCE parameter types

| JUCE type | Values | Steps / discrete | Notes |
|---|---|---|---|
| `AudioParameterBool` | `false`/`true`; internal range `{0, 1, 1}` [JUCE] | 2 steps, discrete | Default is whatever the constructor says; JUCE's example uses `false`, which is an example, not a standard [JUCE]. |
| `AudioParameterChoice` | index into a `StringArray`; `getIndex()` rounds the stored float [JUCE] | one step per choice, discrete | **List order is saved state** (§2.3). Never insert/remove/reorder after release without a version bump + migration. Stepped hardware-style controls → Choice [SRC: bkohagen]. |
| `AudioParameterInt` | integer min…max [JUCE] | step 1 | Counts, semitones, steps, voices. If the int indexes a table (divisions, oversampling factors), document the table; a Choice with text labels is usually clearer for the user [DESIGN]. |
| `AudioParameterFloat` | `NormalisableRange` (§3.1) [JUCE] | from `interval`; continuous if 0 | The default choice for continuous controls [SRC: bkohagen]. |

Common attributes [JUCE: `RangedAudioParameterAttributes`]:
label/unit, category, meta (non-automatable host parameters),
automatable, inverted orientation, string-from-value and
value-from-string functions. `ParameterID { stringID, versionHint }`
— the string ID is the saved-state key and must never change after
release [REPO: `AGENTS.md` §4; SRC: bkohagen — "never change any
parameter ID after release"].

## 4. Parameter types

Ranges/defaults marked [DESIGN] have **no universal value**. The
"Default" column gives a default only where the neutral point is
definitional or a named repo/source rule fixes it.

| Type | JUCE type | Range / unit | Default | Taper / mapping | Basis |
|---|---|---|---|---|---|
| Bool / toggle | Bool | on/off | [DESIGN] — must be safe/transparent on load (§2.2, §2.4); `false` unless the feature *is* the plugin's point | discrete; crossfade on change | JUCE mechanics; default DESIGN |
| Choice (mode, type, waveform, quality) | Choice | index order = saved state | [DESIGN] — the safe/cleanest mode; record if not index 0 | discrete; crossfade on change | JUCE; SRC bkohagen (stepped → Choice) |
| Int / stepped | Int (or Float+interval) | per function | [DESIGN] | step = the integer; record mapping if it indexes a table | JUCE |
| Continuous generic | Float | per function, physical unit | [DESIGN] | linear unless resolution argues otherwise (§3) | JUCE; DESIGN |
| Time — envelope (attack, release, hold) | Float | ms/s per stage | [DESIGN] per stage | resolution concentrated at short times usually wanted: power skew or true log taper; centre is a resolution choice, not a constant | DESIGN; unit REPO §6 |
| Time — delay / pre-delay | Float | ms/s | [DESIGN] | as above; smoothing/interpolation behaviour is DSP design (see `DSP_RULES.md` for feedback delays) | DESIGN; REPO `DSP_RULES.md` |
| Time — glide / portamento | Float | ms (time) or s/octave-style rate — pick one, record it | [DESIGN]; neutral = instantaneous only if the design defines it | as above | DESIGN |
| Lookahead | Float | ms (physical) | [DESIGN] | ms→samples derived in `prepare()`; **implies latency**: report exact, constant latency via `setLatencySamples()` in `prepare()` only, and delay dry/bypass by the same amount or Mix/Bypass comb-filter | SRC bkohagen; REPO realtime B2 |
| Tempo-synced time | Choice of division × tempo | division labels ("1/4", "1/4T", …) | [DESIGN] | seconds = noteFraction · 240 / BPM [DEF: whole note = 4 beats × 60/BPM]; triplet = ×⅔, dotted = ×3⁄2 [DEF]. Division *list* is DESIGN (no source fixes "11 divisions" or any smallest division). Handle BPM ≤ 0 / no transport → recorded fallback (free time) | DEF formula; list DESIGN |
| Frequency — generic | Float | Hz (display kHz > 1000) | [DESIGN] | power skew or true log taper (§3.1 — do not call a skew "logarithmic" unless the mapping is) | REPO §6 labels; DESIGN values |
| Filter cutoff | Float | Hz, always clamped `< Nyquist` in DSP (≤ 0.45·SR [REPO §7]) | [DESIGN] | as frequency; 20 Hz–20 kHz appears in `AGENTS.md` §6 only as an *example* of log scaling, not as a prescribed range | REPO §6/§7; JUCE |
| Filter Q | Float | dimensionless `Q` | `0.71` ≈ 1/√2, the Butterworth (maximally flat) value [DEF; REPO §6]. For `juce::dsp::StateVariableTPTFilter` JUCE itself documents 1/√2 as the standard 12 dB/oct point and uses it as the member default [JUCE] | UI may expose Q directly, or a Resonance % that maps to Q — the %→Q endpoints/curve are DESIGN and must be recorded. No source fixes max Q = 8 or a mandatory exponential law (see `docs/juce-dsp-catalog.md` correction) | DEF/JUCE for 0.71; DESIGN for % mapping/max |
| Filter resonance (self-oscillating designs) | Float | per topology | [DESIGN] | cap only where the design requires non-self-oscillation; if self-oscillation is the point, gain-compensate and record it [REPO §7] | REPO §7; DESIGN |
| Percent, unipolar | Float | 0–100 % *display*; internal unit may be 0–1 — pick one definition (§2.1) | [DESIGN] per function | linear unless recorded otherwise. "%" is definitional (÷100) [DEF]; there is no JUCE `percentToUnit` API — conversion helpers are per-plugin code and must be defined once | DEF/JUCE; DESIGN default |
| Bipolar amount/offset | Float | internal −1…1, −100…100 %, or dB — pick one | 0, **exact by branch** (§2.1) where 0 means "no offset" by definition | linear, or symmetric skew for centre resolution (§3.2) | DEF neutral; SRC krate exactness |
| Feedback (loop gain) | Float | per effect — see §2.4 | [DESIGN] | gain used as given; skew (if any) changes resolution only, never the gain meaning | DESIGN; feedback-*delay* cap is REPO `DSP_RULES.md` §§2,7 only |
| Drive / saturation amount | Float | % or dB-pre-gain *or* shaper parameter — pick one and record it | 0 **iff** the design defines 0 as clean/linear — then 0 must be exactly linear by branch [SRC bkohagen: "offer a 0 % setting that is exactly linear" for zero-latency saturation]. Tube-style stages voiced dirty at minimum are legitimate if recorded | mapping %→internal is DESIGN. **No source fixes +12/+18 dB maxima**; maximum is a DESIGN value bounded by §2.4 safety | SRC bkohagen (0% linear); DESIGN maxima |
| LFO rate | Float | Hz, free *or* tempo-synced mode (separate Choice) | [DESIGN] | as frequency | DESIGN |
| Modulation amount / depth | Float | **in the destination's unit**: cents (pitch), %/fraction (time, gain), Hz (frequency), dB (gain) | 0 = no modulation, exact by branch | unipolar vs bipolar (offset) is DESIGN — record it. Max depth (how many cents/%/Hz at 100 %) is DESIGN; no source fixes e.g. "±2 % of delay time" | DEF units; DESIGN depth |
| Modulation source/destination/waveform | Choice | per design | [DESIGN] | discrete; crossfade/step per design | JUCE; DESIGN |
| Dry/Wet / Mix | Float | 0–100 % | REPO §6: 100 % on insert effects **unless parallel by design**. A send/return topology (wet-only) is a different design — state which (§8 record) | law is DESIGN: linear sum vs equal-power crossfade sound different (define ends exactly, §2.1–2.2); if wet path has latency, delay dry to match (Lookahead row) | REPO §6; SRC bkohagen |
| Pan | Float | internal −1…1 [JUCE `dsp::Panner`: `setPan` −1…1] | 0 = centre, exact | law is a choice, not "linear": JUCE `Panner` offers the rules `balanced`, `linear`, `sin3dB`, `sin4p5dB`, `sin6dB`, `squareRoot3dB`, `squareRoot4p5dB` [JUCE]. Record the rule. Display `L/C/R` [REPO §6] | JUCE/DEF; rule DESIGN |
| Stereo width | Float | % with definitional anchors **0 % = mono, 100 % = normal, 200 % = wide** [REPO §6] | 100 % (the "normal" anchor) [REPO §6] | mapping beyond the anchors (e.g. behaviour >200 %) is DESIGN and must be recorded | REPO §6 |
| Spread / diffusion amount | Float | per effect | [DESIGN] | What "spread" moves (tap spacing? diffusion coefficient? stereo angle?) is effect-specific — define it in the record. No universal "coefficient stays constant" rule exists | DESIGN |
| Gain / trim (dB) | Float | dB, per device | 0 dB = unity [DEF] | linear **in dB** (taper straight in the dB domain); fine resolution around 0 dB via symmetric skew/interval is the usual intent [REPO §6] | DEF; REPO §6 |
| Threshold | Float | dB (relative to a stated reference — record it) | [DESIGN] | linear in dB | DEF unit; DESIGN value; name REPO §6 |
| Ceiling | Float | dB, ≤ 0 dBFS for a limiter ceiling [DEF: 0 dBFS is full scale] | [DESIGN] | linear in dB | DEF/REPO §6; DESIGN value |
| Ratio | Float | `:1`, `Inf:1` display for limiting [REPO §6] | 1:1 = no dynamics, exact by branch [DEF] | linear-in-ratio vs log-in-ratio is DESIGN; record it | REPO §6/DEF |
| Knee | Float | dB | 0 dB = hard knee [DEF] | linear in dB | DEF/DESIGN |
| Makeup gain | Float | dB | 0 dB [DEF]; auto-makeup is a separate design feature — record which | as Gain (dB) | DEF; name REPO §6 |
| Ducking / envelope amount | Float | % or bipolar, per design | 0 = no ducking, exact if so defined | The follower's own attack/release are **separate time parameters** (envelope rows above) — do not bury detector timing inside one amount knob. Side-chain source/routing is DESIGN | DESIGN |
| Pitch transpose | Int | semitones (1 semitone = 1/12 octave [DEF]) | 0 | stepped by definition | DEF/JUCE |
| Detune / fine tune | Float | cents (1 cent = 1/100 semitone [DEF]) | 0, exact | linear in cents is linear in log-frequency [DEF] | DEF |
| Pitch-bend range | Int/Choice | semitones | [DESIGN] | stepped | DESIGN |
| Pulse width | Float | % of period [DEF] | [DESIGN] (50 % is the symmetric-wave point by definition, not a universal default) | linear in % | DEF; DESIGN default |
| Unison count / detune / spread | Int + Float (cents/% ) | per synth | [DESIGN] | detune/spread units as above | DESIGN |
| Oversampling / quality | Choice (`Off`, `2×`, `4×`, …) + labels | per design | [DESIGN] — the shipping default is a quality/latency decision | discrete; changing factor changes latency: recompute in `prepare()`/`setLatencySamples()`, never mid-stream except as bkohagen prescribes (latency constant while playing) [SRC] | SRC bkohagen; DESIGN list |
| Bypass (plugin's own, if any) | Bool | on/off — note inversion vs "IN" switches | effect **on** (bypass off) unless the design states otherwise | crossfade to bit-exact latency-aligned dry (§2.2); prefer host bypass (`getBypassParameter`) where the format supports it [SRC bkohagen] | SRC bkohagen; DESIGN default |

Notes on rows the previous version got wrong in principle, not
just in numbers: modulation depth is not "relative, never
absolute" (cents and Hz depths are absolute physical units — §2.1);
a percent parameter's internal range may be 0–1 with % only in the
text function [JUCE example]; and "spread", "ducking" and
"diffusion" are effect-specific control *names*, not universal
types with a shared law.

## 5. Choosing a skew centre (procedure)

1. Decide the raw range and unit first [DESIGN + §2.1]. A skew
   cannot rescue a wrong range.
2. Decide where knob travel/resolution is most valuable. The skew
   centre is the raw value at knob centre (0.5) — pick *that value*
   where the user needs the finest control, then call
   `setSkewForCentre(centre)` [JUCE].
3. Verify: centre strictly interior (§3.2), centre ≠ midpoint
   unless linear is intended, and print `convertFrom0to1` at
   0/0.25/0.5/0.75/1 in the design note so reviewers see the actual
   curve. Do not describe a power skew as "logarithmic" (§3.1).
4. For bipolar/centre-valued controls, consider symmetric skew
   (§3.2) instead of `setSkewForCentre`.
5. Record range, interval, skew mode + centre (or custom function),
   and the reason (§7). Changing any of it later is §2.3.

## 6. Feedback-delay parameters in this repo

Scoped exception to §4's "no universal feedback cap" [REPO]:
plugins implementing the canonical feedback-delay architecture in
`docs/DSP_RULES.md` rules 1–5 additionally follow its rules 2 and 7
(feedback parameter 0–100 % used as given; loop bounded physically
by the feedback-product soft-clipper; every channel's total loop
gain bounded by the documented design). Those rules bind *feedback
delays in this repo*; they do not make "feedback stops at 100 %"
a law for filters, resonators or other effects (§2.4).

## 7. Parameter record (required per plugin)

Every plugin keeps a parameter record — in its design note
(`docs/agent-workflow.md` §5) or a per-plugin doc — instantiating
this standard. One row per parameter:

| Field | Content |
|---|---|
| ID | `ParameterID` string + version hint. Frozen after release (§2.3). |
| Name / label / unit | §2.5. |
| JUCE type | Float / Int / Bool / Choice (§3.3). |
| Range + step | start, end, `interval` (or int min/max, or choice list **in order**). |
| Default | value + basis tag (§1). |
| Mapping | linear / power skew centre / symmetric skew / custom function + reason; %↔unit or dB↔gain conversion definition (the one place, §2.1). |
| DSP meaning | what the DSP does with the raw value; neutral point and how exactness is achieved (§2.1); any internal clamp narrower than the range (§2.4). |
| Smoothing | smoother/crossfade kind + ramp duration, or "none — discrete, applied at block boundary" with reason. |
| State impact | none, or version bump + migration + old-form test (§2.3). |

A value that appears in no source and is not a recorded [DESIGN]
decision is invented — do not do that.

## 8. Verified instantiation: the template plugin

The only in-repo instantiation verified against code for this
revision is the template every new plugin copies [REPO: `README.md`
workflow step 1] — `plugins/PassThrough`:

- `gain`: `AudioParameterFloat`, ID `"gain"` (v1), name "Gain",
  range −24…+24 dB, interval 0.01 dB, **linear (no skew)**,
  default 0 dB, label `"dB"`, APVTS root tag `"passthrough"`
  (all frozen per §2.3). Source: `createParameterLayout()` in
  `plugins/PassThrough/source/PluginProcessor.cpp`.
- Smoothing: linear `SmoothedValue`, 0.02 s ramp, initialised from
  the parameter in `prepareToPlay()` (same file). This ramp time is
  this plugin's [DESIGN] record, not a repo-wide constant.

New plugins replace this record with their own (§7); they do not
inherit PassThrough's −24…+24 dB range as a standard.

## 9. Testing checklist for parameter changes

- Endpoints, default and skew centre verified against the record
  (range/step/default/mapping are tested, not eyeballed) [REPO
  pattern: `tools/headless-test/plugins/<Name>/tests.cpp`].
- Finite, bounded output at every parameter's min/max/default and
  under automated sweeps (§2.4; pluginval-style fuzzing [SRC]).
- Neutral points exact: bypass/mix-0 %/amount-0 % produce the
  documented clean/unity result (§2.1–2.2) [SRC bkohagen tests].
- State round-trip: save → load → same values and same render;
  old-form load test after any §2.3 version bump [SRC Surge].
- Block/rate audit bars B1–B4 for the changed path [REPO:
  `realtime-safety-rules.md`].
- A parameter that does nothing (smoother never advanced, value
  read but unused) is a failed test, not a silent knob (§2.2).

## Appendix A — Correction log (previous version → this revision)

| Previous claim | Verdict | Correction |
|---|---|---|
| Time 1–1000 ms / default 250 / centre 100 is the standard; same-number rows for frequency (100–12000 Hz / 1000 Hz), LFO rate (0.02–20 Hz / 1 Hz), feedback (50 %), spread (50 %) | One plugin's layout presented as general law; no source | All such values → [DESIGN] per-plugin record (§4, §7). The file's own provenance ("Manual + code") pointed at that one plugin. |
| Skew gives a "logarithmic taper (equal knob steps = equal time ratios)"; frequency centre is "the geometric centre" | False. JUCE skew is a power law (§3.1); ratios are unequal (worked example), and 1000 Hz was not even the geometric centre (≈1095 Hz) of its range | §3.1–3.2: power law stated exactly; true log taper needs custom remap functions; symmetric skew documented (previously missing). |
| "Centring a percent skew on its default is a no-op numerically" | False unless the default is the midpoint. Feedback centre 50 on 0–100 *is* the midpoint (skew = 1) — the one case where it is a no-op, presented as if general | §3.1, §5: centre = value at knob centre; midpoint centre ⇒ linear. |
| Skew centre "JUCE asserts otherwise" (as if enforced) | Half-true: `jassert` is debug-only; Release computes garbage | §3.2: interior is a design/test rule, not a runtime guard. |
| Resonance: `Q = 0.7071·(8/0.7071)^norm` as the standard mapping | Max Q = 8 and the exponential law appear in no source; JUCE fixes only Q = 1/√2 as the standard/Butterworth point for its SVF | §4 Q/resonance rows: 0.71 kept [DEF/JUCE/REPO §6]; %→Q mapping → [DESIGN]. Matching correction in `docs/juce-dsp-catalog.md`. |
| Drive maxima "+12 dB overdrive / +18 dB distortion / +12 dB asymmetric tube" | Invented precision, no source | §4: mapping and maximum are [DESIGN]; only "0 % exactly linear *if* clean-at-0 is the design" is sourced [bkohagen]. |
| Sync divisions "1/128…½, 11 divisions", default 1/4, "offset index 0 = no offset" | One plugin's choice list + offset convention as universal | §4: formula kept [DEF]; list, default and offset semantics → [DESIGN]; bpm≤0 fallback required. |
| LFO amount "±2 % of delay time at 100 %" | One plugin's wobble depth as universal | §4: depth unit = destination unit; max depth → [DESIGN]. |
| "Modulation depth is relative, never an absolute sample count" | Wrong as stated (cents/Hz depths are absolute; sample counts are the banned form for a different reason) | §2.1 physical-units rule; §4 destination-unit rule. |
| "No over-unity ranges on feedback-like controls" / feedback stops at 100 % universally | Over-generalised from the repo's feedback-*delay* rule | §2.4 + §6: universal requirement is a bounded loop; the unity cap binds only this repo's feedback delays [REPO]. |
| Engine `sanitize()` bounds "may be wider, never narrower"; helper `percentToUnit` | Names from one plugin's code, presented as general architecture/APIs (neither exists in JUCE or shared code) | §2.1/§2.4: one-definition rule + documented-clamp rule, no borrowed symbol names. |
| Dry/wet defaults "100 % send / 50 % insert"; pan "linear law" | Contradicted `AGENTS.md` §6 (insert Mix 100 %) and JUCE (multiple pan laws) | §4: repo §6 default kept; pan law → JUCE `Panner` rule choice [JUCE], recorded. |
| Pan range "−100…+100" with law stated in "±1" | Unit confusion inside one row | §4: internal −1…1 [JUCE] vs display L/C/R [REPO §6] separated. |
| Bools default off / choices default index 0 as rules | Conventions at best; JUCE examples are not standards | §4: safe-on-load + recorded DESIGN default; choice order frozen (§2.3). |
| (missing) Int parameters, steps/intervals, symmetric skew, custom mappings, JUCE attributes, ParameterID versioning, smoothing of continuous vs discrete, threshold/ratio/knee/ceiling/makeup, filter type/slope, width anchors, pitch/detune/pulse-width/unison, oversampling/quality, bypass semantics, lookahead+latency, state-freeze for ranges/skews/defaults | Missing types and rules | Added: §2.2–2.5, §3.2–3.3, §4 rows, §7, §9. |
| Instantiation: a per-plugin doc for the in-development plugin, as the model record | That plugin is unfinished and its code must not be used as a reference; the named doc did not even exist in the tree | §8: only the verified template-plugin record is listed; other plugins write their own §7 record. |

## Appendix B — Sources checked for this revision

| Source | What was taken into §1–§9 | What was **not** taken |
|---|---|---|
| JUCE pinned source 8.0.18-security (`juce_NormalisableRange.h`, RangedAudioParameter, AudioParameter*, `dsp::Panner`, SVF headers) | §3 mechanics, §4 pan/Q facts | Any range/default (JUCE fixes none) |
| Surge `sst-basic-blocks/doc/AGENTS-SHARED.md` + Surge `AGENTS.md` | §2.3 state/sound freezing, version-bump+migration+old-form test | Surge's fixed-parameter-set-for-1.x policy (repo allows feature-PR parameters, `agent-workflow.md` §4) |
| krate-audio root + `dsp/CLAUDE.md` | §2.1 physical units, exact neutrals by branch; §2.2 double smoother state | Its layer/SIMD/lint machinery (already handled in `architecture-layers.md`) |
| `lesliecharlesmusic/plugin-workflow` | §2.2 smoothed-automatable rule (corrected to continuous-smooth + discrete-crossfade); §9 golden/neutral testing ethos | Its phase/skill ceremony for fixes (see `docs/external-references.md`) |
| `bkohagen/Audio` `.claude/skills/audio-plugin/SKILL.md` | §2.2 crossfade/bit-exact bypass, §3.3 Choice-vs-Float, §4 lookahead/oversampling/bypass rows, ID-freeze | Its APVTS prohibition (this repo standardises on APVTS, `AGENTS.md` §§4–5; its root-cause warning is recorded in `realtime-safety-rules.md`) |
| `orizonaudio/Sineless` PR #1 (`CLAUDE.md`) | §2.1 defined-once numbers, shared level helpers, engine-as-truth; "no value ≠ 0" distinction | NaN sentinel (rejected: `/fp:fast`, §2.1) |
| `Tracktion/pluginval` `CLAUDE.md` | §2.4/§9 parameter-fuzz expectation (upstream has `ParameterFuzzTests`) | Any claim that rtcheck runs in this repo's Windows CI — upstream rtcheck is macOS-only; repo CI runs pluginval strictness 10 on Windows (`.github/workflows/build.yml`) |
| CMajor `AGENTS.md`; HISE `CLAUDE.md`; Musicable PR #80; iPlug3 skills marketplace; dsp-engineer/skill collections (§2 of the task list) | — | Nothing. None contains numeric parameter standards; citing them for values would be invention. |
