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
- **DSP precision & layering**: C++20 adapter `source/DispersionPianoDSP.h` preserving the exact `dispersion::` API; post-core stages use native `juce::dsp` primitives (§5) over the stdlib-only vendored core. Both `float` and `double` `processBlock()` supported (`supportsDoublePrecisionProcessing() == true`).
- **Concurrency**: Single-threaded deterministic execution (`opt.workers = 0`, zero background threads, zero locks, zero heap allocations inside `snapParameters()`, `setBlockTargets()`, `noteOn()`, `processSample()`, `noteOff()`). UI keyboard pushes MIDI events through a lock-free epoch-safe SPSC ring buffer; audio-to-UI oscilloscope samples flow via lock-free SPSC buffer.
- **UI**: Custom obsidian-and-champagne-gold `DispersionPianoEditor` styled with `shared/source/PianoLookAndFeel.{h,cpp}`. Race-free `HOLD` sustain sync.

## 2. Parameter Mapping (23 Frozen v1 Parameters)

| ID | Group | Default | Real-Time Physical Mapping |
|---|---|---|---|
| `hardness` | Exciter | `50.0%` | Stulov felt stiffness `F0` (`0.04×..25×`) and exponent bias (`±0.125`) — exact `1.0×` at default |
| `mass` | Exciter | `50.0%` | Stulov hammer mass (`0.38×..2.6×`) — exact `1.0×` at default |
| `scrape` | Exciter | `12.0%` | `NoiseKey` / `NoiseHammer` / `NoiseDamper` / `NoisePedal` through `scr·(1+3·scr²)` (core range 0..4; exact `0.0` at `0%`) |
| `pulsePhase` | Exciter | `30.0%` | Stulov hysteresis time constant `tau` (`0.55×..4.0×`, exact `Design.inc` exponential integrator) |
| `strikePos` | Exciter | `0.22` | Waveguide hammer tap spacing `D2 = tapFar - tapNear` centered at `N/2` (exact `Design.inc` geometry) |
| `stiffness` | Resonator | `0.14` | Full Euler-Bernoulli wire-core (`coreDiameter`) dispersion rebuild via explicit **non-RT** `setStiffnessInstrument()` (never allocates or blocks inside `snapParameters()` / `processBlock()`) |
| `dispersionOrder` | Resonator | `4` | Preserves calibrated designed `dispM` in real time so tuning stays exact; mid-note changes are safe & bounded |
| `decay` | Resonator | `4.50 s` | Total loop-loss targeting: passive one-pole loss filter + bridge admittance, modal pole scaling, and coupled soundboard/duplex pole scaling |
| `damping` | Resonator | `30.0%` | Bipolar HF/DC loss scaling in one-pole loss filter & modal poles |
| `keytrackDamp` | Resonator | `25.0%` | Register-dependent bass-vs-treble loss tilt |
| `drive` | Saturation | `0.0%` | Post-core C¹ bounded `applyLoopSaturation` (`c = 0.96 * (0.13/0.96)^(d^0.65)`, `1 + 0.60*d` makeup, pure bypass at `0`) |
| `asymmetry` | Saturation | `0.0%` | Biased operating point, recentred (`f(0)==0`, `|f| <= 0.98`, `|f'| <= 1`) |
| `curve` | Saturation | `25.0%` | Soft (`u/sqrt(1+u²)`) → Cubic → Hard (`u / (1 + |u|^14)^(1/14)`) |
| `velDrive` | Saturation | `0.0%` | Velocity-weighted drive boost (exact bypass at `0`) |
| `wear` | Wear | `8.0%` | 3D Lorenz attractor (`σ=10, ρ=28, β=8/3`) driving micro-delay pitch drift & damping drift (pure bypass at `0`) |
| `pitchDrift` | Wear | `25.0%` | Preallocated stereo micro-delay drift depth (2.6 ms base, ±120% at wear 100%) |
| `dampDrift` | Wear | `25.0%` | Subtle chaotic damping modulation |
| `chaosRate` | Wear | `0.45 Hz` | Lorenz integration rate |
| `chaosSpread` | Wear | `65.0%` | Per-strike Lorenz seed spread (0% = identical entry point every strike) |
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

## 5. JUCE DSP Modernization Record (2026-12-27)

