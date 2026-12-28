# Welle — design note (instrument plugin)

Status: design gate per `docs/agent-workflow.md` §5, written before the DSP
`.cpp` and revised with the implementation. Research phase read: `AGENTS.md`,
`docs/DSP_RULES.md`, `docs/audio-safety.md`, `docs/realtime-safety-rules.md`,
`docs/juce-dsp-catalog.md`, `docs/parameter-rules.md`,
`docs/juce-ui-catalog.md`, `docs/synth-and-osc-blueprint.md`,
`docs/architecture-layers.md`, `docs/agent-roles.md`, and the archive
instruments `J8X`, `Keks`, `R6Synth`, `XenoKoi`, which set the bar this
instrument is built against.

## What it is

**Welle** is an 8-voice subtractive polysynth in the J8X/Keks class:

- Two oscillators (sine/triangle/saw/pulse/square/noise) with pitch stack,
  hard sync (OSC 2 resets on OSC 1 wrap), cross-modulation FM, pulse-width
  modulation from LFO, mod wheel, pressure and filter envelope, a fixed
  sine sub oscillator, white noise, and a 1–3 voice unison stack.
- Resonant lowpass with 12/24 dB/oct slope, drive saturator, key tracking,
  filter envelope; dual ADSR; one LFO plus independently routed mod wheel
  and channel/poly pressure; glide, pitch bend (smoothed), velocity
  sensitivity, master tune/transpose.
- Sample-accurate arpeggiator (up/down/up-down/random, 1–4 octaves).
- Stereo chorus with damped feedback and an eight-comb-per-channel
  reverb (Freeverb topology, series allpass diffusion) behind a mid/side
  stereo width control.
- Twelve factory presets; bespoke editor on `BasePluginEditor` custom
  panel for parameter plumbing only, with every visible surface drawn by
  Welle's own standalone look-and-feel (tidal panel/rails, tide-dial
  knobs, program bank, mini keyboard, oscilloscope glass, ADSR traces,
  voice lamps and output peak meters).

The whole voice core (oscillators → drive → filter → VCA) runs at **2× the
host sample rate** and is decimated back with a 63-tap Kaiser-windowed FIR
half-band lowpass (Keks architecture pattern), so waveform discontinuities
and filter behaviour are computed away from the host Nyquist and then
band-limited.

## Architecture (following J8X/Keks, the newest archive synths)

- **No APVTS** (AGENTS.md §4/§5 caution). Parameters are
  `AudioParameterFloat/Choice` created in `AudioProcessorParameterGroup`s,
  kept in enum-indexed pointer arrays, read atomically once per block
  (J8X pattern). This also selects the §5 harness route: the
  `tools/headless-test` host harness (XenoKoi template), no standalone
  JUCE-free suite, no harness modifications.
- DSP lives in `plugins/Welle/source/PluginProcessor.{h,cpp}` (J8X
  precedent); the editor is `WelleEditor.{h,cpp}` on
  `BasePluginEditor(CustomPanel{})`, drawing its faceplate through the
  standalone `WelleLookAndFeel.{h,cpp}` — a purpose-built "tidal
  laboratory" design (lagoon ink, bone legends, cyan wave accent, coral
  active markers, tide-dial rotary controls, tidal side rails, glass
  scope/ADSR wells). It shares no drawing code with
  `HardwareLookAndFeel` or `PianoLookAndFeel`; the shared base editor
  remains only for parameter binding, context menus and the preset
  utility plumbing.
- Float and double `processBlock()` both supported
  (`supportsDoublePrecisionProcessing() == true`); one templated render
  path, all recursive state in `double`. Float output gets 1-LSB TPDF
  dither then the §7 guard (Keks pattern: guard *after* dither so the
  ±2.0 bound is exact in both precisions).
