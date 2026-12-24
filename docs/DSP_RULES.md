# DSP Rules

Mandatory DSP reference for this repository. If a fix needs to break one of
these rules, stop and ask first. These rules describe the canonical feedback
delay architecture; plugin-specific details (e.g. `plugins/EchoEcho/DSP_RULES.md`)
may add constraints but must not contradict them.

## 1. Canonical Feedback Loop Order (Per Sample)

Every feedback delay loop processes one sample in this order:

1. Read from the ring buffer.
2. Highpass DC blocker (`10–20 Hz`).
3. Band-limiting filter.
4. Soft-clipper on the feedback product (`softClip(delayed * feedback)`).
5. Sum with the input and write back to the ring buffer.

The DC blocker and band-limiting filter live *inside* the loop, on the
circulating signal only — never on the dry path.

## 2. Soft-Clip the Product (`delayed * feedback`), Not Just `delayed`

The soft-clipper must bound the *product* of the delayed signal and the
feedback gain, immediately before the write back into the delay buffer.
Never apply `feedback > 1.0` after clipping, and never use artificial
parameter-warping caps (such as `limitExcess` or hidden AGCs) to mask
instability. Bound the feedback loop physically with a static
soft-clipper (`std::tanh` / `softClip` with a controlled ceiling such as
`0.35–0.5` / `-9` to `-6 dBFS`). A parameter must mean what it says:
`Feedback` is `Feedback`, at 1 ms as at 1 s.

## 3. Mandatory DC Blocker & Loop Damping

Every nonlinear feedback loop must include a 1st-order highpass DC blocker
(`10–20 Hz`) and high-frequency roll-off inside the loop to prevent DC
integration and harsh ultrasonic / 2 kHz runaway at short delay times
(`1 ms`). Asymmetric shapers (Tube, Tanh) accumulate DC offset in short
loops (1 ms = 1,000 loops/sec), which pushes the delay line into
saturation bursts. The DC blocker stops that at the source.

## 4. Energy-Neutral Filters & Bounded States

Use Topology-Preserving Transform (TPT / SVF) filters for modulated
cutoffs and resonances, and cap internal filter state energy
(`ceiling <= 2.0`) so rapid parameter sweeps cannot discharge spikes.
Every state write into a resonant filter must go through a bounded-state
guard.

## 5. Non-Boosting Delay Interpolation & Crossfades

Smooth delay times with a 1st-order lowpass (`~15–30 Hz`) in pitch-glide
mode. In dual-tap crossfade (Keep Pitch) mode, ensure the crossfade
weights satisfy `wA + wB <= 1.0` at all times, so splicing never injects
energy into the feedback loop. Delay interpolation must never boost
amplitude above the stored samples.

## 6. Test Integrity

Never loosen test assertions or raise peak / dBFS thresholds in
`tests.cpp` to make a failing test pass. Fix the DSP code, not the test.

## 7. Control Mapping: No Over-Unity Feedback, Skew Semantics

A control skew only changes knob geometry. The DSP always sees raw
parameter values, so a skew never warps a gain. What a skew may not do
is invent range the DSP rules forbid.

### JUCE `setSkewForCentre` semantics (verified against JUCE source)

`juce::NormalisableRange::setSkewForCentre(centre)` sets the mapping so
that `convertFrom0to1(0.5)` returns `centre`:

```
skew = log(0.5) / log((centre - start) / (end - start))
convertFrom0to1(x) = start + (end - start) * exp(log(x) / skew)
```

Consequences, all mandatory to respect:

- `centre` must be strictly interior (`start < centre < end`); the
  function asserts otherwise. A centre at an endpoint is meaningless.
- A centre at the range midpoint is linear (`skew == 1.0`).
- A centre below the midpoint gives fine resolution at the low end
  and coarse resolution near the top; above the midpoint, the reverse.
- `convertTo0to1` clamps out-of-range values into `[0, 1]` first, so
  requesting a raw value beyond the range silently clamps to the
  endpoint. Range maxima are therefore hard limits, not suggestions.

### The rules

- Feedback ranges stop at unity: `feedback` is `0–100 %`, never
  `200 %`. No over-unity range on any feedback control.
- The feedback skew is centred on the default (`50 %`), so the knob's
  centre position is the default value. Feedback gain itself stays
  linear — a parameter means what it says (rule 2).
- The right-channel offset (`feedback_offset_r`, `−100…+100 %`) is a
  *sum* with the left feedback. The DSP caps that sum at unity, so the
  right channel can never exceed `100 %` feedback either.
- Every `setSkewForCentre` call must have an interior centre and a
  documented reason. Audit table (EchoEcho, the only plugin using
  skews):

  | Control | Range | Default | Skew centre |
  |---|---|---|---|
  | `time` | 1–1000 ms | 250 | 100 |
  | `offset_time` | 0–1000 ms | 0 | 100 |
  | `feedback` | 0–100 % | 50 | 50 |
  | `filter_freq` | 100–12000 Hz | 2000 | 1000 |
  | `lfo_rate` | 0.02–20 Hz | 1 | 1 |

  All other controls (`roll`, `pan`, `spread`, `drive`, `filter_reso`,
  `env`, `wobble`, `lfo_amount`, `dry_wet`, `ducking`,
  `diffusion_amount`, `feedback_offset_r`) are linear percent / bipolar
  ranges with no skew.
- `testEveryKnobHonoursDspRules()` in
  `tools/headless-test/plugins/EchoEcho/tests.cpp` verifies every
  row of this table: endpoints, skew centres, defaults, the `100 %`
  feedback clamp, and bounded output at min / default / max.

## 8. Never Change Existing Sound & Golden-Reference Regression

- Do not change the sound of an existing plugin unless that is the point of
  the issue. Bugfix PRs must be null/difference-clean against a
  golden-reference render (fixed input, fixed parameters, stored reference
  output compared within tolerance). If a sound change is the point, say so
  in the PR and ship before/after renders.
- Golden-reference files live in `tools/headless-test/plugins/<Name>/`
  (small fixtures, in the repo). A golden mismatch is a DSP bug until
  proven otherwise — never regenerate the golden to make CI green without
  a design note. This extends rule 6 (test integrity) to stored renders.
- Saved-state compatibility: parameter IDs and the XML root tag stay stable
  (`AGENTS.md` §4). A state-format change needs a version bump, a migration
  path for the old form, and a test that loads the old form.
