# YoinReverb — design note and parameter record

Written before any `.cpp` (`docs/agent-workflow.md` §5). This file is the
per-plugin parameter record required by `docs/parameter-rules.md` §7 and the
safety case required by `docs/audio-safety.md` §2. All files for this plugin
live in `plugins/YoinReverb/`.

Source of the sound: the "YOIN — Reverb" description (damp paper receiving
ink; pre-delay, 24-tap early reflections, diffuser + 16-line FDN with Hadamard
mixing, in-loop three-band damping, asynchronous modulation with cubic
interpolation, mineral soft-clip, twelve Hanafuda macro cards). Layout source:
the supplied mockup (`/tmp/arena-coding-uploads/mockup.webp`).

## What it is

A stereo reverb. The dry signal is never delayed. The wet path is:
pre-delay → 24 early taps (wet only) and a 4-stage allpass diffuser → 16-line
feedback delay network → stereo output.

Two requested items are **not in `juce::dsp`** and are therefore custom code
(`AGENTS.md` §2): the 16-line Hadamard FDN and the per-line in-loop 3-band
damping with a per-line modulated delay. The shelf and peak coefficients come
written out in the processor as the RBJ cookbook formulas (same formulas as
`juce::dsp::IIR::ArrayCoefficients`). They are not taken from JUCE's IIR
module because the headless harness does not compile that module: its
undefined symbols are auto-stubbed and return garbage, which hid the damping
path in the first run. The biquad state update is 6 lines. Delay lines are
`juce::dsp::DelayLine`, used under JUCE's read-pointer rule (see
Implementation notes).

## Signal flow (per sample, double state, float delay storage)

1. **Input sanitise**: `x = |in| ≤ 100 ? in : 0`.
2. **Pre-delay line** (`DelayLine<float, Linear>`, 2 ch, max 300 ms):
   `p = read(predelay)`; the dry path is not read from this line.
3. **Early reflections**: 12 taps per channel read from the same line at
   `predelay + tapTime` (taps: L 3.1…73.2 ms, R 3.8…79.5 ms, unevenly spaced,
   R offset by a ~0.7 ms ITD). Tap gain `g_k = √(1−0.88²)·0.88^k` (energy
   normalised: Σg² = 1 per channel). Each tap is low-passed by a 1-pole whose
   cutoff is set by **Edge** (log map 12 kHz at 0 % → 1.5 kHz at 100 %).
4. **Diffuser** (Schroeder allpass series, 4 stages per channel, delays
   L 4.8/7.2/10.1/13.7 ms, R 5.3/7.9/10.9/14.6 ms). Stage:
   `w = x + g·d; y = d − g·w; push w`, `d` = delayed `w`. `g = 0.7·Wash`.
   `|g| ≤ 0.7` ⇒ all-pass, stable; not inside the FDN loop.
5. **FDN input**: line `i` receives `(i even ? dL : dR) · 1/√8`.
6. **FDN loop** (16 lines, canonical order of `docs/DSP_RULES.md` §1):
   a. Read: `DelayLine<float, Lagrange3rd>` (cubic) at
      `smoothedDelay_i + depth · w_i(t)` (see Modulation).
   b. 1st-order DC blocker, 15 Hz, `y = x − x₁ + R·y₁`, `R = e^(−2π·15/sr)`.
   c. Three cascaded biquads (shelf / peak / shelf): low shelf 120 Hz,
      peak 1 kHz, high shelf 8 kHz; all `Q = 0.71`; gains are cut-only
      (−12…0 dB). Cutoffs clamped to `≤ 0.45·sr`.
   d. Mineral Pigment: `x' = (1−m)·x + m·tanh(4x)/4` (gain-normalised,
      `|tanh(u)/u| ≤ 1`, so `|x'| ≤ |x|`). Skipped by branch when `m = 0`.
   e. Decay gain `g_i = 10^(−3·L_i / T60)` with `L_i` the target length in
      seconds and `T60` = Decay (−60 dB after `T60`).
   f. Hadamard H16 (orthonormal, `1/4` normalisation, fast in-place butterflies)
      mixes the 16 products.
   g. **Feedback-product soft clipper**: `0.5·tanh(v / 0.5)` per line
      (`docs/DSP_RULES.md` §2, ceiling `−6.02 dBFS`).
   h. Write: `line_i ← clampWrite(input_i + clipped_i)`, clamp `±2`.
7. **Output**: `wetL = earlyGain·Σ early_L + (1/√8)·Σ_{i even} y_i`,
   `wetR` the same with odd lines. Early gain = `10^(EarlyLevel/20)`.
