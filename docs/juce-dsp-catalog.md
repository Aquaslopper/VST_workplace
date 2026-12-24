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

### Filter Parameter & Topology Rules (Mandatory)
- **Resonance Scaling:**
  - `StateVariableTPTFilter::setResonance(Q)` expects a Q-factor. JUCE documents `1 / sqrt (2)` (`0.70710678...`) as the standard 12 dB/octave (Butterworth) point and uses it as the member default. That value is definitional; nothing in JUCE fixes a maximum Q or a mandatory knob mapping.
  - If a plugin exposes a Resonance % knob instead of Q directly, the %->Q endpoints and curve are a per-plugin design decision recorded in its parameter record (`docs/parameter-rules.md` sections 4/7). Exponential interpolation between a chosen minimum Q (not below the flat 0.7071 point for this filter) and a chosen maximum Q is one legitimate choice - it is not a JUCE requirement, and Q = 8 as a maximum is not sourced. Never invert the direction (higher knob must not mean lower Q than the flat point).
- **Notch / Band-Stop Filters:**
  - `StateVariableTPTFilter` only supports `lowpass`, `bandpass`, and `highpass`.
  - When a **Notch** filter is needed, either use `juce::dsp::IIR::Filter` with `juce::dsp::IIR::Coefficients::makeNotch(sampleRate, cutoffHz, q)` (updating coefficients safely) or sum **one `lowpass` + one `highpass`** `StateVariableTPTFilter` at the exact same cutoff and Q (never `highpass + highpass`).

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
