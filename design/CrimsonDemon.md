# Crimson Demon — a KonoSuba-themed polyphonic instrument

Design note for `plugins/CrimsonDemon`. Written before any `.cpp`, per
`docs/agent-workflow.md` §5. Sources used for the theme: the *KonoSuba*
anime/light-novel character design (party colour coding — Aqua blue, Megumin
red, Darkness gold/yellow, Kazuma green; Megumin's Explosion magic; Aqua's
water-goddess Blessing; Darkness's guard/armour) and the world setting
(Belzerg / Axel / the Crimson Demon village). All artwork is original vector
drawing in code; no copyrighted images are embedded.

## 1. Concept

An 8-voice virtual-analog instrument whose four control columns are the party:

| Column | Character | Colour | Role in the synth |
|---|---|---|---|
| Megumin | Archwizard | crimson `#E44C35` | two band-limited oscillators + the **Detonate** shaper (Explosion magic) |
| Darkness | Crusader | gold `#F2C14E` | 2-pole resonant low-pass **Guard** filter (cutoff, resonance, key track, env amount) |
| Aqua | Water goddess | aqua `#4EA8E0` | stereo **Blessing** chorus (rate, depth, mix) |
| Kazuma | Adventurer | green `#63B34C` | **Luck** envelope, glide and master volume |

The UI keeps the shared `HardwareLookAndFeel` chassis (brushed panel, fluted
knobs, amber scope) and adds a night-sky Belzerg wash, four vector emblems
(water molecule, explosion starburst, shield, leaf), eight party voice lamps
and a live oscilloscope. Knob caps are colour-coded per character with the
existing shared knob styles (`SilverRed`, `PointerIvory`, `PointerBlue`,
`FlutedSilver`).

## 2. Signal flow

```
MIDI note/CC/pitch-bend
  → voice (osc 1 + osc 2 + noise, band-limited polyBLEP/polyBlamp/sine)
  → per-voice level + constant-power pan
  → 2-pole StateVariableTPTFilter low-pass
       cutoff = base × keyTrack(note) × 2^(ampEnv · envAmt · 4)
  → amp ADSR × velocity
  → stereo sum
  → Detonate shaper (bounded, gain-normalised at small signal)
  → Blessing chorus (2 modulated DelayLines, no feedback)
  → master volume
  → per-sample hard clamp [-2.0, +2.0]
```

No feedback path exists anywhere in the plugin: the chorus is a feed-forward
modulated delay and the filter is a passive TPT topology. Therefore no
in-loop soft-clipper/DC-blocker is required by `docs/DSP_RULES.md`; the
bounded-output argument is in §5.

## 3. Parameters (record, `docs/parameter-rules.md` §7)

All IDs are `ParameterID(id, 1)`; the XML root tag is `crimsondemon`. Every
value is a `[DESIGN]` decision recorded here; units/labels follow `AGENTS.md`
§6 and the parameter standard.

| ID | Name | Type | Range / step | Default | Mapping | DSP meaning | Smoothing |
|---|---|---|---|---|---|---|---|
| `osc1_wave` | Wave | Choice | Saw, Square, Triangle, Sine, Noise | Saw | discrete | osc 1 waveform; 10 ms crossfade on change | discrete (crossfade) |
| `osc1_semi` | Semi | Float | −12…+12 st, step 1 | 0 st | linear in st | osc 1 semitone offset | 20 ms exp |
| `osc1_level` | Level | Float | 0…100 % | 65 % | linear | osc 1 mix level | 20 ms exp |
| `osc2_wave` | Wave | Choice | Saw, Square, Triangle, Sine, Noise | Saw | discrete | osc 2 waveform; 10 ms crossfade | discrete (crossfade) |
| `osc2_semi` | Semi | Float | −12…+12 st, step 1 | 0 st | linear in st | osc 2 semitone offset | 20 ms exp |
| `osc2_fine` | Fine | Float | −100…+100 ct, step 1 | 0 ct | linear in ct | osc 2 fine detune (chorus width) | 20 ms exp |
| `osc2_level` | Level | Float | 0…100 % | 55 % | linear | osc 2 mix level | 20 ms exp |
| `detonate` | Detonate | Float | 0…100 % | 15 % | linear | Explosion shaper amount; 0 % is exactly the dry signal | 20 ms exp |
| `flt_cutoff` | Cutoff | Float | 40…18000 Hz | 1200 Hz | power skew, knob centre 1200 Hz (see below) | filter cutoff before key/env modulation; clamped to ≤ 0.44·SR | 20 ms exp |
| `flt_reso` | Reso | Float | 0.71…3.0 Q | 0.71 Q | linear in Q | TPT filter Q; 0.71 = Butterworth flat point, 3.0 is below self-oscillation | 20 ms exp |
| `flt_keytrk` | Key Trk | Float | 0…100 % | 35 % | linear | cutoff tracks note pitch: (f/261.63)^amt | 20 ms exp |
| `flt_env` | Env Amt | Float | −100…+100 % | +25 % | linear, exact 0 by branch | amp envelope → cutoff, ±4 octaves at ±100 % | 20 ms exp |
| `cho_rate` | Rate | Float | 0.05…8.0 Hz | 0.8 Hz | power skew, knob centre 0.8 Hz | Blessing chorus LFO rate | 20 ms exp |
| `cho_depth` | Depth | Float | 0…100 % | 25 % | linear | chorus delay modulation depth (0…12 ms) | 20 ms exp |
| `cho_mix` | Mix | Float | 0…100 % | 30 % | linear, exact ends by construction | dry + mix·(delayed − dry); weights sum ≤ 1 | 20 ms exp |
| `env_att` | Attack | Float | 1…2000 ms | 8 ms | power skew, knob centre 8 ms | amp attack | 20 ms exp |
| `env_dec` | Decay | Float | 5…3000 ms | 160 ms | power skew, knob centre 160 ms | amp decay to sustain | 20 ms exp |
| `env_sus` | Sustain | Float | 0…100 % | 70 % | linear | amp sustain level | 20 ms exp |
| `env_rel` | Release | Float | 10…4000 ms | 90 ms | power skew, knob centre 90 ms | amp release: dB-linear ramp, −54 dB per knob time, freed at −60 dB (see §4) | 20 ms exp |
| `glide` | Glide | Float | 0…400 ms | 0 ms | power skew, knob centre 45 ms | portamento time between notes | 20 ms exp |
| `volume` | Volume | Float | −24…+6 dB, step 0.1 | 0 dB | linear in dB | master output gain | 20 ms exp |

`Detonate` 0 % is exactly the dry signal because the shaper blend weight is
zero; `Key Trk` 0 % and `Env Amt` 0 % are exact by a zero multiplier; `Mix`
ends are exact because `out = dry + mix·(wet − dry)` with `mix ∈ [0,1]`.

Skew centres are set exactly with `setSkewForCentre` rather than
hand-computed constants (a "0.35" power skew on 1…2000 ms centres the knob
at ≈277 ms, not 8 ms — hand arithmetic got this wrong once already). The
headless suite (§1b, `docs/parameter-rules.md` §9) asserts each centre to
±1 % and that it is strictly interior: `flt_cutoff` 1200 Hz (40…18000 Hz,
near the default, fine resolution in the musical mid-band), `env_att` 8 ms
(1…2000 ms), `env_dec` 160 ms (5…3000 ms), `env_rel` 90 ms (10…4000 ms),
`cho_rate` 0.8 Hz (0.05…8 Hz), `glide` 45 ms (0…400 ms). These are
power-law skews, **not** logarithmic tapers (`docs/parameter-rules.md` §3.1).

Stereo placement: the first four sounding voices are parked at pan
`−0.6, −0.2, +0.2, +0.6` (the four party members) and the fifth onwards use
the 12-tone chromatic pan law `(note − 60)/36` clamped to ±0.75. The pan is
equal-power (`angle = (pan+1)·π/4`), so `panL + panR = 1` and the pan cannot
change the voice's total energy.

Chorus: the modulated delay is biased to half the modulation depth so the
delayed copy is never the dry signal (which would smear the direct sound).
The Design's 0…12 ms modulation span is preserved; only its centre moves, and
`cho_depth = 100 %` still reserves the full 50 ms delay line allocated in
`prepareToPlay`.

## 4. Real-time safety

- `processBlock` does no allocation, locking, I/O or exceptions. Voices,
  filters, delay lines, scope ring and all state are preallocated in
  `prepareToPlay`/the constructor.
- Parameters are read once per block from cached `AudioParameter` pointers
  (`get()`), then smoothed per sample with a sample-rate-aware exponential
  smoother (`τ = 20 ms`, `coef = 1 − exp(−1/(τ·SR))`). Smoother state is
  `double`; oscillator phases and envelopes are `double`.
- Waveform Choice changes are crossfaded over 10 ms per voice (absolute
  per-sample fade), so no waveform switch click.
- Envelope, chorus LFO and glide advance per sample from persistent state, so
  host block size does not restart control-rate phase (bar B1).
- `ScopedNoDenormals` guards every block; output bus enablement and channel
  count are checked; zero-length and oversized blocks are handled; all history
  is zero-initialised on construction/`prepareToPlay`.
- Supported layouts: main input disabled, main output mono **or** stereo
  (`isBusesLayoutSupported` rejects everything else). Block size is arbitrary
  (1…4096 tested); no minimum. Buffer capacity follows the host.
- `prepareToPlay` reallocates only the two chorus `DelayLine`s (50 ms at the
  new rate) and re-arms the SVFs; voices are always the 8 preallocated slots.
- Release uses `getTailLengthSeconds() = 6.0` (max release 4 s + chorus tail).
- Release is a linear ramp in the dB domain, seeded at the envelope level on
  note-off and falling at −54 dB per knob-reported release time; the voice is
  freed at −60 dB, i.e. after ≈1.11× the knob time. A dB-linear ramp was
  chosen over an exponential gain decay (`docs/DSP_RULES.md` §8) because it
  decays at a constant perceived rate and reaches −54 dB at the reported
  time for every knob setting, whereas an exponential spends most of a short
  release below audibility and ends early relative to the knob. The rate
  derives from the already-smoothed release knob, so turning the knob
  mid-release glides the decay rate instead of jumping (no separate
  gate smoother). Measured in the suite: −51…−74 dB at knob time across
  10 ms…4 s settings, silence 2 s later. The reported tail length (6 s vs
  4 s max release) stays deliberately generous so hosts do not truncate
  the decay.

## 5. Safety case (summary, `docs/audio-safety.md` §2)

1. **Gain map (per voice, before panning).** Osc levels ≤ 1 each → pre-filter
   sum ≤ 2. The fixed per-voice headroom `1/8` (`kVoiceHeadroom`) is applied
   *before* the filter, so each voice drives the SVF with ≤ 0.25 and the
   filter state stays ≤ Q × 0.25 = 0.75 — inside the `docs/DSP_RULES.md` §4
   bound of 2.0 on per-filter-state magnitude (the filter is linear, so the
   headroom placement is sonically identical to post-filter, but the state
   bound is what §4 audits). Amp env ≤ 1 × velocity ≤ 1. Pan is equal-power
   (`panL + panR = 1` by construction), so one voice contributes at most its
   own level to either channel. Detonate shaper is odd and bounded by
   `C = 1.4` (asymptote), with unity small-signal gain. Chorus
   `out = dry + mix·(delayed − dry)` has weights `1−mix` and `mix`, so
   `wA + wB ≤ 1` and it cannot amplify beyond the larger of its two terms.
   Volume ≤ +6 dB (×2). A final per-sample clamp at ±2.0 is the backstop
   (`docs/audio-safety.md` §1.6), not the level plan.
   The `1/8` per-voice headroom is a **documented fixed gain** (not a hidden
   AGC): a constant in the source that never adapts to the signal. Measured
   worst cases are listed in item 5.
2. **Loop energy.** No feedback path. The only recursive state is the SVF
   (bounded TPT topology, Q ≤ 3.0, cutoff clamped to ≤ 0.44·SR) and the chorus
   delay (feed-forward, no feedback). No loop can accumulate energy.
3. **Assumptions.** Instrument, excitation-bound: output decays to silence
   after note-off. Input bounds: the synth ignores the audio input bus; MIDI
   is the only driver. Supported layouts: output mono/stereo, input disabled;
   8 kHz–192 kHz tested; float and double `processBlock`. Downstream monitor/PA gain
   and transducers are outside the plugin's control and are not guaranteed.
4. **Worst cases.** Defaults; all-parameter min/max; max resonance + max
   cutoff + max detonate + max volume; rapid automation; corrupt/old state
   (all values clamped to `[0,1]` at load); silence after excitation;
   8 kHz and 192 kHz; mono/stereo; zero-length and 1024-sample blocks.
5. **Measurements** (headless suite at 44.1 kHz unless stated; extreme
   chords are 8-note velocity-127 over a 400-block window): default 5-note
   chord RMS 0.0728 / peak 0.2457 / DC −0.00003 / L−R 0.0373; release tail
   RMS 0.02277 → 0.000046 (−54 dB); release level at knob time −51…−74 dB
   across 10 ms…4 s settings and silence 2 s later; single note at velocity
   100 peak 0.095; max resonance (Q 3.0) 8-note peak 0.82; max chorus-mix
   peak 0.46; max detonate peak 0.44; all-max renders finite with peak ≤ 2.0;
   DC < 1e-3 in 5 s all-max renders at 8/44.1/192 kHz (worst 0.00079);
   finite everywhere including all-parameter min/max, mono/stereo and
   float/double; no non-finite leakage with NaN/Inf input; state round-trip
   exact; block-size partition invariance is bit-exact (worst sample
   difference 0.0 for blocks 1…2048 against the 512 reference).

## 6. Test plan

`tools/headless-test/plugins/CrimsonDemon/tests.cpp` (ASan+UBSan, host-style,
drives the real `PluginProcessor`): metadata/MIDI flags; default chord health
and release decay; every parameter at 0/1; all-max/all-min; MIDI stress
(voice stealing, sustain, pitch bend, all-notes-off); 44.1/48/96/192 kHz,
mono/stereo, float/double, block churn; hostile input; state round-trip;
long-run extremes; peak/DC/safety-clamp checks; all 8 party-voice lamps and
scope ring indices exercised through `getActiveVoiceMask`/`getScopeHead`/
`getScopeSample`. Section 1b transcribes the parameter record in §3
(defaults, endpoints, skew centres, display-text round-trip) and fails on
any drift from the code (`docs/parameter-rules.md` §9). Section 7 asserts
the B1 bar (`docs/realtime-safety-rules.md`): renders at block sizes
1…2048 null bit-exactly against a 512-sample reference. `main()` pins
FTZ/DAZ via `juce::ScopedNoDenormals` so results do not flip between CPUs.
The GUI path is not covered by this harness (pluginval in CI owns it).
