# Halftrack design record

## Concept and sources

Halftrack is a feed-forward **Artificial Double Tracking (ADT)** effect: a quiet,
slightly late companion performance with tape-like pitch instability, rather than
a generic chorus. The original ADT was developed at Abbey Road in 1966 by Ken
Townsend; the Studer J37/BTR2 arrangement used a vari-speed oscillator and an
offset of roughly 8–12 ms. Modern ADT descriptions commonly start the companion
about 15–25 ms behind the lead and use small, irregular movement. The lag range
and default below are design choices informed by those descriptions, not values
claimed to be a standard. [Abbey Road ADT history](https://www.abbeyroad.com/news/inside-abbey-road-artificial-double-tracking-2530)
and [Lit Factory ADT overview](https://litfactorynyc.com/journal/artificial-double-tracking-abbey-road-to-your-daw).

Wow is treated as slow pitch drift (0.5–6 Hz), flutter as faster texture
(6–100 Hz), and scrape flutter as still higher-frequency content. The fixed
0.8 Hz and 12 Hz LFOs are design choices inside those bands. Head-bump and tape
saturation references motivated the optional low-shelf and bounded soft clip;
the exact shelf frequency and drive law are design choices, not measurements of
a particular tape machine. [Tonalux wow/flutter overview](https://tonalux.org/blog/tape-wow-flutter-scrape-flutter-mechanisms)
and [Electronic Production bass-bump overview](https://www.electronicproduction.co.uk/post/the-bass-bump-why-tape-pultecs-and-filters-make-bass-feel-bigger).

## Signal flow and gain map

There is **no feedback path**. Each channel follows:

```
input -> variable linear delay -> HPF (Low Cut) -> optional warm shelf
       -> optional Drive shaper -> LPF (Tone) -> 15 Hz DC blocker
       -> stereo width -> linear dry/wet Mix -> Output gain -> safety guard
```

The dry signal is not filtered. The wet delay is at most 100 ms of allocated
storage; the legal lag is 5–40 ms and the three modulation sources add at most
2.0 + 0.8 + 0.2 ms. Delay reads are clamped to 1 … maximum-delay-minus-one
samples. Linear interpolation is used between stored samples and cannot exceed
the magnitude of its two neighbouring samples.

The optional Drive shaper uses `tanh ((1 + 4 * drive) * x)`, with drive in
0…1. At zero it branches to exact `x`; at maximum the pre-gain is 5 and the
shaper ceiling is ±1. There is no hidden makeup gain or AGC. The warm shelf
adds `(shelfGain - 1) * lowpass(x)` at 80 Hz, with `shelfGain` from 1 to 2
(maximum +6 dB at low frequencies); at zero it branches to exact `x`. These
explicit gains are the only intentional gain staging above unity, apart from
the user Output control (-24…+6 dB). Width changes only the side component
from 0× through 1× to 2× (0%, 100%, 200% respectively). Mix is a linear
crossfade: 0% is exact dry, 100% is exact wet. The last operation on every
output sample is a hard `[-2, +2]` safety clamp; it is not a musical limiter.

All filter Q values are fixed at `1/sqrt(2)` (Butterworth), and every cutoff is
clamped to at most `0.45 * sampleRate`. The DC blocker is a 15 Hz high-pass.
Inputs, delay writes, and recursive filter outputs are bounded to ±100;
out-of-range or non-finite samples are replaced with zero, and an invalid
recursive filter output resets that filter. This is hostile-input protection,
not a hidden output limiter. The final clamp does
not by itself prove listening safety; downstream monitoring gain is outside the
plugin's control.

## Modulation and state

Three double-precision phase accumulators run continuously, including when
their amount is zero, so block boundaries and amount changes do not restart
phase. Humanize uses the Rate parameter; Wow and Flutter use fixed 0.8 Hz and
12 Hz clocks. Each waveform is a fundamental plus a harmonic (2× for Humanize
and Wow, 3× for Flutter), producing a clustered rather than perfectly sinusoidal
movement. The right channel uses a phase offset. Delay modulation is:

```
humanize/100 * 2.0 ms * humanWave
wow/100      * 0.8 ms * wowWave
flutter/100  * 0.2 ms * flutterWave
```

The sum is added to Lag and clamped to the legal delay interval. Width is
applied after the wet channels are rendered: 0% collapses them to their mono
sum, 100% leaves them unchanged, and 200% doubles the side component. All
continuous controls use a 20 ms linear `SmoothedValue<double>` ramp, advanced
once per sample and shared by both channels. This ramp duration is a [DESIGN]
choice.

## Safety case and test plan

- **Topology/energy:** there is no circulating feedback product, so no loop-gain
  argument is needed. The feed-forward shaper and shelf gains are listed above;
  filter states and delay writes have explicit ±100 guards.
- **Assumptions:** mono and stereo main buses, float and double processing,
  sample rates from 8 kHz through 384 kHz, arbitrary block sizes including zero.
  Invalid sample rates fall back to 44.1 kHz. No MIDI or sidechain is consumed.
- **Worst cases:** default, every parameter endpoint, all-max drive/width/output,
  random automation, corrupt state, DC step, large finite input, silence after
  excitation, mono/stereo and sample-rate/block-size changes.
- **Pass criteria fixed before running:** all outputs finite and within ±2;
  after one second of silence following excitation, RMS below 1e-4; settled DC
  mean magnitude below 1e-4; no autonomous sustained tone. Constant-setting
  renders at different block sizes are compared for partition invariance. The
  harness also checks state round-trip and float/double finite output.
- **Residual limits:** the headless suite stubs the GUI and does not prove VST3
  validation, actual allocation freedom, or listening SPL. A real DAW/listening
  check and Windows pluginval remain required. No feedback-loop decay claim is
  made because this design has no feedback loop.

## Parameter record (initial version 1)

All IDs have `ParameterID` version hint 1. All continuous parameters use the
20 ms linear double smoother described above. “Frozen” means that after release
any ID, range, mapping, default, unit, or order change requires a version bump,
migration, and an old-form state test. Log ranges use exact endpoint branches
and a true logarithmic `NormalisableRange` remap, not a power skew.

| ID / version | Name / unit | JUCE type | Range and step | Default / basis | Mapping, DSP meaning, and exact neutral | Smoothing | State impact |
|---|---|---|---|---|---|---|---|
| `lag` v1 | Double Lag / ms | Float | 5–40 ms, 0.1 ms interval | 18 ms [DESIGN] within the sourced 15–25 ms ADT region | Linear delay time; converted to samples in `prepare()`; no zero-delay neutral is claimed | 20 ms | Initial v1; frozen after release |
| `humanize` v1 | Double Humanize / % | Float | 0–100%, continuous | 35% [DESIGN] for audible but restrained companion movement | 0 branches off modulation; 100% gives the documented 2 ms maximum | 20 ms | Initial v1; frozen after release |
| `rate` v1 | Double Rate / Hz | Float | 0.05–8 Hz, continuous, true log remap | 0.7 Hz [DESIGN] for a slow human-like drift | Controls the Humanize phase accumulator only; no audio-rate oscillator | 20 ms | Initial v1; frozen after release |
| `width` v1 | Double Width / % | Float | 0–200%, continuous | 100% [REPO] normal stereo anchor | 0% mono, 100% unchanged, 200% twice side; zero branches to mono | 20 ms | Initial v1; frozen after release |
| `wow` v1 | Wobble Wow / % | Float | 0–100%, continuous | 20% [DESIGN] for slow tape drift | 0 branches off; 100% gives 0.8 ms at the fixed 0.8 Hz clock | 20 ms | Initial v1; frozen after release |
| `flutter` v1 | Wobble Flutter / % | Float | 0–100%, continuous | 10% [DESIGN] for restrained texture | 0 branches off; 100% gives 0.2 ms at the fixed 12 Hz clock | 20 ms | Initial v1; frozen after release |
| `drive` v1 | Wobble Drive / % | Float | 0–100%, continuous | 0% [DESIGN] for a clean initial wet path | 0 branches to exact input; otherwise the documented tanh pre-gain/ceiling applies | 20 ms | Initial v1; frozen after release |
| `warmth` v1 | Tone Warmth / % | Float | 0–100%, continuous | 0% [DESIGN] for no initial shelf boost | 0 branches to exact input; 100% adds at most +6 dB at 80 Hz | 20 ms | Initial v1; frozen after release |
| `tone` v1 | Tone LPF / Hz | Float | 500–16000 Hz, continuous, true log remap | 8000 Hz [DESIGN] for gentle tape top-end roll-off | Low-pass Q=0.7071; cutoff clamped to 0.45·SR in DSP | 20 ms | Initial v1; frozen after release |
| `lowcut` v1 | Tone HPF / Hz | Float | 20–200 Hz, continuous, true log remap | 30 Hz [DESIGN] for rumble removal without intentional sub-bass emphasis | High-pass Q=0.7071; cutoff clamped to 0.45·SR in DSP | 20 ms | Initial v1; frozen after release |
| `mix` v1 | Mix / % | Float | 0–100%, continuous | 50% [DESIGN] because ADT is deliberately parallel, keeping the lead audible | Linear crossfade; 0% branches to exact dry and 100% to exact wet | 20 ms | Initial v1; frozen after release |
| `output` v1 | Output / dB | Float | -24…+6 dB, 0.01 dB interval | 0 dB [DEF] unity | Linear in dB, converted through `Decibels::decibelsToGain` after smoothing; final safety clamp remains separate | 20 ms | Initial v1; frozen after release |