8. **Mix / Power**: `w = Mix · PowerSmooth`; `out = (1 − w)·dry + w·wet`.
   `w = 0` ⇒ bit-exact dry; `w = 1` ⇒ pure wet (`1 − 1 = 0` exact). Then the
   final per-sample clamp to `[−2, 2]` (`AGENTS.md` §7).

There is no output gain, no master limiter and no tanh on the master bus. The
only `tanh` calls are the feedback-product clipper and the mineral stage.

## Loop-energy argument (`docs/audio-safety.md` §1.3, §2.2)

Every element of the loop map `v ↦ clip(H · G · M(v))` is non-expansive in
the L2 norm, so the loop cannot grow:

| Element | Gain bound |
|---|---|
| DC blocker (1-pole HP, `0 < R < 1`) | `|H| ≤ 1` at all frequencies |
| Shelf/peak damping (cut-only, `G ∈ [0.25, 1]`) | `|H| ≤ 1` at all frequencies (RBJ shelves/peak with linear gain ≤ 1 are monotone between 1 and their gain) |
| Mineral stage | Lipschitz ≤ 1 (`d/dx[(1−m)x + m·tanh(4x)/4] = (1−m) + m·sech²(4x)` ≤ 1) |
| Decay gain `g_i = 10^(−3L_i/T60)` | `< 1` for all `L_i > 0`, `T60 > 0` |
| Hadamard H16 (orthonormal) | `‖Hv‖ = ‖v‖` |
| Feedback clipper `c·tanh(v/c)` | Lipschitz ≤ 1 (slope `sech² ≤ 1`) |
| Delay read (cubic, time-varying delay) | **Not** proven. Lagrange-3 weights can sum to more than 1 in magnitude (overshoot). The overshoot is bounded by the state clamp (±2) and the feedback clipper, and boundedness is measured in the suite (see Test plan) |

Product: `‖loop‖` decays by at least `max_i g_i` per pass, so the tail decays.
No intentional resonance exists; damping is cut-only, so no band is boosted
inside the loop. The early taps and the diffuser are outside the loop and
bounded by their gains (energy-normalised taps, allpass `|g| ≤ 0.7`).

Summing: the taps and allpass are FIR/all-pass, and the loop is decaying;
the output is a sum of finite terms bounded by the input energy times a
constant ≤ `1 + 1` (early + late), and then the final clamp.

## Gain map (`docs/audio-safety.md` §2.1)

| Path | Gain > 1? | Bound |
|---|---|---|
| Input sanitise | no | `|x| ≤ 100` else 0 |
| Early taps | no | energy-normalised `g_k`, Σg² = 1 per channel |
| Allpass | no | `|g| ≤ 0.7` |
| FDN input | no | `1/√8` |
| Loop | no | see the table above |
| Output | no | `1/√8`, early gain ≤ 1 (EarlyLevel max 0 dB) |
| Mix/Power | no | `w ∈ [0,1]` |
| Final | — | clamp `[−2, 2]` |

Interpolation weights: Lagrange-3 and Linear reads never exceed the stored
samples by more than the cubic overshoot of a band-limited signal; this
overshoot lies inside the loop bound above and is measured.

## Modulation (per line, asynchronous, willow-drift)

`w_i(t) = (sin θ_i + 0.5·sin ψ_i) / 1.5`, `θ_i += 2π·f_i/sr`, `ψ_i += 2π·0.37·f_i/sr`,
`f_i = ModRate · (1.0 + 0.113·i)`. The frequency ratios are distinct per line,
so no two lines share a phase-locked pattern. Depth in samples is
`depthMs·sr/1000` with `depthMs = min(8, 6 · ModDepth/100 · cardModMul)`.
Modulation is applied to the delay read, so the sum of all lines' pitch
drifts averages to zero (stereo image breathes).

## Size, prime delays, Morph cards

- Base line lengths (ms, 16 values 23.1 … 61.3) are physical. The target
  length of line `i` is `L_i = nextPrime(round(base_i · sizeScale · sr / 1000))`
  where `sizeScale = (0.6 + 0.8·Size/100) · cardSizeMul`. Prime targets are
  recomputed on the 32-sample control grid, so consecutive lines have
  mutually prime integer lengths at every size (trial-division search; the
  search cost is ≤ 16 × ~ 70 divisions per 32 samples).
- Actual read delay glides to the target by a 1-pole at 20 Hz
  (`docs/DSP_RULES.md` §5, pitch-glide mode), so a prime change never clicks.
