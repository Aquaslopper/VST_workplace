# Reelism — design note

A **tape / lo-fi character effect**. It models the *transport* of analog tape
(wow & flutter pitch wobble) plus tape saturation, a tone (HF rolloff) control
and a touch of tape hiss, wrapped in the shared hardware UI.

Surprise brief ("create a plugin, surprise me"): instead of another verb/echo, a
small, characterful **tape machine** that's musical at defaults and wild at the
extremes.

## Algorithm

Per channel, feedforward (no feedback loop):

```
input
  -> transport : modulated delay line (read position = basePos + wow + flutter)
  -> Drive     : symmetric tape saturator (tanh, exact-linear at 0 %)
  -> Tone      : StateVariableTPTFilter lowpass (HF rolloff)
  -> Hiss      : xorshift noise (bounded), tape hiss
  -> dry/wet mix (linear crossfade)
  -> Output gain (dB)
  -> safety clamp [-2, 2]
```

The **transport** is the heart. A delay line is read at a slowly-varying
position; the rate of change of that position is the pitch deviation. Two LFOs
drive it:

- *Wow*: slow sine ~0.6 Hz (tape speed drift).
- *Flutter*: faster sine ~6.5 Hz plus a 2× harmonic (mechanical resonance).

Per channel the phases are offset (L vs R) so the stereo image breathes rather
than collapses. The modulated read position is `basePos + mod`, where `mod` is
bounded so the read index always stays strictly positive.

The wobble depth is expressed as a **pitch deviation** (fraction) and converted
to a sample-amplitude per sample rate, so the *musical* effect (e.g. 0.3 %
pitch wobble) is identical at 44.1 kHz and 192 kHz:

```
ampSamples(freq, devFraction) = devFraction * sampleRate / (2π * freq)
```

`basePos` (and therefore reported latency) scales with sample rate to preserve
that deviation. There is no feedback, so no in-loop DC blocker / soft-clip is
required.

## State

- Per channel: `transport` delay line, `dry` delay line (fixed `basePos`), TPT
  lowpass, xorshift seed, two LFO phases.
- Smoothed control values (`SmoothedValue<double>`) for the 7 parameters.
- All allocated in `prepareToPlay`; `processBlock()` does zero allocation, no
  locks, no system calls, no `rand()`. `ScopedNoDenormals` wraps each block.

## Parameter mapping

`[DESIGN]` = per-plugin design decision, recorded here with a reason.
`[DEF]` = definitional. `[REPO]` = `AGENTS.md` / docs.

| ID | Name | Unit | Range | Default | Taper | Basis |
|---|---|---|---|---|---|---|
| `wow` | Wow | % | 0–100 | 18 | linear | DESIGN |
| `flutter` | Flutter | % | 0–100 | 12 | linear | DESIGN |
| `drive` | Drive | % | 0–100 | 0 | linear (0 % exactly linear) | DESIGN + REPO §4 |
| `tone` | Tone | Hz | 2000–18000 | 12000 | **logarithmic** (custom remap) | REPO §6/§7 |
| `hiss` | Hiss | % | 0–100 | 0 | linear | DESIGN |
| `mix` | Mix | % | 0–100 | 100 | linear crossfade | REPO §6 |
| `output` | Output | dB | −24…+24 | 0 | linear in dB | DEF |

Hidden constants (DESIGN): `wowRate = 0.6 Hz`, `flutterRate = 6.5 Hz`,
`wowMaxDev = 0.003` (0.3 % peak pitch at 100 %), `flutterMaxDev = 0.0015`
(0.15 %), saturation pre-gain `1 → 4` at 100 % Drive, hiss peak `0.005`
(~−46 dBFS) at 100 % Hiss, smoother time `0.03 s`.

### DSP meaning of each control
- `wow`/`flutter`: percent of the respective peak pitch deviation. `0 %` = no
  wobble (mod = 0, static read at `basePos`).