- Buses: output only, mono or stereo (`isBusesLayoutSupported` rejects any
  input bus, Keks precedent). Sample-accurate MIDI (segment loop,
  Keks/J8X pattern). GUI keyboard notes travel through a bounded lock-free
  SPSC queue (Keks pattern) — `MidiKeyboardState` is never touched from the
  audio thread. `reset()` only sets an atomic flag consumed at the top of
  `processBlock` (Keks `pendingDspReset` pattern) instead of touching
  voices from the message thread.
- Zero allocation in `processBlock`: voices, filters (prepared at the 2×
  rate), delay lines, decimator history and scope ring are preallocated in
  `prepareToPlay` (sample rate sanitised to [8000, 384000] with 44100
  fallback, J8X pattern). Decimator coefficients are computed once there.

## Signal flow and safety case (AGENTS.md §7, DSP_RULES.md)

Per voice, at 2× the host rate (two substeps per output sample), in order:

1. **Oscillators** — PolyBLEP saw/pulse/square (same published formulation
   as `archive/J8X`), naive triangle/sine, seeded noise. Every oscillator
   output is finite-checked (bitwise exponent test, safe under `/fp:fast`
   — never `std::isnan`) and clamped to ±1.5. Hard sync: OSC 2 (the slave)
   resets when OSC 1 wraps, detected on the pitch OSC 1 actually advanced
   by (cross-mod included) and applied at the next substep at the
   fractional slave phase `step2 * (1 - frac)`; a noise master never
   triggers sync. Cross-mod is true exponential FM of OSC 1 from the
   previous OSC 2 sample: frequency factor `2^(crossMod * prev * 2)`,
   ±2 octaves at 100 %. Waveform switches are
   crossfaded over 64 host samples so a switch mid-note cannot click.
   Unison copies are detuned ±`unison_detune` cents and scaled by 1/√count.
   Frequencies are clamped to [1 Hz, 0.45·fs_os]; the pitch stack is
   `note + transpose + glide + bend + LFO/wheel pitch mod`, computed in the
   log domain. Bend, wheel and pressure controllers are smoothed (~5 ms)
   before use.
2. **Mixer** — levels are 0..1 each, summed at unity; the sub sine carries
   a documented +3.5 dB mixer trim (`kSubTrim = 1.5`, level 100 % = 1.5×
   peak) so it balances the saw stack at equal knob settings instead of
   sitting under it. The sum needs no clamp: every source is bounded by
   construction (|osc1|, |osc2| ≤ 1.5 after sanitizeOsc, |sub| ≤ 1.5 with
   the trim, |noise| ≤ 0.8), so |mix| ≤ 5.5 at unity levels; only a
   finite (poison) check remains.
3. **DC blocker (5 Hz, one-pole HP at the 2× rate)** before any
   nonlinearity (DSP_RULES §7 order), state clamped to ±8.
4. **Drive saturator** — pregain into tanh, referenced to a 1.0 mixer
   peak: `tanh(s·x)/tanh(s)` with shape `s = 5·drive` [DESIGN]. A 1.0-peak
   input maps to 1.0 at every setting (peaks are preserved, not scaled
   down), small-signal gain rises with drive as `s/tanh(s)` (up to +14 dB
   at 100 %), and harmonics/RMS rise monotonically — measured saw RMS
   −15.6 dBFS at 0 % → −11.8 dBFS at 100 % with peak held (the previous
   `tanh(g·x)/g` law *attenuated* with drive and is gone). The limit
   `s → 0` is exact identity; **0 % is exactly linear by branch** —
   a neutral point that is exact, per parameter-rules §2.1/§4. Output is
   bounded by `1/tanh(s)`; a ±3 clamp at the filter input is a blowup
   guard (≈3× a one-oscillator patch peak, unreachable normally).
