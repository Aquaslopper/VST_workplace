# Maw — design note

A formant vowel filter: feed it any sound and it speaks vowels. The wet path is
two parallel resonant band-pass filters (the vocal-tract resonances F1 and F2)
whose centre frequencies morph continuously through vowel space
(/u/ → /a/ → /æ/ → /e/ → /i/), scaled by a vocal-tract Size control and swept
by an optional auto-vowel LFO. A gentle drive stage enriches harmonics so the
formants have something to bite on; Mix blends the voice over the dry body.

Vowel identity is carried primarily by the first two formants, F1 and F2
(Peterson & Barney 1952 measured data, middle-90% ranges and vowel averages
summarised in [4]). The anchor frequencies below are the adult-male Peterson
averages as tabulated by Stanford CCRMA [2]:

| Anchor | F1 (Hz) | F2 (Hz) |
|---|---|---|
| /u/ "oo" | 300 | 870 |
| /a/ "ah" | 730 | 1090 |
| /æ/ "ae" | 660 | 1720 |
| /e/ | 530 | 1840 |
| /i/ "ee" | 270 | 2290 |

Female formants sit roughly 15–20 % above male values for the same vowel [5];
the Size control (85–130 %) covers the female range and beyond toward smaller
tracts, recorded as a [DESIGN] range.

## Topology & gain map

Per channel (`ch` = 0, and 1 when stereo), per sample, all state in `double`:

1. `x` = input sample (raw; used untouched for the dry path).
2. Wet-path input sanitiser: range-check `x` (bit-cast finite check, valid
   under `/fp:fast`), clamp to ±8.0. This is the hostile-input bound for every
   recursive state in the wet path.
3. Drive shaper (explicit, documented musical saturation):
   `s = (1−k)·x + k·tanh(4·x)/4`, `k` = smoothed Drive 0–1.
   Small-signal slope is exactly 1 for every `k`; the pre-gain 4 (+12.04 dB,
   [DEF]) is internal to the saturator and fully compensated by the `/4`.
   `k == 0` is an exact branch to `s = x` (0 % is exactly linear).
4. Two `juce::dsp::StateVariableTPTFilter<double>` band-passes in parallel,
   fed by `s`, at (F1, Q) and (F2, Q). JUCE's TPT band-pass peaks at gain Q;
   per the pinned JUCE header, multiplying by R2 = 1/Q gives the classic
   0 dB-peak band-pass [JUCE `juce_StateVariableTPTFilter.h`, tag
   8.0.18-security]. Wet = `1.0·BP1/Q + 0.7·BP2/Q` (weights [DESIGN]: F2 sits
   below F1 in vowel spectra [1]). Steady peak wet gain ≤ 1.7 × shaped input;
   no other gain above unity exists in the wet path.
5. Mix (linear law, exact-end branches on the smoothed value):
   `m == 0 → dry`, `m == 1 → wet`, else `(1−m)·dry + m·wet` — a convex
   combination, so |out| ≤ max(|dry|, |wet|) before Level.
6. Level: smoothed linear gain from the dB parameter
   (`juce::Decibels::decibelsToGain`, 0 dB = exactly 1.0 [DEF]).
   Range −18…+18 dB (×0.126…×7.94) is an ordinary user trim, documented here;
   it is never hidden and defaults to unity.
7. Mandatory final per-sample hard safety clamp to [−2.0, 2.0] (AGENTS.md §7).
   There is no limiter, AGC, or master saturator anywhere.

Freq/Q values are clamped before every `setCutoffFrequency`/`setResonance`
call: F ∈ [20 Hz, 0.45·sampleRate] (JUCE only asserts; the clamp is ours),
Q ∈ [0.71, 12]. Each band-pass output is range-checked; on violation the
filter is reset and contributes 0 for that sample (the XenoKoi `NativeFilter`
pattern).

## Loop-energy / safety argument (audio-safety.md §2)

- **No feedback delay, network, or diffusion.** The only feedback in the
  product is inside each TPT state-variable filter (two trapezoidal
  integrators). With `g = tan(πF/sr)` finite (F ≤ 0.45·sr) and
  `R2 = 1/Q > 0`, the poles stay inside the unit circle for every allowed
  (F, Q, sr): the filter is BIBO-stable and cannot self-oscillate. It rings
  only decayingly when excited — longest ring: Q = 12 at the lowest possible
  F1 (270 × 0.85 ≈ 230 Hz) gives τ ≈ Q/(πF) ≈ 17 ms, i.e. −60 dB in ~0.12 s.
  Silence in → silence out (decay gate, measured in the headless suite).
- **Gain map**: every gain > 1 is listed above (wet peak sum 1.7, Level trim).
  The drive stage has slope 1 by construction. No hidden makeup.
- **Spectrum**: formant peaks live between 230 Hz and 2290 × 1.30 ≈ 2.98 kHz —
  far from infrasonic (< 20 Hz) or ultrasonic (> 18 kHz) emphasis; there is no
  resonant peak, feedback emphasis, or sample-rate trick aimed at either band.
  The wet path band-passes, so steady DC in produces no DC out (measured).
- **Assumptions**: buses mono/stereo, input == output layout (enforced by
  `isBusesLayoutSupported`); sample rates 44.1–192 kHz in physical units
  (8 kHz hostile-rendered in tests); float and double `processBlock`;
  zero-length and oversized blocks (loops bounded by the given block).
  Downstream monitor/PA gain and transducers are outside the plugin's
  control; the digital guarantees are |out| ≤ 2.0, decay to silence, and no
  DC plateau from the wet path.