Scope: adapter/processor layer only. Parameter IDs, ranges, defaults, skews, the
`"dispersionpiano"` XML root tag (version 1), presets, and the custom
`DispersionPianoEditor` layout are unchanged, so saved FL Studio projects load
identically. `CMakeLists.txt` already linked `juce::juce_dsp` + `PluginUI` with
`PLUGIN_CODE DsPn` / `PRODUCT_NAME "Dispersion Piano"` — verified, unchanged.

**Hidden-limiter audit (§7).** The only master-bus bound is the mandatory
per-sample hard safety clamp at `[-2.0, 2.0]` (engine `processSample` +
processor `processAudio`, both precisions) — no `tanh`/soft-clip, compressor,
AGC, or gain reduction on the master output. `applyLoopSaturation` is the
explicit Drive/Asymmetry/Curve effect and is bypassed by the caller at
`drive == 0 && asym == 0`; its former internal soft-clip branch at zero drive
was a hidden limiter in the function's own contract and is now an exact
transparent bypass (input sanitised to `±2.0` only). The vendored core's
`±8.0 → 0` output guard (`Engine.inc`) is a blowup sanitiser beyond any
musical level, not a limiter, and precedes the same `±2.0` clamp. The
`-12.5 dB` internal `OutputGain` staging is unchanged and documented in §3.

**juce::dsp migrations (drop-in, sound-preserving).**
- Output DC blockers (was hand-written 1st-order HP): `juce::dsp::StateVariableTPTFilter<double>`
  high-pass at 8 Hz, Q = `0.70710678` (Butterworth point), cutoff clamped to
  `<= 0.45 * sampleRate`, wrapped in the existing `±8` in / `±4`-reset-out
  `/fp:fast`-safe sanitisation. Prepared with a `ProcessSpec` built from the
  `prepareToPlay(sampleRate, samplesPerBlock)` arguments; `reset()` in engine reset.
- Lorenz wear pitch-drift delay (was hand-written `std::vector` ring + linear interp):
  `juce::dsp::DelayLine<double, Linear>` ×2, maximum delay set in `prepare()`
  (12 ms at the host rate), `pushSample`/`popSample` every sample (the read pointer
  only stays in sync with paired push/pop), dry selected out when wear is inactive.
- Parameter ramps (was hand-written `SimpleSmoother`): `juce::SmoothedValue<double>`
  (linear, double state per `realtime-safety-rules.md`) ×9, `reset(sampleRate, 0.020)`
  in `prepare()`, `setCurrentAndTargetValue` on snap, `setTargetValue` once per block,
  `getNextValue` once per sample.

**Intentionally retained.** The vendored AETHERHAMMER core (waveguide strings,
fitted biquad-allpass dispersion, Thiran fractional delays, modal strings,
soundboard plate, radiation/room stage) is calibrated instrument design data,
not naive oscillators/filters: generic `Oscillator`/`LadderFilter`/`ProcessorChain`
stages cannot reproduce it without changing the instrument's sound
(`DSP_RULES.md` §8). No `ProcessorChain` block processing is used because the
engine is sample-accurate per-sample (`processSample`) with 8-sample sub-blocks;
the primitives above are used in their per-sample forms. `Oscillator`/`LadderFilter`
have no applicable stage in the adapter. The saturation curve law (tanh/cubic/hard
morph + asymmetry ceilings + documented makeup) is the requested Drive effect
itself and stays a pure function; `WaveShaper` would only add `std::function`
indirection around it.

**Real-time safety.** Both `processBlock` precisions start with
`juce::ScopedNoDenormals`, check the output bus, and touch no heap, locks, or I/O
(setters/`processSample` of the migrated primitives allocate nothing; all
allocation happens in `prepare()`). `engine->prepare(sampleRate, maxSamplesPerBlock)`
is now explicitly non-`noexcept` (it designs the instrument) and is called only
from `prepareToPlay`. `setStateInformation` already guarded null/zero data, null
XML, wrong root tag, and non-finite/out-of-range values; the audit added the one
missing dereference guard (`stiffnessParam` in `timerCallback`) and nullptr
parameter-element guards in both state functions. State format is byte-compatible.