5. **Filter** — two serial `StateVariableTPTFilter` lowpasses at the 2×
   rate. Stage 1 alone is the 12 dB/oct slope; stage 2 always runs (so
   slope switching cannot resurrect stale state) and is mixed in for
   24 dB/oct. Stage 1 carries the user Q (clamped 0.5..12), stage 2 is
   Butterworth. Cutoff after key-track + filter-envelope + LFO/wheel
   modulation is clamped to [16 Hz, 0.44·fs_os] every substep. Static
   resonance compensation (depends only on the Q knob — no detector):
   above Q = 2 the stage-1 input is scaled by 2/Q, capping the resonant
   peak (~Q × passband for a 2-pole lowpass) at +6 dB over passband;
   passband level falls at extreme Q (ladder-like), and Q ≤ 2 — including
   the default 0.9 — is unaffected (factor 1.0). If either stage output is ever
   non-finite or beyond ±16, both stages reset and the substep is zeroed
   (state-reset guard).
6. **VCA + decimation** — amp envelope (linear attack, exponential
   decay/release, levels clamped 0..1) × velocity curve × tremolo × fixed
   voice gain 0.55 (`kVoiceGain`, fixed gain staging disclosed here and in
   code; not a limiter) passes a stated ±8 hard bound at the decimator
   input -- it engages only near the ±16 filter-state bound (high-Q
   resonance with a stacked patch at 0 % drive) -- then the 63-tap
   half-band FIR decimator,
   and the host-rate result is finite-checked and constant-power panned
   (note-tracked spread, full pan at ±2 octaves from centre, ± LFO/wheel
   pan modulation). A non-finite decimated value resets the voice
   filter/decimator state.
7. **Voice sum** — active-voice-count power normalisation ×1.0 (1–2
   voices), ×0.71 (4), ×0.5 (8): `sqrt(2/count)`, smoothed ~3 ms. The gain
   depends only on how many voices are sounding, never on signal level —
   it is the polyphony headroom law, not a limiter/AGC, and it is what
   lets one voice sit near −11 dBFS peak while an 8-voice default chord
   peaks at 1.6 (measured both-channel, guard at 2.0). Then 10 Hz DC
   blocker per channel (states clamped) → chorus/reverb/width → × master
   gain (SmoothedValue).
   - **Chorus feedback loop** (canonical DSP_RULES order): read tap →
     15 Hz in-loop DC blocker → one-pole damping → soft-clip the feedback
     product only (`0.5·tanh(0.35·damped/0.5)`, ceiling 0.5) → sum with the
     **unprocessed** input → write. The dry input never passes through a
     saturator. Effective loop gain ≤ 0.35·|softClip′|·|damp|·|interp|
     ≤ 0.35 < 1. **Balance law (recorded):** parallel by design; dry always
     passes at unity (exact at chorus 0 %); the knob scales the modulated
     tap from 0 to 0.8× tap level at 100 % (the tap is the delayed input plus
     the bounded feedback term, so its level tracks the input -- it is
     not a copy of the instantaneous dry sample). Turning chorus up
     adds the modulated tap and never removes dry level; for
     decorrelated content the wet RMS at 100 % is √(1 + 0.8^2)
     ≈ 1.28× dry (the old 50/50 crossfade law gave √(0.5^2 + 0.5^2)
     = −3 dB on the same decorrelated basis).
   - **Reverb** (Freeverb topology): eight combs per channel (25.3–36.7 ms,
     stereo offset 23 samples) in canonical order (read → 15 Hz in-loop DC
     blocker → one-pole damping α=0.3 → soft-clip the feedback product
     `0.5·tanh(fb·damped/0.5)` → sum with `input·0.25` → write), `fb ≤ 0.985`
     derived from the requested RT60 ≤ 10 s, then two series allpass
     diffusers per channel (12.6 ms / 10.0 ms, delay-loop gain 0.5).
     Effective loop gain per comb ≤ 0.985·|softClip′|·|damp|·|HP| ≤ 0.985
     < 1 (DC loop gain zero via the in-loop HP) -- that proves decay,
     not level. Level comes from staging: input ±8 × 0.25 plus the
     ±0.5 clipped feedback bounds every comb write to ±2.5 (sustained wet
     within ±2.5 after the gain-1 allpasses); state checks are finite-only
     there, and the final allpass output carries a stated ±16 bound
     (adversarial transient bound 22.5; sustained content far below). Wet gain tuned by measurement: a sustained saw at
     reverb 100 % / RT60 10 s measures 1.19× dry RMS held and a tail at
     26 % of held RMS 0.56 s after release (previously ≈0.5 % / −50 dB
     class). Wet level is a send over the dry/chorus result; the knob is
     outside every loop.
   - **Width**: mid/side scaling, smoothed, before master gain.
