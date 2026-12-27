# Klangkasten — design note

A tuned sympathetic-string resonator bank as an insert effect: any audio fed
into it makes a set of eight tuned strings ring at a chosen chord, like
singing into a piano with the damper pedal down. Drums turn into tuned
percussion, a vocal gains a glassy chord halo, a pad blooms into a string
cluster. Nothing in `plugins/` or `archive/` does tuned resonance — the
existing verbs/delays diffract the signal; this one *tunes* it.

German *Klangkasten* = soundbox/resonance body: the box that sympathetic
strings live in. Product name `Klangkasten`, plugin code `KlKa` (unused
elsewhere in this repo, checked against every `PLUGIN_CODE` in
`archive/` + `plugins/`).

## Research (online sources consulted)

- Tuned comb-filter banks for sympathetic resonance are a proven family:
  Harpverb is described as "a bank of 61 tuneable resonating comb filters"
  simulating "sympathetic string resonances"
  ([plugins4free](https://plugins4free.com/plugin/3248)); Sympathizer is
  "based on a tunable comb filter bank" of freely tunable string
  resonators and "can be used for creating tuned reverbs or drone pad
  sounds" ([KVR Audio](https://www.kvraudio.com/product/sympathizer_by_soundbytes)).
  Klangkasten is a deliberately smaller, fixed-chord version of that idea
  (8 strings, one chord at a time) so it stays a one-screen effect.
- Karplus–Strong / Smith & Jaffe: a string is a feedback delay loop whose
  `filter gain must be less than 1 at all frequencies` for stability, and
  the fundamental is set by the total loop phase delay `D = Fs/F0`;
  fractional delay and loop-filter phase must be compensated or the string
  tunes sharp/flat. Linear interpolation is the elementary fractional
  delay, and the 2-point averaging / one-pole loop filters contribute a
  frequency-dependent phase delay that tuning corrections account for
  ([Synthedit Karplus-Strong reference](https://synthedit-help.co.uk/karplus-strong-synthesis/))
  — implemented here as an explicit phase-delay compensation of the
  in-loop DC blocker and damping lowpass, measured in prototype (see
  "Prototype evidence").
- Parameter groups: `juce::AudioProcessorParameterGroup` + `addParameterGroup`
  is the JUCE mechanism the shared `BasePluginEditor` renders as hardware
  columns ([JUCE docs](https://docs.juce.com/master/classAudioProcessorParameterGroup.html)).
  No APVTS for new code (`AGENTS.md` caution block); parameters are plain
  `AudioParameterFloat/Choice/Bool` added to groups, exactly like
  `archive/StepGate` and `archive/XenoKoi`.

## Algorithm (per sample, double state, float/double paths share it)

Signal flow per channel `c`, string `k` (8 strings × 2 channels = 16 combs):

1. Sanitise input sample (bitwise finite check, clamp ±2.0 — `/fp:fast`
   safe, never `std::isnan`).
2. Exciter highpass (one-pole, `HP` parameter) → × Input gain (dB) × Hold
   gain (1, or 0 while Hold is on) = excitation for this channel.
3. Per string each sample (shared across channels): current frequency
   `f_k = Pitch × 2^(Tune/1200) × chordRatio_k × detune_k`, octave-folded
   while `f_k > min(12000 Hz, 0.2·Fs)`; loop gain
   `g_k = exp(−ln(1000)/(f_k·Ring))` clamped to ≤ 0.995; injection gain
   `(1 − g_k) × 4`; delay length `Fs/f_k` corrected by the phase delay of
   the two in-loop filters at `f_k` (DC blocker + damping lowpass), so the
   comb peaks at `f_k` (see prototype evidence); equal-power pan gains
   from the fixed pan table × Width.
4. Per comb, canonical loop order (`docs/DSP_RULES.md` §1):
   read ring buffer (linear interpolation, weights sum to 1) → DC blocker
   (one-pole HP, 15 Hz) → damping one-pole lowpass (`Damp` Hz) →
   soft-clip the feedback product: `0.45·tanh(delayed·g_k/0.45)` → sum
   with injection `excitation × (1−g_k) × 4` → clamp ±2.0 → write back.
   Comb output tap: `0.5·tanh(damped/0.5)` (per-comb ceiling 0.5).
5. Wet = Σ comb outputs × pan gains ÷ 4 (documented normalization).
   Output = linear mix of dry and wet by `Mix` (exact at 0 % and 100 % by
   branch) × `Level` gain, final safety clamp ±2.0.

`Hold` mutes the excitation only; the strings keep ringing and decay
naturally. It never sustains forever (no frozen loop) — dropping the
damper metaphor: hold is "stop feeding the box", not "freeze the audio".

## Safety case (docs/audio-safety.md §2)

1. **Gain map (every gain > 1, no hidden makeup).**
   - `Input` −24…+12 dB: gain into the strings only, never the dry path.
   - Injection `(1−g_k)×4`: small-signal steady-state resonant gain per
     comb is 4.0 before the 0.45/0.5 soft ceilings and the ÷4 wet
     normalization (net ≤ 1 per comb at resonance, before ceilings).
   - Wet divisor 4.0: theoretical wet peak ≤ (16 combs × 0.5 ceiling ×
     pan ≤ 1)/4 = 2.0 before Mix/Level; the final ±2.0 clamp is the last
     resort, not the level plan.
   - `Level` −24…+24 dB: overall output gain at the user's hand, applied
     after the mix. No AGC, no hidden limiter; saturation exists only
     inside the loops and at the per-comb output taps, both documented here.
2. **Loop energy.** Effective loop gain = `g_k` × |DC blocker| ×
   |damping LP| × |linear interpolation| × soft-clip slope. Each factor
   ≤ 1 (soft-clip slope `sech²(·) ≤ 1`; interpolation weights sum to 1;
   one-poles ≤ 1) and `g_k ≤ 0.995`, so loop gain < 1 at every frequency,
   setting, sample rate and filter state. The loop product is bounded
   before write-back by the 0.45-ceiling soft-clipper (`DSP_RULES` §2);
   every filter/delay state write is clamped to ±2.0 (§4).
3. **Assumptions.** Hostile finite/non-finite input is sanitised per
   sample; sample rates 8 kHz–192 kHz tested (code guards 1–1000 kHz,
   falling back to 44.1 kHz); mono/stereo main bus; any block size
   including 0. Downstream monitor gain is outside the plugin's control;
   the guaranteed bound is the ±2.0 output clamp plus the decay/DC gates
   below.
4. **Worst cases.** Defaults; every parameter at min/max; all-max
   (Mix 100 %, Level +24 dB, Input +12 dB, Ring 12 s); DC step; silence
   after excitation; NaN/Inf/×1000 hostile input; state round-trip;
   sample-rate/block/layout churn (headless fuzz).
5. **Measurements (thresholds fixed here, before the run).** Peak ≤ 2.0
   always; no non-finite output; wet-only DC mean < 1e-3 after a DC step;
   after excitation stops, wet peak in the final 0.25 s of a
   Ring+1.75 s silence render < 2e-3 (design is −60 dB at Ring=2.5 s for
   the fundamental by construction); exact silence from fresh state with
   no input at Mix 100 %; Mix 0 % + Level 0 dB nulls against the input
   exactly; block-size partition null < −80 dBFS at constant parameters.
   Residual risk: extreme Level/Mix/Input combinations can still be made
   loud by the user — that is honest, documented user gain, bounded by
   the final clamp; no setting sustains autonomously.

## Prototype evidence (pre-implementation, Python, 44.1 kHz)

- Without phase compensation the string-0 resonance peaks ≈112 Hz for a
  109.6 Hz string; with compensation it peaks at the swept 110 Hz grid
  point (nominal 109.6 Hz) — compensation is load-bearing, not cosmetic.
- Injection factor 4 with wet divisor 4 (mono prototype, exciter HP
  80 Hz, 0.5-amplitude inputs): sine at a string frequency wet peak
  ≈0.11, broadband noise wet peak ≈0.08, impulse wet peak ≈0.004 —
  audible return level, well inside bounds; step-sine tail decays to
  <0.00005 within the render after input stops.

## Parameter record (docs/parameter-rules.md §7)

All IDs version hint 1, frozen at first release. XML root tag
`klangkasten` stores normalised values per parameter ID.

| ID | Name / unit | Type | Range + step | Default | Mapping | DSP meaning | Smoothing |
|---|---|---|---|---|---|---|---|
| `pitch` | Pitch, Hz | Float | 40–1000 Hz, cont. | 110 Hz [DESIGN] | power skew, centre 180 Hz (fine low register) | chord root; folded ≤ min(12 kHz, 0.2·Fs) | `SmoothedValue<double>` 30 ms |
| `tune` | Tune, cents | Float | −100…+100, 1 | 0 [DEF neutral] | linear | ×2^(cents/1200) on root; 0 exact | 30 ms |
| `chord` | Chord | Choice | Octaves, Fifths, Major, Minor, Harmonics, Cluster | Major [DESIGN, tonal default] | discrete, order = saved state | 8 semitone/harmonic ratios, log-domain glide 50 ms | discrete (ratio one-pole) |
| `ring` | Ring, s | Float | 0.05–12 s, cont. | 2.5 s [DESIGN] | power skew, centre 1.2 s | per-string g = e^(−ln1000/(f·Ring)), clamp ≤0.995 [DESIGN safety clamp] | 50 ms |
| `damp` | Damp, Hz | Float | 200–16000 Hz, cont. | 8000 Hz [DESIGN] | power skew, centre 2500 Hz | in-loop damping LP cutoff; phase-compensated | 30 ms |
| `input` | Input, dB | Float | −24…+12 dB, 0.1 | +6 dB [DESIGN] | linear in dB | exciter gain into strings only (documented gain) | 20 ms |
| `hp` | HP, Hz | Float | 20–2000 Hz, cont. | 80 Hz [DESIGN] | power skew, centre 160 Hz | exciter highpass (outside loop) | 30 ms |
| `hold` | Hold | Bool | on/off | off [DESIGN] | discrete | excitation gain 1→0 smoothed; strings decay naturally | 25 ms gain ramp |
| `width` | Width, % | Float | 0–200 %, 1 | 100 % [REPO §6 anchor] | linear | scales fixed pan table, equal-power law, clamped ±1 | 30 ms |
| `mix` | Mix, % | Float | 0–100 %, 0.1 | 50 % [DESIGN — parallel by design, hence not the 100 % insert default] | linear | dry/wet linear crossfade, exact ends by branch | 20 ms |
| `level` | Level, dB | Float | −24…+24 dB, 0.1 | 0 dB [DEF unity] | linear in dB | overall output gain after mix (documented) | 20 ms |

Editor groups (shared `BasePluginEditor` columns): Tuning (Pitch, Tune,
Chord), Strings (Ring, Damp), Excite (Input, HP, Hold), Output (Width,
Mix, Level) — four columns so the shared editor is 520 px wide and its
preset bar fits beside the spaced product title.

Fixed design tables [DESIGN]: pan positions
[−0.8, −0.3, 0.35, 0.85, −0.55, 0, 0.6, −0.15]; per-string detune cents
[−6, −2, 3, 7, −4, 0, 5, −3]; chord semitone sets — Octaves
[0,12,12,24,24,36,36,48], Fifths [0,7,12,19,24,31,36,43], Major
[0,4,7,12,16,19,24,28], Minor [0,3,7,12,15,19,24,27], Cluster
[0,1,2,3,4,5,6,7], Harmonics ratios [1,2,3,4,5,6,7,8] exact.
Constants: DC blocker 15 Hz (`DSP_RULES` §3 range 10–20 Hz); feedback
soft-clip ceiling 0.45 (`DSP_RULES` §2 range 0.35–0.5); state clamp ±2.0
(`DSP_RULES` §4 / AGENTS §7); injection factor 4 and wet divisor 4
[DESIGN, prototype-tuned above]; loop-gain clamp 0.995 [DESIGN].

## Real-time safety argument

No allocation/locks/I-O in `processBlock`: ring buffers (16 × capacity
`ceil(Fs/25)+8` doubles) are allocated and cleared in `prepareToPlay`
only; per-sample work is fixed-count arithmetic over 8 strings with
stack-local arrays; parameters are read once per block via cached
pointers and advanced through `SmoothedValue<double>` once per sample
(partition-invariant, `realtime-safety-rules` B1); no APVTS, no
ValueTree on the audio thread; `ScopedNoDenormals` per block; buses
checked before buffer access; zero-length blocks return after the bus
check; tail length 14 s > max ring 12 s.

## Test plan

`tools/headless-test/plugins/Klangkasten/tests.cpp` (non-APVTS harness
path, `./tools/headless-test/build.sh plugins/Klangkasten`): smoke
float+double, exact Mix-0 null, wet decay gate, DC gate, silence
invariant, per-parameter endpoint sweep + all-min/all-max boundedness,
hostile-input recovery, block-partition null, state round-trip,
zero/oversized blocks, parameter fuzz with rate/layout churn. CMake
configure/build on Windows + pluginval strictness 10 run in CI
(`.github/workflows/build.yml`); locally the headless ASan/UBSan harness
is the gate (no CMake/X11 in the authoring sandbox).
