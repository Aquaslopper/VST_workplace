# Mundwerk — design note, safety case, and parameter record

Written before any `.cpp` (docs/agent-workflow.md §5). Mundwerk is a new
plugin in `plugins/`; the workflow in README.md (copy PassThrough, keep
`PluginUI`, `hasEditor() == true`) applies, with one deliberate deviation:
the editor is a custom `BasePluginEditor(CustomPanel{})` subclass, because
the user explicitly asked for an own design and the centrepiece control
(an XY vowel pad) is not a rotary knob (AGENTS.md §4 exception).

## 1. Concept

**Mundwerk** ("mouthwork") is a parallel formant resonator bank — a talking
filter. The incoming signal excites three parallel resonant bandpass
filters tuned to the first three vocal-tract formants F1/F2/F3; their
weighted outputs are summed. Moving the pad pointer over the vowel
quadrilateral retunes the three resonators continuously, so any source
(drums, synths, vocals) speaks vowels.

Why parallel (not cascade): a parallel bank gives per-band peak-gain
normalisation and a simple, provable per-band gain bound; cascade formant
synthesis needs no amplitude control but cannot normalise per band
(Aalto thesis, "Methods, Techniques, and Algorithms", formant synthesisers
[1]). Adjacent parallel resonators are summed in opposite phase to avoid
unwanted spectral zeros (O'Shaughnessy 1987, via [1]) — Mundwerk uses
signs +, −, +.

Archive gap this fills: archive/ holds delays (4delayer), reverbs
(DeepVerb, PSXVerb), synths (J8X, Keks, MaspXT, NewYorkSynth, R6Synth,
XenoKoi) and a step gate, but no resonator/formant effect and no
standalone filterbank. Mundwerk is that missing family member.

## 2. Formant table (sourced values)

Corner vowels are the adult-male Peterson & Barney (1952) averages as
tabulated by SFU Sonic Studio and CCRMA [2][3]:

| Vowel | Context | F1 (Hz) | F2 (Hz) | F3 (Hz) |
|---|---|---|---|---|
| /i/ close front | "heed" | 270 | 2290 | 3010 |
| /æ/ near-open front | "had"  | 660 | 1720 | 2410 |
| /ɑ/ open back      | "hod"  | 730 | 1090 | 2440 |
| /u/ close back     | "who'd" | 300 | 870 | 2240 |

X = front (0) → back (1), Y = close (0) → open (1) — the IPA vowel chart
orientation. F1 rises toward open vowels, F2 falls toward back vowels
[2][3]. Interpolation is bilinear in log2(frequency) [DEF log domain for
pitch-like quantities], so the whole pad is one continuous vowel space.
One definition, used by DSP and editor alike:
`PluginProcessor::formantFrequencies(front01, open01)` (§2.1 of
parameter-rules). Klatt's male ranges (F1 180–750, F2 600–2300,
F3 1300–3100 Hz [4]) bracket the table; Shift/Env may leave them
deliberately (vocal-tract size / effort), clamped as in §4.

## 3. Topology and gain map (safety case §2.1)

Per channel (one filter instance per formant per channel, prepared mono,
`processSample(0, …)`; mono layout uses instance 0 without spread offset):

1. **Input sanitiser**: non-finite or |x| ≥ 128 → 0 (bitwise exponent
   test, the AGENTS.md §7 pattern, safe under `/fp:fast`); then hard
   clamp to ±2.0. The same sanitised sample feeds dry and wet, so
   bypass/mix coherence is exact for in-range signals.
2. **Resonator bank**: three `juce::dsp::StateVariableTPTFilter`
   bandpasses per channel (TPT/SVF per DSP_RULES §4, the JUCE primitive
   mandated by juce-dsp-catalog). JUCE's bandpass peak gain equals the
   resonance parameter Q, and multiplying by R2 = 1/Q gives the classic
   0 dB peak-gain bandpass (pinned JUCE 8.0.18-security source,
   juce_StateVariableTPTFilter.h doc note [JUCE]). Each band is therefore
   multiplied by 1/Q: **every band has 0 dB peak gain at any Q**.
   Formant weights (signs per §1): w = [+1.00, −0.75, +0.50] [DESIGN:
   F1-dominant vowel envelope; theoretical wet peak bound Σ|w| = 2.25×
   input, RMS bound √(Σw²) ≈ 1.33× input for uncorrelated bands].
   All formants share one Q [DESIGN simplification; Klatt bandwidths
   B1/B2/B3 = 50/70/110 Hz [4] differ, but a single Resonance knob is the
   instrument gesture here].
