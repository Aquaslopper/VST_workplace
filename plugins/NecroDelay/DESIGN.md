# Necronomicon — design note

A feedback delay with a biomechanical character. The visual design follows
H.R. Giger's biomechanical work: a dark, airbrushed ground, bone-coloured
vertebrae and ribs, pipes and sinew, and a sickly green phosphor accent.

Algorithm: a stereo-capable feedback delay (mono or stereo layout) built on
`juce::dsp::DelayLine` (Lagrange 3rd), with the canonical loop order from
`docs/DSP_RULES.md` §1.

## Signal path (per sample, per channel)

1. Taps: `Spine` reads 8 fixed fractions of the current delay time
   (`k/8 × time`, k = 1…8) from the delay line, without advancing the read
   pointer. Each tap has a fade gain that follows `Spine` (count) and a
   geometric weight `0.7^k`, normalised so that a full spine peaks near 0.5.
2. Main read: the delay line at the glided delay time (advances read pointer).
3. Highpass DC blocker, 15 Hz, `FirstOrderTPTFilter` — inside the loop.
4. Band limit (`Bite`), `StateVariableTPTFilter` lowpass, Q = 1/√2, cutoff
   clamped to `0.45 × sampleRate`, log-domain smoothing.
5. Bounded-state guard on the filter output (`±4`), then the feedback
   product `delayed × feedback + warpBias` is soft-clipped with
   `c × tanh(x / c)`, `c = 0.5` (−6 dBFS). `Warp` sets `warpBias` (asymmetric
   bias before the clipper; its DC is removed by the loop's DC blocker).
6. Write `input + clipped product` back to the delay line.
7. Output: `dry × (1 − mix) + wet × mix`, where `wet = delayed + spine`. Final
   safety clamp `[−2, +2]` (`AGENTS.md` §7). Non-finite state is reset to zero.

Time glide: the delay time follows its target through a one-pole lowpass at
20 Hz (`DSP_RULES.md` §5). Changing `Time` or `Pulse` produces audible
pitch glides, which is part of the character.

`Pulse` is a slow biomechanical heartbeat. A sine at a fixed 0.4 Hz scales the
delay time by `1 ± 0.06 × pulse`. Its phase is kept as a rotating phasor in
processor state, so phase is continuous across block boundaries.

Real-time safety: the delay lines, filters and tap buffers are allocated and
prepared in `prepareToPlay()` for both `float` and `double`. The audio thread
does no allocation, locking or I/O. Parameters are read once per block
through cached raw atomics.

## Parameter record (`docs/parameter-rules.md` §7)

Parameter IDs and the XML root tag `necronomicon` are frozen after release.
Every value below is a DESIGN decision unless marked otherwise.

| ID | Label | Unit | JUCE type | Range / step | Default (basis) | Mapping | DSP meaning | Smoothing |
|---|---|---|---|---|---|---|---|---|
| `time` | Time | ms (s above 1000) | Float | 1.0–2000.0, interval 0.01 | 350 ms (DESIGN) | `setSkewForCentre(300)`; skew 0.3648; curve at 0/¼/½/¾/1 = 1, 45.7, 300, 909.6, 2000 ms. Reason: finer control in the short-to-medium range where rhythmic echoes sit | Delay in samples = ms × sr / 1000, clamped to `[1, maxDelay]` | One-pole glide 20 Hz on delay samples (pitch-glide) |
| `feedback` | Feedback | % | Float | 0–100, interval 0.1 | 45 % (DESIGN) | Linear. Stops at 100 % (`DSP_RULES.md` §7) | Feedback gain = value / 100 applied to the loop product | Linear ramp 50 ms |
| `bite` | Bite | Hz (kHz above 1000) | Float | 400–18000, interval 1 | 6000 Hz (DESIGN) | `setSkewForCentre(4000)`; skew 0.4368; curve at 0/¼/½/¾/1 = 400, 1136, 4000, 9509, 18000 Hz. Reason: the centre sits in the midrange where a loop dulls naturally | Loop lowpass cutoff, clamped to `≤ 0.45 × sr` | Ramp 20 ms in log2(Hz) domain |
| `warp` | Warp | % | Float | 0–100, interval 0.1 | 0 % (DESIGN; exact neutral) | Linear | Asymmetric bias = 0.2 × warp, added before the loop clipper. 0 % = symmetric clipper | Linear ramp 50 ms |
| `spine` | Spine | taps (count) | Int | 0–8, step 1 | 3 (DESIGN) | Integer | Number of active spine taps (fixed positions k/8 of time). Taps fade in and out (time constant ~10 ms) instead of stepping | Per-tap fade, 10 ms |
| `pulse` | Pulse | % | Float | 0–100, interval 0.1 | 0 % (DESIGN; exact neutral) | Linear. Depth = pulse × 6 % of time, at 0.4 Hz (DESIGN) | Time modulation depth, bipolar sine | Linear ramp 50 ms |
| `mix` | Mix | % | Float | 0–100, interval 0.1 | 100 % (REPO: `AGENTS.md` §6, insert effect) | Linear | Dry/wet, `dry × (1−m) + wet × m` (linear law; ends are exact) | Linear ramp 50 ms |

The skew values are computed with `skew = log(0.5) / log((centre − start) / (end − start))`
(`docs/DSP_RULES.md` §7, JUCE `juce_NormalisableRange.h` 8.0.18-security).
Both centres are strictly interior.

## Bounds and tests

- Feedback max 100 % (`DSP_RULES.md` §7). The loop is bounded by the clipper at
  `±0.5` plus the input, so at unity feedback the loop stays finite. At
  maximum settings the output can reach the `±2` guard: 1 ms delay, 100 %
  feedback, full-scale input and all 8 spine taps. The guard is the last line
  of defence, not a limiter. Keep the spine level and Warp in mind when mixing
  hot input.
- `tests/NecroDelayTests.cpp` (run with `tests/run.sh`, not part of CMake or
  CI) checks: delay accuracy within one sample at 44.1 / 48 / 96 kHz; spine tap
  positions and amplitudes; mix 0 % is bit-exact dry; bounded, finite output at
  extreme settings at 44.1 / 96 / 192 kHz; NaN and infinity input does not
  leak; render is identical at block sizes 512 / 37 / 1 (bar B1); float and
  double agree (max difference 2e-5); `prepare()` after use equals a fresh
  engine; the Time and Bite skew centres and endpoints. The suite runs under
  ASan and UBSan.
- Not covered by the headless suite: the parameter defaults and the APVTS
  wiring, which need `juce_audio_processors`. Those are left to pluginval.

## Build and validation

- `plugins/NecroDelay/CMakeLists.txt` is picked up by the root CMake glob, the
  same as every other plugin. It links `PluginUI` (for `BasePluginEditor`), `juce_audio_processors`,
  `juce_dsp` and `juce_audio_utils`.
- Editor: `NecroEditor` subclasses `BasePluginEditor` through its protected
  `CustomPanel` constructor (the shared base's contract for fixed panels), keeps
  the shared preset bar and parameter controls, and replaces the hardware skin
  with `NecroLookAndFeel`, which draws the Giger-style knobs. The editor
  artwork is drawn by the plugin itself.
- `VST3` only, `JUCE_VST3_CAN_REPLACE_VST2=0`,
  `JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0`.

## Verification status

- Compiled with `g++ -std=c++20 -O2 -Wall -Wextra -Wshadow -Wpedantic -Wconversion`:
  `PluginProcessor.cpp`, `NecroEditor.cpp` and `NecroDelayDSP.h` give no warnings
  from plugin code.
- Headless DSP suite: passes under ASan and UBSan (see Bounds and tests).
- Not yet run: the full CMake/VST3 build, pluginval, and a visual check of the
  editor. The sandbox has no X11 development headers, and JUCE's `juceaide`
  tool cannot build without them. These are CI's job (Windows build plus
  pluginval strictness 10).
