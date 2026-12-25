# OssuaryDelay — design note and parameter record

Written before any `.cpp` (`docs/agent-workflow.md` §5). This file is the
per-plugin parameter record required by `docs/parameter-rules.md` §7.
All files for this plugin live in `plugins/OssuaryDelay/`; the headless
suite lives in `tests/` inside this folder and is run through the shared
harness with an explicit `TESTS=` override (see "Test plan").

## What it is

A stereo feedback delay with three weird loop textures, in a custom
H.R. Giger biomechanical skin built on the shared hardware UI base
(`BasePluginEditor` fixed-panel path, `HardwareLookAndFeel` knobs and
Satoshi fonts retained; artwork is drawn over the shared panel behind
the shared controls).

- **Warp** — the delay time drifts on the shared pulse LFO:
  `target = base ± warpMs · sin(2π·phase)`, right channel inverted so
  the echo image breathes apart. Depth is an absolute time in ms.
- **Grind** — in-loop saturation blend
  `x' = (1−g)·x + g·tanh((1+7g)·x)/(1+7g)`. The shaper is an odd
  function (zero at zero input, generates no DC), and
  `|tanh(u)/u| ≤ 1` so the blend never boosts the loop signal.
- **Slice** — in-loop chop gain `1 − s·(0.5 − 0.5·cos(2π·phase))`,
  in `[1−s, 1]`: it can only turn the loop down, never up.

Warp and Slice share one pulse clock (`Rate`); one phase accumulator
serves both textures and both channels.

## Signal flow (canonical order, `docs/DSP_RULES.md` §1, per sample)

1. Read the ring (`juce::dsp::DelayLine<float, Linear>`; linear
   interpolation weights sum to 1, so a read can never exceed the
   stored samples — §5). The read happens **before** the write, so a
   delay of `D` samples returns the sample written `D` samples ago.
   Delay time is glide-smoothed with a 1-pole lowpass at 20 Hz (§5,
   pitch-glide mode) and clamped to `[1, maxDelay]`.
2. 1st-order highpass DC blocker, 15 Hz, inside the loop (§3).
3. 1-pole lowpass damping filter inside the loop; cutoff clamped to
   `≤ 0.45 · sampleRate` (`AGENTS.md` §7), state clamped to `±2.0` (§4).
4. Loop textures (Warp already applied at the read; Grind and Slice
   here). Each is exactly neutral at 0 % depth (branch) and cannot
   inject signal at zero input.
5. Soft-clip the feedback **product**:
   `0.5 · tanh(loop · feedback / 0.5)` — static ceiling 0.5
   (−6.02 dBFS [DEF: 20·log10(0.5)]), applied to the product, before
   the sum (§2). No AGC, no parameter warping: `Feedback` is used as
   given (0–100 %, §7).
6. Sum with the sanitised input, clamp the write to `[-2, 2]`, write
   to the ring.

Wet tap: the loop signal after steps 2–4 (post-texture, pre-feedback),
so echoes carry the mutation. Output is the dry/wet crossfade
`(1 − Mix)·dry + Mix·wet`, then the Output gain, then the mandatory
final per-sample hard clamp at `[-2.0, 2.0]` (`AGENTS.md` §7).
Both ends are exact by branch: 0 % is bit-exact dry, **100 % is pure
wet** (the dry term is exactly 0.0). There is no
tanh or gain cut on the master bus; the only `tanh` calls are inside
the loop (Grind, and the feedback-product clipper).

Gain staging bound: the crossfade coefficients sum to 1, so the
mix itself can never exceed the larger of dry/wet magnitude; the
write clamp bounds ring content to `±2`, the damping state ceiling
bounds the wet tap to `±2` in the worst transient, and Grind/Slice
never increase magnitude. The `[-2, 2]` guard is therefore never
engaged by the plugin's own dynamics at 0 dB Output (worst-case
peaks are measured, not assumed, in the test suite); it only catches
user Output gain above 0 dB or a hypothetical math bug.

