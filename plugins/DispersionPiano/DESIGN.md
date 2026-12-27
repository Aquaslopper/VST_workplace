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
     - **Full-period struck-string hammer excitation** filling the string cycle smoothly (`pulseSec = T₀ * (0.36 + 0.58 * mass)`, clamped `[5 samples, 24 ms]`, `0.65 * T₀` at default `mass`), combining a `sin²(π u)` compression arch with `pulsePhase` harmonic skew and a fast percussive double-decay `attackBloom` (`~110–280 ms`, applied outside the feedback loop). No narrow pulsar spike or dead gap per cycle.
     - **Exponentially decaying noise burst** (multiplicative envelope, zero per-sample `exp`) from a deterministic per-voice xorshift32 PRNG (no `rand()`), crest-calibrated so `Scrape 0% → 100%` stays balanced in loudness.
   - Mixed by `Noise / Scrape (0–100%)` using exact-endpoint trigonometric balance (`cos/sin`, exact `0` at endpoints).
   - Shaped by a **pitch-tracked 2-pole TPT SVF low-pass filter** (`Hardness`, `200 Hz–15 kHz * (f0/261.6)^0.45`, clamped to `[120 Hz, 0.45 * fs]`), modulated by `Velocity → Hardness` (exact bypass at `0%`).
   - Passed through a **feedforward strike-position comb filter** (`y[n] = g_comp * (x[n] - depth * x[n - β T])`, `β ∈ [0.05, 0.50]`, `depth ∈ [0.62, 0.94]`), keeping warm singing fundamental across bass/mid while cancelling even harmonics cleanly at center (`β=0.50`).
   - Passed through an exciter **1st-order 15 Hz DC blocker** so the initial strike introduces zero DC offset.
   - Headroom calibrated (`exciterVelocityAmp <= 0.34`) so single notes sit around `-17..-14 dBFS` and 6-note fortissimo chords peak cleanly at `0.863` (`-1.3 dBFS`, `+6 dB` = `1.721`) with **zero hidden limiter**.

2. **Resonator ("The Stiff Wire") & Control-Rate Cache**
   - Preallocated `32768`-sample masked `float` ring buffer per string (and `16384`-sample exciter comb buffer; covers down to `16 Hz` at `384 kHz` with large margin).
   - Up to 3 unison strings per voice (`{-d, 0, +d}` cents from `Unison / Detune`, crossfaded smoothly from single string at `0 cents` with `1/√3` energy normalization).
   - **Rate-invariant control-rate coefficient update** (`controlInterval = clamp(round(fs / 1500), 16, 128)`, `32` samples @ `48 kHz`): moves all `pow`, `sin`, `cos`, `atan2`, `exp`, `sqrt`, Lorenz integration, and 14-step phase-delay margin contraction out of the per-sample loop (4.1× faster: `16.9%` vs `73.0%` of 1 core RT for 16 default voices @ `48 kHz`). Per-voice countdown preserves exact block-partition invariance (`B1`). Note-off, sustain release, pitch bend, and `snapParameters()` force immediate recalculation on sample 0.
   - **Per-sample canonical feedback loop order (`docs/DSP_RULES.md` §§1–5)**:
     1. Read fractional delay using **4-point Hermite cubic interpolation** in `double` precision, monotonically clamped to `[min(s1, s2), max(s1, s2)]` so interpolation can never overshoot or inject energy.
     2. Normalized 1st-order **DC blocker** (`10 Hz`): `H(z) = ((1 + R)/2)(1 - z^-1)/(1 - R z^-1)` (`H(1) = 0`, `|H(ω)| <= 1.0`).
     3. Frequency-dependent **one-pole low-pass loss filter**: `H(z) = (1 - p)/(1 - p z^-1)`, exact lossless bypass when `effDamp == 0`. For `effDamp > 0`, cutoff tracks `f0` over a wide acoustic range (`ratio = 80 * (3.0 / 80)^effDamp`, `dampFc = clamp(f0 * ratio, 140 Hz, 0.45 * fs)`), and pole `p` is solved in closed form so `|H(2*f0)|` matches `1 / sqrt(1 + (2*f0 / dampFc)^2)` identically across `44.1–384 kHz`.
     4. **All-pass dispersion filter cascade** (`1–8` active stages): `H_ap(z) = (a + z^-1)/(1 + a z^-1)`, pitch-tracked dispersion ratio `apRatio = 32.0 * (1.45 / 32.0)^stiffness` tilted upward for shorter/thicker treble strings (`pitchTilt = clamp((f0 / 261.63)^0.40, 0.65, 2.20)`), `apFreqHz = clamp(f0 * apRatio / pitchTilt, 80 Hz, 0.45 * fs)`, `a = -exp(-2π * apFreqHz / fs)` clamped `|a| <= 0.985`, `|H_ap(ω)| ≡ 1.0`. Newly enabled stages reset cleanly; shared across unison strings.
     5. Loop gain `g_loop = clamp(10^(-3 / (decaySeconds * f0)) / |H_loss(f0)|, 0.0, 0.9997)`, compensating one-pole droop at `f0` so `Decay` seconds represent an honest acoustic `T60` across bass, mid, and treble, transitioning smoothly to felt-damper release (`~0.11–0.44 s`) on note-off.
     6. **Non-linear feedback saturation** applied to the feedback product `y = circulated * g_loop`, strictly after the all-pass cascade:
        - At `drive == 0 && asymmetry == 0`: strictly linear below `0.85` with a C¹ `tanh` knee into `0.98`.
        - Continuous morph across **Soft (`tanh`)**, **Cubic**, and **Hard-ish**, all satisfying `f(0) = 0` and `|f'(x)| <= 1.0`.
        - `Drive` exponentially lowers the saturation ceiling `c = 0.95 * (0.06 / 0.95)^(d^0.65)` calibrated to the `-1.3 dBFS` chord gain staging so high Drive produces rich bass growl and intermodulation rumble.
     7. Single bitwise IEEE-754 finite guard per string (auto-resets on non-finite) and ring writeback clamped to `[-2.0, 2.0]`. Internal loop stages use branchless `fastClamp`.
   - **Exact phase-delay pitch compensation**: Every string subtracts the exact unwrapped fundamental phase delay of `N` all-pass stages, the one-pole loss filter, and the `10 Hz` in-loop DC blocker from `T = fs / f0`, with 14-step margin contraction ensuring `D_line >= 3.0` samples.

