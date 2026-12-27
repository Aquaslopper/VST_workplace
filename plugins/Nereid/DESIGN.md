# Nereid — design and safety record

Nereid is an original six-column hardware-style instrument with **eight voices**
of two-operator phase-modulation FM. A sine
carrier is phase-modulated by a sine modulator, then passes through a JUCE TPT
low-pass filter and a per-voice ADSR. A free-running sine LFO called **Tide**
moves the FM index. Note-dependent equal-power panning and a mid/side **Width**
control provide the stereo image. There are no samples, feedback delays,
saturation stages, or hidden limiters.

The carrier's JUCE `Oscillator` waveform is a sine whose phase is offset by the
current modulator sample. This is phase modulation, not ring modulation; both
oscillators remain continuous sine functions, so no discontinuous saw/square
wavetable is used. The modulator and carrier use JUCE oscillator phase and
frequency smoothing. The filter is `juce::dsp::StateVariableTPTFilter` and the
envelope is `juce::ADSR`; a short double-precision output-envelope smoother
crossfades envelope retuning and voice retrigger tails.

## Signal and gain map

```
MIDI note -> fine/ratio -> sine carrier <-> sine modulator (phase FM)
                         -> TPT low-pass (Q <= 1.2) -> ADSR
                         -> fixed voice gain 0.15 -> equal-power note pan
                         -> master dB -> mid/side width -> 10 Hz DC blocker
                         -> final finite-range guard [-2, +2]
```

Both oscillator outputs and the phase-modulated carrier are bounded to `[-1, 1]`.
The fixed voice gain is `0.15`; Level is at most 1, velocity at most 1, and the
ADSR at most 1. The low-pass is non-self-oscillating with Q capped at 1.2. The
width law is `side = (L-R)/2 * 2w/(100+w)` for `0 < w < 200`, with exact branches
at 0% (mono) and 100% (unchanged stereo). Thus side gain is below
1.334 and a hard-panned voice is below 1.167 times its input. With eight coherent
voices, Q=1.2, and maximum width, the analytic pre-master bound is below 1.68;
the master maximum is 0 dB. The final guard is only a numeric last resort, not a
limiter or a substitute for the gain map. The 10 Hz high-pass is a JUCE TPT
filter at Butterworth Q, not a feedback loop. There is no feedback product to
soft-clip and no delay interpolation in this design.

The output DC blocker and all filter states are zero-initialised. A non-finite or
out-of-range voice/filter result resets that voice instead of propagating it;
filter and DC-blocker inputs/outputs use the ±2 state ceiling. The final output
uses an explicit range check (`value >= -100 && value <= 100`) before the
`[-2, 2]` clamp, rather than relying on `isfinite` under `/fp:fast`.
Host input is not used by this output-only instrument. Supported host rates are
44.1–192 kHz, mono/stereo, float/double, zero-length and oversized blocks. The
plugin cannot control downstream monitor or PA gain; the guarantee here is the
bounded digital output and excitation-bound note tails, not a listening SPL.

## Parameter record

All IDs have version hint 1 and the XML root is `nereid`. Values below are
[DESIGN] decisions unless a definitional unit or JUCE mechanic is stated. Continuous
controls use a 20 ms `SmoothedValue<double>` ramp; the tide/filter control update
is at an absolute 64-sample clock so host block boundaries do not restart it.
Envelope output has an additional 5 ms double-precision crossfade. The ADSR times
are seconds internally (`ms / 1000`), sustain and percent controls are divided by
100, and dB is converted with `juce::Decibels::decibelsToGain`.

| ID | Name / unit | Type; range, step; default | Mapping and DSP meaning | Smoothing |
|---|---|---|---|---|
| `fine` | Fine / cents | Float; -100…100, 0.1; 0 | Linear cents; carrier frequency multiplier `2^(cents/1200)` | 20 ms |
| `level` | Level / % | Float; 0…100, 0.1; 80 | Linear percent; fixed voice gain multiplied by `level/100` | 20 ms |
| `ratio` | Ratio / :1 | Float; 0.5…8, 0.01; 2.01 | Linear ratio; modulator frequency = carrier frequency × ratio | 20 ms |
| `index` | Index | Float; 0…8, 0.01; 2.0 | Linear dimensionless FM index; carrier phase offset = modulator × index | 20 ms |
| `cutoff` | Cutoff / Hz | Float; 80…16000, 0.1; 4200 | Power skew centred at 1200 Hz for low-frequency resolution; DSP clamps to `0.45*sampleRate` | 20 ms; filter update every 64 samples |
| `q` | Q | Float; 0.71…1.2, 0.01; 0.71 | Linear Q; 0.71 is the JUCE/Butterworth reference, 1.2 is the safe design cap | 20 ms; filter update every 64 samples |
| `attack` | Attack / ms | Float; 1…5000, 0.1; 8 | Power skew centred at 100 ms; ADSR attack | 20 ms parameter ramp + 5 ms envelope crossfade |
| `decay` | Decay / ms | Float; 1…5000, 0.1; 450 | Power skew centred at 100 ms; ADSR decay | same |
| `sustain` | Sustain / % | Float; 0…100, 0.1; 65 | Linear percent; ADSR sustain | same |
| `release` | Release / ms | Float; 10…8000, 0.1; 900 | Power skew centred at 500 ms; ADSR release | same |
| `tide_rate` | Rate / Hz | Float; 0.05…8, 0.01; 0.18 | Power skew centred at 0.5 Hz; free-running sine LFO rate | 20 ms; LFO frequency update every 64 samples |
| `tide_depth` | Depth / % | Float; 0…100, 0.1; 25 | Linear percent; index multiplier `1 + (depth/100)*tide`, clamped to 0…8 | 20 ms |
| `master` | Master / dB | Float; -48…0, 0.1; -3 | Linear dB; explicit output gain, no hidden makeup | 20 ms |
| `width` | Width / % | Float; 0…200, 0.1; 100 | Linear percent; exact mono/normal branches, bounded mid/side law above | 20 ms |