8. **Final guard** — per sample, finite-check then hard clamp to
   **[−2.0, +2.0]** (the mandated §7 currency; no master tanh/limiter).
   Honest bound: measured defaults stay clear of the clamp (single note
   peak 0.29, 8-voice chord peak 1.59 both-channel, one voice at Q12 /
   cutoff = fundamental peak 0.26). In the contrived worst case (all
   parameters maxed simultaneously, 8 sustained voices, full wet) peaks
   can still reach the clamp. That is disclosed, not hidden: states stay
   bounded and finite in all cases and the clamp is the last line of
   defence. At default settings no measured programme material
   engages it (peaks above); engaging it requires gains far from
   defaults, and when it engages it hard-clips. It is the mandated
   safety guard, stated plainly rather than dressed as inaudible.

Envelopes and glide use clamped time constants and exponential coefficients
recomputed per substep from sanitised block parameters; a non-finite
coefficient falls back to the parameter default. Voice stealing picks a
free voice, else the oldest releasing voice, else the oldest voice;
envelopes restart from their current level, so a steal cannot produce an
unbounded transient — amplitude stays within the per-voice bound above.
The arpeggiator routes host notes through a sorted held-note stack;
switching arp mode releases every voice so no note can stick across modes.
Tail length reported to the host: 18 s (max release 8 s + max reverb
RT60 10 s).

## Parameters (frozen at creation; IDs, ranges, defaults per AGENTS.md §6)

Basis tags per `docs/parameter-rules.md` §7: **[P]** physical unit,
**[S]** standard-convention, requests, **[N]** normalised 0..1 mix/depth
shown as %.

53 parameters in 9 groups (OSC 1, OSC 2, SUB+NOISE, FILTER, AMP ENV,
FILTER ENV, LFO, PERF, MASTER). Continuous parameters are smoothed:
cutoff/resonance/master/chorus/reverb/reverb-time/width through
`juce::SmoothedValue` (linear, 20–50 ms), pitch through the glide
coefficient, controllers (bend/wheel/pressure) through a 5 ms one-pole,
discrete choices are not smoothed (waveform changes are crossfaded inside
the oscillator instead — a sound decision, not a parameter ramp). Exact
neutrals (transpose 0, detune 0) are exact by construction (integer steps /
direct value), no taper can shift them.

