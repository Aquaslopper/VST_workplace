# Dispersion Piano — Design & Safety Record

## 1. Overview
`Dispersion Piano` is a polyphonic physical-modeling VST3 instrument built on **Extended Karplus-Strong / Digital Waveguide Synthesis with Non-Linear Stiffness Dispersion and Chaos-Modulated Exciters**.

- **Format & Identifiers**: VST3 Instrument (`IS_SYNTH TRUE`, `NEEDS_MIDI_INPUT TRUE`, `PLUGIN_MANUFACTURER_CODE Aplp`, `PLUGIN_CODE DsPn`, `PRODUCT_NAME "Dispersion Piano"`, `VST3_CATEGORIES Instrument Synth Piano`).
- **Parameter architecture**: Plain JUCE `addParameterGroup()` / `addParameter()` (no `APVTS`). XML root tag `"dispersionpiano"`, `version="1"`. All parameter IDs are frozen at v1.
- **DSP precision & layering**: Pure JUCE-free C++20 header `source/DispersionPianoDSP.h` (`double` recursive state, `float` delay-line ring buffers). Both `float` and `double` `processBlock()` supported (`supportsDoublePrecisionProcessing() == true`).
- **Concurrency**: Strictly zero-lock audio thread. Fixed preallocated 16-voice pool (up to 3 unison strings/voice = 48 waveguide strings max) — does not use `juce::Synthesiser`. UI keyboard (`juce::MidiKeyboardComponent`) pushes MIDI events through a preallocated lock-free SPSC ring buffer; audio-to-UI oscilloscope samples and voice telemetry flow via lock-free SPSC buffer / relaxed atomics.
- **UI**: Custom obsidian-and-champagne-gold `DispersionPianoEditor` styled exclusively with `shared/source/PianoLookAndFeel.{h,cpp}` matching `design/Dispersion Piano/UI_atlas.png`. Full right-click parameter context menus merging VST3 host `getContextMenuForParameter()` items (with collision-free lambda callbacks) alongside exact-value entry, quick values, copy/paste, default reset, and editor presets.

## 2. Signal Flow & Physics

1. **Exciter ("The Hammer")**
   - Dual-layer impulse per voice trigger:
     - **Variable-phase single-cycle non-linear polynomial pulse** windowed by `sin²(π u)` (`u ∈ [0, 1]`, zero value and slope at both endpoints), shifted in phase/asymmetry by `Pulse Phase (0–100%)`, duration controlled by `Mass (0–100%)` (`0.8–8.0 ms`, mildly scaled by pitch so bass hammers feel heavier and treble hammers crisper), with hammer weight compensation (`0.85 + 0.65 * mass`).
     - **Exponentially decaying noise burst** from a deterministic per-voice xorshift32 PRNG (no `rand()`), decay `1.2–7.0 ms`, crest-compensated (`0.65×`).
   - Mixed by `Noise / Scrape (0–100%)` using exact-endpoint trigonometric balance (`cos/sin`, exact `0` at endpoints).
   - Shaped by a **2-pole TPT SVF low-pass filter** (`Hardness`, `120 Hz` felt thud to `14 kHz` metallic tack, clamped to `<= 0.45 * fs`), modulated by `Velocity → Hardness` (exact bypass at `0%`).
   - Passed through a **feedforward strike-position comb filter** (`y[n] = g_comp * (x[n] - 0.94 * x[n - β T])` where `β ∈ [0.03, 0.50]` from `Strike Position`), cancelling even harmonics sharply at center (`h2/h1 ≈ 0.014` at `β=0.50`) and producing glassy/nasal tone near the bridge (`h2/h1 ≈ 0.82` at `β=0.03`). Normalized so max gain `g_comp * 1.94 <= 1.0`.
   - Passed through an exciter **1st-order 15 Hz DC blocker** so the initial strike introduces zero DC offset.

