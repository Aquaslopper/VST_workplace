# GigerDelay — design note

Written before any `.cpp` (docs/agent-workflow.md §5). New DSP for a new plugin;
no existing plugin changes sound or saved state.

## What it is

A stereo-capable feedback delay with three weird loop textures (Wobble, Grind,
Slice) plus output taps. The editor is a custom `GigerDelayEditor` fixed panel:
the request explicitly asks for a unique H.R. Giger biomechanical design, which
is the case AGENTS.md §4 allows a per-plugin editor for (custom controls beyond
rotary knobs — a level meter and fixed artwork layout). It still subclasses the
shared `BasePluginEditor` through its protected `CustomPanel` constructor, links
`PluginUI`, keeps `HardwareLookAndFeel` (bone-ivory / fluted-silver knobs, Satoshi
fonts, shared preset bar) and only adds artwork over the shared panel plus a
meter driven through `refreshMeters()`. No custom LookAndFeel replaces the shared
one (it is `final` by design).

## Algorithm (per sample, per channel)

Canonical order from docs/DSP_RULES.md §1:

1. Read the ring buffer at the smoothed delay time. Linear interpolation only:
   weights are `(1-frac)` and `frac`, so the read can never exceed the stored
   samples (DSP_RULES.md §5). Delay time is smoothed with a one-pole lowpass at
   20 Hz (pitch glide, §5).
2. First-order highpass DC blocker, 15 Hz, inside the loop (§3).
3. Band-limiting damping lowpass, first order, inside the loop (§3). Cutoff is
   clamped to `<= 0.45 * sampleRate` (AGENTS.md §7), state clamped to `±2.0`
   (§4 bounded states; a one-pole has no resonance, so no TPT/SVF is needed and
   its state is a convex combination of past inputs).
4. Loop textures, in fixed order, each energy-bounded and each exactly neutral
   at 0 % and at zero input (nothing is injected into the loop):
   - **Grind**: asymmetric saturation blend. `shaped = tanh(x*drive + bias) - tanh(bias)`,
     `drive = 1 + 3*g`, `bias = 0.12*g`, output `(1-g)*x + g*shaped`. At `g = 0`
     the blend is exactly `x`; at `x = 0`, `shaped = 0`.
   - **Slice**: rhythmic chopping gain `1 - s*(0.5 + 0.5*sin(2*pi*7.3*t))^2`,
     in `[1-s, 1]`. Never boosts; at `s = 0` the gain is exactly 1.
5. Soft-clip the feedback **product**: `0.5 * tanh((loop * feedback) / 0.5)`
   (§2; ceiling 0.5 = -6 dBFS, inside the documented 0.35-0.5 band). The bias of
   Grind is inside the shaper input only — it is never added after the feedback
   multiplication, so feedback means what it says at every setting (§2, §7).
6. Sum with the (sanitised) input and write back to the ring buffer.

Wet tap: the loop signal after steps 2-4 (post DC-blocker, post damping, shaped),
so the first echo is already the effected sound, passed through a second 15 Hz
DC blocker for the wet path only — Grind's asymmetric shaper can regenerate DC
downstream of the loop blocker, and the wet tap must not pass it. The loop path
itself keeps the canonical single blocker. **Taps** adds output-only reads
at fractions 1/4, 1/2, 3/4, 4/4 of the current delay time (linear interpolation,
geometric weights normalised to a sum of 0.30). Taps are not fed back.

Output: `dry*(1-mix) + wet*mix`, linear law, ends exact by branch (§2.1 of
parameter-rules). Final per-sample safety clamp `[-2.0, 2.0]` (AGENTS.md §7);
there is no output tanh/limiter — the only `tanh` calls are inside the feedback
loop (step 5) and the Grind shaper (step 4).

**Wobble**: delay-time modulation, `offset = depth * 18 ms * (0.65*sin(2*pi*0.37*t)
+ 0.35*sin(2*pi*1.13*t))`, inverted sign on the right channel. The 20 Hz glide
smooths the result. Depth and rates are DESIGN decisions recorded below.

**Gain-staging bound** (full-scale input, worst case): the ring buffer holds at
most `|in| + 0.5` (input plus the clipped feedback). The damping state is a
convex combination, so `|loop| <= |in| + 0.5`; Grind's blend is bounded by
`max(|loop|, ~1.12)`, Slice only attenuates. Taps add at most `0.30*(|in|+0.5)`.
Wet is therefore `<= 1.3*|in| + 0.65 = 1.95` at `|in| = 1`, below the `±2.0`
guard, and the mix law cannot exceed `max(|dry|, |wet|)`. The guard is a safety
net for hostile input, not a limiter that normal settings reach.