- Max line length: largest `sizeScale` is `(0.6 + 0.8) · 1.30 = 1.82` (Aug
  card size multiplier 1.30). Longest base line 61.3 ms gives
  `61.3 · 1.82 + 8 ms (modulation guard) ≈ 120 ms`. The buffer is allocated
  for 140 ms (`kLineMaxMs`, `prepareToPlay`), and target lengths are clamped to
  `lineMaxSamples − 8`.

Morph: `Card A` and `Card B` pick two of 12 macro cards; `Morph` is the blend
(0 % = card A alone, 100 % = card B alone). Each card sets 6 offsets, the
effective value is `lerp(cardA, cardB, Morph)`:

| Card | size × | Damp High Δ dB | Mod × | Wash Δ % | Edge Δ % | Mineral Δ % |
|---|---|---|---|---|---|---|
| Jan Matsu | 0.80 | +2.5 | 0.5 | −10 | −30 | −10 |
| Feb Ume | 0.90 | +1.5 | 0.7 | −5 | −20 | −5 |
| Mar Sakura | 1.00 | +1.0 | 0.8 | 0 | −10 | 0 |
| Apr Wisteria | 1.10 | 0 | 1.2 | +5 | 0 | 0 |
| May Iris | 1.00 | −1.0 | 1.0 | 0 | 0 | +5 |
| Jun Peony | 1.20 | −2.0 | 0.9 | +10 | +5 | +10 |
| Jul Lespedeza | 1.10 | −3.0 | 1.1 | 0 | +5 | +5 |
| Aug Susuki | 1.30 | −4.0 | 1.0 | +5 | +10 | +25 |
| Sep Chrysanthemum | 1.05 | −2.5 | 1.3 | −5 | 0 | +5 |
| Oct Maple | 0.95 | −1.5 | 0.8 | +5 | −5 | 0 |
| Nov Willow in Rain | 1.00 | −5.0 | 2.0 | +25 | +15 | 0 |
| Dec Paulownia | 1.25 | −2.0 | 0.6 | +10 | +10 | +15 |

Each effective value is clamped to its legal range after the offset
(Damp High to −12…0 dB; Wash, Edge, Mineral, Mod depth to 0…100 %; size scale
has no clamp beyond its range). The table values are `[DESIGN]`: no
source fixes them; they are the musical mapping of the description
("Draw January: delays tighten…", "Draw November: diffusers open wide…").

The mockup shows 13 card slots with "FEB MATSU" at slot 3 and NOV in slot 2.
The description and Hanafuda's 12 months give 12 cards, with Feb = Ume and
Nov = Yanagi. This plugin follows the 12-card description.

## Parameter record (`docs/parameter-rules.md` §7)

IDs are `ParameterID` strings, version hint 1, frozen after release (§2.3).
XML root tag `yoinreverb`. Every float carries `withLabel`,
`withStringFromValueFunction` and `withValueFromStringFunction` (§2.5).
Skew centres are verified against `juce_NormalisableRange.h`
(`setSkewForCentre`, `docs/DSP_RULES.md` §7) in the headless suite.
Basis tags: [DESIGN] = recorded design decision with reason; [MOCK] = value
read from the supplied mockup; [DEF] = definitional; [REPO] = `AGENTS.md`.

