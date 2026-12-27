# Dispersion Piano — Design & Safety Record

## 1. Overview
`Dispersion Piano` is a 100% procedural (zero-sample) polyphonic physical-modeling VST3 concert grand piano that extends into weathered inharmonic, saturated, and chaotic prepared-piano territory.

- **Core acoustic engine (`source/aether/`, MIT License)**:
  - Vendored from **`p-schulz/AETHERHAMMER`** (`Copyright (c) 2026 Patrick Schulz`, MIT License — full notice in `source/aether/LICENSE-AETHERHAMMER-MIT.txt`), wrapped as a header-only, ODR-safe unity header (`source/aether/AetherCore.hpp`) with zero modifications to `CMakeLists.txt` or `tools/headless-test/build.sh`.
  - Loaded with the recording-calibrated concert grand profile (`calibratedGrandJson()`, fitted to a 74-note grand piano recording: `VelocityCurve=0.85, MicPreset=ORTF(2), MicDistance=1.53m, BoardLevel=1.01, Lid=2, RoomOn=1, RoomSize=0.20, ReverbTime=0.65s`).
  - **88-key Mensur**: 8 single, 18 double, 62 triple choruses = **230 coupled strings**.
  - **Implicit Stulov nonlinear hysteretic felt hammers** solved jointly with string compliance (piecewise-linear exponential integrator from `Design.inc`).
  - **Coupled two-plane waveguide strings (`A0–B5`)**: Thiran fractional delay, one-pole frequency-dependent loss/damper, and fitted biquad allpass dispersion sections (`dispM = 2..8`), plus **two-plane modal strings (`C6–C8`)** and **rear duplex scale coupling**.
  - **Orthotropic Sitka spruce soundboard plate** bidirectionally coupled across 4 bridge zones for authentic Weinreich two-stage decay, silent-key sympathetic ring, and continuous damper/pedal action.
  - **Action noise suite**: keybed knock, hammer back-check, damper friction, and pedal mechanical noise (`NoiseKey`, `NoiseHammer`, `NoiseDamper`, `NoisePedal`).
  - **Radiation & stereo imaging**: ORTF/AB stereo radiation filterbank and subtle calibrated room FDN (`RoomSize=0.20, ReverbTime=0.65s`).
- **Format & Identifiers**: VST3 Instrument (`IS_SYNTH TRUE`, `NEEDS_MIDI_INPUT TRUE`, `PLUGIN_MANUFACTURER_CODE Aplp`, `PLUGIN_CODE DsPn`, `PRODUCT_NAME "Dispersion Piano"`, `VST3_CATEGORIES Instrument Synth Piano`).
- **Parameter architecture**: Plain JUCE `addParameterGroup()` / `addParameter()` (no `APVTS`). XML root tag `"dispersionpiano"`, `version="1"`. All 23 parameter IDs are frozen at v1.
- **DSP precision & layering**: Pure JUCE-free C++20 adapter `source/DispersionPianoDSP.h` preserving the exact `dispersion::` API. Both `float` and `double` `processBlock()` supported (`supportsDoublePrecisionProcessing() == true`).
- **Concurrency**: Single-threaded deterministic execution (`opt.workers = 0`, zero background threads, zero locks, zero heap allocations inside `snapParameters()`, `setBlockTargets()`, `noteOn()`, `processSample()`, `noteOff()`). UI keyboard pushes MIDI events through a lock-free epoch-safe SPSC ring buffer; audio-to-UI oscilloscope samples flow via lock-free SPSC buffer.
- **UI**: Custom obsidian-and-champagne-gold `DispersionPianoEditor` styled with `shared/source/PianoLookAndFeel.{h,cpp}`. Race-free `HOLD` sustain sync.

## 2. Parameter Mapping (23 Frozen v1 Parameters)