- **Worst cases measured** (headless suite, pass criteria fixed before runs):
  defaults; every parameter at min/max (individually and all-at-once); maximum
  Q + Drive + Mix + Level with hot programme; impulse then 2 s silence at
  max-Q worst case; DC step at 100 % wet; hostile inputs (±1000, NaN, Inf,
  denormals) followed by recovery; corrupt/truncated/wrong-tag state;
  sample-rate and block-size churn; 44.1/96/192 kHz renders.

## Transitions & determinism

All continuous parameters are smoothed per sample (`SmoothedValue<double>`,
20 ms ramps [DESIGN], advanced once per sample, never per channel) and the
filter frequency/Q are recomputed per sample from the smoothed values — this
keeps renders partition-invariant (block-size independent to −80 dBFS,
tested) and zipper-free. `reset()`/`prepareToPlay()` snap every smoother to
the current parameter values, zero the filter state and the LFO phase, so a
re-prepared instance renders bit-identically to a fresh one. The LFO phase is
a `double` accumulator advanced per sample (absolute-sample clock, B1).

## Parameter record (docs/parameter-rules.md §7)

IDs and ranges are frozen on release (§2.3). XML root tag: `maw`.

| ID | Name / unit | Type | Range + step | Default | Mapping | DSP meaning / smoothing |
|---|---|---|---|---|---|---|
| `vowel` | Vowel, % | Float | 0–100 %, 0.1 | 50 % [DESIGN] | linear; equal 25 % segments between the five anchors above | Morph position p∈[0,1]; F1/F2 log-interpolated between anchors, then ×Size. Smoothed 20 ms double. |
| `size` | Size, % | Float | 85–130 %, 0.5 | 100 % [DESIGN] | linear | Vocal-tract multiplier on F1/F2; result clamped to [20 Hz, 0.45·sr]. Smoothed 20 ms. |
| `resonance` | Resonance, Q | Float | 0.71–12 Q, 0.01 | 3.5 Q [DESIGN] | power skew, centre 3.5 (finer resolution at low Q); centre strictly interior | TPT `setResonance(Q)` on both filters; outputs compensated ×1/Q to 0 dB peak [JUCE]. 0.71 = 1/√2 Butterworth [DEF/JUCE]. Smoothed 20 ms. |
| `drive` | Drive, % | Float | 0–100 %, 0.1 | 35 % [DESIGN] | linear | k in the shaper above; 0 % exactly linear by branch. Smoothed 20 ms. |
| `rate` | Rate, Hz | Float | 0.05–4 Hz, 0.01 | 0.4 Hz [DESIGN] | power skew, centre 0.4 Hz (finer at slow rates) | Auto-vowel LFO frequency; phase increment rate/sr per sample. Smoothed 20 ms. |
| `depth` | Depth, % | Float | 0–100 %, 0.1 | 0 % (LFO off, exact) [DESIGN] | linear | Morph offset ±(depth/100)·0.5·sin(2πφ), clamped [0,1]; 0 % exact by branch (offset 0). Smoothed 20 ms. |
| `mix` | Mix, % | Float | 0–100 %, 0.1 | 65 % [DESIGN] | linear law, exact ends by branch | Parallel-by-design (dry body + vowel layer), hence not the 100 % insert default (parameter-rules §4). Smoothed 20 ms. |
| `level` | Level, dB | Float | −18…+18 dB, 0.01 | 0 dB = unity [DEF] | linear in dB | Smoothed linear gain via `Decibels::decibelsToGain` once per block. |

Skew notes: `setSkewForCentre` is a power law in normalised space, not a log
taper (parameter-rules §3.1) — centres above were chosen purely for knob
resolution placement and recorded as such.

## Real-time argument

`processBlock` (float and double share one templated path, filters always
`double`): no allocation, locks, I/O, or JUCE calls that take locks; filter
vectors are sized in `prepareToPlay`. Parameter values are loaded once per
block from cached `AudioParameterFloat*` pointers (APVTS
`getRawParameterValue` does not exist without APVTS in the pinned JUCE —
verified in `juce_AudioProcessorValueTreeState.h`), sanitised (finite +
range-clamped) and handed to the smoothers. Per-sample work is a fixed small
amount of arithmetic (2× tanh only when Drive > 0, 1× sin, 2× exp for the
log-interpolation, 4× TPT steps).

## Test plan

`tools/headless-test/plugins/Maw/tests.cpp` (adapted XenoKoi template, no
sidechain): smoke (float+double), parameter-record verification (ranges,
defaults, skew centres), Mix-0 % bit-exact dry, formant response peaks at
F1 (/a/) and F2 (/i/), parameter sweep + fuzz with rolling death detector,
worst-case boundedness (peak ≤ 2.0), decay-to-silence gate, DC rejection,
hostile/corrupt-state recovery, block-partition invariance, state
round-trip, mono/zero/oversized blocks, sample-rate churn.

## Sources

[1] Familiar Sounds Audiogram addendum — formant relative levels (Peterson &
Barney 1952; Hillenbrand et al. 1995): https://www.hearingfirst.org — used
only to justify F2 weight < F1 weight.
[2] Stanford CCRMA, "What is formant" — Peterson formant table (76 speakers
averaged, 1952), male F1/F2/F3: https://ccrma.stanford.edu/~kglee/m220c/formant.html
[4] Peterson & Barney (1952) data summary — F1/F2 ranges and vowel averages:
https://behavioralsignals.com/speech-f0-f1-f2-f3-formants/
[5] FizziQ, "Formants: sung vowel spectra" — typical male formants and the
female +15–20 % shift: https://www.fizziq.org/en/activities/vowels/
[JUCE] Pinned source tag 8.0.18-security: `juce_StateVariableTPTFilter.h/.cpp`
(band-pass peak gain Q, R2 compensation note; `setCutoffFrequency` assert-only
Nyquist guard), `juce_SmoothedValue.h`, `juce_NormalisableRange.h`.