| ID | Name / label / unit | Type | Range + step | Default (basis) | Mapping (reason) | DSP meaning | Smoothing |
|---|---|---|---|---|---|---|---|
| `predelay` | Pre-Delay / `ms` | Float | 0–200 ms, 0.1 | 32 ms [MOCK] | Power skew, centre 40 ms (interior) [DESIGN: fine resolution at short times where the breath is heard] | Read offset of the wet path; dry is not delayed | 20 ms ramp (sample-domain fractional read) |
| `early` | Early Level / `dB` | Float | −60…0 dB, 0.1 | −6.0 dB [MOCK] | Linear in dB; max 0 dB = unity [DESIGN: early taps never boost] | Gain of the 24 taps | 20 ms ramp (dB→linear) |
| `edge` | Edge / `%` | Float | 0–100 %, 0.1 | 52 % [MOCK slider position] | Linear % → log cutoff 12 kHz…1.5 kHz [DESIGN] | Per-tap 1-pole cutoff; 100 % = soft | 20 ms, coefficient on the 32-sample grid |
| `wash` | Wash / `%` | Float | 0–100 %, 0.1 | 64 % [MOCK] | Linear; `g = 0.7 · Wash` [DESIGN: |g| ≤ 0.7 keeps the allpass well inside stable] | Diffuser allpass gain | 20 ms ramp |
| `decay` | Decay / `s` | Float | 0.5–20 s, 0.01 | 3.8 s [MOCK] | Power skew, centre 3.8 s (interior) [DESIGN] | T60 in the FDN gains | 20 ms ramp, gains recomputed on the 32-sample grid |
| `size` | Size / `%` | Float | 0–100 %, 0.1 | 55 % [MOCK] | Linear; scale `0.6 + 0.8·Size` [DESIGN] | Scales the 16 prime line lengths | Targets on the grid; read glide 20 Hz |
| `dampHigh` | Damp High / `dB` | Float | −12…0 dB, 0.1 | −3.2 dB @ 8 kHz [MOCK] | Linear dB, **cut-only** (max 0 dB) [DESIGN: keeps every loop band at |H| ≤ 1, §Loop-energy] | High-shelf gain per loop pass | 20 ms ramp, grid |
| `dampMid` | Damp Mid / `dB` | Float | −12…0 dB, 0.1 | −1.0 dB @ 1 kHz [MOCK] | Linear dB, cut-only [DESIGN] | Peak gain at 1 kHz, Q 0.71 | 20 ms ramp, grid |
| `dampLow` | Damp Low / `dB` | Float | −12…0 dB, 0.1 | −0.5 dB @ 120 Hz [MOCK] | Linear dB, cut-only [DESIGN] | Low-shelf gain at 120 Hz, Q 0.71 | 20 ms ramp, grid |
| `mineral` | Mineral Pigment / `%` | Float | 0–100 %, 0.1 | 28 % [MOCK] | Linear; blend `(1−m)·x + m·tanh(4x)/4` [DESIGN] | In-loop soft-clip blend (odd symmetry, see Note) | 20 ms ramp |
| `modDepth` | Mod Depth / `%` | Float | 0–100 %, 0.1 | 22 % [MOCK] | Linear; excursion `min(8, 6 ms · %)` [DESIGN: 8 ms is the buffer headroom] | Delay-read excursion | 20 ms ramp |
| `modRate` | Mod Rate / `Hz` | Float | 0.05–5 Hz, 0.01 | 0.42 Hz [MOCK] | Power skew, centre 0.42 Hz (interior) [DESIGN] | Base rate of the 16 wandering LFOs | Phase advanced once per sample |
| `mix` | Mix / `%` | Float | 0–100 %, 0.1 | 62 % [MOCK] | Linear crossfade | `(1−w)·dry + w·wet` | 20 ms ramp |
| `cardA` | Card A / choice | Choice | 12 names, order frozen | Nov Willow in Rain (index 10) [MOCK highlight] | Order: Jan…Dec | Macro card A | None — discrete, read per block |
| `cardB` | Card B / choice | Choice | 12 names, order frozen | Aug Susuki (index 7) [MOCK highlight] | Order: Jan…Dec | Macro card B | None — discrete, read per block |
| `morph` | Morph / `%` | Float | 0–100 %, 0.1 | 0 % [DESIGN: default plays card A alone] | Linear blend A→B | Card blend | 20 ms ramp |
| `power` | Power / bool | Bool | off/on | on [MOCK "ON"] | Discrete | `w = Mix · PowerSmooth`; off fades to bit-exact dry | 20 ms ramp (exact at both ends) |

Note on the mineral stage: the mockup caption reads "soft-clip / even
harmonics". The stage is odd-symmetric, so it adds odd harmonics only. The
caption shown in the editor is "soft-clip", and the DSP does not claim even
harmonics.

Internal constants and their reasons:

- DC blocker 15 Hz (`docs/DSP_RULES.md` §3, range 10–20 Hz).
- Delay glide 20 Hz (`docs/DSP_RULES.md` §5, range 15–30 Hz).
- Feedback clipper ceiling 0.5 (`−6.02 dBFS`, `docs/DSP_RULES.md` §2).
- Bounded filter state `±2.0` (`docs/DSP_RULES.md` §4).
- Shelf/peak Q 0.71 (`AGENTS.md` §6, Butterworth point).
- Final guard `[−2, 2]` (`AGENTS.md` §7).
- Control grid 32 samples on the absolute sample counter (partition-invariant,
  B1).
- Parameter ramps 20 ms (`SmoothedValue<double>`, linear) [DESIGN].

## Editor