## Real-time safety argument

- Engine is a JUCE-free templated header (`GigerDelayDSP.h`, stdlib only),
  `float`/`double` instantiations with `double` recursive state (phase, ramps,
  filter states, smoothed delay), per docs/architecture-layers.md and
  docs/realtime-safety-rules.md (recursive-state precision).
- All allocation in `prepare()` (ring buffers sized for the maximum delay plus
  modulation margin). `process()` allocates nothing, takes no locks, does no
  I/O. Parameters are read once per block in the processor (`getRawParameterValue`
  atomics, relaxed) into a plain `Controls` snapshot; the engine smooths them
  per sample with linear ramps advanced **once per sample, not once per channel**.
- `processBlock` follows the PassThrough template: `ScopedNoDenormals`, bus
  enablement checks, output-only channels cleared, mono/stereo layouts only.
- State sanitisation uses range checks (`v >= -100 && v <= 100`), never
  `std::isnan`/`isinf` (Release is `/fp:fast`). NaN/Inf input samples become 0
  before they can enter the loop.
- Meter: processor publishes one `std::atomic<float>` peak per block (relaxed);
  the editor reads it in `refreshMeters()` on the message thread (30 Hz timer
  from `BasePluginEditor`). No UI calls from the audio thread.
- Layout support: mono and stereo, input set == output set (template pattern).

## Parameter record (docs/parameter-rules.md §7)

Range/default/centre constants live once in `GigerDelayDSP.h`; the processor
reads them for the APVTS layout and the editor reads parameters, never constants.
IDs (`ParameterID` string, version hint 1) and the APVTS root tag `gigerdelay`
are frozen after release.

| ID | Name / label / unit | JUCE type | Range + step | Default (basis) | Mapping + reason | DSP meaning | Smoothing |
|---|---|---|---|---|---|---|---|
| `time` | Time, `ms` (switches to `s` at 1000) | Float | 1.0-2000.0 ms, interval 0.01 | 350 ms (DESIGN) | `setSkewForCentre(300)`; skew 0.3648; curve at 0/0.25/0.5/0.75/1 = 1, 45.7, 300, 909.5, 2000 ms. Reason: finest resolution on short/slapback times where rhythmic echoes sit. Centre strictly interior. | Delay samples = ms * sr / 1000, target clamped to `[1, bufferLen-8]`; Wobble offset added before the clamp | One-pole glide 20 Hz on delay samples (pitch glide) |
| `feedback` | Feedback, `%` | Float | 0.0-100.0, interval 0.1 | 45 % (DESIGN) | Linear. Stops at 100 % (DSP_RULES.md §7). Linear means the % is the gain, used as given | Loop gain = value/100 applied to the loop-signal product before the soft-clipper | Linear ramp 50 ms |
| `damping` | Damping, `Hz` (switches to `kHz` at 1000) | Float | 200.0-18000.0, interval 1 | 6000 Hz (DESIGN) | `setSkewForCentre(2000)`; skew 0.3025; curve at 0/0.25/0.5/0.75/1 = 200, 382, 2000, 7077, 18000 Hz. Reason: centre in the midrange where loop dullness is judged. Centre strictly interior | In-loop lowpass cutoff; DSP clamps to `<= 0.45*sr` (binds only below ~40 kHz sample rate) | Linear ramp 20 ms in log2(Hz) domain |
| `wobble` | Wobble, `%` | Float | 0.0-100.0, interval 0.1 | 20 % (DESIGN) | Linear; depth mapping below is DESIGN | Delay-time offset `+-18 ms * depth` at 100 % (two sines, 0.37 Hz + 1.13 Hz, weights 0.65/0.35), right channel inverted. 0 % is the exact neutral (offset 0) | Linear ramp 50 ms |
| `grind` | Grind, `%` | Float | 0.0-100.0, interval 0.1 | 0 % (DESIGN; exact neutral by definition) | Linear; `drive = 1+3g`, `bias = 0.12g` are DESIGN | Asymmetric saturation blend inside the loop (see step 4). 0 % is exactly linear | Linear ramp 30 ms |
| `slice` | Slice, `%` | Float | 0.0-100.0, interval 0.1 | 0 % (DESIGN; exact neutral) | Linear; 7.3 Hz chop rate is DESIGN | In-loop chop gain in `[1-s, 1]` (see step 4) | Linear ramp 30 ms |
| `taps` | Taps, `taps` | Int | 0-4, step 1 | 2 (DESIGN) | Integer; list order is the count | Output-only tap reads at 1/4, 1/2, 3/4, 4/4 of the delay; weights geometric (0.55^k) normalised to sum 0.30 (DESIGN) | Per-tap linear fade 10 ms (discrete change crossfaded, parameter-rules §2.2) |
| `mix` | Mix, `%` | Float | 0.0-100.0, interval 0.1 | 100 % (REPO: AGENTS.md §6, insert effect) | Linear law; ends exact by branch | `dry*(1-m) + wet*m`; `m=0` is bit-exact dry, `m=1` is wet only | Linear ramp 50 ms |