3. **Frequency mapping** (per sample, from smoothed parameters):
   f_k = clamp(f_table,k × 2^((shift + envShift + spreadOffset_c)/12),
   40 Hz, 0.45 × sampleRate) — the §7 Nyquist clamp [REPO] plus a 40 Hz
   floor so a −12 st shift of F1 = 270 Hz (→135 Hz) stays well-formed.
   Cutoff applies to all channels' instances independently (spread).
4. **Mix**: equal-power law, dry × cos(mix·π/2), wet × sin(mix·π/2),
   with exact-end branches (mix == 0 → dry bit-exact; mix == 1 → wet
   bit-exact) per parameter-rules §2.1/§2.2.
5. **Level**: honest user output gain in dB, post-mix, documented here
   and in the parameter record. No hidden makeup, no AGC, no master
   limiter (AGENTS.md §7, audio-safety §1.2).
6. **Final guard**: per-sample hard clamp to [−2.0, +2.0] (AGENTS.md §7)
   as the last operation. It is a numeric guard, not proof of safety;
   §5 gates are the proof burden.

No gain above unity exists except: Σ|w| = 2.25 (wet sum, §3.2),
equal-power mix (≤1 per path), and Level (≤ +12 dB, user-requested,
min/max in record). No feedback path exists anywhere in Mundwerk:
the bank is feed-forward, so there is no loop-energy accumulation path.

## 4. Safety case (audio-safety.md §2)

- **Loop energy**: not applicable as a loop (feed-forward). Each TPT SVF
  is BIBO-stable for Q > 0 and f < Nyquist (bilinear-based TPT
  structure); with input bounded by the sanitiser to ±2.0, all internal
  states are bounded. Ringing is excitation-bound and decays with the
  resonator time constant (≈ Q/(πf); worst case Q = 12 at f = 135 Hz
  after −12 st shift → τ ≈ 28 ms, −60 dB in ≈ 200 ms).
  Unintentional self-oscillation is impossible without a feedback path;
  sustained output requires sustained input.
- **Assumptions**: sane DAW levels at the input (|x| ≤ 1 nominal,
  sanitiser bounds the rest); sample rates 44.1–192 kHz; mono/stereo;
  float and double paths. Downstream monitor/PA gain and transducers
  are outside the plugin's control (audio-safety §0) — Mundwerk
  guarantees the digital bounds in §5, not listening SPL. Level's
  +12 dB maximum is an honest, labelled user gain, like the −24…+12 dB
  Vol precedent in DeepVerb [REPO pattern].
- **Worst cases measured** (§5): defaults; all-min/all-max endpoints;
  max Q + min shift (longest ring); max Level into the final clamp;
  hostile inputs (full-scale square/noise, ±10 amplitude garbage,
  NaN/Inf bit patterns via the sanitiser); silence after excitation
  (decay gate); DC step (wet must decay to ~0; dry passes input DC
  unchanged — the plugin creates no DC); zero-length and oversized
  blocks; mono/stereo; 44.1/96/192 kHz; corrupt state bytes;
  random per-block automation fuzz.
- **Transitions**: every continuous parameter is smoothed per sample
  (SmoothedValue<double>, 20 ms — the PassThrough template's recorded
  ramp [REPO, parameter-rules §8]); the envelope detector is one-pole
  state, no resets in the callback; state load and re-prepare snap
  smoothers to current values (DeepVerb `snapToTargets` pattern), so
  no parameter step discharges state. JUCE TPT filters are designed
  for fast cutoff modulation (JUCE doc note); residual zipper is
  bounded by the 20 ms smoothing of every frequency input.
