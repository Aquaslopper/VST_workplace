# GhostHarp — design note & parameter record

**Tagline:** Turns any sound into a tuned ghost harp.

## Concept

Eight feedback-comb "strings" per channel, tuned to a chosen scale, are
excited by the incoming audio. A clap, kick, held pad or hum therefore
blooms into pitched, plucked ringing that decays like sympathetic harp
strings — always in key, whatever the source. No other plugin in this
workspace occupies this page: the catalogue has reverbs, delays, a gate
and synths, but no tuned resonator bank.

## Algorithm (per sample, per channel, per string)

Canonical feedback-loop order (`docs/DSP_RULES.md` §1), one string at a
time, internal state in `double` for both float and double hosts:

1. Read the string's `juce::dsp::DelayLine<double, Linear>` tap at its
   fractional delay (`sampleRate / frequency`, linear interpolation —
   weights sum to 1, never boosting, §5).
2. DC blocker on the circulating signal only: 1st-order high-pass,
   15 Hz (inside the mandated 10–20 Hz band, §3).
3. Band-limiting/damping one-pole low-pass inside the loop, coefficient
   from **Bright** (§3). Its output is also the string's output tap.
4. Feedback product `damped * gain`, bounded by a static soft-clipper
   with a 0.5 ceiling (`0.5 * tanh(product / 0.5)`), applied to the
   product before the write (§2). No AGC, no parameter warping: the
   feedback gain means what it says — it is derived from the **Decay**
   (T60) parameter by definition below.
5. Sum with the (sanitised) input sample and write back.

State writes go through bounded-state guards (`!(v >= -100 && v <= 100)`
resets to 0 — safe under `/fp:fast`, `AGENTS.md` §7). The wet sum is
normalised by `1/sqrt(8)` [DESIGN: eight strings; a single strongly
excited string then loses ≈9 dB, corrected by user with **Level**],
panned per string (constant-power, **Spread**), mixed linearly with the
dry signal, and finished with the mandatory ±2.0 output safety clamp.
There is no master-bus saturator.

Delay times are smoothed per sample with a 20 Hz one-pole (pitch-glide,
§5) so Root/Scale/Register changes glide instead of clicking; the ramp
advances once per sample, not once per channel. Audible parameters
(Decay, Bright, Spread, Mix, Level) ramp linearly per sample across the
block at whose start they were read (the StepGate pattern in this repo).

Feedback gain from Decay, per string (definitional): a loop pass happens
`f` times per second, so requiring −60 dB after `T60` seconds gives
`gain = exp(-6.907755279 / (f * T60))`, clamped to `[0, 0.999]`
[DESIGN clamp]. The in-loop damping low-pass shortens the true decay of
upper partials additionally — deliberately, like a real string.

Frequencies: `baseMidi = registerBase + root`, register bases Low/Mid/
High = MIDI 36/48/60 [DESIGN], note = equal temperament from A440
(definitional), clamped to `[30 Hz, sampleRate * 0.25]` [DESIGN safety
clamp]. Delay capacity is allocated in `prepareToPlay` for the lowest
possible fundamental (MIDI 36) at the current sample rate.

## Real-time-safety argument

- All allocation (one 16-channel `DelayLine`) happens in
  `prepareToPlay`; `processBlock` performs arithmetic only — no locks,
  I/O, allocations or system calls. `ScopedNoDenormals` first, bus
  enablement checked, output-only channels cleared (template pattern).
- Per-block hoisting: frequencies, delays, feedback gains and pan gains
  are computed once per block into stack arrays; the per-sample loop is
  arithmetic and state only.
- Hostile input (NaN/Inf/hot) is sanitised per sample before it can
  reach a delay line; output is clamped to ±2.0 regardless.

## Parameter record (`docs/parameter-rules.md` §7)

IDs are version 1 and frozen on release. No APVTS (repo rule); plain
`addParameter` groups, saved as normalised values under XML root
`ghostharp` (StepGate pattern).

