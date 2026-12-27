# Glassline — Design Note & Safety Case

## Concept
**Glassline** is a polyphonic (8-voice) sympathetic bowed-glass and harmonic resonator synthesizer inspired by the glass harmonica, bowed vibraphone, and acoustic harmonic prisms.

## Architecture
- **No `APVTS`**: Uses plain `juce::AudioProcessorParameterGroup` + `addParameter()` for full compatibility with `BasePluginEditor` and `tools/headless-test`.
- **Shared Hardware UI**: Links `PluginUI`, returns `new BasePluginEditor(*this)` with 4 grouped rotary columns (`Voice`, `Filter`, `Envelope`, `Space`).
- **Lock-Free Voice Engine**: Fixed pool of 8 preallocated voices rendered directly on the audio thread with zero mutexes, zero heap allocations, and zero syscalls.
- **Anti-Aliasing**: PolyBLEP correction on sawtooth/triangle morphs; shimmer partial is band-limited sine with frequency clamped below `0.45 * sampleRate`.
- **Filter**: Per-voice TPT State-Variable Lowpass filter with cutoff clamped strictly to `[20 Hz, 0.45 * sampleRate]` and resonance `Q` capped at `8.0`.
- **Sympathetic Stereo Halo**: Preallocated stereo delay lines with linear interpolation, in-loop 1-pole DC blocker (~15 Hz), damping LPF (~5 kHz), and `std::tanh` soft-clipper inside the feedback path. Effective loop gain is strictly capped at `< 0.72`.
- **Double Precision**: Both `processBlock(AudioBuffer<float>&, ...)` and `processBlock(AudioBuffer<double>&, ...)` are supported.

## Safety Case (Hearing & Equipment Protection)
- **No Self-Oscillation**: Filter `Q` is bounded to `[0.71, 8.0]`; delay feedback is bounded to `[0.0, 0.72]` with in-loop damping and static `tanh` soft-clipping.
- **DC & Subsonic Protection**: 1-pole high-pass DC blockers (~15 Hz) run inside each delay feedback loop and on the final stereo output.
- **No `/fp:fast` NaN Reliance**: All recursive state variables (filter integrators, delay reads, envelopes) are sanitized with explicit range checks (`v >= -100.0 && v <= 100.0 ? v : 0.0`).
- **Mandatory Output Safety Guard**: Final per-sample hard clamp to `[-2.0, 2.0]` (`+6 dBFS`) at the end of `processBlock()`. No hidden master limiter or unrequested `tanh` on the master output bus.
- **Safe Defaults**: Master `Level` defaults to `-6.0 dB` for comfortable polyphonic headroom.
- **Hostile State Handling**: `setStateInformation()` clamps every restored parameter to its valid `NormalisableRange`.

## Parameter Record
| Group | ID | Label | Range | Default | Unit | Scaling |
|---|---|---|---|---|---|---|
| Voice | `morph` | Morph | 0–100 | 35 | % | Linear |
| Voice | `shimmer` | Shimmer | 0–100 | 40 | % | Linear |
| Voice | `detune` | Detune | 0–100 | 22 | % | Linear |
| Voice | `air` | Air | 0–100 | 18 | % | Linear |
| Filter | `cutoff` | Cutoff | 20–18000 | 3800 | Hz | Log |
| Filter | `reso` | Reso | 0.71–8.0 | 1.25 | Q | Skew 0.4 |
| Filter | `envAmt` | Env Amt | 0–100 | 45 | % | Linear |
| Envelope | `attack` | Attack | 1–3000 | 65 | ms | Log |
| Envelope | `decay` | Decay | 10–4000 | 420 | ms | Log |
| Envelope | `sustain` | Sustain | 0–100 | 68 | % | Linear |
| Envelope | `release` | Release | 15–6000 | 950 | ms | Log |
| Space | `motion` | Motion | 0–100 | 30 | % | Linear |
| Space | `space` | Space | 0–100 | 38 | % | Linear |
| Space | `drive` | Drive | 0–100 | 12 | % | Linear |
| Space | `level` | Level | -24–6 | -6 | dB | Linear |
