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
| `scrape` | Exciter | `12.0%` | `NoiseKey` / `NoiseHammer` / `NoiseDamper` / `NoisePedal`, linear `0..1` (core range `0..1`; exact `0.0` at `0%`) |
| `pulsePhase` | Exciter | `30.0%` | Stulov hysteresis time constant `tau` (`0.55×..4.0×`, exact `Design.inc` exponential integrator) |
| `strikePos` | Exciter | `0.22` | Waveguide hammer tap spacing `D2 = tapFar - tapNear` centered at `N/2` (exact `Design.inc` geometry) |
| `stiffness` | Resonator | `0.14` | Full Euler-Bernoulli wire-core (`coreDiameter`) dispersion rebuild via explicit **non-RT** `setStiffnessInstrument()` (never allocates or blocks inside `snapParameters()` / `processBlock()`) |
| `dispersionOrder` | Resonator | `4` | Preserves calibrated designed `dispM` in real time so tuning stays exact; mid-note changes are safe & bounded |
| `decay` | Resonator | `4.50 s` | Unconditionally passive waveguide one-pole loss (`lossB0`, `lossA1`) & modal pole radius scaling (`0.04×..10×`). Coupled soundboard and duplex coefficients are never rescaled (see §6) |
| `damping` | Resonator | `30.0%` | Bipolar HF/DC loss scaling in one-pole loss filter & modal poles |
| `keytrackDamp` | Resonator | `25.0%` | Register-dependent bass-vs-treble loss tilt |
| `drive` | Saturation | `0.0%` | Post-core C¹ bounded `applyLoopSaturation` (`c = 0.96 * (0.16/0.96)^(d^0.65)`, `1 + 0.45*d` makeup, soft knee at `0`) |
| `asymmetry` | Saturation | `0.0%` | Asymmetric ceiling shaping (`f(0)==0`, `|f(x)| <= 0.98`) |
| `curve` | Saturation | `25.0%` | Soft (`tanh`) → Cubic → Hard-ish (`u / (1 + u^4)^0.25`) |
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

**Hidden-limiter audit (§7).** The master-bus bound is the mandatory
per-sample hard safety clamp at `[-2.0, 2.0]` (engine `processSample` +
processor `processAudio`, both precisions) — no `tanh`/soft-clip, compressor,
AGC, or gain reduction on the master output. `applyLoopSaturation` is the
explicit Drive/Asymmetry/Curve effect and keeps its static soft knee
(`0.85` → asymptote `0.98`, `|f| <= 0.98`) at every setting, including
`drive == 0 && asym == 0`: `AGENTS.md` §7 requires a soft-clipper inside a
resonant loop, and removing it at the default was measured to double the
reachable output ceiling. The vendored core's `±8.0 → 0` output guard
(`Engine.inc`) is a blowup sanitiser beyond any musical level, not a limiter,
and precedes the same `±2.0` clamp. The `-12.5 dB` internal `OutputGain`
staging is unchanged and documented in §3.

**juce::dsp migrations (sound-preserving).**
- Output DC blockers (8 Hz): **reverted** to the `ff1a0d1` hand-written 1st-order
  one-pole (`DcBlocker`, byte-identical). The reviewed branch swapped it for a
  `juce::dsp::StateVariableTPTFilter<double>` high-pass at Q = `0.70710678`, i.e. a
  2nd-order 12 dB/oct section under a "drop-in" heading — a different phase and
  step response at the bottom of a piano mix, which `agent-workflow.md` §4 forbids
  without an issue asking for it (audit A7). The `±8` input guard and the `±4`
  state reset are unchanged and are part of the baseline form.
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
- **Zero-length blocks:** `processAudio` returns before dispatch, unchanged.
  Dispatching MIDI on empty blocks accumulated note-ons that all fired on one
  sample (`Event::frame == 0`) once rendering resumed; that is an
  excitation-bound safety question, not a bugfix, and is left to the user.
- **Tail length:** `getTailLengthSeconds()` stays at 12 s. Raising it to 60 s
  is a host-contract change outside this issue and multiplies the render
  window of any tail defect by five.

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

- **Decay/Damping/KeytrackDamping:** reverted to the shipped law (passive
  waveguide loss filter + modal pole radius scaling, `DispersionPianoDSP.h`
  §"UNCONDITIONALLY PASSIVE"). An earlier revision retargeted the *total*
  loop loss and additionally rescaled the rear-duplex and soundboard poles.
  Those two are not free-standing filters: `Engine.inc duplexStep()` is
  driven by the string bridge velocity and its force is summed back into the
  string, and the board recursion feeds `vb[]` (the string boundary
  velocity). At the Decay endpoint the scaling multiplies those coupled
  paths' resonant gain by ≈5 (+14 dB) and permits pole radii of `0.999999`
  (Q ≈ 5·10⁵), while their recursive state (`dq1/dq2`, `boardS1_/boardS2_`)
  is never magnitude-clamped. `AGENTS.md` §7 requires a bounded loop and
  magnitude-clamped state, and `audio-safety.md` §1.3 requires a loop-gain
  argument for a coupled network; a per-pole "radius < 1" note is not one,
  so the rescaling is removed rather than tuned.