2. **Resonator ("The Stiff Wire")**
   - Preallocated `32768`-sample masked `float` ring buffer per string (and `16384`-sample exciter comb buffer; covers down to `16 Hz` at `384 kHz` with large margin).
   - Up to 3 unison strings per voice (`{-d, 0, +d}` cents from `Unison / Detune`, crossfaded smoothly from single string at `0 cents` with `1/√3` energy normalization).
   - **Per-sample canonical feedback loop order (`docs/DSP_RULES.md` §§1–5)**:
     1. Read fractional delay using **4-point Hermite cubic interpolation** in `double` precision, monotonically clamped to `[min(s1, s2), max(s1, s2)]` so interpolation can never overshoot or inject energy.
     2. Normalized 1st-order **DC blocker** (`10 Hz`): `H(z) = ((1 + R)/2)(1 - z^-1)/(1 - R z^-1)` (`H(1) = 0`, `|H(ω)| <= 1.0`).
     3. Frequency-dependent **one-pole low-pass loss filter**: `H(z) = (1 - p)/(1 - p z^-1)`, exact lossless bypass when `effDamp == 0`. For `effDamp > 0`, cutoff tracks `f0` relatively (`ratio = 36 * (2.2 / 36)^effDamp`, `dampFc = clamp(f0 * ratio, 120 Hz, 0.45 * fs)`), and pole `p` is solved in closed form so `|H(2*f0)|` matches `1 / sqrt(1 + (2*f0 / dampFc)^2)` identically across `44.1–384 kHz` (eliminating Nyquist frequency warping). `effDamp` combines `Damping`, `Keytrack Damping` (using transposed effective MIDI note), and chaotic `Damp Drift`.
     4. **All-pass dispersion filter cascade** (`1–8` active stages): `H_ap(z) = (a + z^-1)/(1 + a z^-1)`, rate-invariant exponential frequency map `apFreqHz` (`12 kHz -> 220 Hz`), `a = -exp(-2π * apFreqHz / fs)` clamped `|a| <= 0.985`, `|H_ap(ω)| ≡ 1.0`. Newly enabled stages reset cleanly to prevent mid-note state clicks; fractional delay smooths at ~20 Hz while active (snapping on note-on).
     5. Loop gain `g_loop = 10^(-3 / (decaySeconds * f0))` (strictly `< 1.0`, clamped `<= 0.9997`), transitioning smoothly to a natural piano felt damper release decay (`~0.10–0.42 s`) on note-off when sustain pedal is up.
     6. **Non-linear feedback saturation** applied to the feedback product `y = circulated * g_loop`, strictly after the all-pass cascade:
        - At `drive == 0 && asymmetry == 0`: strictly linear below `0.85` with a C¹ `tanh` knee into `0.98` (zero hard clamp discontinuity).
        - Continuous morph across **Soft (`tanh`)**, **Cubic** (`u - u³/3`, C¹ clamped), and **Hard-ish** (sharp `0.78*c` linear knee into `tanh`).
        - All three curves satisfy `f(0) = 0` and slope `|f'(x)| <= 1.0` everywhere — never creating net loop energy!
        - `Drive` (plus smoothed `Velocity → Drive` scaled by strike velocity) exponentially lowers the saturation ceiling `c = 0.95 * (0.18 / 0.95)^drive` so fortissimo hits drive deeply into harmonic saturation & intermodulation rumble and clean up naturally as energy decays below the knee.
        - `Asymmetry / Bias (-100%..+100%)` shifts the operating point (`b = asym * 0.60 * c`) with `f(b)` subtracted so `f(0) = 0` strictly, introducing even-order harmonics while the in-loop DC blocker removes residual AC asymmetry DC.
     7. Sum with exciter sample and write back to ring buffer clamped to `[-2.0, 2.0]`.
   - **Exact phase-delay pitch compensation**: Every string subtracts the exact unwrapped fundamental phase delay of `N` all-pass stages, the one-pole loss filter, and the `10 Hz` in-loop DC blocker from `T = fs / f0`. If the dispersion cascade delay exceeds `T - 2.0` on extreme high notes, `|a|` is automatically scaled back (14-step margin contraction) so `D_line >= 2.0` samples and pitch remains accurate.

3. **Micro-Modulation ("The Wear")**
   - Per-voice 3D **Lorenz chaotic attractor** (`σ = 10, ρ = 28, β = 8/3`) integrated in `double` precision with `dtBase = clamp(chaosRate * 0.75 / fs, 0, 0.004)` (~1 lobe orbit/sec at `1.0 Hz`) and state sanitization/reseeding if any variable leaves `[-100, 100]`.
   - `Chaos Spread (0–100%)` offsets initial voice phase seeds and slight rate ratios so chords breathe independently rather than modulating together like a single LFO.
   - `Wear / Drift` scales:
     - `Pitch Drift` (`±18 cents` max excursion modulating fractional delay length).
     - `Damp Drift` (`±0.35` max normalized damping shift modulating the loop loss cutoff).
   - At `Wear = 0%`, exact zero modulation by branch.