3. **Micro-Modulation ("The Wear")**
   - Per-voice 3D **Lorenz chaotic attractor** (`σ = 10, ρ = 28, β = 8/3`) initialized directly on the butterfly attractor lobe (`(±8.48, ±8.48, 27.0)`) so `Wear`, `Pitch Drift`, `Damp Drift`, `Chaos Rate`, and `Chaos Spread` respond immediately from sample 1 instead of idling near the unstable origin. Stepped at control rate (`dt = clamp(chaosRate * 0.75 * controlInterval / fs, 0, 0.02)`).
   - `Wear / Drift` scales `Pitch Drift` (`±26 cents` max) and `Damp Drift` (`±0.65` max damping offset); exact zero modulation at `Wear = 0%`.

4. **Soundboard Body & Output Safety**
   - Pure zero-comb **4-band minimum-phase stereo spruce soundboard EQ** (`SoundboardPeak`: `138/146 Hz +3.2 dB`, `308/324 Hz +1.8 dB`, `470/488 Hz -2.8 dB`, `1080/1140 Hz +2.2 dB`) followed by a gentle `7.2 kHz` 1-pole air low-pass filter shapes the wooden body tone without any comb-filter ringing, reverb wash, or hidden limiting.
   - Stereo voice panning subtly spreads across the keyboard.
   - Master `Gain (-60 dB .. +12 dB)` smoothed over `20 ms`, exact `0.0` at `-60 dB` and exact `1.0` at `0.0 dB` by branch.
   - Final 1st-order `18 Hz` output DC blockers and mandatory hard safety clamp at `[-2.0, 2.0]` (`+6 dBFS`). **No hidden output limiter, `tanh`, or AGC.**
   - **Race-free `HOLD` sustain sync**: `DispersionPianoEditor` tracks `sustainPendingUi` / `sustainPendingTarget` / `lastSeenAudioPedal` so clicking `HOLD` stays immediately latched while waiting for the audio thread to drain `uiMidiQueue` (even when DAW playback is idle), while still tracking external hardware MIDI CC 64 edges.

## 3. Parameter Record (`docs/parameter-rules.md` §7)

