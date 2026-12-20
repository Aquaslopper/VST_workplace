# JUCE DSP building blocks

Use the native JUCE 7/8 components below before implementing DSP yourself. Link
`juce::juce_dsp` in the plugin's `target_link_libraries` and include
`<juce_dsp/juce_dsp.h>`. Prepare processors with a `juce::dsp::ProcessSpec`,
reset them on lifecycle changes, and process `AudioBlock`s using a suitable
`ProcessContextReplacing` or `ProcessContextNonReplacing`. Respect each
component's channel, parameter, and thread-safety requirements.

## Filters

- `juce::dsp::StateVariableTPTFilter`: modulation-friendly low, band, high pass.
- `juce::dsp::LadderFilter`: ladder-model low/high/band pass with resonance and drive.
- `juce::dsp::IIR::Filter` and `juce::dsp::FIR::Filter`: coefficient-based filters;
  prepare per-channel state (e.g. `ProcessorDuplicator`). Compute and swap
  coefficients without allocating or destroying reference-counted objects on the
  audio thread; design a safe handoff and lifetime strategy.
- `juce::dsp::LinkwitzRileyFilter`: crossover low/high/all-pass filtering.

## Oscillators and synthesis

- `juce::dsp::Oscillator`: waveform function, optionally accelerated with a
  lookup table via `initialise(function, lookupTableNumPoints)`. A lookup table
  alone does **not** band-limit discontinuous waveforms; use an appropriate
  band-limited source/technique when aliasing matters.
- `juce::Synthesiser`, `juce::SynthesiserVoice`, `juce::SynthesiserSound`:
  polyphonic MIDI voice and sound management.
- `juce::MPESynthesiser`: MPE-aware voice management; use matching MPE voices.
- `juce::ADSR`: per-voice envelope; set sample rate before use.
- `juce::dsp::WaveShaper`: stateless waveshaping function.

## Effects and dynamics

- `juce::dsp::DelayLine`: delay with `DelayLineInterpolationTypes::Linear`,
  `Lagrange3rd`, or `Thiran` interpolation; set maximum delay outside audio.
- `juce::dsp::Reverb`, `Convolution`, `Chorus`, `Phaser`.
- `juce::dsp::Compressor`, `Limiter`, `NoiseGate`.

## Routing and utilities

- `juce::dsp::ProcessorChain`: compose processors and prepare/process together.
- `juce::dsp::DryWetMixer`: latency-compensated dry/wet mixing.
- `juce::dsp::Oversampling`: oversample nonlinear processing; initialise buffers
  ahead of time and account for latency.
- `juce::dsp::Gain`, `Panner`: gain and stereo panning.
- `juce::SmoothedValue`: ramp changing control values to avoid zipper noise.
- `juce::dsp::FFT`: frequency-domain transforms; allocate transform and scratch
  storage outside the callback.

Native does not automatically mean allocation-free or thread-safe for every
method. Check the exact JUCE version's API and implementation, especially for
coefficient changes, convolution IR loading, and synthesiser locking. See
[real-time rules](realtime-safety-rules.md) and the
[synth blueprint](synth-and-osc-blueprint.md).
