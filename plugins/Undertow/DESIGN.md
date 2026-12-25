# Undertow — design note and parameter record

## Concept

A stereo reverb whose tail sinks. Each time the sound circulates through the
feedback network, every delay line lowers its pitch by a small amount, so the
reverb falls slowly into the low end. When it drops below about 20 Hz the
in-loop DC blocker removes it, so the tail disappears into the floor instead
of ringing as a rumble.

The four lines do not sink at the same speed. Their speeds are fixed
multiples (1.0, 0.5, 0.75, 1.25) of the Sink rate, so the falling tail
stacks into a moving chord.

Conventional reverbs (Schroeder/Freeverb, FDN, plate, spring, convolution)
hold pitch. Octave-up shimmer is a known effect; this design uses a
downward, rate-controlled glide inside the loop with the loop filter
removing the sunk energy.

## Algorithm

Four-line feedback delay network, stereo in and out.

- Lines 0 and 2 are fed from the left input; lines 1 and 3 from the right.
  Each line is fed with `0.5 × input`.
- Each line's read head is a two-grain pitch-lowering shifter. Two grains,
  50 ms long and half a grain apart, read the delay line at a rate that
  lowers the pitch by `Sink × share × line length` semitones per pass.
  Grain windows are `sin²` and `cos²`, so their amplitudes sum to 1 and a
  sink of 0 is an exact plain delay.
- Per-sample loop order (`DSP_RULES.md` §1):
  1. read the shifted delay line (linear interpolation);
  2. first-order highpass at 20 Hz (DC blocker);
  3. one-pole lowpass (Damp);
  4. Hadamard mix (orthonormal 4×4, scaled by 1/2);
  5. feedback product `decay gain × mixed`, soft-clipped as
     `0.5 · tanh(product / 0.5)`, summed with the input and written back.
- Output: left = `0.5 × (m0 + m2)`, right = `0.5 × (m1 + m3)` after the
  mix, times the wet gain. Dry/wet is linear.

## State and real-time safety

- Delay buffers (`float`, power-of-two capacity ≥ 0.25 s) and all loop state
  (`double`) are allocated and zeroed in `prepare()`. `processBlock()`
  allocates nothing (verified by an operator-new trap in `tests/tests.cpp`).
- Parameters are read through cached atomic pointers, once per block, into
  one-pole smoothers (50 ms). The audio thread alone touches the engine.
- Runaway guard: any loop state outside ±100, or NaN, is flushed to 0. Feedback
  gain is capped at 0.995 and the soft clipper bounds every pass.
- Final output guard at ±2.0 (+6 dBFS) at the end of `processBlock()`.
- `juce::ScopedNoDenormals` is set in both `processBlock()` overloads.

## Parameter record

Basis tags: `[DESIGN]` = recorded design decision (reason given),
`[JUCE]` = JUCE 8.0.18-security source, `[AGENTS]` = repo rule.

| ID (v1) | Name / unit | Type | Range, step | Default | Mapping | DSP meaning | Smoothing |
|---|---|---|---|---|---|---|---|
| `size` | Size / % | Float | 0–100 %, 0.1 | 50 % [DESIGN] | linear in %; DSP scale `0.25 × 8^size` (×0.25 to ×2) | scales all four base line lengths (23.3, 31.9, 37.7, 47.1 ms) | 50 ms one-pole |
| `decay` | Decay / s | Float | 0.2–12.0 s, 0.01 | 2.5 s [DESIGN] | power skew, centre 2.0 s [DESIGN: most useful reverb tails sit near 2 s, so the middle of the knob gives that time] | loop gain `10^(−3 × 0.8 × L_mean / decay)`, `L_mean` = mean line length plus sink lag, capped at 0.995. 0.8 is measured (see below) | 50 ms one-pole |
| `sink` | Sink / st/s | Float | 0–24 st/s, 0.01 | 3.0 st/s [DESIGN] | linear | semitones per pass per line = `rate × share × L_line` (shares 1.0, 0.5, 0.75, 1.25); grain delay growth `1 − 2^(−st/12)`. Per-second rate is the same at any Size | 50 ms one-pole |
| `damp` | Damp / Hz | Float | 1500–18000 Hz, 1 | 8000 Hz [DESIGN] | power skew, centre 6 kHz [DESIGN: puts a warm-to-bright tone range around the middle of the knob] | loop one-pole lowpass `1 − exp(−2π fc / sr)`, `fc` clamped to [20 Hz, 0.45 sr] | 50 ms one-pole |
| `mix` | Mix / % | Float | 0–100 %, 0.1 | 40 % [DESIGN] | linear | `out = (1 − mix) × dry + mix × wet` | 50 ms one-pole |

APVTS root tag: `undertow`. Plugin code `UnDw`, manufacturer `Aplp`, product
`Undertow`, VST3 Fx, stereo only. Parameter IDs and root tag are frozen from
this version.

### Fixed values (not user parameters)

| Constant | Value | Basis |
|---|---|---|
| Base line lengths | 23.3, 31.9, 37.7, 47.1 ms (×Size scale) | [DESIGN] mutually non-commensurate |
| Sink shares | 1.0, 0.5, 0.75, 1.25 | [DESIGN] four different sinking speeds |
| Grain length | 50 ms | [DESIGN] balance between shift smoothness and grain-rate texture; not tuned beyond the values in the test suite |
| DC blocker | 20 Hz, 1st order | [DSP_RULES] §3, upper end of 10–20 Hz |
| Loop soft-clip ceiling | 0.5 (−6 dBFS) | [DSP_RULES] §2, range 0.35–0.5 |
| Feedback cap | 0.995 | [DESIGN] keeps the loop strictly below unity |
| Decay calibration | 0.8 | Measured: with linear-interpolated reads, the 60 dB fall time ran about 20% short. Tests confirm the 1 s and 3 s settings land within 15% at Sink 0 |
| Input gain to loop | 0.5 | [DESIGN] keeps the loop well inside its ceiling |
| Wet gain | 2.0 | [DESIGN] full-scale noise in the worst corner peaks at about 1.6, under the ±2 guard. Higher values clipped the guard in testing |
| Output guard | ±2.0 | [AGENTS] §7 |

## Test plan (`tests/tests.cpp`, ASan+UBSan, pure C++)

Last run: all checks pass (`ALL PASSED`).

- Silence in gives exact silence out.
- Mix 0 % is bit-exact dry.
- First echo timing matches the shortest line (×0.25) at 44.1 kHz and 96 kHz.
- Decay setting holds within 15% at Sink 0, for 1 s and 3 s.
- Sink 12 st/s drops the tail's zero-crossing rate well below Sink 0.
- Output is identical for arbitrary host block partitions.
- Double-precision path matches the float path to 1e-6.
- Every parameter corner stays finite and under the ±2 guard, with no allocation during `process()`.

## Known limits

- Sink takes energy out of the tail beyond Decay, by design: the tail falls
  under the 20 Hz blocker. Decay is exact at Sink 0.
- Wet level is modest by design (wet gain 2.0 for headroom). At Mix 100 % the
  tail sits roughly 15–24 dB under the input on noise. Raise Mix to taste.
- Linear fractional-delay reads are used rather than Lagrange, because the
  interpolator must not boost (`DSP_RULES.md` §5).
- Stereo only.
- UI uses the shared `BasePluginEditor` (AGENTS §4). A custom visual needs an
  explicit request.
- Verified in this sandbox: the DSP suite (ASan/UBSan) and a syntax-only check
  of `PluginProcessor.cpp` against JUCE 8.0.18-security headers. A full VST3
  build, and pluginval, run in CI on Windows.