Tempo sync: the `Sync` latch switches the delay time from the free
`Time` knob to a division of the host tempo,
`seconds = fraction · 240 / BPM` ([DEF]: whole note = 4 beats ×
60/BPM), triplet ×2/3, dotted ×3/2 — list in the parameter record.
BPM is read from the playhead once per block. No usable tempo
(no BPM, or outside (0, 1000]) falls back to the free `Time` value.
The result is clamped to `[1 ms, 2000 ms]` — an internal clamp
narrower than the longest dotted divisions at slow tempos,
documented here per `docs/parameter-rules.md` §2.4. Sync and
Division are discrete parameters applied at the block boundary;
the 20 Hz delay glide (§5) smooths the resulting time jump.

## State

| State | Where | Precision / guard |
|---|---|---|
| Ring buffer | `juce::dsp::DelayLine<float, Linear>` (1 line, 2 ch) | `float` (delay lines stay float, `docs/realtime-safety-rules.md`); capacity `(2000 ms + 25 ms) · sr + 4` samples, allocated in `prepareToPlay` |
| DC blocker, damping | per channel `double` | state writes clamped to `±2.0` (§4) |
| Glide (smoothed delay) | per channel `double` | clamped to `[1, maxDelay]` samples |
| Pulse phase | shared `double` in `[0, 1)` | wraps once per cycle; ticked once per sample, never per channel, never reset at block boundaries |
| Smoothers | `SmoothedValue<double>` ×8 | 20 ms ramps [DESIGN], initialised from the parameters in `prepareToPlay` |

`prepareToPlay` re-creates the capacity for the actual sample rate,
resets the delay line and all recursive state, and re-initialises
every smoother from the current parameter values, so a re-prepare
renders bit-identically to a fresh instance (tested).

## Real-time safety argument

No allocation, lock, I/O or throw in `processBlock`: all buffers are
allocated by `DelayLine::prepare`/`setMaximumDelayInSamples` and the
smoothers' `reset` in `prepareToPlay`; the per-sample loop is
arithmetic plus at most two `tanh` evaluations per channel (one
always, for the feedback clipper; one only while Grind > 0).
Parameters are read once per block (`AudioParameterFloat::get()` is
the atomic load in the pinned JUCE source) and pushed into the
smoothers once per block; each smoother advances once per sample,
shared across channels. Zero-length blocks advance nothing.
`ScopedNoDenormals` and the bus-enabled check open every
`processBlock`. Sanitisation is a range check
(`v >= -100.0 && v <= 100.0`, else 0), never `std::isnan` under
`/fp:fast` (`AGENTS.md` §7). UI telemetry is one relaxed atomic
peak store per block, read by the editor's 30 Hz timer.

## Parameter record (`docs/parameter-rules.md` §7)

IDs are `ParameterID` string + version hint 1 and are frozen once
shipped (§2.3). XML root tag: `ossuarydelay`. Every `Float` parameter
carries `withLabel`, `withStringFromValueFunction` **and**
`withValueFromStringFunction`, so hosts display and parse the same
text the editor shows (§2.5). Skew centres were verified against the
pinned `juce_NormalisableRange.h` (`setSkewForCentre` semantics,
`docs/DSP_RULES.md` §7) and are asserted against the real
`NormalisableRange` objects in the headless suite.