- **Residual risks**: at Level = +12 dB with a full-scale sustained
  input the final clamp will engage audibly — that is user-requested
  gain into a documented guard, reported honestly by the §5 peak/RMS
  measurements at defaults (the gate that matters) rather than hidden.
  GUI and VST3 host wrapping are not covered by the headless harness
  (tools/headless-test/README honest limits); pluginval in CI owns them.

## 5. Measurement gates (recorded before the run)

Headless ASan+UBSan suite (`tools/headless-test/plugins/Mundwerk/`),
44.1 kHz reference unless stated:

| Gate | Criterion |
|---|---|
| Peak | ≤ 2.0 at every setting/input incl. hostile, mono/stereo, float/double |
| Finite | every output sample passes the range check −2 ≤ x ≤ 2 (implies finite) |
| Decay | after input stops: max \|out\| < −60 dBFS within 1.0 s at max Q, min shift, Env/Spread max |
| DC | zero-mean input (sine/noise): \|mean(out)\| < 10⁻³ over 1 s at Mix 100 %; DC step at Mix 100 % decays to \|mean\| < 10⁻³ |
| Neutral | Mix 0 %, Level 0 dB: output bit-exact to input for \|x\| ≤ 2 |
| Formant | wet-only sine responses peak near F1/F2/F3 of the pad position (argmax within ±15 % of expected, and ≥ 6 dB above a probe one octave away) |
| Partition (B1) | 512-block render vs 64-block render: max diff < −80 dBFS |
| Rates (B2/B4) | 44.1/96/192 kHz, 0-length and 8192-sample blocks: bounded, alive, decay gate holds |
| State | save→load round-trip: identical parameters and bit-identical render; corrupt bytes: safe finite output |
| Fuzz | random per-block parameter jumps (10 s): bounded, finite, decays after |

## 6. Parameter record (parameter-rules.md §7)

Percent parameters are stored 0–1 with % text conversion (allowed by
parameter-rules §4 note; DeepVerb pctAttrs idiom). XML root tag
`"mundwerk"`. All IDs version 1, frozen on release (§2.3).

| ID | Name | Type | Range / step | Default | Mapping | DSP meaning / smoothing |
|---|---|---|---|---|---|---|
| front | Front | Float | 0–1 (%), interval 0.001 of raw (host steps) | 0.65 [DESIGN: front-of-centre (1 = fully front), near /æ/] | linear | Pad X / knob; bilinear log-freq F1/F2/F3. Smoothed 20 ms. |
| open | Open | Float | 0–1 (%), interval as above | 0.60 [DESIGN: open, near /a/] | linear | Pad Y / knob; as above. Smoothed 20 ms. |
| shift | Shift | Float | −12…+12 st, interval 0.1 st (10 cents) | 0 st exact [DEF] | linear in semitones (log-freq) | Whole-bank transpose ×2^(st/12) (tract size). Smoothed 20 ms. |
| resonance | Resonance | Float (Q) | 0.7071…12 Q, interval 0.01 | 2.5 [DESIGN] | setSkewForCentre(2.5), strictly interior [JUCE §3.1]; curve below | Shared Q for all bands; each band ×1/Q normalisation. Min 0.7071 ≈ JUCE flat point 1/√2 [JUCE/catalog]. Max 12 [DESIGN: bounds ring time, §4]. Smoothed 20 ms. |
| env | Env | Float | 0–1 (%) | 0.25 [DESIGN] | linear | Env-follow amount: +env×envLevel×7 st [DESIGN max: a fifth at full amount and full level; 0 % is exact branch → ×1]. Detector: linked max(\|L\|,\|R\|), attack 5 ms / release 150 ms one-pole [DESIGN], envLevel clamped 0…1. Amount smoothed 20 ms; detector state is the smoothing. |
| spread | Spread | Float | 0–1 (%) | 0.20 [DESIGN] | linear | Per-channel detune ∓amount×2 st (L down, R up) [DESIGN]; 0 % exact branch → identical channels. Mono: no offset. Smoothed 20 ms. |
| mix | Mix | Float | 0–1 (%) | 0.70 [DESIGN: parallel by design — dry blend is core to a resonator bank; recorded exception to the 100 % insert default, §4] | linear | Equal-power dry/wet, exact ends by branch (§3.4). Smoothed 20 ms. |
| level | Level | Float | −24…+12 dB, interval 0.1 dB | 0 dB exact [DEF unity] | linear in dB | Post-mix honest gain (§3.5). Smoothed 20 ms (dB→gain per sample). |