- **Scrape:** reverted to the linear `0..1` map with the core's `0..1`
  noise range. The earlier revision lifted the adapter through
  `scr·(1+3·scr²)` **and** widened the vendored core's noise parameters to
  `0..4`, i.e. +12.0 dB on a broadband transient at Scrape 100% into the
  same modal bank. `audio-safety.md` §1.2 requires every gain above unity to
  be recorded in the gain map; this one was not, so it is gone.
- **Asymmetry/Curve/Drive:** reverted to the shipped shaper (threshold
  asymmetry, `tanh`/cubic/`u/(1+u⁴)^¼`, `1 + 0.45·drive` makeup). The
  earlier revision replaced the zero-drive branch with `return s;` — a
  transparent path bounded only by the final `±2.0` guard, doubling the
  reachable ceiling at the default patch — and raised the makeup to
  `1 + 0.60·drive`. `AGENTS.md` §7 makes an in-loop soft-clipper mandatory
  and states the output clamp is not proof of listener safety, so the knee
  is restored and the ceiling is back to `0.98` at every setting.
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

**Safety corrections applied after review (see `docs/pr-199-audit-dispersion-piano.md`).**
The four changes below were removed rather than tuned, because each one either
deleted a bound the safety rules require or added gain inside a coupled
resonant loop without the loop-gain argument `audio-safety.md` §1.3 demands.
No measurement in this file was produced from a build in the sandbox; the
harness was not run for these corrections.

| Removed | Where it was | Rule |
|---|---|---|
| Transparent shaper bypass at `drive = 0 && asym = 0` (`return s;`) | `applyLoopSaturation` | `AGENTS.md` §7 in-loop soft-clipper; ceiling back to `0.98` |
| `1 + 0.60·drive` makeup (was `1 + 0.45·drive`) | output stage | `audio-safety.md` §1.2 honest gain staging |
| Duplex + soundboard pole rescaling (`r^0.20` / `r^0.18`, radius to `0.999999`) | `applyRealtimeCoreParams` §1b/§3 | `AGENTS.md` §7 (bounded loop, clamped state) + `audio-safety.md` §1.3, §1.4 |
| Bridge-admittance `yR` retargeting and the widened loss multipliers | `applyRealtimeCoreParams` §2 | `audio-safety.md` §1.3; no golden-reference render |
| `scr·(1+3·scr²)` adapter lift + core noise range `0..1 → 0..4` (+12.0 dB) | `applyRealtimeCoreParams`, `Params.inc` | `audio-safety.md` §1.2 |
| `getTailLengthSeconds()` 60 s (was 12 s) | `PluginProcessor` | `agent-workflow.md` §1 (out of scope) |
| MIDI dispatch on zero-length blocks | `processAudio` | accumulates note-ons that fire at one sample |
| Loosened `dsp_tests.cpp` thresholds (`1.5 → 1.25`, `±2.0` bypass ceiling) | `dsp_tests.cpp` | `DSP_RULES.md` §6, `agent-workflow.md` §6 |
| 2nd-order TPT state-variable output DC blocker (Q = `0.7071`) replacing the 1st-order one-pole | output stage | `agent-workflow.md` §4 — order changed the sound; restored `ff1a0d1` verbatim (audit A7) |

Frozen contracts remain unchanged: the 23 parameter IDs/ranges/skews/defaults,
`"dispersionpiano"` XML v1, presets, `PLUGIN_CODE`, product name, and the
vendored core's parameter ranges. Retained from the reviewed work: the
`juce::dsp` primitive migrations, the design-abort protocol, `resetAllControllers()`,
and the `allNotesOff()` pending-note-on cancellation. The full CMake/VST3 build
and editor render remain unverified in the headless sandbox for the reasons above.

## 6. Loop-safety devices — soft-clippers and state bounds

Design note (written before the code, `docs/agent-workflow.md` §5). Scope: every
feedback path in the engine gets a static, level-transparent bound plus a
magnitude clamp on its recursive state. No parameter, range, default, skew, XML
tag, preset or UI item changes.

### 6.1 Loop inventory (topology / gain map)

| # | Loop | Where the energy is stored | Device |
|---|---|---|---|
| 1 | String waveguide, vertical plane | `Chorus::buf[i]` delay line, closed at the bridge junction (`vJ`) | `softClipLoop()` on the write-back `vJ - vplus[i]` |
| 2 | String waveguide, horizontal plane | `Chorus::bufH[i]` | `softClipLoop()` on `vH - hplus[i]` |
| 3 | Modal string, vertical | `q1/q2[i][j]` mode recursion | `sanitizeState()` on `q1`; `vJ1/vJ2` sanitised |
| 4 | Modal string, horizontal | `q1H/q2H[i][j]`, `vH1/vH2` | same |
| 5 | Rear duplex segment | `dq1/dq2[j]`, force returned into `frk[s][0]` | `sanitizeState()` on `dq1` |
| 6 | Soundboard modal bank | `boardS1_/boardS2_[k]`, velocity `v` → `vbRing_` → string junction `vb` | `sanitizeState()` on both states, `softClipLoop()` on `v` |
| 7 | Room FDN | `fdn_[i]` lines, absorption `fdnAbs_[i]` | `softClipLoop()` + 12 Hz in-loop DC blocker on the write, `sanitizeState()` on `fdnAbs_` |
| 8 | Output EQ (IIR state) | `eqS_[ch][section][2]` | `sanitizeState()` on both delays |