`YoinReverbEditor : BasePluginEditor` (custom panel). The base class supplies
the `HardwareLookAndFeel`, the 30 Hz timer, and `showContextMenuForParameter`,
which is the host context menu (right-click) for every control.
The base preset bar is not positioned (we do not call the base `resized`), so
the mockup header is drawn by the editor. There is no preset-file system in
this plugin; the `Preset:` box shows the active Card A name.

Controls: rotary knobs are `juce::Slider` (`RotaryHorizontalVerticalDrag`,
`HardwareLookAndFeel::setKnobStyle`), bound with
`juce::SliderParameterAttachment`. Horizontal sliders are `juce::Slider`
(`LinearHorizontal`), bound the same way. Card tiles and the ON lamp are
custom components bound with `AudioParameterChoice`/`AudioParameterBool`
setters inside gestures. Card click = Card A; Shift+click = Card B; right-click
= host context menu. Meters are fed by two relaxed atomic peaks written once
per block; no UI call is made on the audio thread.

The editor is 1568×1045 reference artwork, scaled to fit with a locked 3:2
aspect ratio.

## State

| State | Where | Precision / guard |
|---|---|---|
| Pre-delay line | `DelayLine<float, Linear>`, 2 ch, 300 ms | float delay storage |
| Diffuser allpass lines | `DelayLine<float, Linear>` ×8, fixed integer delays | float; `|g| ≤ 0.7` |
| FDN lines | `DelayLine<float, Lagrange3rd>` ×16, 140 ms | float |
| DC blocker, early LP, biquads | per line / per tap, `double` | states clamped to `±2` |
| LFO phases | `double` ×32 | advanced once per sample, wrap at 1 |
| Smoothers | `SmoothedValue<double>` × 16 | 20 ms linear, from parameters in `prepareToPlay` |
| Sample counter | `uint64_t` | control-grid phase |

`prepareToPlay` re-creates the line capacities, resets every state,
re-initialises every smoother, and keeps the sample counter, so a re-prepare
renders bit-identically to a fresh instance.

## Real-time safety

No allocation, lock, I/O or throw in `processBlock`. Coefficients are computed
on the 32-sample grid by value (`ArrayCoefficients` returns `std::array`).
Parameters are read once per block (`AudioParameterFloat::get()` is an atomic
load), and each smoother advances once per sample, shared across channels.
`ScopedNoDenormals` and the bus-enabled check open every `processBlock`.
Sanitisation is a range check (`v ≥ −100 && v ≤ 100`), never `std::isnan`
under `/fp:fast`.

## Safety case (`docs/audio-safety.md` §2)

1. Topology and gain map: above.
2. Loop-energy argument: above (non-expansive loop; all loop gains ≤ 1).
3. Assumptions: 44.1–192 kHz (tests run 8–192 kHz); mono and stereo; float
   and double paths; any block size including zero-length and oversized.
   Downstream monitor gain is not controlled by the plugin; the final guard
   is numeric only.
4. Worst cases considered: all-min and all-max endpoints; Decay 20 s with
   Size 100 %; Damp at 0 dB; Mineral 100 %; Mod 100 % with Mod Rate 5 Hz;
   Morph between extreme cards; hostile NaN/Inf/±1e6 input; corrupt state;
   silence after excitation; sample-rate switches; zero-input.
5. Measurements: the test plan below. Pass criteria are fixed here:
   peak ≤ 2.0; DC of the settled output ≤ 0.02; output decays to ≤ −60 dB
   (|x| < 1e-3) within 2 × Decay + 1 s after the input stops; no tone above
   the noise floor after the tail has decayed; finite output for all inputs.

## Test plan (`plugins/YoinReverb/tests/headless_tests.cpp`)

Run with the shared harness and an explicit `TESTS=` override. The build
output goes to `/tmp`, not into the repository (`tools/headless-test/build.sh`
hard-codes `tools/headless-test/build`; see the session note).

Coverage: parameter record (endpoints, defaults, skew centres against the real
`NormalisableRange`, choice counts and order, string round-trips); pre-delay
and early-tap positions from an impulse; Mix 0 bit-exact dry; Power off
bit-exact dry; silence in → silence out; decay gate after excitation; DC of
the settled wet output; loop-gain checks (per-band magnitude ≤ 1 for the
damping shelves, orthonormal H16, decay gains < 1); worst-case boundedness at
44.1, 96, 192 kHz; hostile input and recovery; block-size partition invariance
(B1); zero-length and oversized blocks (B4); sample-rate sweep 8–192 kHz (B2);
float and double paths; prepare/reset-equals-fresh; state round-trip; card
morph endpoints; parameter fuzz; no allocation inside `processBlock`.