| ID | Name / label / unit | Type | Range + step | Default (basis) | Mapping (reason) | DSP meaning / neutral point | Smoothing |
|---|---|---|---|---|---|---|---|
| `time` | Time / `ms` (`s` ≥ 1000) | Float | 1–2000 ms, step 0.1 | 375 ms [DESIGN: mid-range dotted-eighth habitat at 120 BPM is 375 ms by definition of the note value — chosen musical centre] | Power skew, centre 300 ms (strictly interior): knob travel 0/¼/½/¾/1 → 1 / 45.7 / 300 / 909.5 / 2000 ms. Fine resolution at short, comb-like times [DESIGN]. Not a log taper (§3.1) | Delay time before warp/glide (§5 smoothing in DSP), used directly when Sync is off or no tempo is available. Internal clamp `[1 ms, 2000 ms]`, buffer adds the 25 ms warp headroom | Delay glide 20 Hz 1-pole in DSP; read per block |
| `feedback` | Feedback / `%` | Float | 0–100 %, step 0.1 | 35 % [DESIGN] | Linear: feedback gain is used exactly as given (`docs/DSP_RULES.md` §7, max = unity) | Loop gain multiplying the loop signal before the product soft-clipper. 0 % ⇒ ring writes input only | `SmoothedValue<double>`, 20 ms |
| `mix` | Mix / `%` | Float | 0–100 %, step 0.1 | 100 % [REPO: `AGENTS.md` §6 insert-effect default] | Linear crossfade | Dry/wet crossfade `(1−Mix)·dry + Mix·wet`. Both ends exact by branch: 0 % ⇒ bit-exact dry and 100 % ⇒ pure wet (dry term exactly 0.0), both tested | `SmoothedValue<double>`, 20 ms |
| `sync` | Sync / — | Bool | on/off | off [DESIGN: free time is the transparent default] | Discrete latch; no mapping | Tempo-sync switch: on ⇒ delay time comes from `division` × host BPM (Tempo sync above) and the `Time` knob is ignored. Switching is applied at the block boundary; the 20 Hz glide smooths the time jump. No usable BPM ⇒ falls back to `Time` | None — discrete, applied at block boundary |
| `division` | Division / choice text | Choice | `1/2, 1/2T, 1/2., 1/4, 1/4T, 1/4., 1/8, 1/8T, 1/8., 1/16, 1/16T, 1/16., 1/32, 1/32T, 1/32., 1/64, 1/64T, 1/64., 1/128, 1/128T, 1/128.` (21, order frozen) | `1/4` (index 3) [DESIGN] | Stepped (one step per choice); seconds = fraction · 240/BPM [DEF], triplet ×2/3, dotted ×3/2 | Note-value fraction above; result clamped to `[1 ms, 2000 ms]` (see Tempo sync). Only audible while `sync` is on | None — discrete, applied at block boundary |
| `lpf` | LPF / `Hz` (`kHz` ≥ 1000) | Float | 200–18000 Hz, step 1 | 6500 Hz [DESIGN] | Power skew, centre 2000 Hz (strictly interior): 0/¼/½/¾/1 → 200 / 382 / 2000 / 7077 / 18000 Hz. Resolution where damping is voiced [DESIGN] | In-loop damping cutoff. Internal clamp `≤ 0.45·sr` (§7) is narrower than the range at low sample rates — documented here per §2.4; at 44.1 kHz the clamp is 19845 Hz, above the range top, so it never truncates at ≥ 40 kHz | Coefficient smoothed directly, 20 ms (`SmoothedValue<double>` on the 1-pole coefficient; mapping Hz→coeff per block) |
| `warp` | Warp / `ms` | Float | 0–25 ms, step 0.1 | 0 ms [DESIGN range; 0 = no modulation, exact by branch] | Linear in ms — modulation depth in the destination's unit (`docs/parameter-rules.md` §4: time modulation in ms). Max 25 ms [DESIGN: audible drift without leaving the buffer headroom] | Absolute delay-time excursion `±warp` on the pulse LFO, R inverted. 0 ⇒ target = base exactly | Depth `SmoothedValue<double>`, 20 ms; excursion then glide-smoothed at 20 Hz |
| `rate` | Rate / `Hz` | Float | 0.05–8 Hz, step 0.01 | 0.45 Hz [DESIGN] | Power skew, centre 0.8 Hz (strictly interior): 0/¼/½/¾/1 → 0.05 / 0.12 / 0.8 / 3.03 / 8 Hz. Slow organic rates get the travel [DESIGN] | Pulse LFO rate driving Warp and Slice. Phase is `double`, advanced once per sample | `SmoothedValue<double>`, 20 ms, advanced once per sample (shared) |
| `grind` | Grind / `%` | Float | 0–100 %, step 0.1 | 0 % [DESIGN; 0 is exactly linear by branch, per §4 Drive row] | Linear %→blend; drive `1+7g` (max 8× ≈ +18.06 dB into the shaper [DEF]) [DESIGN] | In-loop saturation blend (see above). Never boosts, zero at zero input, no DC generated | `SmoothedValue<double>`, 20 ms |
| `slice` | Slice / `%` | Float | 0–100 %, step 0.1 | 0 % [DESIGN; 0 = gain exactly 1 by branch] | Linear %→chop depth | In-loop gain in `[1−s, 1]` at the pulse rate. Never boosts | `SmoothedValue<double>`, 20 ms |
| `output` | Output / `dB` | Float | −12…+12 dB, step 0.1 | 0 dB [DEF: unity] | Linear in dB (§4 Gain row) | Post-mix gain, before the `[-2, 2]` safety clamp. 0 dB is multiplication by exactly 1.0 | `SmoothedValue<double>`, 20 ms |

