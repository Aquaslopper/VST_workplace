# SKADI — control map (reference image → implementation)

Reference: `1797798145500-…webp` (AI render, 1600×1600). Every visible interactive
element is listed with its label, type, position/group, parameter ID, range and
default, and what it changes in the DSP. Unreadable or inconsistent labels are
marked **[inferred]**; assumptions are stated inline.

Verification legend (filled in after implementation):
- **[T]** headless ASan/UBSan suite `tools/headless-test/plugins/Skadi/tests.cpp`
  (parameter sweep, MIDI, fuzz, state round-trip) — run via `tools/headless-test/build.sh plugins/Skadi`.
- **[B]** full CMake configure/build of the `Skadi` VST3 target.
- **[V]** visual/interactive check of the custom editor against the reference image.

## Signal path implied by the image

```
MIDI → voice (polyphony / mono, portamento, velocity, atk)
     → OSC A + OSC B (wave mode, motion, sweeper, index×2, shift/octave/cent, per-osc ADSR + vol)
     → per-voice low-pass filter (cutoff = MOD C "filter", resonance fixed Q = 1.0;
        modulated by FILTER ENV amt/inv + keytrack + keytrack shift)
     → SHAPER (curve select, drive, mix, tone, env/kbd tracking, meter)
     → EFFECTS slot (chorus | delay | reverb + mix/time/feedback/pan/width)
     → REVERB module (always-on; size/decay/damp)
     → MASTER (drive, volume, soft clip, bypass, mute) → [-2.0, +2.0] safety clamp
Modulators: MOD A (LFO → pitch / index / shift), MOD C (LFO → motion / vol / MOD A rate;
its "filter" knob is the base filter cutoff).
```

## Left column — VOICE / brand

| Label | Type | Param ID | Range / default | Effect on audio | Verified |
|---|---|---|---|---|---|
| FROST PATCH plaque | preset display (click → preset menu, ◀ ▶ step, SAVE) | — | — | saves/loads full parameter state via `BasePluginEditor` preset bar | [B][V] |
| polyphony | knob | `polyphony` | 1…16 voices, def 8 | max simultaneous voices (voice stealing by age) | [T] |
| velocity | knob | `velocity` | 0…100 %, def 100 | velocity → amplitude depth: `gain = 1 − amt·(1 − vel)` | [T] |
| portamento | knob | `portamento` | 0…500 ms, def 0 | glide time (active in Mono mode) | [T] |
| voices | lever switch | `voices` | Poly / Mono, def Poly | Mono = single-voice legato with portamento | [T] |
| atk | knob | `atk` | 0…100 %, def 60 | **[inferred]** velocity → attack depth: higher velocity shortens the OSC amp attack up to 90 % | [T] |
| shift (upper) | knob | `gshift` | −24…+24 st, def 0 | global transpose of all voices | [T] |
| mod | knob | `gmod` | 0…100 %, def 100 | mod-wheel depth (scales wheel vibrato) | [T] |
| pitch wheel | interactive wheel (no host param) | — | ±2 semitones | UI wheel added to host pitch-bend; springs back on release | [V] |
| mod wheel | interactive wheel (no host param) | — | 0…100 % | UI mod wheel (CC1-like), summed with host CC1 | [V] |
| keytrack | knob | `keytrack` | 0…100 %, def 50 | filter key tracking: `cutoff × 2^((note−60+ktshift)·amt/12)` | [T] |
| shift (lower) | knob | `ktshift` | −12…+12 st, def 0 | offset added to the keytrack note | [T] |
| spread | knob | `spread` | 0…100 %, def 40 | stereo pan spread of voices across the stereo field | [T] |
| SKADI I plaque, medallion, snowflakes, pillars | decoration | — | — | drawn in `SkadiEditor::paint`; medallion is generated artwork embedded as binary data | [V] |

## MOD A (upper middle) — LFO 1