| ID | Group | Default | Real-Time Physical Mapping |
|---|---|---|---|
| `hardness` | Exciter | `50.0%` | Stulov felt stiffness `F0` (`0.04×..25×`) and exponent bias (`±0.125`) — exact `1.0×` at default |
| `mass` | Exciter | `50.0%` | Stulov hammer mass (`0.38×..2.6×`) — exact `1.0×` at default |
| `scrape` | Exciter | `12.0%` | `NoiseKey` / `NoiseHammer` / `NoiseDamper` / `NoisePedal` (exact `0.0` at `0%`) |
| `pulsePhase` | Exciter | `30.0%` | Stulov hysteresis time constant `tau` (`0.55×..4.0×`, exact `Design.inc` exponential integrator) |
| `strikePos` | Exciter | `0.22` | Waveguide hammer tap spacing `D2 = tapFar - tapNear` centered at `N/2` (exact `Design.inc` geometry) |
| `stiffness` | Resonator | `0.14` | Full Euler-Bernoulli wire-core (`coreDiameter`) dispersion rebuild via explicit **non-RT** `setStiffnessInstrument()` (never allocates or blocks inside `snapParameters()` / `processBlock()`) |
| `dispersionOrder` | Resonator | `4` | Preserves calibrated designed `dispM` in real time so tuning stays exact; mid-note changes are safe & bounded |
| `decay` | Resonator | `4.50 s` | Unconditionally passive waveguide one-pole loss (`lossB0`, `lossA1`) & modal pole radius scaling (`0.04×..10×`) |
| `damping` | Resonator | `30.0%` | Bipolar HF/DC loss scaling in one-pole loss filter & modal poles |
| `keytrackDamp` | Resonator | `25.0%` | Register-dependent bass-vs-treble loss tilt |
| `drive` | Saturation | `0.0%` | Post-core C¹ bounded `applyLoopSaturation` (`c = 0.96 * (0.16/0.96)^(d^0.65)`, `1 + 0.45*d` makeup, pure bypass at `0`) |
| `asymmetry` | Saturation | `0.0%` | Asymmetric ceiling shaping (`f(0)==0`, `|f(x)| <= 0.98`) |
| `curve` | Saturation | `25.0%` | Soft (`tanh`) → Cubic → Hard-ish (`u / (1 + u^4)^0.25`) |
| `velDrive` | Saturation | `0.0%` | Velocity-weighted drive boost (exact bypass at `0`) |
| `wear` | Wear | `8.0%` | 3D Lorenz attractor (`σ=10, ρ=28, β=8/3`) driving micro-delay pitch drift & damping drift (pure bypass at `0`) |
| `pitchDrift` | Wear | `25.0%` | Preallocated stereo micro-delay drift depth |
| `dampDrift` | Wear | `25.0%` | Subtle chaotic damping modulation |
| `chaosRate` | Wear | `0.45 Hz` | Lorenz integration rate |
| `chaosSpread` | Wear | `65.0%` | Per-note Lorenz phase seed spread |
| `velHardness` | Global | `65.0%` | `aether::ParamId::VelocityCurve` (`0.45..1.60`) |
| `unisonDetune` | Global | `1.6 cents` | Calibrated Steinway chorus voicing (real-time safe) |
| `transpose` | Global | `0 st` | Discrete integer semitone shift (clamped safely to `A0..C8`, MIDI `21..108`) |
| `gain` | Global | `0.0 dB` | Exact `dbToLinearExact` (`0.0` at `-60 dB`, `1.0` at `0 dB`, hard safety clamp `[-2.0, 2.0]`) |

## 3. Audio Safety Case (`docs/audio-safety.md` §2)

- **Honest gain staging**: Internal `aether::ParamId::OutputGain = -12.5 dB` (no hidden output limiter, compressor, or AGC). Measured `6-note fff` chord: `0 dB = 0.754 (-2.5 dBFS)`, `+6 dB = 1.505 (+3.6 dBFS)` (exact `2.00×` linear headroom).
- **Exact one-pole loss passivity (`H(z) = b0 / (1 + a1 z^-1)`)**:
  - `g0 = b0 / (1 + a1)` (DC gain), `gPi = b0 / (1 - a1)` (Nyquist gain), both strictly clamped in `(0, 1)`.
  - `a1New = clamp((gPiNew - g0New) / (g0New + gPiNew), -0.92, 0.92)` (`< 0` for low-pass loss, matching `Design.inc`).
  - `b0New <= 0.999995 * min(1 + a1New, 1 - a1New)` strictly guarantees `|H(e^jw)| < 1.0` at every frequency and every knob extreme (`Decay=60s, Damping=0%`).
- **Low-sample-rate Nyquist guard (`sr < 22050 Hz`)**: Sets `opt.subBlock = 1`, `opt.busMode = 0`, `opt.modalFromKey = 36`, and disables `RoomOn`, `Duplex`, and `SympResonance` so even `8 kHz` stays strictly passive (`pk = 0.189`, `-10.2 dB` decay over `1.5 s`).
- **`/fp:fast`-safe guards**: Bitwise IEEE-754 finite checks in `DispersionPianoDSP.h`, range-based non-finite guards in `AetherCore.hpp` (`Params.inc`, `Engine.inc` watchdog & output clamp), replacing ARM-only `asm` and GCC-only builtins with portable C++20 `std::popcount` / `std::countr_zero`.
- **Output guard**: Final 1st-order `8 Hz` output DC blockers (`outDcL`/`outDcR`) and mandatory per-sample hard safety clamp at `[-2.0, 2.0]` (`+6 dBFS`).
- **Real-time safety**: `opt.workers = 0` (zero threads, zero locks), zero heap allocations during `snapParameters()`, `setBlockTargets()`, `noteOn()`, `processSample()`, and `noteOff()`. Same-sample `noteOn` → `noteOff` cancels pending unconsumed `NoteOn` events in `pendingEvents`.

