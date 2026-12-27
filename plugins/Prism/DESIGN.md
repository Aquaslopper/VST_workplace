# Prism — design and safety record

## Concept

Prism is a zero-feedback spectral rotor. A fourth-order Linkwitz–Riley crossover
separates the signal into low and high bands. Two quadrature LFOs pan those bands
in opposite, rotating directions, so a static input can acquire a moving stereo
image without delay-line feedback, resonance, or an autonomous tail.

The default is a gentle parallel effect. `Mix = 0%` selects the dry path exactly
for ordinary full-scale audio; `Rotation = 0%` and `Drive = 0%` make the wet path
the linear crossover/all-pass path. The plugin has no MIDI input or output.

## Topology and gain map

For each channel, the input is first sanitised: non-finite values become zero and
finite values outside `[-1, 1]` are clamped to that interval. This is hostile-input
protection, not a makeup or loudness stage; ordinary audio in that interval is
unchanged.

1. `juce::dsp::LinkwitzRileyFilter<double>` produces low and high outputs at the
   smoothed crossover frequency. Its dual-output sum is the LR all-pass for a
   static cutoff. Cutoff is always clamped to at most `0.45 * sampleRate`.
2. Two `juce::dsp::Oscillator<double>` instances generate sine and cosine LFOs.
   Rotation `r` in `[0, 1]` sets low-band pan `r * sine` and high-band pan
   `r * cosine`. The balanced-pan law used here is JUCE `PannerRule::balanced`:
   both gains are 1 at centre, one gain is 1 and the other 0 at a hard pan, and
   every gain is in `[0, 1]`.
3. Stereo wet outputs are the panned low band plus the panned high band. Mono
   uses the average of the two panned versions, which preserves the centre
   all-pass level. There is no feedback path.
4. Drive `a` in `[0, 1]` is an explicit wet-band saturation control. A JUCE
   `WaveShaper` evaluates `x / sqrt(1 + x*x)`. The shaped band is
   `(1-a) * x + a * (1+a) * shaper(x)`. At `a=0` the branch is exactly `x`.
   The maximum pre-shaper gain is 2 (+6.02 dB), and the shaper has magnitude no
   greater than `min(|x|, 1)`. Thus the deliberate wet-band gain is at most
   `1+a <= 2`; there is no hidden compensation or master limiter.
5. Mix uses the linear law `dry * (1-m) + wet * m`, with exact branches at 0 and
   1. Output is a user trim from -24 to 0 dB, so its gain is at most 1. The only
   output safety operation is the required final non-finite check and hard clamp
   to `[-2, 2]`; it is not a sounding limiter.

There is no loop-energy argument because there is no feedback loop. The crossover
has no user resonance control. Filter state is double precision and is reset if a
band output becomes non-finite or leaves `[-2, 2]`; this prevents an unsafe
recursive state from being discharged into the output. LFO and smoother state is
also double precision and is checked before use.

## State and real-time safety

All parameter objects, crossover state, oscillator state, smoothers, and scratch
storage are constructed or prepared outside `processBlock()`. The callback reads
each parameter once per block, advances each shared smoother/LFO once per sample,
and never allocates, locks, performs I/O, or touches the UI. Cutoff coefficients
are updated at an absolute 32-sample control tick, not restarted at block
boundaries; oscillator-rate updates use that same control tick. Both float and
double host buffers use the same double-precision engine. Mono and stereo layouts
are supported; output-only channels are cleared. JUCE scratch preparation is capped
at 8192 samples because only sample-wise APIs are used; larger host blocks are
processed without growing that scratch storage.

`prepareToPlay()` and `reset()` clear crossover and oscillator state and snap the
smoothers to the current, sanitised parameter values. `releaseResources()` resets
the same state. Zero-length blocks return without advancing state; oversized
blocks are processed sample by sample without relying on a fixed block size.

## Parameter record

All IDs have version hint 1 and are frozen after release. The XML root is
`prism`. Values are stored as normalised host values; the DSP reads physical
values from the atomic `AudioParameterFloat` objects once per block.