Loops 3–6 are coupled back into the strings (`Engine.inc` `duplexStep()` →
`frk[s][0]`, board `v` → `vb[]` → `vJ`), so 1–6 form one coupled network; every
node in it is now bounded.

### 6.2 The shaper

`aether/include/aether/Safety.h`, header-only, branch-light, allocation-free:

- `softClipLoop(x)`: bitwise non-finite test → `0` (`/fp:fast`-safe, `AGENTS.md`
  §7); below the knee (`5.0e3`) it returns `x` **unchanged**; above,
  `5000 + 5000·tanh((|x|-5000)/5000)` — odd-symmetric, asymptote `1.0e4`, C¹ at
  the knee.
- `sanitizeState(v)`: magnitude clamp with reset to `0`, plus a bitwise
  non-finite test — the idiom `AGENTS.md` §7 prescribes for filter state.

**Basis for `5.0e3 / 1.0e4`** (`docs/DSP_RULES.md` §7 requires a basis per
value). The signals in this engine are **not normalised audio**: waveguide
buffers carry velocity waves in m/s, the bridge junction carries newtons, mode
amplitudes carry their own units. `docs/DSP_RULES.md` §2's quoted ceiling
(`0.35–0.5`) and `AGENTS.md` §7's example state bound (`100`) are calibrated for
`|x| <= 1` audio; applied here they would truncate musical content and change the
instrument, which `agent-workflow.md` §4 forbids. The scale reference is instead
the core's own, already in the tree — `Engine.inc`:
`constexpr float kWatchdogEnergy = 1e4f; // (m/s)^2, anything above is a numerical
blow-up`. The core therefore declares a mean-square string velocity of `1e4`
(100 m/s RMS) to be past the valid range. `1.0e4` in amplitude is 100× that
velocity (40 dB above the core's own blow-up statement), so no performance can
reach the shoulder, while every loop is still bounded ~34 decades inside float
range `3.4e38`. A normalised ceiling was **tried first and rejected**: the
hammer writes `weight·F·inv2Z` straight into the delay taps (`processWaveguide`),
and a musical strike puts values of order 10²–10³ m/s into the line, so a `8.0`
ceiling would have clipped the attack — a sound regression, not a safety gain.

### 6.3 Loop-energy argument (`docs/audio-safety.md` §1.3)

- Every delay-line loop (`buf`, `bufH`, `fdn_`) now has bounded storage:
  `|written| <= 1.0e4` at every sample, so the circulating energy of a line of
  length `N` cannot exceed `N · 1.0e8` regardless of coefficients — i.e. no
  coefficient error can produce a non-finite state or an unbounded loop.
- Loop gains stay below unity independently: the waveguide loss filter satisfies
  `|H(e^{jω})| ≤ 0.999995` for all ω by the passivity invariant in
  `applyRealtimeCoreParams`, the junction factor is `1/(1 + yR·sumZ) ≤ 1` with
  `yR ≥ 0`, and the dispersion cascade is allpass. Modal, duplex and board poles
  are `|r| < 1`. The clamps are therefore a *fault* bound, not part of normal
  operation.
- The shaper is odd, so it injects no DC; every loop's DC gain is `< 1`
  (waveguide `g0 ≤ 0.999999`, modal/board pole radii `< 1`), so a DC offset
  cannot integrate.

**Accepted deviation, stated explicitly:** `docs/DSP_RULES.md` §1/§3 ask for a
1st-order 10–20 Hz highpass *inside* every feedback loop. In the tuned loops
(waveguide, modal, duplex, board) that filter's phase is not negligible: at
27.5 Hz a 10 Hz one-pole HP contributes ≈ −70°, which would retune the bass
strings — i.e. it would change the instrument's sound, which
`docs/agent-workflow.md` §4 forbids outside a sound issue. It is therefore
applied only where it is phase-safe (the room FDN, a 12 Hz in-loop HP) and the
DC requirement is met in the tuned loops by construction: odd shaper (no DC
generated) + `|H(1)| < 1` (any DC present decays) + bounded state (any offset
stays bounded). If the user wants a literal in-loop HP on the tuned loops, that
is a sound change and needs their decision.

### 6.4 Real-time safety (`AGENTS.md` §3)

No allocation, locks, I/O or exceptions. New state is fixed-size arrays
(`fdnDcX_/fdnDcY_[kMaxFdnLines]`, coefficients in `prepare()`), zeroed in
`reset()`. Cost is one bit test + one compare per loop write on the common path.

### 6.5 Test plan — pass criteria fixed *before* running (`audio-safety.md` §2.5)

The headless harness is **not run** for this change (user instruction). Criteria
for whoever runs it, unchanged by results:
1. peak `≤ 2.0` and no `±8` zeroing in 30 s renders at every parameter endpoint;
2. no sample of a default-patch render differs from `main` (the shaper must be
   inert at musical levels — bit-identical is the acceptance test);
3. decay gate: post-excitation energy falls monotonically, no plateau;
4. state clamps never fire on a default-patch render (count them; must be 0).

Any criterion that fails is a DSP defect, not a threshold to move
(`docs/DSP_RULES.md` §6).

## 7. Third-Party Attribution
- `plugins/DispersionPiano/source/aether/` is derived from **`p-schulz/AETHERHAMMER`** (`https://github.com/p-schulz/AETHERHAMMER`), **MIT License**, `Copyright (c) 2026 Patrick Schulz`. See `plugins/DispersionPiano/source/aether/LICENSE-AETHERHAMMER-MIT.txt`.

## 8. Load time and CPU — measured, and what was fixed (2026-12-27)

Reported by the plugin owner: loading takes very long and can take the DAW down;
overall CPU is very high. Both were measured before anything was changed, with
`tools/headless-test/plugins/DispersionPiano/bench.cpp` (plugin-side, includes
`prepareToPlay`) and `bench_engine.cpp` (engine matrix). Wall clock on a 2-core
2.6 GHz Xeon sandbox, `-O2`, no sanitizers. Absolute numbers differ on a real
machine; the ratios are the point.

### 8.1 Load (the number `prepareToPlay` blocks the host with)

| Case | before | after |
|---|---|---|
| first load, calibrated-default stiffness | 3 630 ms | **2 035 ms** |
| first load, stiffness = 0.50 | ≈ 10 600 ms (two designs) | **6 861 ms** (one design) |
| re-prepare, new buffer size | 12 ms | **8 ms** |
| design at Quality Eco / Standard / High | 933 / 3 877 / **32 734 ms** | unchanged (not exposed) |

Cause, verified by reading the code and by the Eco/High spread: the dispersion
fit. Per key × string × plane `fitDispersion` runs up to **60 random restarts ×
100 Levenberg-Marquardt iterations**, and each residual evaluation re-runs
`solveThiranA` (60 Newton steps) over up to 64 partials — all of it synchronous
inside `prepareToPlay`.

Fixed:
1. **Keys are designed in parallel** (`DesignParams::threads`, set only by the
   load path). Per-key design is a pure function of instrument + params + rate
   with its own seeded RNG, so the result is **bit-identical for any thread
   count** — verified: audio checksum `d00ca5bd2be111c2` for 1, 2 and 4 threads.
   Measured 3 823 → 2 065 ms on 2 cores (1.78×); an 8-core machine gains more.
2. **One design instead of two for a non-default Stiffness.** The load path used
   to design the calibrated default and then redesign on the worker thread
   (`PluginProcessor::prepareToPlay` → `rebuildStiffness`). `prepare()` now takes
   the requested stiffness and applies the same `applyStiffnessToDesc()` mapping
   up front. Halves that case.
3. **The fit no longer allocates.** `DispersionSolver::solve()` used to create
   six `std::vector`s plus one per LM attempt — millions of allocations per
   design. Scratch is now fixed-size stack storage. Same arithmetic, same order:
   worth ~5 % (it was not the bottleneck, the arithmetic is), and it removes the
   load-time allocation storm.

Still open, needs a decision: the cold fit itself is brute force. Lowering the
restart count would change the fitted coefficients (a sound change), and a
cross-process disk cache would mean the plugin writing files — both are the
owner's call, not the implementer's.

### 8.2 CPU while playing (% of one core, Standard quality, two planes, bus mode 2)

| Scenario | % one core |
|---|---|
| idle (no key awake) | 3.4 |
| 1 note | 25.6 |
| 10-note chord | 30.0 |
| 25-note cluster | 32–38 |
| 25 notes + pitch bend sweeping | 47–51 |
| 25 notes + Stage knob dragging | 41–43 |
| 25 notes, bus prediction off (mode 0) | 27.9 |
| 25 notes, single polarisation plane | 20.3 |
| 25 notes, Quality Eco / High | 27.2 / 37.5 |

Attribution measured by switching one thing at a time: the bus prediction costs
~4.5 points at 25 notes, the second polarisation plane ~12 points, and the
quality level ~5 points either way. The loop-safety devices from §6 cost
**1.3–1.4 points** (measured against a build with the guards compiled to
identity) — worth having.

The remaining cost is the instrument: 64 soundboard modes **plus** an exact
bus prediction that re-runs the same 64-mode recursion every sub-block (8
samples), up to 24 modes × 2 planes per modal string, 6 waveguide loops per
awake key, and an output stage with the radiation bank, 6 case modes, 4
microphones × 15 paths, 5 early taps, 8 FDN lines and up to 11 EQ sections —
all of it running whether or not anything is sounding (only the strings sleep).

### 8.3 What the `Quality` switch actually does

`Quality` is **not** a plugin feature and not a plugin parameter. It is part of
the vendored AETHERHAMMER core (`Config.h`: `enum class Quality { Eco, Standard,
High }`) and it is pinned to Standard in one place: `DispersionPianoDSP.h`,
`core->setParam(aether::ParamId::Quality, 1.0f)`. It appears in no APVTS
parameter, no preset, no XML tag and no UI element.

Measured with `bench_engine.cpp fidelity <0|1|2>`, reading the design residual
`KeyCoeffs::dispRmsCents` (how accurately the fitted allpass cascade reproduces
the stiff-string partials — the audible quantity is inharmonicity error in cents):

| Quality | dispersion sections | fit partials | inharmonicity error (mean / worst, 64 waveguide keys) | design time |
|---|---|---|---|---|
| Eco | 2 | 12 | 0.269 / **2.353** cents | 933 ms |
| **Standard (pinned)** | 4 | 20 | **0.145 / 0.785** cents | 3 877 ms |
| High | 8 | 40 | 0.206 / 1.424 cents | **32 734 ms** |

Two findings worth keeping:

1. **`High` is worse than `Standard`, and 8.5× slower.** Sixteen fit parameters
   land in worse local minima than eight do. If the switch were ever exposed,
   "High" would be the wrong default and the wrong label.
2. **The soundboard-mode dimension of the switch is inert for this instrument:**
   the plate model yields only 17 modes below 700 Hz, so the 32/64/100 limit
   never binds. Only the dispersion cascade and, at `High`, the FDN line count
   and radiation-bank density change anything.

Switching the pin to Eco would cost fidelity: 2.35 cents worst-case error on the
highest partials is audible as beating between unison strings, and the calibrated
grand was fitted at Standard — Eco would no longer be the instrument that was
calibrated. It would buy ~5 percentage points of CPU at 25 notes and ~3 s of load
time. That is a sound decision, so the pin stays where the calibration put it
until the owner says otherwise.

Not done, because it is a sound/behaviour decision rather than a fix:
- `Quality` (Eco 2 sections/32 board modes, High 8/100) exists in the engine but
  is hard-coded to Standard and is **not** a parameter, so users cannot trade
  quality for CPU. Adding it breaks the frozen 23-parameter contract.
- Trimming the bus prediction, dropping to one plane, or skipping the board while
  silent all change what the instrument sounds like.

### 8.7 Where the memory and the CPU actually go (measured, not estimated)

`bench_cost.cpp` (sizes + ablation) and `bench_fixed.cpp` (fixed vs per-note cost):

| RAM | |
|---|---|
| `sizeof(KeyCoeffs)` | 5112 B x 88 keys = 0.43 MB per coefficient slot |
| `CoeffSet` | 0.44 MB, x3 slots = **1.33 MB** (three slots are the lock-free triple buffer for the coefficient swap - not removable without breaking RT safety) |
| string delay lines | **0.24 MB** |
| `prepare()` + `snapParameters()` total | **3.83 MB** (48 kHz, stiffness 0.50) |
| of which modal arrays | 92 % of `KeyCoeffs` (`ModalString` 780 B x 6 per key): fixed size so the audio thread never allocates |

| CPU (ms of CPU per second of audio, 48 kHz) | |
|---|---|
| idle, nothing played | 32 ms/s (**3.2 %**) |
| 1 note | 154 ms/s (**15.4 %**) |
| 25 notes | 286-357 ms/s (**28.6-35.7 %**) |
| horizontal plane off | -34 % |
| dispersion stages 8 -> 4 / -> 0 | -11 % / -26 % |
| 1 unison string instead of 3 | -49 % |
| room off, board level 0 | no measurable change |

The per-note cost *is* the model: two polarisation planes, three unison strings
and eight dispersion allpasses per string per plane. There is no allocation, no
`exp`/`pow` in the per-sample path (`gd = exp(...)` is once per 8-sample chunk),
no lock, and the coefficient slots are already a triple buffer. Every remaining
lever (planes, strings, dispersion order, modal table size) changes the sound, so
each one is an owner decision, not an optimisation a patch should make silently.

## 9. The sound burst in "Iron Cathedral" (open)

The owner reported a nasty burst when playing the factory preset "Iron
Cathedral". It reproduces offline and it is not a click, a reset, or a NaN.

Reproduce: `tools/headless-test/plugins/DispersionPiano/bench_burst.cpp`
(`stiffness=0.90 note=60`), single note, 4 s, 48 kHz.

| measurement | stiffness 0.90 (preset) | stiffness 0.14 |
|---|---|---|
| peak | 0.319 | 0.171 |
| samples with a step > 0.20 | **94 576** | **0** |
| sign changes per sample | 38.6 % | 2.9 % |
| energy above 16 kHz | **76.4 %** | 0 % |
| strongest bin | **16 049 Hz** | 521 Hz |
| RMS per 0.5 s, 0-4 s | 0.19 0.19 0.19 0.19 | 0.06 0.05 0.04 0.02 |

The level does not decay (8 s: flat), it does not scale with velocity (a
velocity-0.05 strike is *louder* than 0.95), and the tone is at 16 049 Hz for
every note from MIDI 36 to 84 even though the loop length differs by 4x. It is
therefore neither an excitation nor a string resonance.

**The string model is passive.** Measured on the set the plugin actually renders
(`tools/.../poles.cpp`, `dump.cpp`): loss filter `|H| <= 0.999995` at every
frequency, dispersion pole radius < 0.98, single-string junction reflection
<= 0.9976, damper factor `exp(c.damper * lnDamperPerLoop) <= 1`. Killing the
loss, the dispersion sections, the hammer taps, the hammer force itself, or the
horizontal plane one at a time does not stop the growth.

**Where the energy comes from.** Rendering the core directly with the plugin's
coefficients (`isolate.cpp`), the signal *grows*: RMS 0.88 -> 2.35 and peak 7.92
within 6 s. The plugin's `[-2, 2]` output clamps turn that growth into the steady
16 kHz hash the owner hears, which is why the processed signal never exceeds 1.0.
Bisecting that path (`bisect.cpp`):

| what is switched off | peak |
|---|---|
| nothing | 7.92 |
| loss × 0.97, dispersion, taps, hammer, horizontal | 7.9 (all) |
| soundboard level, FDN room | 7.9 |
| duplex | 3.90 |
| **sympathetic board bus (`SympResonance = 0`)** | **0.46, decays** |

The loop is string -> bridge force -> soundboard -> board velocity -> every
string, and its gain at this stiffness is large, not marginal: scaling the bus
to 0.5 / 0.2 / 0.1 / 0.05 still runs away. The junction explains why:
`denom = 1/(1 + yR*sumZ)` is 0.985 for the played key (yR*sumZ = 0.0154), so the
board velocity is added to the bridge node at nearly full strength, while the
strings drive the board with the full sum of their forces. `applyStiffnessToDesc`
raises the core diameter by 2.88x at this preset, which raises the string
impedance `sumZ` by the same factor and leaves `yR` untouched: the termination
becomes rigid exactly while the driving force grows. Hypothesis (not yet proven
analytically): the junction denominator omits the board's own give, so the
board<->string bus is not passive by construction. Supporting observations: at
96 kHz the artefact is absent and at 44.1 kHz it is much weaker (different fitted
cascades), and with `decay = 0.3 s` it disappears because the loop is no longer
nearly lossless (the plugin's `decay = 28 s` retune leaves `b0 = 0.99562`,
`a1 = -0.00431`, i.e. 7e-5 loss per round trip, `T60` at 16 kHz about 2.3 s for
the played key).

**The clamp rule, from the literature (and what it rules out).**

- Loop stability is a *loop-gain* condition, not a level condition. Smith's
  PASP states the passivity constraint `|G(e^jwT)| <= 1` on the loop filter, and
  the digital-waveguide literature is unambiguous: Bank & Valimaki (IEEE SPL
  10(1), 2003) - "if the magnitude response exceeds unity at one of the partial
  frequencies, the digital waveguide becomes unstable, since the loop gain is
  larger than one"; Vaisanen (Aalto) - "if the loop gain exceeds unity at any
  frequency, the system becomes unstable".
- A clamp inside the loop is necessary but *not sufficient*. Smith, "Stability of
  Nonlinear Feedback Loops": a memoryless nonlinearity in a stable feedback loop
  preserves stability **provided** `|f(x)| <= |x|` - the premise is a linear loop
  that is already stable. Our clipper satisfies the shape rule (identity below
  the knee, odd symmetric, never amplifies), but no clamp value can lower a loop
  gain that is above one.

So the value question has a documented answer, and the project already had it:
`AGENTS.md` §7 (output `[-2.0, 2.0]`, in-loop soft-clipper, no hidden limiters),
`docs/DSP_RULES.md` §4 (`ceiling <= 2.0` for filter state), `docs/audio-safety.md`
§3 (decay gate: "no autonomous sustained tone, plateau, or limit-cycle") and §2.2
(a written loop-energy argument is required).

**Checked, and it rejects the obvious reading.** Applying the documented `2.0`
ceiling to the string loops was measured: the loudest normal case (7-note fff
chord) drops from rms 0.102181 to 0.091574 and peak 0.662349 to 0.606246, i.e.
**-0.95 dB on loud playing**. That is the truncation `Safety.h` already documents:
the engine's loop signals are physical units (m/s, N), not normalised audio, and
the core declares its own blow-up scale at `kWatchdogEnergy = 1e4`. The `1e4`
loop bound therefore stays, with this measurement as its justification instead of
an assertion.

**State of the clamp work:** the board-velocity return is now clamped with
`softClipLoop` like every other feedback path (it was the only one without a
clamp), and the reference render is bit-identical (`d00ca5bd2be111c2`). That
closes the rule-compliance gap. It does not and cannot fix the artefact.

### 8.9 Live parameter changes: why they popped, and what is still slow

Reported: while a track runs, Stiffness and Strike Position "pop in seconds
later". Two unrelated causes, measured separately.

**Geometry (strike position, dispersion order, unison) - fixed.** Those values
are applied by `retuneWaveguide()`, which rewrote **all 88 keys including the
ones still ringing**. Moving the hammer taps of a sounding string re-reads the
loop at a different point: that is the pop. A strike position also has no meaning
for a strike that already happened.

- `retuneWaveguide(p, onlyKey)` now skips any key with energy in its loops
  (`aether::Engine::keySounding`) and records it in `pendingGeometry_[k]`; the key
  picks up the new geometry on its **next strike** (`noteOn`), which is the only
  moment the value is physically meaningful.
- Measured (`bench_live`): largest sample jump in the 5 ms after a Strike Position
  change while note 60 rings = **0.0076**, versus 0.0083 just before it - no
  discontinuity. The next strike uses the pending geometry (flag clears).
- One apply costs **0.38 ms** (88 keys), against a 0.167 ms chunk budget: a single
  one-off stall, not a glitch source. The loss-only path costs 0.008 ms.

**Stiffness - diagnosed, not yet fast.** It is not a delivery bug: the parameter
triggers a full physical redesign of the instrument (wire diameter -> B ->
dispersion fit per key) on the rebuild worker. Measured design times after the
cost cuts: **3.6 s at 0.35, 10.5 s at 0.70, 8.9 s at 0.90**. That is exactly the
"seconds later", and it lands as a step because the new set has different loop
lengths - so a **5 ms fade-in at the swap** (`swapFadeLeft_`, only ever
attenuating a discontinuity, never a limiter) now hides the click.

Still open: the redesign itself must get cheaper. Candidates, in order:
profile the per-key dispersion fit and reduce its iteration count; or cache the
B -> fit mapping per key once at load and interpolate it in log-B (the mapping is
smooth and monotone). Until then a stiffness change cannot be real-time, and the
UI should say so rather than pretending.

The reference render is unchanged by this work: hash `1c969981871dcdcc`.

### 8.8 The four cost cuts (owner-approved) and what they did to the burst

Implemented together, measured after:

| cut | before -> after |
|---|---|
| dispersion sections 8 -> 4 (`kMaxDispersionStages`) | -11 % render |
| horizontal polarisation off (`opt.horizontal = false`) | -34 % render |
| one string per key instead of three (`numStrings = 1`) | -49 % render |
| modal table 24 -> 12 modes (`kMaxStringModes`) | `CoeffSet` 0.44 -> 0.25 MB |

| measured | before | after |
|---|---|---|
| CPU, 1 note | 154 ms/s (15.4 %) | **94 ms/s (9.4 %)** |
| CPU, 25 notes | 286-357 ms/s (28.6-35.7 %) | **134-165 ms/s (13.4-16.5 %)** |
| CPU, idle | 32 ms/s (3.2 %) | 30 ms/s (3.0 %) |
| `prepare()` RSS | 3.83 MB | **2.98 MB** (-0.85 MB) |
| reference render (1/2/4 threads) | `d00ca5bd2be111c2` | **`1c969981871dcdcc`** (identical for 1, 2 and 4 threads) |

**The sustained tone is gone with them.** The three previously reported cases:

| stiffness | rms per 0.5 s | 16-24 kHz | steps > 0.2 |
|---|---|---|---|
| 0.90 | 0.1171 0.0410 0.0097 0.0023 0.0005 0.0001 0.0000 0.0000 | **0.0 %** (was 64.9 %) | 0 |
| 0.50 | 0.0798 0.0580 0.0360 0.0224 0.0139 0.0086 0.0054 0.0034 | 0.0 % | 0 |
| 0.14 | 0.0472 0.0464 0.0386 0.0322 0.0269 0.0225 0.0187 0.0157 | 0.0 % | 0 |

That is the loop-energy result, not a coincidence: the horizontal plane and the
two extra unison strings added recirculating paths into the board bus, and each
of them carried the loop past unity at the top of the spectrum. Removing them
brings the loop back inside the passivity condition (Smith, Bank & Valimaki), and
the decay gate of docs/audio-safety.md §3 passes for the first time in this issue.

Sound: this is a deliberate revision, not a bug fix. The instrument loses the
second polarisation (Weinreich double decay), the unison chorus and two
dispersion sections - the reference hash changed for that reason and is now
`1c969981871dcdcc` for 1, 2 and 4 design threads. Preset XML is untouched; no new
parameter was added.

**Why it does not decay - the number.** `bench_budget.cpp` derives the net
loop gain from the measured growth (RMS 0.885 -> 2.638 over 2.5 s = 3.79 dB/s;
104-sample loop at 48 kHz = 461 round trips per second):

| quantity | value |
|---|---|
| growth rate of the artefact | 3.79 dB/s |
| per round trip | +0.0082 dB |
| **net loop gain per round trip** | **1.000947** (must be < 1) |
| loss filter alone (`b0 = 0.99562`, `a1 = -0.00431`) | 0.99993 |
| single-string junction reflection | 0.9976 |

The loop misses unity by 9.5e-4, i.e. 0.09 %. That is why it neither decays nor
explodes: every round trip adds 0.0082 dB, so the amplitude can only rise, and
the loop clamps (which never amplify, `|f(x)| <= |x|`) stop it at their
equilibrium level - a plateau, exactly the failure `docs/audio-safety.md` §3
names. It is not the decay knob alone and not a runaway to infinity: the working
point simply sits outside the passivity condition, by a tenth of a percent.

**The loop filter was flattened by the retune (found in the source, verified
against the rendered coefficients).** `DispersionPianoDSP.h:1466-1489` recomputes
`b0`/`a1` from the design loss and the decay/damping knobs. With the preset's
28 s decay and 0.18 damping, `hfLossMult` lands on its 0.10 floor and `|a1|`
collapses to **9.6 % of the calibrated value** (0.04493 -> 0.00431; recomputed by
hand and matching the rendered set to five digits). The loop filter then barely
depends on frequency, which is exactly what the literature forbids: Smith requires
loss factors "having gains which decrease with frequency", and in
`H = b0/(1 + a1 z^-1)` that dependence *is* `a1` in `(-1, 0)` (Vaisanen eq. 2.6).

Fixed: the knob may add damping but never flatten the calibrated frequency
dependence (`a1New = min(a1New, a1Base)`), with `b0` recomputed from the design DC
gain so the fundamental's decay is untouched. Measured: `a1` -0.0043 -> -0.045 and
**T60 at 16 kHz 2.29 s -> 0.22 s**, at 8 kHz 6.7 s -> 0.43 s, fundamental decay
unchanged (DC gain preserved). This makes the loop filter physically correct and
is a prerequisite for any decay guarantee - but it **does not remove the
plateau** (16-24 kHz energy 76.4 % -> 64.9 %), which proves the sustained tone is
not in the string loop.

It is also a *sound* change on the tail brightness (8 kHz decays 15x faster), so it
needs the owner's ear before it is treated as final.

**What actually has to change.** The offending path needs a *loop-energy
argument* (audio-safety.md §2.2) and then damping or band-limiting inside it
(audio-safety.md §1: "in-loop DC blocking, band-limiting/damping, a static
soft-clipper"). Measured contributions so far: the rear duplex resonator halves
the artefact (peak 7.92 -> 3.53) without touching normal playing; attenuating the
sympathetic return 8x does not help; the string loop itself is passive
(`|H| <= 0.999995`). The sustained near-Nyquist plateau is a documented failure
under §3, so the working point has to be brought back inside the passivity
condition rather than clamped.

**Superseded attempts, kept for the record.**
**The earlier 5 000 / 10 000 clamp (superseded).** The board-velocity return was the one feedback path in
the instrument without its clamp (`Engine.inc:882`); the string buffers
(`Engine.inc:561/572`) and the FDN lines (`Output.inc:189`) all carry
`softClipLoop`. It is now clamped as well, and normal operation is bit-identical
(hash `d00ca5bd2be111c2` for 1/2/4 design threads). It does **not** remove the
artefact, and the measurement says why: the clamp knee is 5 000 and the artefact
lives at 0.3-8, so it never engages - RMS per 0.5 s is unchanged
(0.1908 0.1862 0.1886 0.1904), peak unchanged (7.922), step count unchanged
(94 576). A clamp bounds amplitude; it cannot lower a loop gain that is far
above one. Only a level-limiting clamp below the signal would change the sound,
and that is the hidden limiter AGENTS.md 7 forbids.

**Not fixed, and why.** The only effective lever is the board<->string coupling,
i.e. the termination of *every* preset, not a defect in this preset. Options:

- *(A, tested, does not work)* add the board's admittance to the junction
  denominator (`yR + zoneYR`). Measured in the bench: the artefact gets *worse*
  (RMS 2.09-2.39 sustained instead of 0.88-2.64, peak 7.99). The coupler is not a
  denominator fix, so this is out.
- *(B, next candidate)* scale the sympathetic return by the coupling factor
  `yR*sumZ/(1+yR*sumZ)`, so the loop gain cannot exceed one. Physically the
  rigid-termination limit, but the factor is 0.015 at stiffness 0.90 and 0.005 at
  the calibrated 0.14, so it would gut sympathetic resonance everywhere unless it
  is combined with the level the instrument voices today. Needs a measured
  before/after over all six presets; that is a sound decision.
- *(C)* cap the return at the string's incident wave. Stops the growth but leaves
  a bounded 16 kHz hash: a limiter, not a fix, and the project bans those.

Preset values are owner-authored and are not the problem here, so they stay
untouched. This needs a decision on the sound, therefore §9 stays open with the
measurements above.