| Label | Type | Param ID | Range / default | Effect | Verified |
|---|---|---|---|---|---|
| wave display | oscilloscope-style display (animated) | `ma_wave` | — | draws the selected LFO shape + phase lamp | [V] |
| ▲▼ stepper | stepper | `ma_wave` | Sine / Triangle / Saw / Square, def Sine | same parameter as the display (duplicate control, kept in sync) | [V] |
| sync | lit switch + lamp | `ma_sync` | off | rate snaps to host-tempo divisions (1/16…32 bars, 8 steps) | [T] |
| env | lit switch + lamp | `ma_env` | off | LFO phase retriggers on note-on | [T] |
| lfo | lamp button | `ma_lfo` | on | gates all MOD A outputs | [T] |
| rate | knob | `ma_rate` | 0.02…20 Hz, def 5.0 (log) | LFO rate (division-quantised when sync on) | [T] |
| pitch | knob | `ma_pitch` | 0…100 %, def 0 | pitch depth → vibrato ±2 st (plus mod wheel) | [T] |
| index | knob | `ma_index` | 0…100 %, def 0 | master depth of index (phase-distortion) modulation | [T] |
| shift | knob | `ma_shift` | 0…100 %, def 0 | depth of ±12 st modulation onto each OSC shift knob | [T] |

## MOD C (middle) — LFO 2 / router

| Label | Type | Param ID | Range / default | Effect | Verified |
|---|---|---|---|---|---|
| wave display | display | `mc_wave` | Sine/Tri/Saw/Square, def Sine | draws MOD C shape | [V] |
| ▲▼ stepper | stepper | `mc_wave` | same param as display | select LFO shape | [V] |
| sync | lit switch | `mc_sync` | off | host-tempo sync | [T] |
| env | lit switch | `mc_env` | off | retrig on note-on | [T] |
| red LED (dot row) | lamp button | `mc_lfo` | on | gates MOD C outputs (the 4 bronze balls are decorative rivets) | [V] |
| rate | knob | `mc_rate` | 0.02…20 Hz, def 0.5 (log) | sweep/tremolo rate | [T] |
| motion | knob | `mc_motion` | 0…100 %, def 45 | depth added to each OSC sweep LFO (brightness/PW sweep) | [T] |
| vol | knob | `mc_vol` | 0…100 %, def 0 | tremolo depth on the voice mix | [T] |
| filter | knob | `mc_filter` | 20 Hz…20 kHz, def 1500 Hz (log) | **base filter cutoff** (the only cutoff control in the reference) | [T] |
| mod:A | knob | `mc_moda` | 0…100 %, def 0 | rate modulation of MOD A (±100 %) | [T] |

## OSC A / OSC B (identical controls; reference rows render inconsistently — **[inferred]** symmetric)

| Label | Type | Param ID (A / B) | Range / default | Effect | Verified |
|---|---|---|---|---|---|
| title ▲▼ stepper | stepper | `oa_wave` / `ob_wave` | Saw / Pulse / Wavetable, def Saw / Wavetable | wave mode (duplicate of the radio row, kept in sync) | [V] |
| saw · pulse · wavetable | LED radio row | `oa_wave` / `ob_wave` | same param | selects PolyBLEP saw, PolyBLEP pulse, or wavetable bank playback | [V] |
| WT bank stepper (right of wave stepper) | stepper | `oa_wt` / `ob_wt` | Saw / Square / Pulse / Triangle / Formant / Harmonic, def Saw | built-in wavetable set used in Wavetable mode (16 morph frames each; JUCE has no Wavetable class or loader, so banks are generated, not loaded) | [T][V] |
| motion | knob | `oa_motion` / `ob_motion` | 0…100 %, def 25 / 20 | sweep-LFO **rate** (0 = frozen, 100 % ≈ 8 Hz) | [T] |
| Sweeper: | horizontal slider | `oa_sweep` / `ob_sweep` | 0…100 %, def 50 | base sweep position: wavetable brightness frame / pulse width / saw↔tri morph | [T] |
| index (left) | knob | `oa_index` / `ob_index` | 0…100 %, def 15 | phase-distortion shape index (adds sidebands to the osc) | [T] |
| index (right) | knob | `oa_indexmod` / `ob_indexmod` | 0…100 %, def 100 | per-osc amount of the MOD A `index` modulation (**[inferred]** second "index" label) | [T] |
| shift | knob | `oa_shift` / `ob_shift` | −12…+12 st, def 0 | oscillator semitone trim (also target of MOD A `shift`) | [T] |
| octave | knob | `oa_octave` / `ob_octave` | −2…+2 st (integer), def 0 | oscillator octave | [T] |
| sent / cent | knob | `oa_fine` / `ob_fine` | −100…+100 cents, def 0 / +7 | fine detune. **[inferred]** OSC A label "sent" is the same control as OSC B "cent" (cents fine tune) | [T] |
| A D S R | vertical faders | `oa_atk/dec/sus/rel`, `ob_*` | A/D/R 0.1…5000 ms (log, def 5/250/300 and 8/300/350), S 0…100 % (def 75/70) | per-oscillator amplitude envelope | [T] |
| vol | vertical fader | `oa_vol` / `ob_vol` | 0…100 %, def 80 / 75 | oscillator level into the mix | [T] |
| "Sweeper:" tab over faders | decoration | — | — | gold tab drawn as in the reference (the reference shows a duplicate tab) | [V] |