- `drive`: `g = 1 + drive * 3`. Output `tanh(x*g)/g`. At `0 %` the branch
  returns `x` **exactly** (linear), satisfying the "0 % is exactly linear" rule;
  slope is 1 at 0 and the ceiling is `≈ 1/g`, so loud material is soft-clipped
  without hidden makeup. Documented gain shaping, no AGC.
- `tone`: lowpass cutoff in Hz; clamped to `≤ 0.45·sampleRate` in the DSP.
- `hiss`: scales bounded xorshift noise added in the **wet** path only, so
  `mix = 0 %` is hiss-free.
- `mix`: `out = dry·(1−m) + wet·m`, a linear crossfade (DESIGN law). At `0 %`
  → delayed clean; at `100 %` → fully processed. The dry path is delayed by
  `basePos` so both sides line up with the reported latency.
- `output`: explicit `decibelsToGain`; default 0 dB, no hidden compensation.

## Real-time safety argument
- No allocation / free / lock / `rand()` / filesystem in `processBlock`.
- All buffers and filter/delay state pre-allocated in `prepareToPlay`; reset on
  re-prepare and sample-rate change.
- Recursive state (`SmoothedValue`, LFO phase) is `double` → sample-rate
  invariant (B2) and block-invariant (B1): phase advances by absolute sample
  count, never restarted at block boundaries.
- Buses validated; extra output channels cleared; empty blocks skipped.
- Float and double `processBlock` both implemented; the double path casts to
  `float` for DSP (matches the repo's existing plugins) and back.

## Audio-safety case (AGENTS.md §7 / audio-safety.md)
- **Topology**: feedforward only. No feedback, resonance, diffusion or self-
  oscillation — the loop-energy / soft-clip-in-loop rules do not apply.
- **Output guard**: every sample clamped to `[-2, 2]` (`+6 dBFS`) at the very
  end. No unrequested `tanh`/limiter on the master — saturation lives only in
  the Drive stage where it is the requested sound.
- **Gain honesty**: no hidden makeup. Saturation is gain-normalised (unity slope
  at 0, soft ceiling `1/g`); Output is an explicit, labelled dB control.
- **Filters**: `tone` cutoff clamped `<= 0.45·sampleRate`; Q fixed at 1/√2
  (Butterworth, no self-oscillation).
- **Sanitisation**: delay pops sanitised to `[-100, 100]` and reset on non-
  finite; input NaNs replaced by 0; tone filter reset on bad output. No reliance
  on `isnan`/`isinf` (uses a bit-cast NaN/Inf test, valid under `/fp:fast`).
- **Transitions**: every continuous control is smoothed (0.03 s); no step into a
  discharged state. `prepare`/`reset` leave the engine deterministic and silent
  until driven.
- **Residual risk**: at extreme `drive` + hot input the saturator reduces level;
  this is part of the sound and bounded by the final clamp. Host SPL is outside
  the plugin's control (stated assumption).

## Test plan
- `tools/headless-test/plugins/Reelism/tests.cpp` (ASan+UBSan, Linux/g++):
  - smoke (float + double), wet probe alive;
  - parameter sweep to both extremes + all-max / all-min;
  - fuzz (rate/block/layout/state churn, hostile input);
  - lifecycle (prepare/release/reset/state round-trip);
  - mono/stereo layouts;
  - `±2` safety guard + >0 dBFS headroom preserved;
  - hostile input (NaN/Inf, hot, denormal, zero-length blocks);
  - long-run stability at 8 kHz / 44.1 kHz / 192 kHz.
- Windows CI (`.github/workflows/build.yml`) runs pluginval strictness-10 on the
  built VST3 — the host-compatibility gate this harness does not cover.

## Compatibility
- XML root tag `"reelism"`, parameter IDs and ranges frozen on first release
  (AGENTS.md §4). Saved state round-trips via `getStateInformation` /
  `setStateInformation`.
