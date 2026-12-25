# DSP Rules

Mandatory DSP reference for this repository. If a fix needs to break one of
these rules, stop and ask first. These rules describe the canonical feedback
delay architecture; plugin-specific documents may add constraints but must
not contradict them.

> **Hearing/equipment safety:** the math here is necessary but not
> sufficient. The binding Safety Constitution is in
> [`../AGENTS.md`](../AGENTS.md#safety-constitution) and the detailed
> normative criteria are in [`audio-safety.md`](audio-safety.md). Read both
> before creating or modifying feedback, resonant, diffusive, saturating,
> or high-gain DSP.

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

A control skew changes only the normalised↔raw mapping (knob travel
and host-automation resolution); the DSP always consumes the
de-normalised raw value in physical units, so feedback gain itself
stays linear — a parameter means what it says (rule 2). What a skew
may not do is invent range the DSP rules forbid.

### JUCE `setSkewForCentre` semantics

Verified against the pinned JUCE source (`juce_NormalisableRange.h`,
tag `8.0.18-security`). Full parameter treatment:
`docs/parameter-rules.md` §3. Summary for this rule set:

`juce::NormalisableRange::setSkewForCentre(centre)` sets the mapping so
that `convertFrom0to1(0.5)` returns `centre` (non-symmetric skew, no
custom remap functions):

```
skew = log(0.5) / log((centre - start) / (end - start))
convertFrom0to1(x):  p = clamp(x, 0, 1)
                     if skew != 1 && p > 0: p = exp(log(p) / skew)
                     return start + (end - start) * p
convertTo0to1(v):    p = clamp((v - start) / (end - start), 0, 1)
                     return skew == 1 ? p : pow(p, skew)
```

Consequences, all mandatory to respect:

- `centre` must be strictly interior (`start < centre < end`). JUCE
  expresses this as a debug-only `jassert`; in Release an endpoint
  centre computes `log(0)`/division-by-zero garbage. Interior is a
  design/test rule here, not a runtime guard. A centre at an endpoint
  is meaningless.
- A centre at the range midpoint is linear (`skew == 1.0`) — a no-op.
- A centre below the midpoint gives fine resolution at the low end
  and coarse resolution near the top; above the midpoint, the reverse.
- A skew is a **power law** in normalised space, not a logarithmic
  taper: equal knob steps are not equal ratios. For a true log taper
  use JUCE custom remap functions (which replace the skew formula).
  See `docs/parameter-rules.md` §3.1.
- `convertTo0to1`/`convertFrom0to1` clamp into `[0, 1]` first, so
  requesting a raw value beyond the range silently clamps to the
  endpoint. Range maxima are therefore hard limits, not suggestions.

### The rules (feedback-delay plugins in this repo)

Scoped to the canonical feedback-delay architecture above. These are
repo rules for feedback delays, not a universal law for every
feedback-like control (filters, resonators — see
`docs/parameter-rules.md` §2.4):

- The feedback *parameter* stops at unity: `feedback` is `0–100 %`,
  never `200 %`. The loop is bounded physically by rule 2, not by
  warping the gain meaning: the DSP uses the feedback gain as given
  (a parameter means what it says), and any per-channel offset a
  plugin adds is bounded in the DSP so the total loop gain stays
  within the documented design.
- Every `setSkewForCentre` call — and every symmetric-skew or custom
  remap choice — must have an interior centre (where applicable) and
  a documented reason in the plugin's parameter record
  (`docs/parameter-rules.md` §7). No plugin's current knob values are
  listed here: this file states the semantics, the plugin's record
  states its values.
- The plugin's headless suite verifies its own record: endpoints,
  skew centres, defaults, the `100 %` feedback bound above, and
  bounded output at min / default / max (`docs/parameter-rules.md` §9).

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