4. **Output & Master Safety**
   - Stereo voice panning subtly spreads across the keyboard (bass slightly left, treble slightly right, subtle unison string width).
   - Master `Gain (-60 dB .. +12 dB)` smoothed over `20 ms`, exact `0.0` at `-60 dB` and exact `1.0` at `0.0 dB` by branch.
   - Final gentle 1st-order `18 Hz` output DC guard to eliminate any subsonic residual from rapid re-triggering.
   - **Mandatory final hard safety clamp at `[-2.0, 2.0]` (`+6 dBFS`)** with bitwise IEEE-754 finite guard (unaffected by `/fp:fast`). **No hidden output limiter, `tanh`, or AGC on the master bus.**

## 3. Parameter Record (`docs/parameter-rules.md` §7)

| ID | Group | Name | Unit | Type | Range (step) | Default | Mapping / Basis | Smoothing |
|---|---|---|---|---|---|---|---|---|
| `hardness` | Exciter | Hardness | `%` | Float | `0–100` (`0.1`) | `55.0%` [DESIGN] | Linear; `120 Hz–14 kHz` exp cutoff | Per-note / 20 ms |
| `mass` | Exciter | Mass | `%` | Float | `0–100` (`0.1`) | `45.0%` [DESIGN] | Linear; `0.8–8.0 ms` duration + weight gain | Per-note |
| `scrape` | Exciter | Noise / Scrape | `%` | Float | `0–100` (`0.1`) | `35.0%` [DESIGN] | Linear; exact cos/sin balance | Per-note |
| `pulsePhase` | Exciter | Pulse Phase | `%` | Float | `0–100` (`0.1`) | `25.0%` [DESIGN] | Linear; phase/asymmetry shift | Per-note |
| `strikePos` | Exciter | Strike Position | — | Float | `0.0–1.0` (`0.001`) | `0.14` [DESIGN] | Power skew centre `0.25` (fine bridge control) | Per-note |
| `stiffness` | Resonator | Stiffness (B) | — | Float | `0.0–1.0` (`0.001`) | `0.28` [DESIGN] | Power skew centre `0.25` (fine piano dispersion) | 20 ms |
| `dispersionOrder` | Resonator | Stages | — | Int | `1–8` (`1`) | `4` [DESIGN] | Discrete integer stage count | Block boundary |
| `decay` | Resonator | Decay | `s` | Float | `0.1–60.0` (`0.01`) | `4.50 s` [DESIGN] | Power skew centre `4.0` (fine piano range, long drones) | 20 ms |
| `damping` | Resonator | Damping | `%` | Float | `0–100` (`0.1`) | `38.0%` [DESIGN] | Linear; relative `f0 * (36..2.2)` exp cutoff, exact bypass at 0% | 20 ms |
| `keytrackDamp` | Resonator | Keytrack Damping | `%` | Float | `-100–100` (`0.1`) | `40.0%` [DESIGN] | Linear; bipolar (transposed note), exact 0 | 20 ms |
| `drive` | Saturation | Drive | `%` | Float | `0–100` (`0.1`) | `22.0%` [DESIGN] | Exp ceiling `0.95 → 0.18`; C¹ clean at 0% | 20 ms |
| `asymmetry` | Saturation | Asymmetry | `%` | Float | `-100–100` (`0.1`) | `10.0%` [DESIGN] | Linear; bipolar bias, exact 0 | 20 ms |
| `curve` | Saturation | Curve | `%` | Float | `0–100` (`0.1`) | `25.0%` [DESIGN] | Linear; Soft(0) → Cubic(50) → Hard-ish(100) | 20 ms |
| `velDrive` | Saturation | Velocity → Drive | `%` | Float | `0–100` (`0.1`) | `45.0%` [DESIGN] | Linear; exact 0 branch | 20 ms |
| `wear` | Wear | Wear / Drift | `%` | Float | `0–100` (`0.1`) | `20.0%` [DESIGN] | Linear; exact 0 branch | 20 ms |
| `pitchDrift` | Wear | Pitch Drift | `%` | Float | `0–100` (`0.1`) | `35.0%` [DESIGN] | Linear; `±18 cents` max | 20 ms |
| `dampDrift` | Wear | Damp Drift | `%` | Float | `0–100` (`0.1`) | `30.0%` [DESIGN] | Linear; `±0.35` damp offset | 20 ms |
| `chaosRate` | Wear | Chaos Rate | `Hz` | Float | `0.01–5.00` (`0.01`) | `0.45 Hz` [DESIGN] | Power skew centre `0.50` (fine slow age drift) | 20 ms |
| `chaosSpread` | Wear | Chaos Spread | `%` | Float | `0–100` (`0.1`) | `65.0%` [DESIGN] | Linear; per-voice Lorenz seed offset | Per-note |
| `velHardness` | Global | Velocity → Hardness | `%` | Float | `0–100` (`0.1`) | `65.0%` [DESIGN] | Linear; exact 0 branch | Per-note |
| `unisonDetune` | Global | Unison / Detune | `cents` | Float | `0.0–50.0` (`0.1`) | `8.0 cents` [DESIGN] | Linear; exact single string at 0 cents | 20 ms |
| `transpose` | Global | Transpose | `st` | Int | `-12–12` (`1`) | `0 st` [DEF] | Discrete integer semitones | Per-note |
| `gain` | Global | Gain | `dB` | Float | `-60.0–12.0` (`0.1`) | `0.0 dB` [DEF] | Linear in dB; exact `0.0` at `-60 dB`, exact `1.0` at `0 dB` | 20 ms |

