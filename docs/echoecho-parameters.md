# EchoEcho — Parameter Reference

Complete parameter list for `plugins/EchoEcho`. Every entry traces to
one of three sources, and the **Source** column says which:

- **Manual** — stated in the official The Echo operation manual
  (docs.propellerheads.se / docs.reasonstudios.com, "The Echo :
  Parameters").
- **Code convention** — not published by the manual; the value is what
  `PluginProcessor.cpp` / `EchoEchoDSP.h` define. Never presented as
  a manual fact.
- **DSP_RULES** — mandated by `docs/DSP_RULES.md` (rule number given).

There is no complete online parameter table for The Echo: the manual
describes the parameters but publishes numeric ranges only for Time
(1–1000 ms), Offset R (1–1000 ms) and Sync (1/128–½ note). Do not
fill the gaps from memory — this file is the record.

Skew semantics (`setSkewForCentre`, formula, audit) are documented in
`docs/DSP_RULES.md` rule 7. A control skew only changes knob geometry;
the DSP always sees raw values.

## Parameters

| Parameter | Range | Default | Skew centre | DSP logic | Source |
|---|---|---|---|---|---|
| `bypass` | bool | off | — | Standard bypass switch | Manual (common features) |
| `mode` | choice: Normal / Triggered / Roll | Normal | — | Mode gate: Normal passes input continuously; Triggered gates on `trig`; Roll ramps feedback to `max(panel, roll)`, closes input late, mixes dry→wet late | Manual |
| `trig` | bool | off | — | Momentary input gate, only in Triggered mode | Manual |
| `roll` | 0–100 % | 0 | — | Roll slider, only in Roll mode | Manual |
| `time` | 1–1000 ms | 250 ms | 100 | Delay time; with `sync`, 11 divisions 1/128 … ½ incl. triplets (`kDivisionLabels`) | Manual (range + sync) |
| `offset_time` | 0–1000 ms | 0 | 100 | Right-channel delay offset; with `sync`, division index 0 maps to "no offset" (replaces 1/128) | Manual (range 1–1000; sync rule) |
| `keep_pitch` | bool | off | — | Opt-in: splice read heads to the new time instead of gliding | Manual (opt-in toggle) |
| `sync` | bool | off | — | Tempo sync for `time` / `offset_time` | Manual |
| `ping_pong` | bool | off | — | Feedback swaps channels each round trip; input is summed to mono and split by `pan` | Manual |
| `pan` | −100 … +100 | 0 | — | Linear ping-pong law: `bounce = pan`; 0 = equal split (no width), ±1 = first repeat hard one side. No output pan (ping-pong only) | Manual (width + start side) |
| `feedback` | 0–100 % | 50 % | 50 | Unity at 100 %; `send = fb / safeDriveGain`, loop bounded by the feedback-product clip `min(0.35, 0.85 / driveGain)` | Manual (unity at 100 %) + DSP_RULES 2, 7 |
| `feedback_offset_r` | −100 … +100 | 0 | — | Bipolar offset added to the right channel's feedback, sum clamped to the feedback amount range: `fbR = clamp(fbL + offset, 0, 1)` | Manual (bipolar) + DSP_RULES 7 |
| `diffusion` | bool | off | — | Enables the diffusion allpass bank | Manual |
| `spread` | 0–100 % | 50 | — | Widens the spacing of near-repeats: delay scale 0.35×–1.65× on prime delays 7 / 11 / 17 / 23 ms (at 50 %). Coefficient stays at the constant Schroeder value 0.7 | Manual (widens spacing) + code |
| `diffusion_amount` | 0–100 % | 50 | — | Level of the near-repeats: wet/dry crossfade `x + amount · (v − x)` over the 4-stage allpass bank | Manual (level) + code |
| `drive` | 0–100 % | 0 | — | Amount of the selected distortion/limiter (inside the loop). Input gain into the tanh shaper, unity at 0: OVDR `1 + 3d` (max 4×), DIST `1 + 7d` (max 8×), TUBE `1 + 3d` (max 4×, asymmetric negative ceiling 0.5); LIM is a unity-gain soft limiter, knee −2.5 → −12 dBFS, ceiling 0 dBFS | Manual (amount) + saturation practice (no manual numbers) |
| `drive_type` | choice: LIM / OVDR / DIST / TUBE | LIM | — | Algorithm selector: limiter / overdrive / distortion / tube | Manual (four algorithms) |
| `filter_freq` | 100–12000 Hz | 2000 Hz | 1000 | Resonant bandpass centre frequency inside the loop | Manual (bandpass centre); range = code convention |
| `filter_reso` | 0–100 % | 0 | — | Resonance amount: `Q = 0.7071 · (8 / 0.7071)^norm` (0 % → Q 0.707, 100 % → Q 8) | Manual (resonance amount) + code |
| `env` | −100 … +100 | 0 | — | Bipolar pitch bend of the repeats from the input envelope: absolute ±10 ms × envelope follower at ±100 % (seconds → samples at the current rate) | Manual (bipolar, zero = no effect) + code |
| `wobble` | 0–100 % | 0 | — | Tape wow/flutter: random delay-time modulation, 0.5 ms RMS at 100 % | Manual (wow/flutter) + code |
| `lfo_rate` | 0.02–20 Hz | 1 Hz | 1 | LFO speed, opposite polarity on L/R | Manual (speed); range = code convention |
| `lfo_amount` | 0–100 % | 0 | — | LFO depth: absolute ±5 ms at 100 % (seconds → samples at the current rate), independent of the delay time | Code convention (manual only says Amount "sets the amount of LFO"; it publishes no depth) |
| `dry_wet` | 0–100 % | 100 | — | Dry/wet mix. Default 100 % wet (send-effect design; confirmed by Selig, RE Developer) | Manual + Selig |
| `ducking` | 0–100 % | 0 | — | Attenuates the wet signal while the dry input is loud: `1 − ducking · min(1, 2·envelope)` | Manual + code |

## Notes

- `percentToUnit` divides percent values by 100 before the DSP sees
  them. Choice parameters map by index (`mode`: 0/1/2, `drive_type`:
  0/1/2/3).
- The Engine's `sanitize()` accepts wider internal bounds than the
  controls expose (e.g. feedback up to 2.0) as a robustness stress
  allowance. The controls never expose those values, and the loop is
  bounded physically by the feedback-product clip (DSP_RULES rule 2),
  never by a parameter cap.
- `filter_freq` is clamped to 20 Hz … 45 % of the sample rate inside
  `updateColorFilter`, regardless of the control range.

## Verification

`testEveryKnobHonoursDspRules()` in
`tools/headless-test/plugins/EchoEcho/tests.cpp` checks every row of
this table against the live APVTS: endpoints, defaults, skew centres,
the 100 % feedback clamp, and bounded output at min / default / max,
plus feedback 100 % + offset R 100 %.