| ID | Name | Range (unit) | Default | Basis |
|---|---|---|---|---|
| `osc1_wave` | Osc 1 Wave | choice Sine/Tri/Saw/Pulse/Square/Noise | Saw | [S] |
| `osc1_oct` | Osc 1 Octave | −3..+3 st (step 1) | 0 | [P] |
| `osc1_detune` | Osc 1 Detune | −100..+100 ct | 0 | [P] |
| `osc1_pw` | Osc 1 Pulse Width | 0.05..0.95 | 0.5 | [P] |
| `osc1_level` | Osc 1 Level | 0..100 % | 85 % | [N] |
| `cross_mod` | Osc 1 Cross Mod | 0..100 % | 0 % | [N] |
| `osc2_wave` | Osc 2 Wave | choice (as OSC 1) | Saw | [S] |
| `osc2_semi` | Osc 2 Semitones | −24..+24 st | 0 | [P] |
| `osc2_fine` | Osc 2 Fine | −100..+100 ct | +6 | [P] |
| `osc2_pw` | Osc 2 Pulse Width | 0.05..0.95 | 0.5 | [P] |
| `osc2_level` | Osc 2 Level | 0..100 % | 60 % | [N] |
| `osc2_sync` | Osc 2 Sync | choice Off/On | Off | [S] |
| `sub_level` | Sub Level | 0..100 % | 25 % | [N] |
| `noise_level` | Noise Level | 0..100 % | 0 % | [N] |
| `cutoff` | Cutoff | 20 Hz..20 kHz, power skew | 2800 Hz | [P] |
| `resonance` | Resonance | Q 0.5..12 | Q 0.9 | [P] |
| `drive` | Drive | 0..100 % | 15 % | [N] |
| `key_track` | Key Track | 0..100 % | 40 % | [N] |
| `filter_env_amt` | Filter Env Amt | −100..+100 % | +35 % | [N] |
| `filter_slope` | Filter Slope | choice −12 dB / −24 dB | −24 dB | [S] |
| `pw_env_amt` | PW Env Amt | −100..+100 % | 0 % | [N] |
| `amp_attack`/`decay`/`release` | — | 1 ms..2 s / 5 ms..8 s | 4 ms / 350 ms / 450 ms | [P] |
| `amp_sustain` | — | 0..100 % | 75 % | [N] |
| `filter_*` (a/d/s/r) | — | same ranges | 8 ms / 400 ms / 30 % / 600 ms | [P]/[N] |
| `lfo_rate` | LFO Rate | 0.05..40 Hz, power skew | 3.5 Hz | [P] |
| `lfo_wave` | LFO Wave | choice Sine/Tri/Saw/Square | Sine | [S] |
| `lfo_amt` | LFO Amount | 0..100 % | 0 % | [N] |
| `lfo_dest` | LFO Dest | choice Filter/Pitch/Pan/Tremolo/PWM | Filter | [S] |
| `mod_amt` | Mod Wheel | 0..100 % | 50 % | [N] |
| `mod_dest` | Mod Dest | choice None/Filter/Pitch/Pan/Tremolo/PWM | None | [S] |
| `aftertouch_amt` | Aftertouch | 0..100 % | 50 % | [N] |
| `glide` | Glide | 0 ms..1.5 s | 0 | [P] |
| `vel_sens` | Velocity Sens | 0..100 % | 70 % | [N] |
| `bend_range` | Bend Range | ±1..24 st | ±2 st | [P] |
| `transpose` | Transpose | −12..+12 st | 0 | [P] |
| `tune` | Master Tune | −100..+100 ct | 0 | [P] |
| `unison` | Unison | choice 1/2/3 | 1 | [S] |
| `unison_detune` | Unison Detune | 0..50 ct | 12 ct | [P] |
| `spread` | Spread | 0..100 % | 50 % | [N] |
| `arp_on` | Arp On | choice Off/On | Off | [S] |
| `arp_rate` | Arp Rate | 1..20 Hz, power skew | 8 Hz | [P] |
| `arp_range` | Arp Range | choice 1/2/3/4 octaves | 2 | [S] |
| `arp_mode` | Arp Mode | choice Up/Down/UpDown/Random | Up | [S] |
| `volume` | Volume | −60..+1.94 dB raw (gain 0..1.25) | −1.94 dB (0.8) | [P] raw dB, hint 2 |
| `chorus` | Chorus | 0..100 % | 0 % | [N] |
| `reverb` | Reverb | 0..100 % | 18 % | [N] |
| `reverb_time` | Reverb Time | 0.2..10 s (RT60) | 1.8 s | [P] |
| `width` | Width | 0..200 % | 100 % | [N] |

### Mapping record (skew centres, intervals, smoothing, balance laws)

Skewed parameters use JUCE power skew (`setSkewForCentre`, knob centre =
the stated centre value) — a power law in normalised space, **not** a
logarithmic taper (parameter-rules §3.1). `convertFrom0to1` values at
knob positions 0.25 / 0.50 / 0.75, printed so reviewers see the actual
curves (verified at implementation):

