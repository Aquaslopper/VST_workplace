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

## 4. Audio Safety Case (`docs/audio-safety.md` §2)

### 4.1 Topology & Gain Map
- **Voice modal bank (`DispersionVoice`)**: complex phasor rotation with pole radius strictly `< 1.0` (`rMax = min(0.9999998, exp(-6.907755 / (120 * fs)))`). Each recursive state (`pV, pW, sAV, sAW, sBV, sBW`) is clamped via `/fp:fast`-safe range check `(v >= -40.0 && v <= 40.0) ? v : 0.0`.
- **Hammer ODE (`Stulov`)**: implicit short-memory felt force clamped `0 <= F <= 2200 N`, compression `u <= 8 mm`. Output is emitted on every sample including the hammer-release exit sample (zero drop-to-zero step click).
- **Bridge/wire saturation (`applyLoopSaturation`)**: strictly post-bridge-tap (linear string force feeds the shared bridge bus *before* saturation so `Drive`/`Asymmetry` cannot inject feedback loop gain). Makeup trim reduced to `1.0 + 0.45 * cachedDrive`.
- **Shared sympathetic bridge feedback loop**:
  - **Self-excluded**: voice `i` sums only `j != i` from `prevVoiceBridge[]` (zero self-feedback).
  - **In-loop DC blocker**: 1st-order `15 Hz` `DcBlocker` (`bridgeDc`) on the shared bus (`docs/DSP_RULES.md` §3).
  - **In-loop soft-clipper**: `std::tanh(fastClamp(otherBridge, 4.0) * 0.75)` bounds both the per-voice sympathetic input and `prevBridgeBus`.
  - **Peak-resonance normalization**: every modal sympathetic input is multiplied by `(1 - rP)` / `(1 - rS)`, where `|H_res| = 1 / (1 - r)` identically cancels the resonator peak gain at every pitch, `decaySec` (`0.1..60 s`), `damping` (`0..100%`), and sample rate (`8..384 kHz`).
  - **Voice-count normalization**: `sympScale = (pedalDown ? 0.14 : 0.06) / max(1, prevHeldCount)`.
- **Orthotropic soundboard (`SoundboardPlate`)**: 28 simply-supported spruce plate modes, `gainNorm = (1 - r) * (0.28 + 0.20 * ...)`, `re/im` clamped via `/fp:fast`-safe `(v >= -2.0 && v <= 2.0) ? v : 0.0`.
- **Sympathetic harp (`SympatheticHarp`)**: feedforward only (zero feedback to voices), `std::tanh` input bound, exact `(1 - r)` peak-resonance normalization (`kHarpGain = 0.085` pedal down / `0.008` pedal up), `re/im` clamped to `[-1.0, 1.0]`.
- **Output guard**: 1st-order `8 Hz` DC blockers (`outDcL`/`outDcR`), user `Gain` (`-60..+12 dB`), and mandatory per-sample hard safety clamp at `[-2.0, 2.0]` (`+6 dBFS`, no hidden output limiter/compressor/AGC).

### 4.2 Loop-Energy Argument (Fixes `c3b2f20` Runaway Burst)
- In `c3b2f20`, unnormalized `sympIn = prevBridgeBus * 0.0085` fed directly into `+90 dB` resonators (`|H_res| = 1/(1-r) ~ 33,000..833,000`) with self-feedback enabled, driving default 4-note pedal-down chords to `pk = 2.000, RMS = +4.6..+5.5 dBFS` sustained oscillation.
- After `(1 - r)` normalization, self-exclusion, voice-count normalization, and `tanh` limiting:
  - Peak mode gain seen by `sympIn`: `|H_res| * (1 - r) == 1.000`.
  - Worst-case summed loop gain across all `N` held voices: `G_loop <= 0.14 * (0.78 + 0.34) * 1.25 <= 0.20 << 1.0` (`-14 dB` margin) across all pitches, sample rates, `decaySec`, and `damping`.
- Therefore the sympathetic bus cannot self-oscillate or sustain a runaway burst.

### 4.3 Assumptions & Residual Risks
- Downstream monitor/PA/headphone gain and transducers are outside plugin control.
- Supported sample rates: `8 kHz – 384 kHz`; mono or stereo; `float` and `double` `processBlock()`.
- Stacking 16 identical phase-locked `vel = 1.0` voices of the same note at `decaySec = 60 s, damping = 0%, pedal = 1` naturally sums linearly (`16 × ~0.25`) into the `[-2.0, 2.0]` hard clamp briefly at attack before decaying monotonically (`+2.1 → -2.4 → -8.1 → -11.5 dB` over `6 s`).
- Subjective acoustic realism still requires DAW listening (no audio playback in this sandbox).

## 5. Verification Results (Latest)
- `dispersion_dsp_test` (ASan+UBSan, `-Wall -Wextra -Wshadow -Wpedantic`): **13/13, 0 failure(s)** including new `[13]` hearing-safety resonance-passivity suite:
  - `[1]` `B=0.00: f1=110.00 Hz, f2/f1=2.0000, f3/f1=3.0000`.
  - `[10]` `6-note fortissimo chord: 0dB=0.650, +6dB=1.297`.
  - `[12]` `384 kHz C0: 16.45 Hz (+10.4 ct)`, `E5 2*f0` damping parity across `44.1–384 kHz`: **`-7.05 dB` at every rate (`0.00 dB` spread)**.
  - `[13]` Default pedal-down chords: `4v pk=0.467 (-20.7→-57.7 dB, dc=3.2e-08)`, `8v pk=0.568 (-19.4→-50.0 dB, dc=7.8e-07)`.
  - `[13]` `Decay=60s damp=0% pedal=1 4-note`: `pk=0.502 (-17.3→-24.8 dB, dc=3.5e-06)`.
  - `[13]` `30x pedal-down strikes`: `pk=0.430, max200ms_rms=-21.5 dB`.
  - `[13]` Pedal-down chord decay matches across `8–192 kHz`.
  - `[13]` `M60` attack max sample jump: `0.0501` (zero hammer-exit drop click).
- JUCE `harness 1` (ASan+UBSan `PluginProcessor` suite): **6/6, 0 failure(s)**.
- JUCE `-fsyntax-only -Wall -Wextra -Werror=return-type`: **SYNTAX OK, 0 warnings**.
