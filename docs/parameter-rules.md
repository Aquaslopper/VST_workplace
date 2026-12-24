# Parameter Rules — general parameter standard

This is the general parameter standard for every plugin in this
repository. It is not plugin-specific: it defines how parameter
types are ranged, defaulted, skewed and mapped, so that no plugin
invents its own conventions.

Sources, in order of authority:

1. `docs/DSP_RULES.md` — the DSP rulebook (feedback bounds, physical
   clipping, skew semantics in rule 7).
2. JUCE `NormalisableRange` semantics (verified against the JUCE
   source; formula in `docs/DSP_RULES.md` rule 7).
3. General DSP practice — marked **convention** below. A convention
   is a default, not a law: a deviation is allowed only when it is
   recorded with a reason in the plugin's parameter record.

Every plugin keeps its own parameter record (e.g.
`docs/echoecho-parameters.md`) that instantiates this standard for
its knobs. A value that appears in no source and is not a recorded
convention is invented — do not do that.

## Universal rules (all parameters)

- A skew centre must be strictly interior (`start < centre < end`);
  JUCE asserts otherwise. A centre at an endpoint is meaningless.
- A skew only changes knob geometry. The DSP always sees raw values;
  a skew never warps a gain.
- No over-unity ranges on feedback-like controls. Feedback stops at
  100 % (DSP_RULES rule 7); the loop is bounded physically, never by
  a parameter cap (rule 2).
- Drive / saturation controls are unity gain at minimum (0 %):
  no saturation at the bottom of the knob.
- Bools default to off, unless the feature is the point of the
  plugin. Choice defaults are index 0 unless stated.
- The Engine's internal `sanitize()` bounds may be wider than the
  controls, never narrower. Physical bounds live in the DSP, not in
  parameter caps.
- Modulation depth is absolute in time: a depth in seconds converted
  to samples with the current sample rate (e.g. LFO ±5 ms at 100 %).
  It is never a fraction of the modulated delay time and never a
  bare sample count (which would change meaning with sample rate).

## Parameter types

| Type | Range | Default | Skew centre | Mapping / logic | Basis |
|---|---|---|---|---|---|
| Bool / toggle | on / off | off | — | — | Convention |
| Choice | index order | 0 | — | Index maps by position | Convention |
| Time (ms) | 1–1000 ms | 250 ms (or stated) | 100 | Logarithmic taper (equal knob steps = equal time ratios) | Convention |
| Sync divisions | 1/128 … ½ note, incl. triplets (11 divisions) | 1/4 (or stated) | — | Knob position → division index → `fraction · 240 / BPM`; offset index 0 = "no offset" | Manual + code |
| Frequency | stated per device (e.g. 100–12000 Hz) | stated per device | 1000 Hz | Logarithmic taper; skew at the geometric centre of the range | Convention |
| Percent, unipolar | 0–100 % | per function (0 for effects, 50 for mixes) | — (linear) | Linear; `percentToUnit` divides by 100 | Convention |
| Bipolar | −100 … +100 | 0 | — | Linear, zero = no effect | Convention |
| Feedback | 0–100 % | 50 % | 50 | Hard stop at unity; gain used as given, loop bounded by the feedback-product clip | DSP_RULES 2, 7 |
| Drive / saturation | 0–100 % | 0 | — | Unity at 0; input gain into the shaper, maxima from saturation practice: overdrive +12 dB (4×), distortion +18 dB (8×), tube +12 dB (4×, asymmetric) | Practice |
| Resonance | 0–100 % | 0 | — | Exponential Q: `0.7071 · (8 / 0.7071)^norm` | Convention |
| LFO rate | 0.02–20 Hz | 1 Hz | 1 | Logarithmic taper | Convention |
| LFO amount / modulation depth | 0–100 % | 0 | — | Absolute time depth (EchoEcho LFO: ±5 ms at 100 %), converted seconds → samples at the current sample rate | Code convention (manual publishes no depth) |
| Dry / Wet | 0–100 % | 100 % wet (send-style) / 50 % (insert-style) — state which | — | Linear mix of dry and wet | Convention |
| Pan | −100 … +100 | 0 | — | Linear law: centre = equal left/right, ±1 = hard side. Only where defined (e.g. ping-pong bounce) | Convention |
| Gain (dB) | stated per device (e.g. −24 … +24 dB) | 0 dB | — | Linear in dB (never in linear gain) | Convention |
| Ducking / envelope amount | 0–100 % or bipolar | 0 | — | Attenuates the wet signal while the dry input is loud | Convention |
| Spread (diffusion) | 0–100 % | 50 | — | Widens the spacing of near-repeats only; the diffusion coefficient stays constant | Convention |

## Skew

`setSkewForCentre(centre)` makes `convertFrom0to1(0.5)` return
`centre` (formula and consequences in `docs/DSP_RULES.md` rule 7).
Defaults for the standard above:

- Logarithmic controls (time, frequency, LFO rate): skew at the
  perceptual centre — 100 ms, 1000 Hz, 1 Hz respectively.
- Percent controls: no skew (linear). Centring a percent skew on
  its default is a no-op numerically; it only documents that the
  knob's centre position is the default.
- Bipolar controls: no skew; zero is the centre by definition.

## Instantiations

- `docs/echoecho-parameters.md` — EchoEcho, every knob with
  range / default / skew / DSP logic / source.
- PassThrough: `gain`, −24 … +24 dB, linear, default 0 dB
  (Gain row above).
