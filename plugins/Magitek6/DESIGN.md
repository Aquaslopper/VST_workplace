# Magitek-6 — design note & parameter record

A polyphonic synth plugin themed on the sound hardware behind *Final Fantasy VI*
(1994, SNES): Sony's SPC700 / S-DSP pair. This is an original interpretation —
no Square Enix artwork, fonts, samples, or code are used. The UI redraws the
era's blue-gradient menu windows in code; the DSP models the S-DSP voice/echo
architecture with modern band-limited oscillators.

Facts used (researched before writing code):

- The S-DSP has **8 independent voices**, each with its own pitch, ADSR/GAIN
  envelope, and L/R volumes, mixed internally to **16-bit stereo at 32 000 Hz**.
- Voices play compressed **BRR** samples resampled with **4-point Gaussian
  interpolation** — the soft top end is part of the sound.
- A hardware **echo** unit keeps a delay buffer in audio RAM: length set in
  16 ms steps (`EDL`), **240 ms maximum**; the return passes through an
  **8-tap FIR filter** (`C0–C7`) and the feedback register (`EFB`) scales what
  re-enters the buffer.
- SNES-era FF menu windows (FFVI included): blue vertical-gradient fill,
  rounded white frame with a grey bevel, white text with dark shadow.

## Signal path

```
2 oscillators/voice (PolyBLEP saw/square/pulse, triangle, sine, noise)
  -> optional BRR-style bit/sample-hold crush (0 % = exact branch bypass)
  -> per-voice HPF? no: cascaded TPT lowpass x2 (12/24 dB), Q on stage 1
  -> amp ADSR x velocity x tremolo x 1/sqrt(8) voice normalisation
  -> per-slot stereo pan ("Spread")
  -> stereo sum
  -> SPC echo (feedback delay, see safety case) + dry
  -> master gain (smoothed) -> TPDF dither -> final +/-2.0 safety clamp
```

8 fixed voices in `prepareToPlay` (no allocation on the audio thread);
`Polyphony` (1–8) and `Voice Mode` (Poly / Mono last-note) allocate from that
pool. MIDI is rendered sample-accurately inside the block; the on-screen
keyboard reaches the audio thread through a bounded lock-free SPSC queue
(same pattern as `archive/J8X`). Parameters are plain
`addParameter()`/`AudioParameter*` (no APVTS, per `AGENTS.md` caution), cached
as raw pointers and read once per block; state is XML (`magitek6` root) of
normalised values with finite/clamp repair on load.

## Safety case (docs/audio-safety.md §2)

Topology & gain map — every path that can exceed unity:

| Path | Bound |
|---|---|
| Oscillator mix | `(A*lvlA + B*lvlB) * 0.5`, levels ≤ 1 → ≤ 1.0 |
| Crush | quantiser output magnitude ≤ input magnitude; hold repeats a sample |
| Filter resonance | Q ≤ 8.0 [DESIGN, matches J8X precedent] with gain compensation `1/(1+0.5*(Q-0.7071))` on the summed path; cutoff clamped ≤ 0.45·SR, ≥ 20 Hz. TPT stages are stable at Q=8; no self-oscillation path (excitation-bound: silent with no notes held and envelopes at rest) |
| Drive | `tanh(x*g)/tanh(g)` is magnitude-non-increasing (`|out| ≤ |x|` for the normalised shaper); blended by amount, 0 % is an exact linear branch |
| Voice sum | × `1/sqrt(8)` per voice → 8 voices at full blast ≈ unity before master |
| Echo feedback | parameter ≤ 90 %; loop order per `DSP_RULES.md`: read → 15 Hz DC blocker → tone lowpass (band-limit) → **soft-clip of the feedback product** `tanh(delayed*fb)` → sum input → write. Effective loop gain < 0.9 at every frequency because the DC blocker/lowpass only remove energy and `|tanh| ≤ 1` bounds the product; weights of the linear delay interpolation sum to 1. All ring/filter state clamped to ±2 and sanitised (`!(v>=-100&&v<=100)` → 0, no `isnan` under `/fp:fast`) |
| Master | volume −24…+6 dB [DESIGN]; final per-sample hard clamp **±2.0** (no hidden limiter/saturator on the master bus) |

