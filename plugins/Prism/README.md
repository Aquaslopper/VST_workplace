# Prism

Prism is an original eight-voice VST3 instrument built around a band-limited,
additive oscillator core. It is not a visual or interface recreation of an
existing hardware synth.

## Sound engine

- Two independently tuned oscillators with sine, triangle, saw and variable
  pulse spectra; an additional sine sub oscillator; and ring modulation.
- Harmonic series stop below Nyquist (and use a fixed harmonic ceiling), so
  bright waves stay controlled without naive discontinuous oscillators.
- Per-voice 12/24 dB low-pass, band-pass or high-pass filtering with envelope,
  key tracking, and a musically scaled resonance control.
- Independent amp and filter envelopes, pitch/filter/pulse LFO destinations,
  pitch bend, sustain pedal, portamento, eight-voice polyphony and eight-voice
  detuned unison.
- Stereo voice spread, native JUCE chorus on stereo layouts, and cross-feedback
  delay (also available in mono). The delay feedback path is soft-limited and
  its state is preallocated.

The default patch is deliberately restrained: moderate oscillator levels,
Butterworth-near resonance, -12 dB master level, and subtle chorus with delay
mix off. Use the shared `BasePluginEditor` / hardware control skin; its visual
identity is separate from the instrument's synthesis inspiration.

## Verification

`PrismDSP.h` is JUCE-free and has a standalone ASan/UBSan suite:

```sh
g++ -std=c++20 -O1 -g -fno-omit-frame-pointer -Wall -Wextra \
  -fsanitize=address,undefined -fno-sanitize-recover=all \
  -Iplugins/Prism/source tools/headless-test/plugins/Prism/tests.cpp \
  -o tools/headless-test/build/prism_dsp_test
timeout 120s tools/headless-test/build/prism_dsp_test
```

The suite covers the DSP core, not APVTS state, the JUCE filter/effect wrapper,
GUI rendering, or DAW-host/VST3 validation.