Skew values recomputed from `skew = log(0.5) / log((centre-start)/(end-start))`
against the pinned JUCE 8.0.18-security `juce_NormalisableRange.h` semantics
(power law, not a logarithmic taper — the curve values above are the actual
knob mapping). The headless suite re-derives both curves and checks endpoints,
centres and the record constants.

Notes:

- Every Float parameter has `withLabel`, `withStringFromValueFunction` **and**
  `withValueFromStringFunction` (parameter-rules §2.5), so hosts show and parse
  the same text. Level-style parameters do not exist here; no parameter displays
  raw linear gain.
- Percent parameters store 0-100 and the DSP divides by 100 in one place
  (the engine's `setControls`), so the definition exists once.
- `getTailLengthSeconds()` returns 4.0 (DESIGN: two maximum-length repeats at
  high feedback; the clipper bounds the tail).
- State impact: none beyond the new plugin itself. No existing plugin is touched.

## Editor

`GigerDelayEditor : BasePluginEditor` (CustomPanel fixed layout, 648x428):
row 1 = Time, Feedback, Damping, Mix; row 2 = Wobble, Grind, Slice, Taps;
level meter strip at the bottom. Knobs use shared `HardwareLookAndFeel` styles
(PointerIvory for the four main controls, FlutedSilver for the textures).
`paint()` calls `BasePluginEditor::paint()` first (shared panel + header +
preset bar), then draws translucent biomechanical artwork (rib arcs, spine,
base pipes, corner vignette) in the margins; controls are children and paint
above it. Artwork uses only `Graphics` primitives and shared Satoshi fonts via
`hardware()`; the meter uses `hardware().drawLevelCell()`.

## Test plan and status

Standalone JUCE-free suite `tests/dsp_tests.cpp` (AGENTS.md §5 pure-DSP route;
kept inside the plugin folder per the task instruction, built and run from
`/tmp` with `tests/run.sh`). ASan + UBSan, plain `g++`, FTZ/DAZ pinned in
`main()`. Covers: parameter-record constants, skew curves/endpoints/centres;
delay accuracy at 44.1/48/96 kHz; taps positions/weights; mix 0 % bit-exact;
bounded finite output at min/default/max (including 1 ms, 100 % feedback, all
textures and taps) at 44.1/96/192 kHz, float and double; NaN/Inf recovery;
DC rejection; no self-sustained signal at feedback 0 with textures maxed;
block-size invariance (512/37/1, bar B1); zero-length and oversized blocks;
mono/stereo independence; reset-equals-fresh (bar: prepare/reset).

Honest gaps: the suite does not cover the APVTS wiring, editor/GUI, or the
VST3 wrapper (pluginval in Windows CI owns those). The full CMake/VST3 build is
not run in this sandbox (no cmake/X11 development files). What is verified
locally: the DSP suite above (all passing, ASan+UBSan, zero warnings with
`-Wall -Wextra -Wshadow -Wpedantic -Wconversion` on the engine); processor and
editor compile warning-free (`-Wall -Wextra -fsyntax-only`) against the pinned
JUCE 8.0.18-security headers; both skew curves verified against the real
`juce::NormalisableRange` class (time skew 0.3648, damping skew 0.3025, curves
as tabled above). CI must still confirm the CMake build + pluginval strictness 10.

## Build

`plugins/GigerDelay/CMakeLists.txt` follows the PassThrough template exactly
(target `GigerDelay`, `PLUGIN_CODE GgDl` — checked unique against every
`PLUGIN_CODE` in the repo — VST3 only, `JUCE_VST3_CAN_REPLACE_VST2=0`,
`JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0`, `PluginUI` linked). Root CMake
discovers it automatically. Nothing outside `plugins/GigerDelay/` is written.