The power-skew centres are strictly interior. The cutoff centre 1200 Hz is below
the arithmetic midpoint 8040 Hz; attack/decay centre 100 ms is below midpoint
2500.5 ms; release centre 500 ms is below midpoint 4005 ms; tide centre 0.5 Hz is
below midpoint 4.025 Hz. The skew is JUCE's power law, not a claim of equal-octave
logarithmic travel. No parameter has an interval beyond the step listed above.

## Real-time and state behavior

The processor owns separate float and double engines. All voices, oscillators,
filters, envelopes, pan tables, and smoother storage are allocated before
playback. MIDI is read as short metadata/bytes; no `MidiMessage` or UI object is
constructed in the callback. Parameter values are snapshotted once per block.
The absolute sample clock and LFO phase continue across blocks; filter and LFO
coefficient updates occur only on the 64-sample control clock. Voice allocation
uses a fixed array and never allocates. State save/load is host-thread XML with
normalized values, finite/range checks, and no APVTS.

## Verification plan (criteria fixed before implementation)

- Metadata, parameter ranges/defaults/skew centres, XML round-trip, corrupt state.
- Note-on produces finite non-silent float and double output; note-off decays to
  silence; mono/stereo and zero/oversized blocks remain safe.
- Every parameter at min/default/max, all-max/all-min, randomized automation,
  sample-rate changes 44.1/48/96/192 kHz, and repeated prepare/reset.
- Peak must never exceed 2; output DC mean must be below 1e-4 after a long
  note-off tail; no autonomous tone may remain after release. Record RMS and
  narrowband/DC measurements in the results section rather than treating the
  final clamp as proof of safety.
- Compare renders at different host block sizes at the same absolute sample
  positions; any difference must be at or below -80 dB.
- With identical prepared parameter settings, reset must reproduce a freshly
  prepared engine bit-for-bit.
- Trap C++ heap allocation during `processBlock`; include zero-length and
  oversized blocks. Automated filter/output/width/Tide transitions must stay
  below a 0.25 full-scale adjacent-sample jump. For sustained default and
  maximum-FM notes, require both
  <20 Hz and >18 kHz band energy to remain below 1% of total measured energy.
- GUI and host VST3 validation remain the responsibility of the normal CMake/
  pluginval path.

## Results

The pinned-JUCE ASan+UBSan host-style suite passes with zero failures. It covers
metadata and skew centres, XML round-trip/corrupt state, float and double MIDI
rendering, mono/stereo, release tails, every parameter endpoint, combined
endpoints, 128/512-sample block invariance, reset-equals-fresh rendering,
zero/oversized blocks, allocation trapping, 44.1–192 kHz lifecycle/automation,
and eight-voice stress.

Measured examples from the final headless run:

- Eight maximum-setting notes: peak `0.88284`, sustained RMS `0.21781`, mean
  `2.569e-05` over two seconds (sixteen 8 Hz Tide cycles).
- Block invariance: bit-identical in the 128-vs-512-sample comparison (`-inf dB`
  difference). The automation transition test measured a maximum adjacent-sample
  jump of `0.01351`, below the predetermined `0.25` gate.
- FFT band ratios: default note subsonic `6.913e-13`, ultrasonic `4.114e-15`;
  maximum-FM note subsonic `2.312e-09`, ultrasonic `2.287e-04` (all below the
  predetermined 1% gate).
- Note-off tails met the `1e-4` RMS/DC-silence checks; the allocation trap did
  not fire in the exercised `processBlock` paths.

Not covered here: GUI rendering, a real DAW, pluginval/VST3 validation, and
subjective listening. The sandbox CMake configure stops at missing PkgConfig
(and the container lacks the Linux X11 development headers), so those checks
remain required before release. No claim of host validation is made.