## 4. Audio Safety Case (`docs/audio-safety.md` §2)
- **Gain & energy map**: Every stage inside the feedback loop is non-expansive: monotonic-clamped Hermite interpolation (`|y| <= max(|s1|,|s2|)`), normalized 10 Hz DC blocker (`|H| <= 1.0`), one-pole LPF (`|H| <= 1.0`), all-pass dispersion cascade (`|H| ≡ 1.0`), loop gain `g_loop <= 0.9997 < 1.0`, C¹ saturator with `|f'(x)| <= 1.0` and `f(0) = 0`.
- **Loop-energy proof**: By sub-multiplicativity, per-cycle contraction factor is strictly `< g_loop < 1.0` at every frequency, amplitude, sample rate, stage count, stiffness, drive, bias, and curve mode. Unbounded growth and self-oscillation are mathematically impossible.
- **Note-off / decay guarantee**: Releasing a note (with sustain pedal up) smoothly lowers `g_loop` to a damped piano decay (`~0.10–0.35 s`) even when `Decay = 60 s`. Output decays strictly to silence after note-off.
- **Hostile inputs & state**: Bitwise IEEE-754 finite guard rejects NaN/Inf under `/fp:fast`. Loaded XML parameters are sanitized and clamped to `[0, 1]`. Zero-initialized ring buffers and filter states in constructor, `prepare()`, and `reset()`.
- **Assumptions & residual risks**: Supports `44.1–192 kHz`, mono/stereo output, zero-length/oversized blocks. Downstream monitor/PA analog gain is outside plugin control; digital output is strictly hard-clamped at `[-2.0, 2.0]` (`+6 dBFS`).

## 5. Verification Plan
- Pure-C++ ASan+UBSan headless DSP suite (`tools/headless-test/plugins/DispersionPiano/dsp_tests.cpp`):
  - Exact pitch accuracy verification across octaves, stiffness values, and dispersion stage counts (1–8).
  - Stiffness dispersion verification (higher partials stretched sharper at high `B` vs low `B`).
  - Exciter controls verified active (`Hardness`, `Mass` weight, `Strike Position` even-harmonic comb cancellation).
  - Nonlinear saturation verification (`Drive`, `Asymmetry` even harmonics, `Curve` Soft vs Cubic vs Hard-ish, `Vel → Drive` high velocity growls then cleans up as it decays).
  - Lorenz wear verification (`Wear = 0` deterministic/static, `Wear = 100%` drifts pitch & damping organically; `Chaos Spread` decorrelates polyphonic voices).
  - Safety tests: all-min / all-max endpoints, 60 s drone decay + release to silence, extreme simultaneous 16-voice polyphony chord, DC offset check, NaN/Inf check, hostile parameter fuzz, sample-rate invariance (`44.1–192 kHz`, bar B2), block-partition invariance (`B1`), reset-equals-fresh, zero-length and oversized blocks, and strict `operator new` allocation trap during rendering.
  - Audit regressions: `pendingRetrigger` + immediate `noteOff` / Panic, mid-note `Stages 1→8→1`, normal-note `Drive 0%→100%` saturation, and `Mass 0%→100%` weight.
- Full JUCE `PluginProcessor` ASan+UBSan harness (`tools/headless-test/plugins/DispersionPiano/tests.cpp`):
  - Metadata & 23-parameter contract, float/double `processBlock()`, zero/oversized blocks, UI MIDI queue, mono layout, XML state round-trip, corrupt XML sanitization, `resetAllParametersToDefault()`, `curveParam` `"Cubic 25%"` round-trip, and all 6 presets.