| ID | Name / unit | Type and range | Default | Mapping and DSP meaning | Smoothing |
|---|---|---|---|---|---|
| `crossover` | Crossover / Hz | Float, 100–10000 Hz, continuous | 1000 Hz [DESIGN] | Power skew centred at 1000 Hz for useful control around the default; DSP clamps to `0.45 * sampleRate` | 20 ms linear [DESIGN] |
| `rate` | Rate / Hz | Float, 0.05–8 Hz, continuous | 0.35 Hz [DESIGN] | Power skew centred at 0.5 Hz for slow-rotation resolution; drives both quadrature LFOs | 20 ms linear [DESIGN] |
| `rotation` | Rotation / % | Float, 0–1, displayed 0–100%, continuous | 65% [DESIGN] | Linear; 0 is exactly no panning, 100% is full quadrature rotation | 20 ms linear [DESIGN] |
| `drive` | Drive / % | Float, 0–1, displayed 0–100%, continuous | 0% [DESIGN] | Linear; 0 is exactly linear, 100% uses the documented +6.02 dB maximum wet-band drive | 20 ms linear [DESIGN] |
| `mix` | Mix / % | Float, 0–1, displayed 0–100%, continuous | 35% [DESIGN] | Linear dry/wet law; parallel routing is intentional for this spectral effect | 20 ms linear [DESIGN] |
| `output` | Output / dB | Float, -24–0 dB, 0.1 dB step | 0 dB [DEF] | Linear in dB; 0 dB is exactly unity and the range never adds output gain | 20 ms linear gain ramp [DESIGN] |

The skew centres are strictly interior and are not endpoints. Frequency and rate
use JUCE power-skew semantics, not a claim of equal-ratio logarithmic travel.
Percent string parsing accepts either a normalised value or a value followed by
`%`; dB and frequency strings use the same conversion helpers as the DSP record.

## Safety case and test plan

The assumptions are mono/stereo, matching input/output buses, sample rates from
44.1 kHz through 192 kHz (with lower rates also clamped safely), arbitrary block
sizes, and float/double processing. Non-finite, sub-1 Hz, rates above 192 kHz,
or overflowing sample rates fall back to 44.1 kHz. Downstream monitor gain and transducers are
outside the plugin's control; the digital backstop is the final `[-2, 2]` clamp,
not a guarantee of listening SPL.

Before running the suite, the pass criteria are:

- finite output and peak no greater than 2.0 for defaults, every parameter at
  min/max, all-min/all-max, random automation, hostile finite/non-finite input,
  corrupt state, and sample-rate/layout/block-size changes;
- exact dry output at Mix 0% with Output 0 dB for ordinary input, exact linear
  wet bands at Drive 0%, and exact unity Output at 0 dB;
- no autonomous tone or sustained plateau after excitation stops; render at
  least several crossover time constants and check decay below -80 dBFS;
- output DC mean below 1e-4 for AC-coupled test signals, and no DC is generated
  from silence. A constant DC input is passed by the transparent dry path by
  design; the wet crossover is not intended to be a DC-blocking device;
- block-size invariance to -80 dB when comparing equivalent absolute-sample
  renders, and safe zero-length/oversized blocks;
- state round-trip preserves every parameter and a render; invalid state values
  fall back to their defaults.

The headless suite will also exercise ASan/UBSan and the allocation trap where
the harness supports it. GUI behaviour and VST3 validation remain the responsibility
of the normal CMake build and Windows pluginval CI; a headless pass is not a GUI
or host-compatibility proof. Residual risk is the expected phase shift of the LR
all-pass and the deliberately moving stereo image; no claim is made about
perceptual loudness or downstream SPL.

## Headless results (2026-12-27)

- ASan+UBSan suite: **0 failures**. Wet probe RMS was 0.307504 with peak 0.480630.
- Block-partition comparison: maximum difference was exactly 0 for 1, 7, 128,
  256, 512, 1024, and 4096-sample blocks in the double-precision render.
- Decay probe: digital silence after 2.3 seconds; reset/silence probe was exactly
  zero. Invalid state values restored their defaults.
- Strict `-Wall -Wextra -Werror` processor compile: clean (apart from the
  harness's pre-existing deprecated Font stub warnings, which were suppressed for
  that check).
- The allocation trap was not implemented; the callback was audited for
  allocation-free JUCE sample-wise calls instead. GUI behaviour and VST3/pluginval
  validation remain unrun here because CMake is unavailable in the sandbox and
  pluginval runs in the Windows CI job.