Honest gaps: the harness stubs the GUI (`YoinReverbEditor` drawing and the
VST3 wrapper are not exercised here). Pluginval in CI owns those.

## Implementation notes (added after the first headless run)

- **JUCE delay-line read rule.** `DelayLine::popSample(ch, d, updateReadPointer)`
  reads relative to a read pointer that only moves when `updateReadPointer` is
  true. Single-tap lines (FDN lines, allpass stages) read with `true` once per
  sample, before the write. The pre-delay line is multi-tap: the 24 early taps
  read with `false`, then the pre-delay read (`true`) advances the pointer, and
  all reads happen before the write. The first version read every tap with
  `false`, so the pre-delay and allpass reads hit fixed slots and impulses were
  lost; the sine-wave test did not catch it.
- **Control-grid state is per instance.** `allpassGain`, `edgeCoeff`, and
  `sizeScale` are members, refreshed on absolute multiples of 32 samples. Once
  they were block-local, a block that did not start on a grid point ran with
  zero coefficients, so the output depended on block size. Block size 1 now
  matches block size 512 bit for bit.
- **Mix and morph smoothers** hold 0–1 values. Their initial values come from
  percent parameters, so `prepareToPlay` divides by 100 (the first 20 ms had
  used Mix 100 %).
- **Mineral** uses the 20 ms smoother per sample (the grid sets the target).

## Mockup deviations (mockup = `/tmp/arena-coding-uploads/mockup.webp`)

- The mockup's card strip has 13 cards (two "FEB" entries) and Nov in second
  place. The spec is 12 cards, Jan–Dec, so the strip is calendar order and Nov
  sits eleventh. Card A default Nov, Card B default Aug.
- The mockup's "24-TAP EARLY EARLY REFLECTIONS" is shown as "24-TAP EARLY
  REFLECTIONS" (duplicate word removed).
- The mockup's mineral caption "soft-clip / even harmonics" is shown as
  "soft-clip / odd harmonics" (see Note on the mineral stage).
- The Morph control is not in the mockup. A horizontal slider (0–100 %)
  was added under the card strip, so Card B is audible. Tap a card to set
  Card A, Shift-tap to set Card B.
- The A/B and folder buttons are drawn but have no behaviour yet. The spec
  defines no compare or preset-file feature.
- The preset box shows the Card A name and is not a dropdown.
- The "VST3 | 48kHz | v1.0" line is static text, so it does not report the
  host sample rate.
- Card artwork is a simple seasonal motif drawn in code, not the mockup's
  illustrations. The waveform strip and the decorative "L • • • R" dots are
  fixed patterns, not live readings.
- The logo mark and the 余韻 glyphs are not drawn (no CJK font is bundled).

## Test status

- Suite: `plugins/YoinReverb/tests/headless_tests.cpp`. Run it with a copy of
  `tools/headless-test/build.sh` that writes to `/tmp`, so no build artifacts
  land in the repository:
  `TESTS=plugins/YoinReverb/tests/headless_tests.cpp bash /tmp/yoin_build.sh plugins/YoinReverb && /tmp/yoin-build/harness 1`
- Last run: 0 failures under ASan and UBSan. Covered: parameter record (defaults,
  endpoints, card order), dry paths (power off; power switched off after the
  ramp; Mix 0), impulse and pre-delay position, bounds (peak ≤ 2), decay gate
  (3.8 s and 20 s worst case), settled DC ≤ 0.02 on a 220 Hz excitation, hostile
  input and recovery, block size 1 vs 512 (bit-exact), oversized blocks,
  zero-length blocks, 8 kHz / 96 kHz / 192 kHz, double precision, state round
  trip (including corrupt state), card morph endpoints, parameter fuzz.
- Not covered yet (gaps): the loop-gain checks listed in the test plan (per-band
  magnitude, H16 orthonormality, decay gains < 1); the no-allocation check in
  `processBlock`; the constant-input DC case (early taps are FIR, so a constant
  input gives a constant early DC, which the zero-mean test does not exercise);
  the GUI, which the headless harness does not build.
- Editor: `YoinReverbEditor.cpp` and `PluginProcessor.cpp` pass a
  `-fsyntax-only -Wall -Wextra` check against JUCE 8.0.18 with the shared
  `BasePluginEditor.h`. The editor has not been run or looked at in a host.
  The CMake build was not run (cmake is not installed here).
