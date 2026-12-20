# Polyphonic synth blueprint

For ordinary host-threading requirements, use JUCE's `Synthesiser` with one
`SynthesiserSound` describing its playable note/channel range and a fixed pool
of `SynthesiserVoice` instances created before playback. Enable MIDI input and
set `IS_SYNTH TRUE` in `juce_add_plugin`; configure output buses for a synth
rather than copying the effect template's mandatory input bus.

Each voice owns its own `dsp::Oscillator<float>`, `ADSR`, and
`dsp::StateVariableTPTFilter<float>` (and equivalent double processing if the
plugin advertises double precision). Initialise waveform and optional lookup
table off the audio thread. Tables alone do not make saw/square waves
band-limited. In `prepareToPlay`, propagate sample rate and a suitable
`ProcessSpec` to every voice, allocate scratch buffers in advance, and reset
state. `startNote` sets pitch/frequency and starts the envelope; `stopNote`
calls `noteOff` for a tail or clears the voice immediately when required.
Render into preallocated scratch, filter, apply envelope and velocity, and add
(not overwrite) voice output to the host buffer. Call `clearCurrentNote()`
when the envelope ends so the voice can be reused. Clamp cutoff below Nyquist.
Handle block sizes beyond the prepared scratch capacity by chunking.

Build the APVTS layout once with stable parameter IDs and parameter groups for
columns (for example Oscillator, Filter, Envelope). `BasePluginEditor(*this)`
discovers the processor parameters and renders grouped controls; retain the
shared editor, `hasEditor() == true`, and standard units. Cache APVTS raw atomic
pointers, snapshot values on the audio thread, smooth modulated controls, and
apply them to voices there. Never access the editor or a ValueTree from a
voice's render callback. Save/restore APVTS state outside real-time processing.

**Strict real-time caveat:** JUCE `Synthesiser::renderNextBlock` and its MIDI/
voice management use a lock. This standard JUCE pattern is therefore not a
strict zero-lock blueprint: do not use it when the project requires zero locks
on the audio thread. In that case choose a suitable preallocated, audited
lock-free voice engine; retain JUCE DSP primitives where appropriate. Verify
voice lifecycle, rapid MIDI, tails, mono/stereo layouts and sample-rate changes
with host-level tests in addition to the headless suite.