Assumptions: host rates 8–384 kHz are clamped to a supported range in
`prepareToPlay`; mono/stereo output; float and double `processBlock`. The
plugin cannot control downstream gain/speakers — with defaults (master −6 dB,
voice norm 1/√8) a single sustained note sits far below full scale.

Worst cases measured by the headless suite: defaults, every parameter at
min/max, max resonance + drive + feedback + volume with 8 held notes, pitch
bend extremes, sample-rate/block-size churn (incl. zero-length and oversized
blocks), double precision, corrupt state. Decay gate: after note-off and the
longest release (8 s param max, tested at default and at max feedback) the
output returns to silence — no autonomous tone (instruments are
excitation-bound; the echo loop-gain argument above bounds its tail).

## Parameter record (docs/parameter-rules.md §7)

Basis tags: [DEF] definitional, [REPO] AGENTS §6/§7 conventions, [JUCE]
pinned-source mechanics, [SPC] S-DSP datasheet behaviour researched above,
[DESIGN] recorded per-plugin decision. IDs/version hints are frozen at v1.

| ID | Name / unit | Type | Range + step | Default | Mapping | DSP meaning / smoothing |
|---|---|---|---|---|---|---|
| `wave_a` | Wave A | Choice | Sine, Triangle, Saw, Square, Noise | Saw [DESIGN] | discrete order = state | osc A waveform, block-boundary switch |
| `wave_b` | Wave B | Choice | same | Triangle [DESIGN] | discrete | osc B waveform |
| `level_a` | Level A % | Float | 0–100 %, 0.1 | 80 % [DESIGN] | linear | ×0.5 mix norm; block read |
| `level_b` | Level B % | Float | 0–100 %, 0.1 | 60 % [DESIGN] | linear | as above |
| `osc_b_oct` | B Octave oct | Int | −2…2, 1 | 0 [DEF neutral] | stepped | semitone shift = 12×value [DEF] |
| `detune` | Detune ct | Float | −100…100 ct, 1 | +8 ct [DESIGN] | linear in cents [DEF] | B pitch multiplier 2^(ct/1200) |
| `pulse_width` | Pulse % | Float | 5–95 %, 0.1 | 50 % [DEF symmetric point] | linear in % of period [DEF] | square/pulse duty |
| `crush` | Crush % | Float | 0–100 %, 0.1 | 0 % [exact clean branch] | linear | BRR-flavoured quantise + sample-hold; 0 skips by branch |
| `cutoff` | Cutoff Hz | Float | 20–18000 Hz | 6000 Hz [DESIGN] | power skew, centre 600 Hz (√(20·18000)≈600) [DEF geo. centre] | TPT LP ×2, DSP-clamped ≤0.45·SR [REPO]; `SmoothedValue<double>` 20 ms [DESIGN] |
| `resonance` | Resonance Q | Float | 0.71–8.0 Q, 0.01 | 0.71 [DEF 1/√2 Butterworth; JUCE] | linear in Q | stage-1 Q + documented gain comp; smoothed 20 ms |
| `env_amt` | Env Amt % | Float | 0–100 %, 0.1 | 35 % [DESIGN] | linear | env × amt × 4 octaves on cutoff; block read |
| `key_follow` | Key % | Float | 0–100 %, 0.1 | 40 % [DESIGN] | linear | cutoff × (f/261.63)^amt |
| `drive` | Drive % | Float | 0–100 %, 0.1 | 0 % [exact linear branch, SRC bkohagen via parameter-rules] | linear | normalised tanh, gain 1+9×amt |
| `attack` | Attack ms/s | Float | 0.001–3 s | 0.004 s [DESIGN] | power skew 0.35 [DESIGN] | ADSR attack (linear ramp) |
| `decay` | Decay ms/s | Float | 0.001–5 s | 0.18 s [DESIGN] | power skew 0.35 | ADSR decay (exp. to sustain) |
| `sustain` | Sustain % | Float | 0–100 %, 0.1 | 70 % [DESIGN] | linear | ADSR sustain level |
| `release` | Release ms/s | Float | 0.001–8 s | 0.35 s [DESIGN] | power skew 0.35 | ADSR release (exp. to zero) |
| `lfo_wave` | LFO Wave | Choice | Sine, Triangle, Square, Random | Sine [DESIGN] | discrete | per-voice retriggered LFO |
| `lfo_rate` | LFO Rate Hz | Float | 0.05–25 Hz | 4.5 Hz [DESIGN] | power skew 0.4 [DESIGN] | LFO rate |
| `lfo_pitch` | LFO Pitch % | Float | 0–100 %, 0.1 | 0 % [exact no-mod branch] | linear | ±100 ct × amt × (1 + mod-wheel level) |
| `lfo_filter` | LFO Filter % | Float | 0–100 %, 0.1 | 0 % [exact no-mod branch] | linear | ±2 oct on cutoff |
| `lfo_amp` | LFO Amp % | Float | 0–100 %, 0.1 | 0 % [exact no-mod branch] | linear | tremolo depth ≤ 50 % |
| `echo_time` | Echo Time ms | Float | 16–240 ms, 0.1 | 144 ms [SPC: EDL 9 × 16 ms] | linear in ms | delay time, one-pole smoothed 20 Hz inside prepare-rate domain; interpolation weights sum to 1 |
| `echo_feedback` | Echo Fb % | Float | 0–90 %, 0.1 | 40 % [DESIGN < unity, DSP_RULES §7] | linear | loop gain used as given; bounded by in-loop soft-clipper |
| `echo_level` | Echo % | Float | 0–100 %, 0.1 | 30 % [DESIGN] | linear | wet level, smoothed 20 ms |
| `echo_tone` | Echo Tone Hz | Float | 300–14000 Hz | 4500 Hz [DESIGN] | power skew, centre ≈2049 Hz (√(300·14000)) [DEF] | in-loop damping lowpass; smoothed |
| `volume` | Volume dB | Float | −24…+6 dB, 0.1 | −6 dB [DESIGN measured headroom] | linear in dB [DEF] | master gain; smoothed 20 ms; final ±2 clamp after |
| `tune` | Tune ct | Float | −100…100 ct, 1 | 0 ct [DEF neutral] | linear in cents | global pitch multiplier |
| `glide` | Glide ms | Float | 0–500 ms, 1 | 0 ms [exact instant] | linear | per-voice freq one-pole; 0 = coefficient 1 |
| `bend_range` | Bend st | Float | 0–12 st, 0.1 | 2 st [DESIGN] | linear | pitch-bend range [DEF semitone] |
| `polyphony` | Voices | Int | 1–8, 1 | 8 [SPC] | stepped | restricts voice pool |
| `voice_mode` | Mode | Choice | Poly, Mono | Poly [DESIGN] | discrete | Mono = last-note priority stack |
| `spread` | Spread % | Float | 0–100 %, 0.1 | 25 % [DESIGN] | linear | per-slot pan law, constant-power [JUCE Panner rule family] |

Groups (editor columns): Oscillator / Filter / Envelope / LFO / SPC Echo /
Master. XML root tag `magitek6`. PLUGIN_CODE `MgTk`, PRODUCT_NAME
`Magitek-6`. Smoothing time 0.02 s matches the PassThrough verified instance
[REPO parameter-rules §8] and J8X precedent.

## Test plan

`tools/headless-test/plugins/Magitek6/tests.cpp` (adapted XenoKoi harness):
silent-without-notes, note on/off decay to silence, endpoint sweep of every
parameter (finite, peak ≤ 2.0 guard), max-everything chord, bend extremes,
44.1/48/96 kHz × block 64/512/4096 + zero-length, double precision, state
round-trip, corrupt state, echo-tail decay at max feedback. CMake build of all
targets + pluginval in CI own GUI/host validation.