| Parameter(s) | Mapping | Skew | @0.25 | @0.50 | @0.75 |
|---|---|---|---|---|---|
| `amp_attack / filter_attack` | centre 0.06261 | skew 0.199 | 0.002899 | 0.06261 | 0.4727 |
| `amp_decay / amp_release` | centre 0.28 | skew 0.206 | 0.01446 | 0.28 | 1.979 |
| `filter_decay / filter_release` | centre 0.28 | skew 0.206 | 0.01446 | 0.28 | 1.979 |
| `cutoff` | centre 885.4 | skew 0.221 | 57.49 | 885.4 | 5449 |
| `arp_rate` | centre 6.261 | skew 0.540 | 2.457 | 6.261 | 12.15 |
| `reverb_time` | centre 1.98 | skew 0.406 | 0.5233 | 1.98 | 5.028 |
| `lfo_rate` | centre 3 | skew 0.266 | 0.2678 | 3 | 13.6 |
| `glide` | skew 0.40 | skew 0.400 | 0.04688 | 0.2652 | 0.7307 |
| `volume` | linear in dB, −60..+1.94 | — | −44.5 dB | −29.0 dB | −13.5 dB |

All other continuous parameters are linear. Steps (interval): stepped
pitch/detune/bend parameters 1.0 (whole semitone/cent — exact neutrals
stay exact); time parameters 0.0005 s; `lfo_rate` 0.001 Hz; `volume`
0.01 dB. Smoothing: cutoff, resonance, master, chorus, reverb,
reverb time and width ramp per sample (`SmoothedValue<double>`, linear,
20–50 ms); bend/wheel/pressure controllers are one-pole smoothed
(~5 ms); envelope and glide coefficients track sanitised block values
per substep; discrete choices are not ramped (waveform switches
crossfade over 64 host samples inside the oscillator). Editor
interactions: right-click any knob for the parameter context menu
(host automation items where offered, plus Reset to Default);
double-click a knob returns it to its default.

### Level laws (power audit revision)

No parameter ID, range, default, skew or choice order changed in this
revision — saved state is untouched; only the DSP interpretation of the
raw values changed (the sound change is the point of the issue,
DSP_RULES §8). Recorded [DESIGN] level laws: drive shape `s = 5·drive`
referenced to a 1.0 mixer peak, exactly linear at 0 % (above); sub mixer
trim ×1.5; voice gain 0.55; voice-count normalisation `sqrt(2/count)`
(count > 2), smoothed ~3 ms; static resonance compensation capped at
+6 dB peak above Q = 2; chorus parallel wet 0 → 0.8× tap level with feedback
0.35 through the feedback-product soft-clipper (ceiling 0.5); reverb
input gain 0.25, wet gain ×2.0 at knob 100 % (measured against a sustained
saw: wet RMS ≈ dry RMS class), feedback-product soft-clipper ceiling 0.5;
cross-mod ±2 octaves exponential; spread full pan at ±2 octaves; tremolo
dip to 0.4× at amount 100 %. Before → after (default patch, note 60,
velocity 0.9, measured headless): peak −19.5 → −11.1 dBFS, RMS −25.9 →
−17.5 dBFS; drive saw RMS falls −19.6 → −28.0 dBFS across the knob before,
rises −15.6 → −11.8 dBFS after; sine reverb RT60 1.8 s tail 1 s after
release −73.8 → −52.8 dBFS RMS (RT60 10 s: −46.3 → −29.6 dBFS); sub
55 Hz component in the default stack (note 45, sub 25 %) 0.027 → 0.075
amplitude.

State impact: none of the above changes any parameter ID, range,
default or choice order. The one mapping correction in this revision
(glide gained the zero-based-time 0.4 power skew, Keks `makeTimeParam`
pattern) was made before any release, so no shipped session state
exists to migrate; had the plugin shipped, it would have required a
version bump per parameter-rules §2.3.

