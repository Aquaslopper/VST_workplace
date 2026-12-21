# Ridge Synth R-6 — Full Parameter & Function Reference

## 1. Top Bar — Preset & Utility Controls

| Control | Function |
|---|---|
| **BROWSER** | Opens the preset/patch library browser |
| **◄ ► Arrows** | Step to previous / next preset in the current bank |
| **Preset Name** ("Ridge Lead 01") | Displays the active patch name |
| **★ Star** | Marks the current patch as a favorite/bookmark |
| **SAVE / SAVE AS** | Stores the current patch (Save As = new name/copy) |
| **INIT** | Resets the synth to a default (initialized) patch |
| **UNDO / REDO** | Reverts / re-applies the last parameter change |
| **A/B + A, B buttons** | Dual patch slots for comparing two versions of a sound; A/B toggles which is active |

## 2. Oscillators (OSC 1–6) — One identical strip per oscillator (each with its own filter ladder section)

| Parameter | Function (DSP standard) |
|---|---|
| **Waveform** | Selects the raw oscillator waveform — Saw, Pulse, square, Triangle, Noise, broadband random, Sine |
| **Octave** | Coarse pitch shift in whole octaves (±) |
| **Semitone** | Pitch shift in half-steps (semitones) |
| **Fine** | Fine tuning in cents (1/100 of a semitone, displayed 0.00) |
| **Level** | Oscillator output gain — the channel's volume into the mixer/filter bus |
| **Pan** | Stereo balance of the oscillator (L–R) |

*Osc → Octave/Semitone/Fine together form the standard per-voice pitch stack: f = f₀ · 2^((oct + semi + fine/100)/12)*

## 3. Filters (OSCs FILTER 1–6) — Ladder topology

| Parameter | Function |
|---|---|
| **Filter Type / Slope dropdown** ("24 dB/oct // 12 dB/oct // ...etc") | Selects filter mode and roll-off steepness — here a 4-pole ladder lowpass (Moog-style), 24 dB/octave attenuation above cutoff |
| **Cutoff** | Cutoff frequency — the -3 dB point where the filter begins attenuating |
| **Resonance (Q)** | Emphasis/boost at the cutoff frequency; high values approach self-oscillation |
| **Drive** | Input gain into the filter's nonlinear (saturating) stage — adds harmonic distortion/warmth |
| **Key Trk (Keyboard Tracking)** | Amount the cutoff follows played key pitch (0% = fixed cutoff, 100% = cutoff tracks 1:1 with pitch, standard for "in-tune" filters) |

## 4. Mixer

| Control | Function |
|---|---|
| **OSC 1–6 Level knobs** | Per-oscillator fader — final gain of each voice source before summing |
| **S (Solo)** | Mutes all other mixer channels, isolating this one |
| **M (Mute)** | Silences this channel |
| **MASTER Level** | Master output gain — overall synth volume |
| **Output Meter** | Post-fader LED level meter — monitors output level / clipping |

## 5. Mod Matrix — Modulation routing

| Column/Control | Function |
|---|---|
| **Source** | The modulator: LFO, envelope, Mod Wheel, Aftertouch, velocity, etc. or OSC to sync|
| **Amount** | Modulation depth, bipolar (±) — scales the source's output; negative inverts phase |
| **Destination** | The target parameter being modulated (e.g., Filter Cutoff, Osc Level, Drive or OSC to sync with) |
| **✕** | Removes the routing slot |
| **＋** | Adds a new modulation row |

*Example routings visible: LFO 1 → Filter 1 Cutoff (+0.50); Env 1 → Osc 1 Level (+0.75); Mod Wheel → All Filter Cutoff (+0.50); Aftertouch → Osc 1–6 Drive (+0.30)*

## 6. Envelopes / LFOs / Macros

| Control | Function |
|---|---|
| **Env 1–4 tabs** | Four independent envelopes (Amp, Filter, Pitch, Aux) |
| **Mode dropdown (ADSR)** | Envelope type — ADSR (Attack–Decay–Sustain–Release) // wave, also typically AD, AHDSR etc. |
| **Envelope graph** | Visual display of the current envelope shape |
| **Attack** | Time from note-on to peak level |
| **Decay** | Time from peak down to the sustain level |
| **Sustain** | Held level (0–100%) while the key is held, after decay |
| **Release** | Time from note-off until the envelope reaches zero |
| **LFOs tab** | Low Frequency Oscillators — periodic modulators (rate, shape, delay, sync) routed via the Mod Matrix |
| **MACROS tab** | User-assignable macro knobs — one control mapped to multiple destinations simultaneously |

## 7. Global — Voice & performance settings

| Parameter | Function |
|---|---|
| **Polyphony (16)** | Maximum simultaneous voices (notes) the synth will play |
| **Voice Mode (Poly)** | Voice allocation — Poly (independent notes), Mono (legato, one note), Unison, etc. |
| **Pitch Bend (±12)** | Pitch bend wheel range in semitones (±12 = one octave) |
| **Transpose (0)** | Global pitch shift of all notes in semitones |
| **Glide (knob)** | Portamento time — seconds for pitch to slide between consecutive notes |
| **Glide Mode (Portamento)** | Glide behavior — Portamento (slides only when notes overlap) vs. always/legato modes |
| **Unison (1)** | Number of detuned voices stacked per note (1 = off) |
| **Detune** | Pitch spread between unison voices (in cents) — width of the chorus/thickening effect |
| **Spread** | Stereo width/pan distribution of the unison voices across the stereo field |

---

**Quick signal-flow summary (standard subtractive architecture):**

```
OSC 1–6 → [per-osc Level/Pan] → FILTERS (ladder) → MIXER (S/M, levels) → MASTER → Output
                ↑                                    ↑
        ENVELOPES / LFO / MOD MATRIX (via Mod Matrix destinations)
```