## FILTER ENV (top right)

| Label | Type | Param ID | Range / default | Effect | Verified |
|---|---|---|---|---|---|
| A D S R | vertical faders | `fe_atk/dec/sus/rel` | A/D/R 0.1…5000 ms (def 15/350/400), S 0…100 % (def 40) | filter envelope (per voice) | [T] |
| inv | lit switch | `fe_inv` | off | inverts envelope polarity (closes instead of opens) | [T] |
| amt | knob | `fe_amt` | 0…100 %, def 55 | envelope → cutoff depth, ±5 octaves at 100 % | [T] |

## SHAPER (right)

| Label | Type | Param ID | Range / default | Effect | Verified |
|---|---|---|---|---|---|
| LED column (6 bars) | level meter (read-only) | — | — | shows shaper input level from a lock-free atomic | [V] |
| round lamp | indicator (read-only) | — | — | lit while the shaper mix is active | [V] |
| env | lit switch + lamp | `sh_env` | off | envelope follower → drive (amount = `sh_amt`) | [T] |
| kbd | lit switch + lamp | `sh_kbd` | off | keyboard tracking → drive (pitch of held notes) | [T] |
| small knob | knob | `sh_amt` | 0…100 %, def 50, label **[inferred]** "AMT" | env/kbd tracking depth | [T] |
| big knob (left) | knob | `sh_drive` | 0…100 %, def 35, label **[inferred]** "DRIVE" | waveshaper drive (gain 1×…10×) | [T] |
| big knob (right) + lamp | knob | `sh_mix` | 0…100 %, def 100, label **[inferred]** "MIX" | dry/wet of the shaper; lamp lights above 0 | [T] |
| sine / saturate / clip / wrap / noise | LED radio row | `sh_curve` | def Sine | curve: sine-fold, tanh, hard clip, wave wrap, noise blend | [T] |
| knob (unlabelled in ref) | knob | `sh_tone` | 0…100 %, def 50, label **[inferred]** "TONE" | post-curve tone (tilt: dark ↔ bright) | [T] |
| semi | knob | `semi` | −24…+24 st, def 0 | **[inferred]** master semitone (coarse) tune of all voices | [T] |

## EFFECTS (right)

| Label | Type | Param ID | Range / default | Effect | Verified |
|---|---|---|---|---|---|
| chorus · delay · reverb | LED radio row ("mode") | `fx_mode` | def Chorus | selects the effect slot algorithm | [T] |
| mix | LED drag-row (lamp brightness = value) | `fx_mix` | 0…100 %, def 40 | wet/dry of the selected effect | [T] |
| time | LED drag-row | `fx_time` | 1…2000 ms, def 300 | chorus delay time (5…30 ms remapped) / delay time / reverb time scale | [T] |
| feedback | LED drag-row | `fx_feedback` | 0…90 %, def 30 | chorus regeneration / delay feedback / reverb size scale | [T] |
| pan | LED drag-row | `fx_pan` | −100…+100, def 0 (L/C/R) | stereo placement of the wet signal | [T] |
| (scribbled label) | LED drag-row | `fx_width` | 0…200 %, def 100, **[inferred]** "width" | stereo width of the wet signal | [T] |

## MASTER (right)

| Label | Type | Param ID | Range / default | Effect | Verified |
|---|---|---|---|---|---|
| drive + lamp | toggle lamp | `m_drive` | on | enables the master drive stage | [T] |
| knob (right of drive) | knob | `m_driveamt` | 0…100 %, def 30, label **[inferred]** "DRIVE" | master drive saturation amount | [T] |
| volume + lamp | toggle lamp (**[inferred]** mute) + fader | `m_mute`, `m_volume` | mute off; volume −60…+6 dB, def 0 dB | lamp = mute (lit red when muted); fader = master output level | [T] |
| soft clip + lamp | toggle lamp | `m_softclip` | off | explicit soft-clip stage before the output clamp | [T] |
| bypass + lamp | toggle lamp | `m_bypass` | off | bypasses drive/soft-clip/volume (true bypass) | [T] |

