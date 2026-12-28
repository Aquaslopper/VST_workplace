# Aurelia — design and safety record

## Instrument and appearance

Aurelia is an original eight-voice, dual-oscillator subtractive VST3 instrument.
Its intended character is warm, spacious analog-inspired polyphony rather than a
clone of a hardware product. The panel direction is a brushed-charcoal desktop
synth with recessed section seams, compact hardware legends, and restrained
rotary controls. The visual references are the Korg Monologue and Arturia
MicroFreak class of approximately-$300 instruments: aluminium/wood construction,
OLED-like displays, and restrained hardware typography. No manufacturer logo,
model name, or proprietary panel artwork is reused.

Online references consulted for these aesthetic decisions:

- https://www.korg.com/us/products/synthesizers/monologue/
- https://www.arturia.com/products/microfreak/overview
- https://blog.dubspot.com/best-hardware-synthesizers-2026

The required shared `PluginUI`/`BasePluginEditor` supplies the brushed panel,
embedded Satoshi fonts, hardware knobs, preset bar, and grouped column layout.
Parameter groups are the two oscillator, mixer, filter, envelope, LFO, and output
columns; no APVTS or per-plugin editor boilerplate is used.

## Signal path and state

There is no audio input bus. Each of eight fixed voice slots owns two JUCE
`dsp::Oscillator<double>` instances, a `dsp::StateVariableTPTFilter<double>`, a
native `juce::ADSR`, a `dsp::Gain<double>`, and fixed smoothing/state members.
The oscillator, filter, gain, and modulation state use double precision for both
host sample types and convert only at the output; the double `processBlock` path
therefore does not accumulate phase or filter state in float. JUCE's native ADSR
keeps its own float envelope state. A shared, statically initialized
band-limited wavetable bank contains saw, square, triangle, and 25% pulse tables
in harmonic bands. JUCE's oscillator advances phase; the tables limit harmonics
to below the safe Nyquist region. Sine is evaluated directly. Wave and harmonic
band changes crossfade over 20 ms.

Per sample: allocation-free raw MIDI event parsing -> oscillator mix -> optional
per-voice drive -> TPT low-pass filter -> ADSR/velocity/voice gain -> balanced
stereo spread -> master gain -> 10 Hz output DC blocker -> final hard safety
clamp. There is no feedback path, delay, reverb,
master saturation, hidden makeup gain, AGC, or output limiter. Voice stealing
fades the old voice for 5 ms before reusing its slot; pending notes and all
voice storage are preallocated.

The LFO is a JUCE oscillator with an absolute-sample phase. Pitch and cutoff
modulation are evaluated per sample. Continuous controls are read once per
block through cached parameter atomics and advanced through double
`SmoothedValue` ramps (20 ms unless noted). MIDI is parsed directly from the
metadata bytes; `MidiMessageMetadata::getMessage()` is never called on the audio
thread, so ignored long/SysEx messages cannot allocate. Sustain and all-notes-off
controllers are scoped to their MIDI channel. Discrete waveform choices use the
20 ms crossfade above. Host block size does not determine oscillator or LFO
phase advancement. No allocation, lock, random number generator, file I/O, or
UI call is made in `processBlock`.

## Parameter record

All IDs have version hint 1 and are frozen after release. Values not fixed by a
unit definition or JUCE are **[DESIGN]** decisions for Aurelia. The common
continuous ramp is 20 ms; voice gain/steal fades are 5 ms. State impact for every
row is: changing an ID, range, default, choice order, or mapping requires a
version bump and migration test.

