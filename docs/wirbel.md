# Wirbel — design note

Rotary-loudspeaker effect: a two-rotor cabinet (horn + drum) with real rotor
inertia, tube-style drive at the amp input, and a stereo pair of virtual mics.
Name: German *Wirbel* (whirl/vortex).

No feedback path, no resonator, no self-oscillation. That is a design choice,
not an omission: every audible movement comes from a modulated delay and a
gain that never exceeds unity.

## 1. Signal path

```
in ──► sanitise ──► drive (tanh blend) ──► LR4 split @ 800 Hz ──┬─► horn rotor ─┐
                                                                └─► drum rotor ─┤
                                                                                ▼
                                                          balance (wet sum) ──► width (M/S)
                                                                                │
                                       dry ─────────────────────────────────────┤
                                                                                ▼
                                                                    mix ──► level ──► [-2, 2] clamp
```

Double-precision host buffers are converted to the engine's internal `float`
path per chunk. The engine has no recursive `double` state to lose precision
in: phases and rates are `double`, samples and delay lines are `float`.

## 2. Rotor model

Each rotor owns one phase accumulator and one rotation-rate state.

- Speeds (design values): horn chorale `0.80 Hz` / tremolo `6.80 Hz`;
  drum chorale `0.70 Hz` / tremolo `5.70 Hz`. These bracket the classic
  Leslie plate speeds (chorale ≈ 40 rpm, tremolo ≈ 400 rpm) in round
  numbers that are easy to verify by ear.
- Inertia: the rate approaches its target with a one-pole per sample.
  Horn accel `0.9 s` / decel `1.8 s`; drum accel `1.4 s` / decel `2.6 s`.
  Brake multiplies the decel time by `2`. Rotors therefore spin up and coast
  down instead of switching speed instantly; the rate is a physical unit
  (`Hz`) and is sample-rate independent.
- Modulators, per rotor and per channel `c` (mic position):
  - Doppler delay: `d = 3 ms + depth · swing · sin(φ + c·π/2)`,
    horn swing `0.55 ms`, drum swing `0.30 ms`. At `6.8 Hz` this is a peak
    pitch deviation of ≈ 2.4 % (≈ 40 cents) on the horn — audible motion
    without Chipmunk warble.
  - Amplitude: `g = 1 − amDepth · (0.5 − 0.5·cos(φ + c·π/2))`, so `g` is in
    `[1 − amDepth, 1]` and the peak is unity at the moment the horn faces the
    mic (doppler zero crossing). Horn `amDepth = 0.8·depth`, drum
    `0.35·depth` (the drum is larger and less directional).
  - Both mics share the same base delay (`3 ms`), so the two bands stay
    time-aligned and the effect has no permanent comb coloration.
- Pixel/phase continuity: phase advances once per sample from an absolute
  clock, so block size never changes the motion (bar B1).

## 3. Crossover and neutrality

The split is a Linkwitz-Riley 4th order built from two cascaded
`juce::dsp::StateVariableTPTFilter` sections at `Q = 1/√2` (the JUCE-documented
12 dB/oct Butterworth setting) per band. LR4 low + high sums to an allpass with
exactly flat magnitude: verified analytically at 50 Hz–16 kHz, and measured in
the headless suite by comparing input/output RMS across the band.

`balance` is a **tilt**, not a crossfade: `horn = min(1, 2b)`,
`drum = min(1, 2(1 − b))`. Both rotors are at unity in the centre, so the
default `50 %` leaves the LR4 sum flat (measured 0.0 dB at 100 Hz–10 kHz). The
opposite rotor fades out toward either end: at `100 %` only the horn band
remains. A linear band crossfade (`horn = b`, `drum = 1 − b`) was rejected
because it attenuates the neutral setting by 6 dB, and a square-root/equal-power
law by 3 dB. Parameters are smoothed (`20 ms`) except the discrete speed
switches, whose transition is the rotor inertia ramps.

## 4. Drive and gain honesty

`drive` blends the input toward `tanh`:
`y = (1 − a)·x + a·tanh(x)`, `a = drive/100`.

- At `0 %` the branch is exact: `y = x`.
- The blend is odd-symmetric (no DC offset) and its slope at zero is exactly
  `1`, so it can never brighten quiet material or add hidden makeup gain.
- For `|x| ≥ 1` the output magnitude is smaller than the input: a saturation,
  never a boost.

There is no output limiter. The only nonlinearity is the documented drive
shaper at the amp input; the stage after it is linear (delays, gains ≤ 1).

## 5. Safety case

1. **Topology / gain map.** No feedback loops. Every band gain is ≤ 1
   (`g ≤ 1`, `horn`, `drum`, the tilt weights), and both are exactly 1 at the
   `50 %` balance. Linear interpolation on the delay lines is convex, so a
   modulated tap never exceeds the stored samples.
   Width is the only stage above unity (2× on the side signal at `200 %`,
   documented as a stereo-width mapping); `level` is user gain, `±24 dB`.
   Final per-sample guard `[-2.0, 2.0]` and input sanitisation
   (`|x| > 16` → `0`, catching NaN/Inf under `/fp:fast`).
2. **Loop-energy argument.** There is no loop, so effective loop gain is zero
   by construction. Sustained output requires sustained input; the only
   memory is ≈ 3.6 ms of delay and the SVF state, both fed by sanitised input.