**DAW life-test hardening (2026-12-27, adversarial suite group [8]).** A first
verification pass only proved finite/bounded smoke behaviour and was rejected
as too weak. The strengthened suite (`tools/headless-test/.../tests.cpp` group
[8]) simulates host-contract abuse — zero-length blocks, bypassed garbage
buffers, CC 121, an 80-note same-timestamp panic, 37-vs-512 block partitions,
44.1–192 kHz pitch checks, mid-note automation steps under a live
message-thread timer pump, seeded automation/MIDI fuzz, and state loads
mid-note — and found five real defects, all fixed at the root:

- **Heap-use-after-free (crash):** `prepareToPlay` → `Engine::prepare` replaced
  every `CoeffSet` slot while the stiffness rebuild worker was mid-`designAll`
  writing through one (ASan: write in `Design.inc` after free in
  `Engine.inc`). Dragging Stiffness while the host changed sample rate
  reproduced it deterministically. Fix: cooperative cancellation — `designAll`
  takes an abort flag checked per key and returns false without publishing;
  `DispersionEngine::prepare` raises the abort, then serializes with the
  worker on `designMutex_` (also taken by `rebuildStiffness`) before replacing
  slots. Three reprepares under an in-flight redesign now complete in 368 ms
  with no sanitizer report. `prepareToPlay` also re-requests the parameter
  stiffness after rebuilding the default, so a sample-rate change no longer
  silently drops it. (Vendored-core diff: `Design.h/.inc`, `Engine.h/.inc`
  only — the triple-buffer publication protocol itself is unchanged.)
- **Dropped note-offs after a large chord (stuck drone):** the 128-entry
  pending-event queue overflowed when 80 note-ons and an all-notes-off landed
  in one chunk (post-panic tail peak 0.041 after 2.5 s). Fix: queue grown to
  512, `allNotesOff` cancels pending note-ons before enqueueing the 88 offs,
  and `enqueueEvent` evicts the oldest pending note-on rather than ever
  dropping a note-off/controller. Post-panic tail now measures 0.00000.
- **CC 121 Reset All Controllers ignored:** pitch bend stayed at +2 st and the
  sustain pedal stayed down. `handleMidiMessage` now routes it to
  `resetAllControllers()` (bend recentred, pedal lifted through the normal
  release path). Measured after the fix: 493.0 Hz → 438 Hz on A4.
- **Zero-length blocks swallowed MIDI:** `processAudio` returned before
  dispatch. Empty blocks now dispatch their MIDI (engine events flush with
  the next rendered chunk).
- **Truncated tails:** `getTailLengthSeconds()` returned 12 s while Decay
  reaches 60 s, cutting host bounces; now 60 s.

