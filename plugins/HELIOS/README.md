# HELIOS

HELIOS is a six-voice, two-VCO subtractive synthesizer with a four-stage resonant ladder, independent filter and VCA ADSRs, per-voice LFO modulation, Prophet-style filter-envelope Poly-Mod, and Poly / Mono / Unison allocation.

## Sound and controls

- Both oscillators offer saw, pulse, and triangle, octave selection, coarse tuning, and fine tuning. VCO 2 adds hard sync and a switchable linear-FM source (LFO or keyboard). Pulse width is shared.
- The filter is a four-stage nonlinear ladder with resonant feedback and a self-oscillating range. Filter-envelope amount is bipolar; keyboard tracking and LFO cutoff modulation are available.
- The LFO offers triangle, square, saw, and sample-and-hold, plus rate and onset delay. It routes independently to both VCO pitches, cutoff, and pulse width.
- The Poly-Mod section routes the filter envelope to VCO 1 pitch, VCO 2 pitch, and pulse width, with bipolar depths.
- Voice mode selects six-note Poly, last-note-priority Mono, or six-oscillator Unison. Glide time is shared; unison detune is adjustable.
- Note allocation steals the quietest active voice (oldest breaks ties). MIDI note overlap, sustain CC64, all-notes-off CC123, and all-sound-off CC120 are handled with fixed-capacity state and no audio-thread allocation.

## Oscillator and DSP notes

Saw and pulse edges use a per-sample PolyBLEP correction. Hard-sync reset edges receive a corresponding BLEP correction. Triangle uses a direct piecewise-linear waveform. There is no oversampling: the ladder uses bounded nonlinear feedback, cutoff stays below 0.45 of sample rate, and the output has soft saturation plus a final +/-2.0 safety clamp. Voice/envelope/filter state is preallocated and sanitized; processing supports both float and double.

## Headless QA

`tools/headless-test/plugins/HELIOS/tests.cpp` exercises MIDI/sustain/state behavior, measures folded saw-alias energy with a windowed Goertzel spectrum, checks hard-sync signal changes and transition size, verifies filter ringing after its oscillator drive is removed, measures the largest adjacent-sample change across voice stealing, and reports a six-voice unison real-time CPU ratio. These are regression checks, not a substitute for listening tests, pluginval, or validating the editor in a VST3 host.
