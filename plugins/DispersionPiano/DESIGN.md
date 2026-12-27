# Dispersion Piano — Design & Safety Record

## 1. Overview
`Dispersion Piano` is a 100% procedural (zero-sample) polyphonic physical-modeling VST3 concert grand piano that extends into weathered inharmonic, saturated, and chaotic prepared-piano territory.

- **Architecture (rebuilt from Karplus-Strong waveguide -> Coupled Modal Grand Piano)**:
  - **Exciter**: Implicitly substepped **Stulov nonlinear hysteretic felt hammer ODE** (`kHammerSubsteps = 8`) coupled to per-key Steinway D hammer/string chorus mass tables (`single` < MIDI 30, `double` 30..45, `triple` > 45), combined with a continuous **Chaigne-Askenfelt felt contact spectrum** and **wooden keybed/action knock + band-passed felt scrape transient**.
  - **Strings**: Up to **32 paired Weinreich modal resonators per voice** (`Prompt` vertical polarization, strong bridge coupling / fast early decay + `Singing A/B` horizontal/chorus polarization, weak bridge coupling / long singing aftersound), obeying the **exact stiff-string dispersion law** $f_n = n f_0 \sqrt{(1 + B n^2)/(1 + B)}$ and subtle **Railsback stretch tuning** across the keyboard.
  - **Soundboard**: **28-mode orthotropic Sitka spruce plate** (`Lx=1.85m, Ly=1.25m, Dx=2430 N·m, Dy=20000 N·m, Dxy=2090 N·m, mu=6.6 kg/m²`, `Q = 4.5..7.5` to prevent wolf spikes) driven across **4 curved bridge zones** with symmetric M/S stereo mic pickup (zero sparse comb delays, zero destructive `h1` cancellation).
  - **Sympathetic Resonance**: Shared bridge bus feeding both a **16-string passive sympathetic harp** (blooms when sustain pedal is lifted) and **undamped/silently held voices** (rate-invariant `48000 / fs` coupling).
- **Format & Identifiers**: VST3 Instrument (`IS_SYNTH TRUE`, `NEEDS_MIDI_INPUT TRUE`, `PLUGIN_MANUFACTURER_CODE Aplp`, `PLUGIN_CODE DsPn`, `PRODUCT_NAME "Dispersion Piano"`, `VST3_CATEGORIES Instrument Synth Piano`).
- **Parameter architecture**: Plain JUCE `addParameterGroup()` / `addParameter()` (no `APVTS`). XML root tag `"dispersionpiano"`, `version="1"`. All 23 parameter IDs are frozen at v1.
- **DSP precision & layering**: Pure JUCE-free C++20 header `source/DispersionPianoDSP.h` (`double` state throughout). Both `float` and `double` `processBlock()` supported (`supportsDoublePrecisionProcessing() == true`).
- **Concurrency**: Strictly zero-lock, zero-allocation audio thread. Fixed preallocated 16-voice pool. UI keyboard pushes MIDI events through a lock-free epoch-safe SPSC ring buffer; audio-to-UI oscilloscope samples flow via lock-free SPSC buffer.
- **UI**: Custom obsidian-and-champagne-gold `DispersionPianoEditor` styled with `shared/source/PianoLookAndFeel.{h,cpp}`. Race-free `HOLD` sustain sync.

## 2. Signal Flow & Physics

1. **Exciter ("The Hammer" — Stulov Felt ODE + Action Mechanics)**
   - Real per-key physical hammer mass (`11.1 g` at `A0` → `5.7 g` at `C8`), scaled by `Mass` (`0.35×..2.60×`), colliding with chorus string mass (`single / double / triple`).
   - Implicit short-memory Stulov felt damping (`F = (F_spring + tau * dF/du * v_rel) / (1 + tau * dF/du * effMassInv * dt)`, strictly non-negative `F >= 0`, `kHammerSubsteps = 8`).
   - `Hardness` + `Velocity → Hardness` scale both felt stiffness `K`, exponent `p`, and the pitch-tracked Chaigne-Askenfelt felt contact spectral corner `fFelt` (`h1` preserved at `1.0`).
   - `Pulse Phase` shifts Stulov felt hysteresis memory time `tau` (`0.08×..3.40×`).
   - `Strike Position` evaluates the exact spatial mode shape $\phi_n = \sin(n \pi \beta)$ (`β ∈ [0.045, 0.50]`, default `0.22 → β = 0.145 ≈ 1/6.9` Steinway strike ratio, `1.0 → β = 0.50` exact even-harmonic null).
   - `Noise / Scrape` blends a short wooden keybed/shank knock (`165–345 Hz`) and a band-passed felt brush transient (exact `0.0` at `0%` or silent key holds `vel < 0.015`).