3. **Assumptions.** Mono or stereo in = out, 8–192 kHz, any block size
   (oversized blocks are processed in prepared-size chunks), zero-length
   blocks are no-ops, corrupt state is clamped to `[0, 1]` before use, and
   downstream monitor gain is outside the plugin's control.
4. **Worst cases considered.** All parameters at min/max, brake during
   tremolo, `depth = 0` (neutral), `width = 200 %` in anti-phase, `drive =
   100 %`, `level = +24 dB`, silence after excitation, state round-trip,
   automation fuzz, sample-rate and layout switching.
5. **Measurements.** Headless suite (`tools/headless-test/plugins/Wirbel`):
   bounded peak, no DC from the symmetric drive, decay to silence within the
   delay length after excitation stops, flat crossover magnitude, rotor rate
   recovered from the amplitude envelope at two sample rates, and the block /
   rate audit bars. Worst measured crest: 0.744 for a 0.5 sine at maximum
   drive, i.e. the wet RMS never exceeds dry RMS while phase dispersion across
   the split raises the peak — still far inside the `[-2, 2]` guard. Residual
   risk: no listening test in a DAW was possible in this environment
   (pluginval owns the host wrapper check in CI).

## 6. Parameter record

| ID | Name / unit | JUCE type | Range + step | Default | Mapping | DSP meaning | Smoothing | State |
|---|---|---|---|---|---|---|---|---|
| `horn_fast` | Horn Fast | Bool | off / on | off (chorale) [DESIGN] | discrete | selects `6.80 Hz` target, rate ramps with `0.9 s` accel | none — rotor inertia is the ramp | bool, frozen |
| `drum_fast` | Drum Fast | Bool | off / on | off [DESIGN] | discrete | selects `5.70 Hz` target, `1.4 s` accel | as above | bool, frozen |
| `brake` | Brake | Bool | off / on | off [DESIGN] | discrete | target rate `0 Hz`, decel time ×2 | as above | bool, frozen |
| `balance` | Balance / % | Float | 0…100, step 0.1 | 50 [DESIGN] | linear; `b/100`; horn `= min(1, 2b)`, drum `= min(1, 2(1−b))` | band tilt; both bands unity at 50 % (flat LR4 sum) | `SmoothedValue<double>`, 20 ms | normalized value, frozen |
| `depth` | Depth / % | Float | 0…100, step 0.1 | 70 [DESIGN] | linear; `d/100` | scales doppler swing and AM depth; `0` = static bands (exact) | 20 ms | frozen |
| `width` | Width / % | Float | 0…200, step 0.1 | 100 [REPO §6 anchors] | linear; factor `w/100` applied to M/S side | stereo width of the wet signal, 0 = mono | 20 ms | frozen |
| `drive` | Drive / % | Float | 0…100, step 0.1 | 0 [DESIGN: 0 is exactly linear] | linear; `a = d/100` | pre-crossover `tanh` blend `(1−a)x + a·tanh(x)` | 20 ms | frozen |
| `mix` | Mix / % | Float | 0…100, step 0.1 | 100 [REPO §6 insert default] | linear crossfade with exact end branches | dry/wet | 20 ms | frozen |
| `level` | Level / dB | Float | −24…+24, step 0.1 | 0 [DEF unity] | `Decibels::decibelsToGain` (one helper) | output gain, exact unity at 0 dB | 20 ms (on gain) | frozen |

Frozen IDs, ranges, defaults and the XML root tag `wirbel`. A later change to
any of them needs a version bump, a migration path and an old-form load test
(`docs/parameter-rules.md` §2.3).

Deliberately absent: no skews (every range is linear in its own unit; the
controls are short travel and the midpoints are meaningful), no tempo sync
(no host BPM plumbing in this PR), no preset bank (the shared editor writes
user presets).

## 7. Test plan

`tools/headless-test/plugins/Wirbel/tests.cpp`, built with the shared harness:

- parameter record: IDs, ranges, steps, defaults, endpoints;
- defaults / wet probe alive in float and double, mono and stereo;
- crossover neutrality (`depth = 0`, `balance = 50 %`, `drive = 0`) across
  100 Hz–6.4 kHz;
- every parameter at both extremes, all-min and all-max, peak ≤ `2.0`;
- RMS does not exceed the dry input with `depth = 100 %`, `drive = 100 %`,
  `level = 0 dB`, `width = 100 %` (no hidden boost);
- symmetric drive produces no DC; output decays to silence after a burst;
- block-size invariance (512 vs 37 vs 1 sample blocks) and rate invariance
  (8 k…192 k), plus rotor speed recovered from the envelope within ±15 %;
- state round-trip, repeated prepare/release/reset, oversized and zero-length
  blocks, random automation fuzz.

## 8. Demo render

`tools/headless-test/plugins/Wirbel/render_demo.cpp` plays an organ progression
through the cabinet and automates the speed switches, brake and drive, then
writes a 24-bit stereo WAV. Build it with the harness using
`TESTS=tools/headless-test/plugins/Wirbel/render_demo.cpp` and run
`tools/headless-test/build/harness docs/wirbel-demo.wav`. The WAV is a
generated artifact and stays out of git (`.gitignore`).