XML state root tag `welle`; normalised values per parameter ID plus the
factory program index; restore is finite-checked and clamped, unknown or
corrupt state is ignored without touching the engine (J8X pattern).
Parameter IDs/ranges/defaults are frozen once this ships (§4 of
agent-workflow). Twelve factory presets (Init Saw, Warm Pad, Glass Lead,
Deep Bass, Analog Stab, Dark Drone, Ephemeral Bell, Bright Unison,
Sync Metal, PWM Strings, Glass Arp, Sub Pulse) each start from the init
patch and apply a delta; the editor program bank is the shared 2×6 pad
geometry.

## Real-time safety argument

- No allocation, locking, file or console I/O in `processBlock` or anything
  it calls: voices/filters/delay lines/decimator are members prepared in
  `prepareToPlay`; the render loop is fixed-trip-count per sample
  (≤ 8 voices × 2 substeps × bounded work, ≤ 3 oscillator evaluations per
  oscillator per substep plus a second waveform during a 128-substep
  switch blend, plus a fixed 63-tap decimation per voice per sample).
- Cross-thread data: parameter atomics (JUCE), the GUI keyboard SPSC queue
  (bounded, drop-oldest-on-overflow → all-notes-off, Keks pattern), the
  scope ring, voice mask and output peaks (relaxed atomics, one writer).
  The editor reads `MidiKeyboardState` only on the message thread.
- Block-size independent: per-sample scalar render, no scratch buffers, so
  oversized blocks (host tampers) are safe; sample rates sanitised before
  any coefficient is computed.

## Test plan

`tools/headless-test/plugins/Welle/tests.cpp` (host harness, XenoKoi
template adapted): gain-staging measurements (default single-note and
8-voice chord peak/RMS windows with both-channel guard margin, drive
RMS + sine-harmonic rise, default-sub LF amplitude, reverb held/tail
energy at RT60 10 s, long-window chorus level, sync slave-fundamental
collapse with cross-mod engaged, Q12 peak bound); golden note probe
(defaults + held note must be
audible, finite, ≤ ±2.0) in float and double; every parameter swept to
both extremes under a held note; all-params-max/min stress; voice
stealing (20+ rapid notes); sustain pedal, pitch bend, mod wheel,
channel pressure, all-notes-off; oscillator pitch accuracy and bend range
by Goertzel measurement; arpeggiator pitch cycling by Goertzel
measurement; hard sync + full cross-mod probe; width=0 mono-collapse
check; release-tail decay check; sample-rate churn 8 kHz..192 kHz
mid-stream; block-size churn 1..2048; MIDI fuzz (random notes/CC/bend/
pressure at random offsets, plus state/reset/prepare/layout churn in the
same loop); GUI keyboard queue; mono/stereo bus layouts including a
shorter-than-layout buffer in a forked child; state save → scramble →
restore round-trip; all 12 factory presets probed; hostile state bytes
(garbage, truncated, wrong tag) leave the engine alive. A silent-window
investigator restores defaults+note and distinguishes a
parameter-explained silence from a hard engine death (XenoKoi pattern).
ASan+UBSan throughout.

Honest limits (headless README): the harness stubs the GUI — a green run
is not editor or VST3 proof. Editor and processor translation units are
additionally compiled clean (`-Wall -Wextra`, zero warnings) against the
real JUCE 8.0.18-security and `shared/` headers. The Windows CMake build
and pluginval run in CI per `README.md` remain the VST3 authority gate;
they are not claimed as run here.

## Known limits (disclosed, not hidden)

- 2× oversampling with FIR decimation controls aliasing; it does not
  eliminate it. The `tanh` drive generates harmonics above the host
  Nyquist that the decimator attenuates but cannot fully remove at
  extreme settings — a bounded sound characteristic, never a level risk.
- Pulse width is per-oscillator but only affects the Pulse waveform
  (Square is fixed at 50 %). Unison stacks OSC 1 only. LFO is
  global/free-running, not per-voice or retriggered.
- Voice steal restarts envelopes from the current level; a fast steal can
  click at normal note amplitude (bounded, never a blast).
- Enabling the arpeggiator mid-note releases sounding voices (by design,
  to prevent stuck notes across modes); held keys must be re-pressed for
  the arp stack to refill.