2. **Resonator ("The Stiff Wire" — Weinreich Prompt + Singing Modal Bank)**
   - Exact complex phasor rotation per mode (`4 mul + 2 add` per sample, unconditionally passive with sample-rate-invariant `rMax = exp(-6.907755 / (120 * fs)) < 1.0`).
   - Default `stiffness = 0.14, stages = 4` matches published **Steinway D** inharmonicity coefficients (`C2=0.00015, C3=0.00020, C4=0.00040, C5=0.00140, C6=0.00400`).
   - `Stiffness = 0.0` gives exact harmonic (`B = 0`). `Stiffness > 0.14` climbs smoothly toward heavy iron bar / bell (`B` up to `0.052+`).
   - `Stages (1–8)` scales dispersion fidelity / order (`0.34×` gentle at `1`, `1.00×` Steinway at `4`, `2.15×` full bell at `8`).
   - Real **Weinreich two-stage decay**: `Prompt` decays at `2.15 * sigma`, `Singing A/B` decay at `0.34 * sigma` (`M60`: ~`38 dB/s` early → ~`11.5 dB/s` late, `3.3×` ratio).
   - Per-partial frequency-dependent damping `sigma_n = sigma_0 * (1 + alpha1*(f_rel - 1) + alpha2*(f_rel^2 - 1))`, tilted across registers by `Keytrack Damping`.
   - Subtle nonlinear tension pitch glide on loud `ff` bass/mid attacks.
   - Per-voice `Drive` / `Asymmetry` / `Curve` / `Velocity → Drive` bridge/wire saturation (`applyLoopSaturation`, `f(0) = 0`, `|f'(x)| <= 1.0`, exact bypass at `drive = 0, asym = 0`).
   - Rate-invariant control-rate coefficient cache (`controlInterval = clamp(round(fs / 1500), 16, 128)`).

3. **Wear ("Lorenz Chaotic Drift")**
   - Per-voice 3D Lorenz attractor (`σ = 10, ρ = 28, β = 8/3`) seeded on the butterfly lobe, modulating pinblock pitch drift (`±36 cents`) and aged felt damping drift (`±0.85`). Exact zero modulation at `Wear = 0%`.

4. **Soundboard, Sympathetic Harp & Output Safety**
   - **28-mode orthotropic Sitka spruce plate** across 4 curved bridge zones with energy-normalized symmetric M/S stereo pickup (`0.80*air + 0.14*cab + 0.55*bodyMid ± 0.95*bodySide`), zero comb ringing, zero destructive `h1` cancellation.
   - **16-string passive sympathetic harp** + **per-voice bridge sympathetic wake-up** (both strictly scaled by `48000 / sampleRate` for exact multi-rate parity).
   - Final 1st-order `8 Hz` output DC blockers and mandatory hard safety clamp at `[-2.0, 2.0]` (`+6 dBFS`). **No hidden output limiter, compressor, or AGC.**

## 3. Parameter Record (23 Frozen v1 Parameters)