Internal constants and their reasons: DC blocker 15 Hz
(`docs/DSP_RULES.md` §3 range 10–20 Hz); delay glide 20 Hz (§5 range
15–30 Hz); parameter ramps 20 ms [DESIGN: zipper-free without lag];
feedback clipper ceiling 0.5 (−6.02 dBFS, §2 controlled-ceiling
range); filter-state ceiling ±2.0 (§4); sanitize band ±100
(`AGENTS.md` §7 pattern); meter scale: full bar at +6 dBFS
(peak 2.0) [DESIGN, display only].

State impact: none beyond the new frozen IDs and XML root tag above.

## Editor

`OssuaryDelayEditor : BasePluginEditor` via the shared `CustomPanel`
constructor: `PluginUI` linked, `hasEditor() == true`,
`createEditor()` returns the custom editor (the task explicitly
requests a unique Giger design, which `AGENTS.md` §4 permits as a
custom `<PluginName>Editor`; the shared hardware controls, fonts
and preset bar are retained). Controls are placed with
`placeControl()` over Giger artwork (ribcage hoops, corner screws,
vent grille) drawn in `paint()` **behind** the child controls —
artwork stays in the background layer and never mimics a control.
`Sync` is a shared latch switch; `Division` is a stepped rotary
choice (21 steps). The level meter is a shared `drawLevelCell` fed by
the processor's relaxed atomic peak, refreshed from the base
editor's 30 Hz timer (`refreshMeters()`); no UI call ever happens
on the audio thread.

## Test plan (headless, ASan+UBSan)

Suite: `tests/headless_tests.cpp` (this folder), run with the shared
harness and an explicit override so nothing outside this plugin
folder is written:

```bash
TESTS=plugins/OssuaryDelay/tests/headless_tests.cpp \
  ./tools/headless-test/build.sh plugins/OssuaryDelay
timeout 120s tools/headless-test/build/harness 1
```

Coverage: parameter record (endpoints, exact defaults, skew centres
against the real ranges, the 100 % feedback bound, string
round-trips); impulse echo position/amplitude; mix-0 bit-exact dry;
textures silent at zero input / zero feedback; DC behaviour at
1 ms / 100 % feedback; worst-case boundedness at 44.1/96/192 kHz;
hostile NaN/Inf/±1e6 input and recovery; block-size partition
invariance (B1) and zero-length/oversized blocks (B4); sample-rate
sweep 8–192 kHz (B2); float + double paths; prepare/reset-equals-
fresh; state round-trip; parameter-automation fuzz at every rate.

Honest gaps: the harness stubs the GUI — editor drawing and the
VST3 wrapper are **not** covered headless (pluginval/CI owns those).
Block/rate bars B1–B4 are covered for the DSP path as described in
`docs/realtime-safety-rules.md`.