| ID | Type; range/step; default | Mapping and DSP meaning | Smoothing / neutral |
|---|---|---|---|
| `osc_a_wave` | Choice: Sine, Saw, Square, Triangle, Pulse; Saw | Oscillator A table/wave selector | 20 ms wave crossfade; discrete choice order is state |
| `osc_a_octave` | Choice: -2, -1, 0, +1, +2; 0 | A frequency multiplier `2^octave` | Frequency ramp; discrete choice order is state |
| `osc_a_tune` | Float, -100…+100 cents, 0.1; 0 cents | A fine tuning, `2^(cents/1200)` | 20 ms frequency ramp; 0 is exact by branch |
| `osc_b_wave` | Choice: Sine, Saw, Square, Triangle, Pulse; Triangle | Oscillator B table/wave selector | 20 ms wave crossfade |
| `osc_b_octave` | Choice: -2, -1, 0, +1, +2; 0 | B frequency multiplier `2^octave` | Frequency ramp |
| `osc_b_tune` | Float, -100…+100 cents, 0.1; 0 cents | B fine tuning before detune | 20 ms frequency ramp; 0 exact by branch |
| `osc_mix` | Float, 0…100%, linear; 50% | 0=A only, 100=B only, otherwise linear A/B sum | 20 ms; endpoints exact by branch |
| `detune` | Float, 0…50 cents, 0.1; 7 cents | Additional B frequency offset, `2^(cents/1200)` | 20 ms; 0 is exactly unity by branch |
| `drive` | Float, 0…100%, linear; 0% | Per-voice pre-filter shaper; at amount `a>0`, `d=8a`, `tanh(d*x)/d` | 20 ms; 0 returns `x` exactly; no hidden makeup |
| `width` | Float, 0…200%, linear; 100% | Balanced pan spread: 0=mono, 100=normal, 200=wide | 20 ms; 0 forces centre pan exactly |
| `filter_cutoff` | Float, 20…18000 Hz; power skew centre 1000 Hz; 4000 Hz | Low-pass cutoff, with envelope/LFO multipliers and per-block safe clamp | 20 ms; DSP clamp is strictly below `0.45*SR` |
| `filter_resonance` | Float, Q=0.707106……2.0, continuous; Q=0.707106… | TPT Q; Q minimum is the Butterworth point | 20 ms; Q is capped at 2.0, no self-oscillation |
| `filter_env` | Float, -100…100%, linear; 0% | Envelope amount, ±4 octaves at full scale | 20 ms; 0 is exactly no modulation by branch |
| `attack` | Float, 1…5000 ms; power skew centre 100 ms; 10 ms | Native ADSR attack, converted ms→s | Native envelope; block coefficient update |
| `decay` | Float, 1…5000 ms; power skew centre 100 ms; 300 ms | Native ADSR decay | Native envelope; block coefficient update |
| `sustain` | Float, 0…100%, linear; 70% | Native ADSR sustain level | Native envelope; 0 and 100 are exact endpoints |
| `release` | Float, 10…8000 ms; power skew centre 500 ms; 500 ms | Native ADSR release, converted ms→s | Native envelope; block coefficient update |
| `lfo_rate` | Float, 0.05…20 Hz; power skew centre 2 Hz; 2 Hz | Free-running LFO frequency | JUCE oscillator frequency ramp |
| `lfo_wave` | Choice: Sine, Triangle, Saw, Square; Sine | LFO shape | 20 ms LFO value smoothing; discrete choice order is state |
| `lfo_pitch` | Float, -100…100%, linear; 0% | LFO pitch depth, ±12 semitones at full scale | 20 ms; 0 is exactly unity by branch |
| `lfo_cutoff` | Float, -100…100%, linear; 0% | LFO cutoff depth, ±4 octaves at full scale | 20 ms; 0 is exactly unity by branch |
| `glide` | Float, 0…2000 ms, linear; 0 ms | Note-to-note frequency glide; 0 is immediate | Note-on ramp; 0 exact by branch |
| `volume` | Float, -24…+6 dB, 0.1 dB; 0 dB | Master linear gain after all voices | 20 ms gain ramp; 0 dB is exactly unity by branch |

The frequency/time skews are JUCE power skews, not claims of a logarithmic
taper. Their centres are strictly interior. The DSP uses physical Hz/ms/dB/cents
values; sample-rate-dependent preparation happens in `prepareToPlay`, and modulated
filter/oscillator values are range-checked again before each sample is rendered.

## Safety and gain map

- Oscillator mix weights sum to one. Each voice has a fixed `1/8` gain, so eight
  simultaneous voices have a conservative unity-sum budget before the filter.
  Velocity and ADSR are bounded to `[0,1]`.
- Drive is inside each voice, before the filter. At zero it is exactly linear.
  For positive drive, `tanh(d*x)/d` has magnitude no greater than `x` for the
  oscillator's `[-1,1]` input; it deliberately does not add makeup gain. Drive
  is not on the master bus and is not a feedback-loop shaper.
- Filter Q is limited to 2.0. A documented resonance compensation of
  `1/(1 + 0.5*(Q-Q_Butterworth))` is applied per voice. Cutoff is clamped to
  `min(18000, 0.449*sampleRate)` and oscillator frequency to a positive safe
  range below Nyquist. Filter/output state is range-checked with bitwise finite
  checks; invalid recursive output resets that voice's filter and returns zero.
- There are no feedback loops, so no loop-gain argument or in-loop DC blocker is
  required. The filter is feed-forward. No intentional infrasonic/ultrasonic
  boost is provided; the table bank band-limits harmonics and cutoff has an
  18 kHz ceiling.
- Master gain is the explicit `volume` parameter only. The last operation on
  every output sample is a hard clamp to `[-2.0,2.0]`; there is no hidden
  limiter. Downstream monitoring gain and transducers remain outside the
  plugin's control.
- Initial state is zero/silent. `prepareToPlay` and `reset` clear voices,
  filters, oscillators, envelopes, pending notes, and modulation state. Hostile
  sample rates and parameter/state values are clamped or rejected before use.

## Verification plan and limits

The custom headless suite feeds sample-positioned MIDI note-on/off events and
checks metadata, parameter/state round trips, finite float and double output,
non-silence while a note is held, release decay, all parameter endpoints,
random automation/MIDI including long SysEx traffic, mono/stereo, zero/oversized
blocks, and 44.1–192 kHz rates. Measurements are recorded before running: peak must never exceed 2.0,
held-note RMS must be above the silence threshold, release RMS must fall below
the documented silence threshold, and output DC must be near zero. The suite
also checks that no MIDI means silence, which is correct for an instrument.

The latest sandbox run of `tools/headless-test/build.sh plugins/Aurelia` and
`tools/headless-test/build/harness 1` passed under ASan+UBSan with zero
failures. It includes sustain-pedal and channel-isolation regressions and
zero-crossing pitch checks for the -1, 0, and +1 octave choices (approximately 130.6, 261.9, and
523.1 Hz respectively). It also covers native no-input-bus layout validation,
processing before preparation, and the 64-sample versus 512-sample partition
check.

A Windows-oriented CMake configure against pinned JUCE `8.0.18-security`
succeeded and discovered the Aurelia target. A full binary build was not
possible in this Linux sandbox because the JUCE helper toolchain and Windows
build dependencies are unavailable. The harness does not instantiate the real
GUI or VST3 host wrapper. Windows CMake build, editor/font rendering, VST3
host validation, and pluginval remain required; those are not claimed as
covered by a green headless run. A real DAW listening check is still needed for
musical character and transition clicks.