| ID | Group | Name | Unit | Type | Range (step) | Default | Mapping / Physics | Smoothing |
|---|---|---|---|---|---|---|---|---|
| `hardness` | Exciter | Hardness | `%` | Float | `0–100` (`0.1`) | `50.0%` | Linear; Stulov felt `K`, `p`, & `fFelt` contact width | Per-note |
| `mass` | Exciter | Mass | `%` | Float | `0–100` (`0.1`) | `50.0%` | Linear; hammer mass `0.35×..2.60×` + balanced weight | Per-note |
| `scrape` | Exciter | Noise / Scrape | `%` | Float | `0–100` (`0.1`) | `12.0%` | Skew `25.0`; wooden keybed knock + BP felt brush | Per-note |
| `pulsePhase` | Exciter | Pulse Phase | `%` | Float | `0–100` (`0.1`) | `30.0%` | Linear; Stulov hysteresis memory `tau` (`0.08×..3.40×`) | Per-note |
| `strikePos` | Exciter | Strike Position | — | Float | `0.0–1.0` (`0.001`) | `0.22` | Skew `0.25`; exact `sin(n*pi*beta)` (`0.045..0.50`) | Per-note |
| `stiffness` | Resonator | Stiffness (B) | — | Float | `0.0–1.0` (`0.001`) | `0.14` | Skew `0.35`; exact Steinway D at `0.14`, `B=0` at `0` | 20 ms |
| `dispersionOrder` | Resonator | Stages | — | Int | `1–8` (`1`) | `4` | Discrete dispersion order gain (`0.34×..2.15×`, `1.0×` at 4) | 20 ms |
| `decay` | Resonator | Decay | `s` | Float | `0.1–60.0` (`0.01`) | `4.50 s` | Skew `4.0`; register-scaled fundamental `T60` | 20 ms |
| `damping` | Resonator | Damping | `%` | Float | `0–100` (`0.1`) | `30.0%` | Linear; quadratic partial loss `alpha1/alpha2` | 20 ms |
| `keytrackDamp` | Resonator | Keytrack Damping | `%` | Float | `-100–100` (`0.1`) | `25.0%` | Linear; bipolar `±0.72` register tilt | 20 ms |
| `drive` | Saturation | Drive | `%` | Float | `0–100` (`0.1`) | `0.0%` | Skew `30.0`; per-voice bridge saturation + makeup | 20 ms |
| `asymmetry` | Saturation | Asymmetry | `%` | Float | `-100–100` (`0.1`) | `0.0%` | Linear; asymmetric ceiling (`f'(0) == 1.0`) | 20 ms |
| `curve` | Saturation | Curve | `%` | Float | `0–100` (`0.1`) | `25.0%` | Linear; Soft(0) → Cubic(50) → Hard-ish(100) | 20 ms |
| `velDrive` | Saturation | Velocity → Drive | `%` | Float | `0–100` (`0.1`) | `0.0%` | Linear; exact 0 bypass | 20 ms |
| `wear` | Wear | Wear / Drift | `%` | Float | `0–100` (`0.1`) | `8.0%` | Skew `30.0`; exact 0 bypass | 20 ms |
| `pitchDrift` | Wear | Pitch Drift | `%` | Float | `0–100` (`0.1`) | `25.0%` | Linear; `±36 cents` max | 20 ms |
| `dampDrift` | Wear | Damp Drift | `%` | Float | `0–100` (`0.1`) | `25.0%` | Linear; `±0.85` damp offset | 20 ms |
| `chaosRate` | Wear | Chaos Rate | `Hz` | Float | `0.01–5.00` (`0.01`) | `0.45 Hz` | Skew `0.50`; Lorenz integration rate | 20 ms |
| `chaosSpread` | Wear | Chaos Spread | `%` | Float | `0–100` (`0.1`) | `65.0%` | Linear; per-voice attractor seed spread | Per-note |
| `velHardness` | Global | Velocity → Hardness | `%` | Float | `0–100` (`0.1`) | `65.0%` | Linear; exact 0 bypass | Per-note |
| `unisonDetune` | Global | Unison / Detune | `cents` | Float | `0.0–50.0` (`0.1`) | `1.6 cents` | Skew `6.0`; coupled Singing A/B chorus beating | 20 ms |
| `transpose` | Global | Transpose | `st` | Int | `-12–12` (`1`) | `0 st` | Discrete integer semitones | Per-note |
| `gain` | Global | Gain | `dB` | Float | `-60.0–12.0` (`0.1`) | `0.0 dB` | Skew `-6.0 dB`; exact `0.0` at `-60 dB`, `1.0` at `0 dB` | 20 ms |

## 4. Audio Safety Case
- Every modal oscillator, orthotropic plate mode, and sympathetic string uses complex phasor rotation with radius strictly `< 1.0` (`rMax <= 0.9999998`, sample-rate-invariant passivity floor).
- Implicit Stulov hammer forces are clamped `>= 0.0` and bounded (`maxForce = 2200 N`, `uSafe <= 8 mm`).
- Sympathetic coupling is scaled by `48000 / sampleRate` for exact multi-rate stability up to `384 kHz`.
- Bitwise IEEE-754 finite guards reject NaN/Inf in voices, soundboard, harp, and output. Hard safety clamp at `[-2.0, 2.0]` (`+6 dBFS`).
- Note-off smoothly accelerates modal damper decay (`0.095–0.36 s`, higher partials faster) and releases even a `60 s` drone to exact `0.000000`.

## 5. Verification Results (Latest)
- Pure-C++ acoustic physics audit (`/tmp/piano_physics_audit`): exact Steinway D `B_ref` (`C2..C6`), `M60` hammer contact `2.35 → 1.77 → 1.60 ms` (`569 → 838 → 1101 Hz`), Weinreich early/late decay `37.9 → 11.5 dB/s` (`3.30×`), `M60` stereo `corr = 0.847` (`L=0.045 R=0.048`), sympathetic `C3` wake-up `+30.9 dB`, CPU `18.1%` RT for 16 full voices @ `48 kHz -O2`.
- `dispersion_dsp_test` (ASan+UBSan, `-Wall -Wextra -Wshadow -Wpedantic`): **12/12, 0 failure(s)** (`6-note chord: 0dB=0.635, +6dB=1.267`, `384 kHz C0: -13.9 ct`, `HF damping parity: 0.73 dB`).
- JUCE `harness 1` (ASan+UBSan `PluginProcessor` suite): **6/6, 0 failure(s)**.
- JUCE `-fsyntax-only -Wall -Wextra -Werror=return-type`: **0 warnings, 0 errors**.