| ID | Group | Name | Unit | Type | Range (step) | Default | Mapping / Basis | Smoothing |
|---|---|---|---|---|---|---|---|---|
| `hardness` | Exciter | Hardness | `%` | Float | `0–100` (`0.1`) | `50.0%` [DESIGN] | Linear; pitch-tracked `200 Hz–15 kHz` exp cutoff | Per-note / 20 ms |
| `mass` | Exciter | Mass | `%` | Float | `0–100` (`0.1`) | `50.0%` [DESIGN] | Linear; `T₀ * (0.36–0.94)` contact time + `0.72–1.44×` weight | Per-note |
| `scrape` | Exciter | Noise / Scrape | `%` | Float | `0–100` (`0.1`) | `12.0%` [DESIGN] | Power skew centre `25.0`; exact cos/sin balance | Per-note |
| `pulsePhase` | Exciter | Pulse Phase | `%` | Float | `0–100` (`0.1`) | `30.0%` [DESIGN] | Linear; unipolar felt skew + phase bite | Per-note |
| `strikePos` | Exciter | Strike Position | — | Float | `0.0–1.0` (`0.001`) | `0.22` [DESIGN] | Power skew centre `0.25` (`β ∈ [0.05, 0.50]`) | Per-note |
| `stiffness` | Resonator | Stiffness (B) | — | Float | `0.0–1.0` (`0.001`) | `0.14` [DESIGN] | Power skew centre `0.35`; pitch-tracked `apRatio 32→1.45` `(f0/261.6)^0.40` | 20 ms |
| `dispersionOrder` | Resonator | Stages | — | Int | `1–8` (`1`) | `4` [DESIGN] | Discrete integer stage count | Block boundary |
| `decay` | Resonator | Decay | `s` | Float | `0.1–60.0` (`0.01`) | `4.50 s` [DESIGN] | Power skew centre `4.0`; `|H_loss(f0)|`-compensated T60 | 20 ms |
| `damping` | Resonator | Damping | `%` | Float | `0–100` (`0.1`) | `30.0%` [DESIGN] | Linear; perceptual `d^0.72`, `f0 * (140..3.2)`, exact bypass at 0% | 20 ms |
| `keytrackDamp` | Resonator | Keytrack Damping | `%` | Float | `-100–100` (`0.1`) | `25.0%` [DESIGN] | Linear; bipolar `±0.82` tilt (transposed note), exact 0 | 20 ms |
| `drive` | Saturation | Drive | `%` | Float | `0–100` (`0.1`) | `0.0%` [DESIGN] | Power skew centre `30.0`; `d^0.65` ceiling `0.95 → 0.06`, outside-loop makeup | 20 ms |
| `asymmetry` | Saturation | Asymmetry | `%` | Float | `-100–100` (`0.1`) | `0.0%` [DESIGN] | Linear; asymmetric ceiling `f'(0) ≡ 1.0` (zero damping loss), exact 0 | 20 ms |
| `curve` | Saturation | Curve | `%` | Float | `0–100` (`0.1`) | `25.0%` [DESIGN] | Linear; Soft(0) → Cubic(50) → Hard-ish(100) | 20 ms |
| `velDrive` | Saturation | Velocity → Drive | `%` | Float | `0–100` (`0.1`) | `0.0%` [DESIGN] | Linear; exact 0 branch | 20 ms |
| `wear` | Wear | Wear / Drift | `%` | Float | `0–100` (`0.1`) | `8.0%` [DESIGN] | Power skew centre `30.0`; exact 0 branch | 20 ms |
| `pitchDrift` | Wear | Pitch Drift | `%` | Float | `0–100` (`0.1`) | `25.0%` [DESIGN] | Linear; `±36 cents` max | 20 ms |
| `dampDrift` | Wear | Damp Drift | `%` | Float | `0–100` (`0.1`) | `25.0%` [DESIGN] | Linear; `±0.85` damp offset | 20 ms |
| `chaosRate` | Wear | Chaos Rate | `Hz` | Float | `0.01–5.00` (`0.01`) | `0.45 Hz` [DESIGN] | Power skew centre `0.50` (`1.8×` Lorenz rate scale) | 20 ms |
| `chaosSpread` | Wear | Chaos Spread | `%` | Float | `0–100` (`0.1`) | `65.0%` [DESIGN] | Linear; per-voice Lorenz lobe seed offset | Per-note |
| `velHardness` | Global | Velocity → Hardness | `%` | Float | `0–100` (`0.1`) | `65.0%` [DESIGN] | Linear; exact 0 branch | Per-note |
| `unisonDetune` | Global | Unison / Detune | `cents` | Float | `0.0–50.0` (`0.1`) | `1.6 cents` [DESIGN] | Power skew centre `6.0`; equal-energy 1→3 crossfade | 20 ms |
| `transpose` | Global | Transpose | `st` | Int | `-12–12` (`1`) | `0 st` [DEF] | Discrete integer semitones | Per-note |
| `gain` | Global | Gain | `dB` | Float | `-60.0–12.0` (`0.1`) | `0.0 dB` [DEF] | Power skew centre `-6.0 dB`; exact `0.0` at `-60 dB`, `1.0` at `0 dB` | 20 ms |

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
