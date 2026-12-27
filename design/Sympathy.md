# SYMPATHY: design note

Plugin: `plugins/Sympathy/` · PLUGIN_CODE `Symp` · VST3 Fx · no APVTS (plain
`AudioParameterFloat` / `AudioParameterChoice` in parameter groups).

## Idea

A bank of four tuned, damped feedback resonators ("sympathetic strings"). Pick
a root note and a chord shape; the input excites four delay-line strings
tuned to the chord, and they ring out on their own after the input stops.
Strings sound like a piano's sympathetic resonance or a bowed-string drone
bank, not like reverb or a chorus.

## Algorithm (per channel, per string)

```
x ──► × excitation (0.5·drive)  ──┐
                                  ▼
 ┌──► delay line (L = sr / f_string, linear-interp fractional read)
 │        │ y
 │        ▼
 │   TPT one-pole lowpass (damping, in loop)
 │        │ lp
 │        ▼
 │   DC blocker (15 Hz corner, in loop)
 │        │ dc
 │        ▼
 │   feedbackClip(dc · g) = 0.5·tanh(2·dc·g)     (static soft clip, ceiling 0.5)
 └────────┴── write: clamp(excitation + fb, ±2)
wet = 0.25 · Σ y over 4 strings
out = clamp(((1−mix)·x + mix·wet) · outGain, ±2)   (NaN/Inf → 0)
```

- Strings: `f_v = root · ratio_v · 2^(detune_v·spread/1200)`, where R channel adds
  `+4·spread` cents for width. Chord ratios: Octaves {1,2,3,4}, Fifth {1,1.5,2,3},
  Major {1,1.25,1.5,2}, Minor {1,1.2,1.5,2}, Quartal {1,4/3,16/9,64/27}.
- Detune pattern: {−25, +25, −12.5, +12.5} cents × spread.
- Pitch changes glide (one-pole, 20 ms); gains smooth (one-pole, 5 ms).

## State

Per channel × string: ring buffer (16384 doubles), write index, smoothed
delay, TPT lowpass state, DC blocker (x, y). Allocated in `prepareToPlay`,
never on the audio thread. Ring capacity covers 20 Hz at 192 kHz (9600 samples).

## Real-time safety

- No allocation, locks, or I/O in `processBlock`; parameter reads are
  `AudioParameterFloat::get()` / `getIndex()` (lock-free).
- `render()` returns silence if called before `prepareToPlay` sized the rings.
- Both float and double `processBlock` go through one template.
- `juce::ScopedNoDenormals` at the top of every block.

## Safety case (feedback loop, per `docs/DSP_RULES.md` and `AGENTS.md` §7)

| Requirement | Implementation |
|---|---|
| Loop gain below unity | `g = 0.5 + 0.46·decay`, max 0.96; never ≥ 1 |
| In-loop DC blocker, 10–20 Hz | 15 Hz, computed from sample rate |
| Band-limiting in loop | TPT one-pole lowpass, 600 Hz – 18 kHz, clamped below 0.45·sr |
| Soft clip on the feedback product | `0.5·tanh(2·x)`: ceiling 0.5 |
| Bounded filter / loop state | every state clamped to ±2.0 |
| Bounded ring write | `jlimit(±2)` on the write |
| Final output clamp | `[-2.0, 2.0]`, NaN/Inf → 0 |
| Min delay for interpolation | 2 samples |

Note: the 0.5 ceiling caps the feedback path, not the input. Input is still
bounded by the final clamp. A fully ringing bank can sit near ±2, which the
output clamp catches.

## Parameter record (`docs/parameter-rules.md` §7)

| ID | Name | Type | Range / step | Default | Mapping | DSP meaning | Smoothing | State |
|---|---|---|---|---|---|---|---|---|
| `root` | Root | Float | 0–1 (norm), display 40–880 Hz | 0.5 (≈187 Hz) | `40·22^v` Hz, log-style | string base frequency | 20 ms glide | none |
| `chord` | Chord | Choice | 5 items in order: Octaves, Fifth, Major, Minor, Quartal | Major (2) | discrete | ratio table | block-boundary (discrete) | none |
| `spread` | Spread | Float | 0–1 → 0–100 % | 0.2 | linear; 25 cents max | detune & R-channel width | 20 ms glide | none |
| `decay` | Decay | Float | 0–1 → 0–100 % | 0.6 | loop gain `0.5 + 0.46·v` | feedback gain | 5 ms | none |
| `damp` | Damping | Float | 0–1 → 600–18 000 Hz | 0.7 | log: `600·30^v` Hz | in-loop lowpass cutoff | per block | none |
| `drive` | Drive | Float | −24…+12 dB, 0.1 dB | 0 dB | dB → linear | excitation level | 5 ms | none |
| `mix` | Mix | Float | 0–100 % | 60 % | %↔fraction | dry/wet | 5 ms | none |
| `output` | Output | Float | −24…+6 dB, 0.1 dB | 0 dB | dB → linear | output trim | 5 ms | none |

Basis tags:
- **[DEF]**: %, dB↔gain, cents↔ratio, mix as a fraction.
- **[DESIGN]**: root range 40–880 Hz covers low bass to A5. Chord ratios are
  just-intonation and 12-TET intervals. Damping 600–18 000 Hz, decay gain cap 0.96
  (chosen to stay well below unity under the 0.5 soft-clip ceiling), drive
  −24…+12 dB, output −24…+6 dB, spread up to 25 cents. Each is recorded here
  because no external source fixes these musical values.
- **[REPO]**: DC blocker 10–20 Hz and the 0.5/2.0 ceilings come from `docs/DSP_RULES.md` and `AGENTS.md` §7.
- **[JUCE]**: `AudioParameterChoice` is used for the chord list; its normalised
  index is handled by JUCE, not by custom code.

## Test plan (headless, `tools/headless-test/plugins/Sympathy/tests.cpp`)

1. Smoke: defaults, float and double, bounds.
2. Pitch: Octaves chord at 110 Hz, Goertzel energy on chord tones vs
   off-chord tones (need > 5×; measured 9.5×).
3. Stability: max decay, damping open, +12 dB input at 40 Hz with the
   quartal chord, then silence. Must decay (measured 3e-5 RMS after 4.3 s).
4. Every parameter at both extremes; all-max and all-min.
5. State save/load round trip, plus garbage state ignored.
6. Lifecycle churn (prepare / release / reset), denormal tail.
7. Fuzz: random automation, state reload, sample-rate and block-size
   churn (8 kHz–192 kHz), mono layout, hostile input at +12 dB.

Build: ASan + UBSan, g++ only (`tools/headless-test/build.sh plugins/Sympathy`).
CMake, VST3 bundle build and pluginval are not verified in this environment;
they run in CI.