Verification: `tools/headless-test/build.sh plugins/DispersionPiano` +
`build/harness 1` (ASan+UBSan) — processor suite 8/8 groups (39 checks) and
DSP suite 13/13 groups (44 checks) pass, exit 0. The full CMake/VST3 build
and editor render remain unverified in the headless sandbox (configure dies
at JUCE's `PkgConfig` probe — no pkg-config/X11 headers; GUI symbols stubbed)
and need a desktop DAW check, including computer-keyboard focus behaviour.

**Per-parameter effect audit & knob repair (2026-12-27, suite group [9]).**
The user report that most knobs "do little to nothing" was tested literally:
group [9] renders every one of the 23 frozen parameters at its extremes
through the processor and measures the audible difference (waveform relDiff,
level-drop windows, isolated pitch/envelope tracks, partial-deviation and
per-strike divergence metrics), rather than accepting finite/bounded smoke
checks. The first audit run failed 10 knobs; the root causes and fixes were:

- **Decay/Damping/KeytrackDamping (loop-gain budget):** only the waveguide
  loss filter was scaled, but per-period loop gain is loss-filter × bridge
  reflection `1/(1+yR·sumZ)`, and at low/mid keys the bridge share dominates —
  Decay 60 s measured identical to default (13.8 dB drop), Damping 0%
  likewise. The override now targets the *total* loop loss: filter via the
  exact passivity invariant plus bridge admittance `yR` solved at the key
  fundamental (both factors < 1, loop stays passive), a 3.0× damping gain,
  keytrack tilt inside the total multiplier, and the same loss law applied
  to the coupled resonators that otherwise floor the tail — soundboard
  modal poles and rear-duplex poles (radius^effLoss, angle preserved; the
  board baseline is snapshotted/restored with the key baseline). Measured
  after: Decay drop 79.5 dB @0.1 s / 14.0 @4.5 s / 5.8 @60 s; Damping
  6.8 @0% / 21.3 @100%; keytrack swing 6.0 dB. (Coupled-pole scaling is
  clamped to <=~x5 T60 so damper release still silences the board/duplex
  tail: DSP drone post-release peak 0.0054.)
- **Scrape:** the core's unity noise gains sit ~35 dB under a forte strike,
  so a linear 0..1 map was inaudible (attack relDiff 0.022, HF ratio 1.00).
  The adapter now lifts through `scr·(1+3·scr²)` (12% default unchanged,
  100% prominent) and the core noise ranges are 0..4. After: attack
  relDiff 0.086. Exact silence at 0% is preserved.
- **Asymmetry/Curve:** threshold-only asymmetry was inaudible below the
  knee (relDiff 0.067 @drive 60) and tanh-vs-hard shapes converged in the
  midrange (Curve 0.045 @drive 75). Asymmetry is now a biased operating
  point recentred so `f(0)==0` exactly; the Soft endpoint is the algebraic
  knee `u/sqrt(1+u²)` and Hard is `u/(1+|u|^14)^(1/14)`. (A curve-dependent
  threshold scaling was tried first, measured worse at 0.042 because the
  endpoints cross in level, and reverted.) Frozen contracts preserved:
  exact bypass at drive 0/asymmetry 0, driven ceiling 0.98, `|f'| ≤ 1`.
  After: Asymmetry 0.251, Curve 0.112 (drive floor lowered 0.16 -> 0.13 and
  makeup raised to 0.60 after the DSP drive-diff measurement).
- **Wear family:** PitchDrift depth (2.2 ms ±85%) measured only ~2.46× over
  the ~1.95 ct no-drift tracker floor; the delay law is now 2.6 ms ±120%
  (isolated pitch wobble 1.95 → 7.58 ct; wear fixture attributable
  7.05 ct). DampDrift gain 0.45 → 1.2 measured by envelope-difference
  isolation (0.703 dB std, relDiff 0.256; raw envelope wobble was swamped
  by chorus beating). ChaosSpread's seed let strike-counter parity flip
  the Lorenz lobe regardless of Spread (measured 1.39×); the seed now
  hashes (note, counter) offsets *scaled by* Spread — 0% locks every
  strike to the identical attractor entry, 100% decorrelates. Measured
  with an isolated same-note/1.2 s-spacing fixture (the original
  different-notes/0.45 s fixture showed ~45 ct of tracker cross-talk at
  both extremes): per-strike divergence 0.08 ct @0% → 44.60 ct @100%.
- **Stiffness:** not dead — the worker redesign adopts within ~1 s; the
  original fixed-window measurement simply sampled before/one-sided.
  Timeline probe: 8th-partial deviation 10.9 ct (default) → 62.9 ct @1.0.
- **Verified already-working (unchanged):** hardness, mass, pulsePhase,
  strikePos, velHardness, stages, drive, velDrive, chaosRate, unisonDetune
  (0.504 → 1.744 dB beating), transpose (ratio 1.995 @+12), gain (exact
  ±12 dB), and reset survival (relDiff 0.000 after vs before).

Verification after the repair: processor suite groups [1]–[9] pass with
0 failures (64 checks, exit 0) and the DSP suite passes 13/13 groups
(44 checks, exit 0), ASan+UBSan. No frozen contract changed: the 23
parameter IDs/ranges/skews/defaults, `"dispersionpiano"` XML v1, presets,
`PLUGIN_CODE`, and product name are untouched (vendored-core diffs are the
noise ranges in `Params.inc` plus the previously recorded abortable-design
changes). The full CMake/VST3 build and editor render remain unverified in
the headless sandbox for the reasons above.

## 6. Third-Party Attribution
- `plugins/DispersionPiano/source/aether/` is derived from **`p-schulz/AETHERHAMMER`** (`https://github.com/p-schulz/AETHERHAMMER`), **MIT License**, `Copyright (c) 2026 Patrick Schulz`. See `plugins/DispersionPiano/source/aether/LICENSE-AETHERHAMMER-MIT.txt`.