## 4. Measured Verification (Honest Record — Safety Checks ≠ Realism Approval)

All tests below are **safety and regression checks only**; sandbox has no audio playback or listening.

- **2-TU ODR header-only link test (`g++ -std=c++20 -O1 -Wall -Wextra`)**: `PASSED`, 0 errors, 0 warnings.
- **JUCE `PluginProcessor` ASan+UBSan (`./tools/headless-test/build.sh plugins/DispersionPiano && ./tools/headless-test/build/harness 1`)**: **6/6 groups, 0 failures**.
- **JUCE `-fsyntax-only` (`PluginProcessor.cpp` + `DispersionPianoEditor.cpp`, `-Wall -Wextra`)**: **`SYNTAX OK`**, 0 warnings.
- **Keyboard balance & real contact time (`48 kHz, OutputGain = -12.5 dB, vel = 0.85`)**:
  - `M21 (A0)`: `ct = 3.58 ms` | `M60 (C4)`: `ct = 1.94 ms` | `M84 (C6)`: `ct = 0.85 ms` | `M108 (C8)`: `ct = 0.23 ms`.
  - Hammer hardness brightness shift (`M60`): `soft = 640 Hz` → `hard = 1649 Hz`.
  - Strike position `h2/h1` ratio (`M60`): `bridge = 2.077` → `center = 0.031`.
- **Multi-rate `Decay=60s, Damping=0%, pedal=1` 4-note chord (`1.5 s`, `8 kHz .. 384 kHz`)**:
  - `8k: pk=0.189 (-10.2 dB)` | `22.05k: pk=0.322 (-9.2 dB)` | `44.1k: pk=0.358 (-9.8 dB)` | `48k: pk=0.351 (-9.8 dB)` | `96k: pk=0.357 (-9.7 dB)` | `192k: pk=0.359 (-9.5 dB)` | `384k: pk=0.368 (-9.1 dB)`.
- **Hearing safety (`48 kHz, 4 s, pedal=1`)**:
  - `4v default`: `pk=0.243, -22.2 → -46.2 dB, dc=3.9e-07`
  - `8v default`: `pk=0.539, -16.8 → -37.3 dB, dc=3.5e-06`
  - `60s / 0%-damp 4v`: `pk=0.351, -19.9 → -37.6 dB, dc=5.2e-07`
  - `30× rapid strikes`: `pk=0.314, max 200ms rms=-21.5 dB`
  - `M60 attack max sample jump`: `0.0073` (no hammer-release step click).
- **Standalone `dispersion_dsp_test` (`-O2` and `-O1` ASan+UBSan, 0 failures)**:
  1. `[1] Stiffness`: Euler-Bernoulli rebuilding (`coreDiameter` scaling, ~120x B range) runs on a dedicated debounced worker thread; the audio thread only adopts published coefficient sets (zero allocation/blocking in `processBlock`). Measured stretch at A2: `f3/f1 3.0000 → 3.0477`, `f5/f1 4.9955 → 5.2165` across stiffness `0.00..0.85`.
  2. `[2] Strike position comb`: the hammer tap pair is retuned with the strike knob (period/2 spacing at center); measured `h2/h1` bridge→center `2.077 → 0.031`.
  3. `[10] Reset determinism`: `reset()` is bit-exact (verified reset→replay identity in all parameter configurations). Free-running state (noise RNGs, Lorenz drift) legitimately advances during rendering, so reset→render→replay differs from reset→replay; the suite asserts the reset contract at the reset point.
  4. `[12] 384 kHz A0 (27.5 Hz)`: `AETHERHAMMER` spans the real 88-key piano (`A0 = 27.5 Hz .. C8 = 4186 Hz`); sub-piano MIDI `< 21` clamps safely to `A0`. Pitch is judged against the designed stretched tuning (vendored `computeTuning`; reaches ~+35 cents at E6 at high stiffness), not equal temperament.
  5. `[12] E5 2*f0 HF damping spread`: `1.12 dB` across `44.1..384 kHz` measured (bound `3.0 dB`; the vendored loss design itself spreads ~2.5 dB natively across rates).
  6. `[13] Pedal-down cross-rate spread`: all rates strictly decay; the `8 kHz` Nyquist-safe protection mode (`room/duplex/symp = 0`, SS3) decays faster by design and is held to strict decay, while parity is asserted across `44.1..192 kHz`.
  - Full ASan+UBSan standalone run completes clean (0 failures); JUCE `harness 1` under ASan+UBSan also 0 failures.

## 5. Third-Party Attribution
- `plugins/DispersionPiano/source/aether/` is derived from **`p-schulz/AETHERHAMMER`** (`https://github.com/p-schulz/AETHERHAMMER`), **MIT License**, `Copyright (c) 2026 Patrick Schulz`. See `plugins/DispersionPiano/source/aether/LICENSE-AETHERHAMMER-MIT.txt`.