| ID | Name / unit | Type | Range + step | Default | Mapping | DSP meaning / neutral point | Smoothing |
|---|---|---|---|---|---|---|---|
| `root` | Root | Choice | C, C#, D, D#, E, F, F#, G, G#, A, A#, B | C (index 0) [DESIGN] | discrete; index = semitone above C [DEF] | Adds 0–11 semitones to the register base | delay glide 20 Hz |
| `scale` | Scale | Choice | Major, Minor, Pentatonic Major, Pentatonic Minor, Chromatic | Pentatonic Major (index 2) [DESIGN: every string is consonant, safest surprise] | discrete; interval tables in DESIGN/code | 8 semitone intervals per scale (Major `0 2 4 5 7 9 11 12`, Minor `0 2 3 5 7 8 10 12`, PentMaj `0 2 4 7 9 12 14 16`, PentMin `0 3 5 7 10 12 15 17`, Chromatic `0 1 2 3 4 5 6 7`) [DESIGN] | delay glide 20 Hz |
| `register` | Register | Choice | Low, Mid, High | Mid (index 1) [DESIGN] | discrete | Base MIDI 36/48/60 [DESIGN] | delay glide 20 Hz |
| `decay` | Decay, ms→s | Float | 100–8000 ms, step 1 ms | 2000 ms [DESIGN] | power skew, centre 1500 ms (interior; knob centre = finest-resolution region for short decays) | T60 in `gain = exp(-6.907755279/(f·T60))`, clamped `[0, 0.999]` [DEF formula; DESIGN clamp] | linear ramp across block |
| `bright` | Bright, % | Float | 0–100 % | 70 % [DESIGN] | linear in %; coefficient `a = 0.02 + 0.98·(v/100)²` [DESIGN] | In-loop damping one-pole coefficient; 100 % ⇒ `a = 1` (no damping) | linear ramp across block |
| `spread` | Spread, % | Float | 0–200 % | 100 % [REPO §6 width anchor: 100 % = normal] | linear in % | String pan = clamp(`v/100 · (2i/7 − 1)`, −1…1), constant-power gains; 0 % = all strings centred [DEF anchors] | linear ramp across block |
| `mix` | Mix, % | Float | 0–100 % | 50 % [DESIGN] | linear sum `(1−m)·dry + m·wet` [DESIGN law] | Parallel-by-design effect, so the 50 % default is the documented exception to the 100 % insert default (REPO §6). 0 % is bit-exact dry by branch | linear ramp across block |
| `level` | Level, dB | Float | −24…+24 dB, step 0.01 dB | 0 dB = unity [DEF] | linear in dB (PassThrough precedent) | Wet-path gain only, `10^(dB/20)`, before the ±2.0 safety clamp | linear ramp across block |

Skew check (`decay`, centre 1500 ms): `convertFrom0to1` at
0 / 0.25 / 0.5 / 0.75 / 1 ≈ 100 / ~470 / 1500 / ~3400 / 8000 ms —
verified numerically in the headless suite, not eyeballed.

## Safety case (`docs/audio-safety.md`)

- Every feedback path contains the §2 soft-clipper (ceiling 0.5) and the
  §3 DC blocker + damping filter; feedback gain < 1 by construction.
- Worst-case sustained output is bounded by construction (loop ceiling
  0.5 + clamped input ±4) and finally by the ±2.0 clamp.
- Default state (Mix 50 %, Level 0 dB) cannot produce a level jump on
  load: wet is normalised and the dry path is never attenuated by more
  than the mix law states.

## Test plan (`tools/headless-test/plugins/GhostHarp/tests.cpp`)

Smoke (float + double), parameter records (ranges/defaults/skew centre),
mix-0 exactness, tuned-ring behaviour (energy persists after the input
stops and decays; a burst at the root rings louder than the same burst
detuned a semitone above the top string is *not* claimed — instead:
burst at root vs burst far below the bank), block-partition invariance
at constant parameters (512 vs 37 samples, nulls below −80 dB), rate
invariance smoke (44.1–192 kHz, physical decay), reset-equals-fresh,
state round-trip, ±2.0 headroom guard, hostile input (NaN/Inf/hot/
denormal/zero-length), parameter sweep + fuzz + lifecycle churn in the
XenoKoi/StepGate style.

## Build

Template workflow (`README.md`): copied from `plugins/PassThrough/`,
target `GhostHarp`, `PLUGIN_CODE GhHp` (unique; checked against every
code in the repo), `PRODUCT_NAME "GhostHarp"`, `PluginUI` linked,
`BasePluginEditor` with Tune/Ring/Output groups,
`JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0`, double precision on.