## REVERB (bottom right) — always-on plate

| Label | Type | Param ID | Range / default | Effect | Verified |
|---|---|---|---|---|---|
| size | knob | `rv_size` | 0…100 %, def 55 | comb-delay scaling (room size) | [T] |
| decay | knob + lamp | `rv_decay` | 0.1…20 s, def 3.5 | reverb decay time (lamp lights above 0) | [T] |
| damp | knob | `rv_damp` | 0…100 %, def 40 | high-frequency damping in the feedback loops | [T] |

## Assumptions summary

1. Reference labels are AI-degraded in places: OSC A "sent" = cents; the second
   "index" per OSC = per-osc MOD A index depth; MOD C's unlabeled dot row =
   sync/env switches + lfo LED (mirroring MOD A); unlabelled SHAPER knobs get
   AMT/DRIVE/MIX, the unlabelled knob in the curve block gets TONE; the scribbled
   EFFECTS row-3 word is read as "width"; "semi" = master semitone tune.
2. `atk` sits under `velocity`, so it is read as velocity→attack depth.
3. `c_filter` ("filter" in MOD C) is the base filter cutoff — the reference has
   no other cutoff control. Resonance has no control in the reference and is
   fixed at Q = 1.0 (safe, non-self-oscillating).
4. The EFFECTS block and the REVERB block are two separate stages (both appear in
   the reference); the REVERB module is always in the chain.
5. Both oscillators get identical control sets (the reference renders OSC A and
   OSC B rows inconsistently).
6. MOD A/C are global LFOs; `env` retriggers them on any note-on.

## DSP modernisation notes (JUCE primitives & AGENTS §7 audit)

The engine uses native `juce::dsp` throughout — per-voice
`StateVariableTPTFilter` (fixed Butterworth Q = 0.7071, cutoff clamped to
`[20 Hz, 0.45·sr]`), `DelayLine` for chorus (Lagrange3rd taps), delay and the
Schroeder combs/allpasses, `juce::ADSR` ×3 per voice (parameters refreshed
per block, velocity→attack folded in), `juce::SmoothedValue` for master
drive/volume, `juce::dsp::WaveShaper` for the SHAPER curve, and an SVF
lowpass for the shaper tone tilt. Saw/pulse stay PolyBLEP; wavetable mode
plays one of six generated 16-frame banks (Saw/Square/Pulse/Triangle/
Formant/Harmonic, selected per oscillator by `oa_wt`/`ob_wt`, default Saw =
the original bank): `dsp::Oscillator`'s single fixed waveform cannot express
the morph / pulse-width / phase-distortion / wavetable-frame controls, and a
lookup table alone is not band-limiting. JUCE ships no `Wavetable` class, so
there is deliberately no user-file wavetable loading.

Limiter audit (AGENTS.md §7 — no hidden output limiting):

| Site | Kind | Verdict |
|---|---|---|
| SHAPER curves (`sh_curve`: Sine/Saturate/Clip/Wrap/Noise) | user-selected effect | explicit — keep |
| Master drive `tanh` (`m_drive`, `m_driveamt`) | user control, default on | explicit — keep |
| Master soft clip (`m_softclip`) | user control, default off | explicit — keep |
| Comb / chorus / delay feedback `tanh` | inside feedback loops | §7-required protection — keep |
| Final output clamp `[-2.0, +2.0]` | safety guard only | §7-mandatory — keep (not ±1.0) |
| All other `jlimit`/`clamp` | control ranges (cutoff, freq, pan, …) | not signal limiters |

State variables (filter inputs, delay taps, comb states, shaper output) are
magnitude-sanitised (`-100..100`, NaN/Inf-safe under `/fp:fast`), a non-finite
SVF state resets its filter instead of dying silently, and `reset()` clears
every delay line, filter and envelope. All pre-existing parameter IDs,
ranges, defaults and the flat `skadi` XML state format are unchanged, so
saved projects load exactly as before (the two new `oa_wt`/`ob_wt` IDs simply
default to the original Saw bank in older projects). `SkadiEditor`'s custom
layout is preserved, plus one bank stepper beside each wave stepper.