Resonance skew curve (convertFrom0to1, [JUCE] power law, centre 2.5):
0 → 0.7071, 0.25 → ≈0.99, 0.5 → 2.5, 0.75 → ≈5.97, 1 → 12 Q.
Fine resolution sits at low Q where the vowel formants separate; high-Q
travel stays coarse deliberately (parameter-rules §5 procedure).

Default-point gain sanity: Front 65 %/Open 60 % interpolates near the
/æ/–/ɑ/ region; Q 2.5 bands are 0 dB peak each; Mix 70 % equal-power;
Level 0 dB. No default gain jump beyond the wet sum bound of §3.2.

## 7. Real-time argument

No allocation, lock, I/O, or throw in `processBlock`: all filter
instances and their state vectors are sized in `prepareToPlay`
(6 instances × 2 precisions, trivial), smoothers are members, meters
are `std::atomic<float>` relaxed stores. Per-sample work is a fixed
small constant: 8 smoothers advanced once per sample (shared across
channels, realtime-safety rule), 6 × (tan-based coefficient update +
processSample) for stereo, envelope one-pole. `ScopedNoDenormals` and
bus-enable checks open every block (PassThrough/DeepVerb pattern).
Recursive state (smoothers, envelope, filter states) is `double`
where the API allows, per realtime-safety "Recursive state precision";
the float path keeps double smoothers and converts once per sample.

## 8. Editor

Custom panel on `BasePluginEditor(CustomPanel{})`: shared hardware
panel/header/preset bar (superclass paint/resized), `placeControl`
hardware knobs for every parameter (Front/Open included, so host
automation and fine trimming exist beside the pad), plus an own-drawn
vowel pad (drag sets front/open via `setValueNotifyingHost` on the
message thread; pad position re-read from the parameters on the 30 Hz
timer so automation shows), nearest-vowel + F1/F2/F3 Hz readouts from
the shared §2 definition, and IN/OUT level cells fed by the processor
atomics (drawn on the message thread only). No DSP constants are
duplicated in editor code (architecture-layers: engine is source of
truth).

## 9. Test plan

`./tools/headless-test/build.sh plugins/Mundwerk` then run the harness
(AGENTS.md §5, non-APVTS path; DSP lives in PluginProcessor.cpp with
JUCE primitives per juce-dsp-catalog — no JUCE-free header, no APVTS).
CMake configure/build of all targets + pluginval are CI's job
(Windows, .github/workflows/build.yml); if a local CMake build is
possible it is run and reported, otherwise stated as a coverage gap.

## Sources

[1] Aalto University, thesis ch. "Methods, Techniques, and Algorithms"
(formant synthesisers; parallel phase rule after O'Shaughnessy 1987) —
research.spa.aalto.fi/publications/theses/lemmetty_mst/chap5.html
[2] SFU Sonic Studio Handbook, "Formant" (Peterson & Barney 1952 table) —
sfu.ca/sonic-studio-webdav/handbook/Formant.html
[3] CCRMA, "What is formant" (Peterson table) — ccrma.stanford.edu/~kglee/m220c/formant.html
[4] Klatt parallel/cascade formant synthesiser notes (ranges, bandwidths) —
github.com/ctoth/Qlatt/papers/Klatt_1980_CascadeParallelFormantSynthesizer/notes.md
[JUCE] Pinned JUCE 8.0.18-security juce_StateVariableTPTFilter.h/.cpp
(bandpass ×R2 = 0 dB peak-gain note; 1/√2 resonance point).
