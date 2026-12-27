# GlassChoir — design note and safety case

A sympathetic-resonance effect: the input excites a bank of tuned
glass-bowl resonators (root + scale), and the bank sings back as a
tuned, beating choir that rings on after the source stops.

New DSP, so this note precedes the code
(`docs/agent-workflow.md` §5). It is also the safety case required by
`docs/audio-safety.md` §2 (resonant topology) and the parameter record
required by `docs/parameter-rules.md` §7.

## 1. Concept and sources

- Sympathetic resonance: a passive vibratory body responds to external
  vibrations with a harmonic likeness; instruments from the sitar to
  the viola d'amore and the **resonator piano** carry auxiliary strings
  that are never directly played but sound in sympathy
  (Wikipedia, "Sympathetic resonance"):
  https://en.wikipedia.org/wiki/Sympathetic_resonance
- Glass harmonica / musical glasses: graduated tuned glass bowls
  sounded by friction of wetted fingers (stick-slip), Franklin's
  armonica mounted the bowls on a rotating shaft
  (Britannica, "Glass harmonica"):
  https://www.britannica.com/art/glass-harmonica
- Helmholtz glass resonators (König, c. 1880–1900) were built to pick
  out individual partials by sympathetic resonance
  (Science Museum Group):
  https://collection.sciencemuseumgroup.org.uk/objects/2009-160
- Singing-bowl acoustics (Serafin, Wilkerson & Smith, DAFx-02): modes
  resemble bell modes; tapping excites several bell modes, rubbing
  mainly the fundamental (2,0) mode and its harmonics; stick-slip
  excitation; beating from slight shape asymmetry splits each mode
  into a close pair: https://www.dafx.de/papers/DAFX02_Serafin_Wilkerson_Smith_bowl_resonators.pdf
- Bowl mode ratios from the thin-ring formula (Terwagne & Bush,
  summarised in the article below): relative to the (2,0) fundamental
  the modes sit at ≈ 1, 2.828, 5.423, 8.771, 12.866 — clearly
  inharmonic. Real bowls vary with geometry, so using the first three
  ratios is a recorded [DESIGN] choice, not a universal claim:
  https://dev.to/taniaalwan/synthesizing-a-tibetan-singing-bowl-in-python-inharmonic-modes-decay-and-beating-with-numpy-bk3
- Resonator primitive: topology-preserving-transform (TPT) state
  variable filter after Simper/Cytomic — `g = tan(pi*f/fs)`,
  `k = 1/Q`, `a1 = 1/(1+g*(g+k))`, `a2 = g*a1`, `a3 = g*a2`, bandpass
  mix (0,1,0); all coefficients lie in (0,1) for g,k ≥ 0 and the
  structure stays stable under per-sample coefficient changes:
  https://gist.github.com/hollance/2891d89c57adc71d9560bcf0e1e55c4b
  and Smith, "Digital State-Variable Filters" (CCRMA):
  https://ccrma.stanford.edu/~jos/svf/svf.pdf

GlassChoir = sympathetic bank (§3) + bowl partials (ratios above,
weights [DESIGN] 1 / 0.38 / 0.15, upper partials decay naturally
faster in a real bowl and here keep the same absolute bandwidth) +
mode-splitting beating pairs (sources above) + struck/bowed exciter
(struck = raw transient feed; bowed = 3.2 kHz lowpassed, soft-clipped
feed, modelling stick-slip sustain excitation).

## 2. Topology and gain map (audio-safety §2.1)

```
input x
  -> hostile sanitize: !(x in [-4,4]) -> 0        (range check, /fp:fast-safe)
  -> x InputGain (<= x2.0, +6 dB endpoint)
  -> exciter ceiling clamp to [-1, 1]             [documented DESIGN ceiling]
  -> exciter = (1-bow)*e + bow * sat(lp(e))       sat(u)=tanh(1.6u)/tanh(1.6)
                                                    ceiling 1.0, small-signal gain 1.735
  -> per resonator i:  exciter * k_i              k_i = 1/Q_i
  -> TPT SVF bandpass (peak gain Q_i)             net peak gain 1.0 per resonator
                                                    (measured 1.000, prototype)
  -> weighted sum (note x partial x pair x capture-comp x colour-tilt)
  -> / norm(colour) * wetTrim 0.25
  -> Mix law: out = (1-m)*dry + m*wet             dry = sanitised x (pre-trim)
  -> x OutputGain (<= x2.0, +6 dB endpoint)
  -> final hard safety clamp [-2, 2]              (AGENTS.md §7, always last)
```

Every gain > 1 is listed above. There is no hidden makeup and no
output limiter/saturator: the only waveshaper is the bowed-exciter
branch, which is part of the sound, feedforward, and ceiling-bounded
at 1.0. Capture compensation `comp = clamp(sqrt(Glow/0.35s), 1, 5)`
is a documented per-resonator gain (≤ x4.78 over the Glow range),
compensating the energy a narrow resonator does not capture from
broadband excitation; it is included in the worst-case measurements
below, not hidden.

Measured prototype worst cases (exciter ceiling ±1, wetTrim 0.25,
compensation on, output 0 dB): coherent sine at root measured peak
0.73 / RMS 0.60; square at root 0.75 / 0.64; full sine stack 0.53 /
0.23; white noise ≤ 0.07 peak. Pass criteria in §5 are set from
these with margin (peak ≤ 1.0, RMS ≤ 0.75).

## 3. Loop-energy argument (audio-safety §1.3)

There is no feedback delay/comb network. Each resonator is a
feedforward-excited TPT SVF; the only recursion is inside the
2nd-order filter. Stability: `k = 1/Q ∈ [0.002, 1.408]`
(Q clamped to [0.71, 500]), `g = tan(pi*f/fs)` with f clamped to
≤ 0.45·fs ⇒ g ≤ 6.32, so a1,a2,a3 ∈ (0,1) and the TPT/ZDF structure
is stable for every g ≥ 0, k > 0 (sources §1). Effective loop gain
is therefore < 1 at every frequency, setting and sample rate;
self-oscillation would need k = 0, which the Q cap excludes.
Decay is by construction: Q is derived from the Glow time T60 via
constant absolute bandwidth `BW = ln(1000)/(pi*T60)`,
`Q = pi*f*T60/ln(1000)`, so the envelope falls 60 dB in ≈ T60
(measured 0.49 s / 2.47 s / 7.99 s for T60 = 0.5 / 2.5 / 8 s).
Zero input with zero state gives exact digital silence forever;
there is no autonomous tone or limit cycle. State writes are
sanitised per sample: finite-pattern fail → state zeroed; finite
overshoot → state clamped to ±2.0 (the `docs/DSP_RULES.md` §4
ceiling; legitimate state peaks measured ≤ 1.25 at exciter ceiling
1.0, so the clamp only engages on blowup). No DC path: every
resonator is bandpass (DC gain 0); the bow lowpass feeds only the
bandpass bank, never the output.

`docs/DSP_RULES.md` canonical feedback-delay rules 1–5 do not apply
(no delay loop); its bounded-state and test-integrity rules do, and
are followed above. Feedback-as-parameter rules (§7 there) do not
apply: GlassChoir has no feedback parameter.

## 4. Assumptions

- Sample rates 44.1–192 kHz in physical units (Hz, s, dB); prepare
  sanitises non-positive/non-finite rates to 44.1 kHz and behaves
  without crashing outside that range (freq clamp ≤ 0.45·fs).
- Mono or stereo, equal input/output channel sets; any block size
  including 0 and oversized (per-sample recursion, no block-rate
  state). Float and double paths share the double-precision engine.
- Normal programme material is finite and roughly within ±4.0;
  larger/non-finite samples are rejected to silence by the
  sanitiser, never passed through.
- Downstream gain and transducers are outside the plugin's control
  (audio-safety §0): GlassChoir guarantees the digital bounds in
  §2/§5 only. Listening level remains the user's monitoring chain.

## 5. Worst cases and pre-registered pass criteria

Written before implementation; thresholds are not loosened to fit
results (fix the DSP, not the test — `docs/DSP_RULES.md` §6).

1. **Sustained worst case** (root 36, Harmonic, Glow 8 s, Colour
   +12 dB, Spread 100 %, Bow 100 %, Input +6 dB, Mix 100 %,
   Output 0 dB) with full-scale sine at root, square at root,
   sine stack at all bank notes, and white noise:
   peak ≤ 1.0 and RMS ≤ 0.75 (any 1 s window after settling).
   The same with Spread 0 % and Colour 0 dB (beating-pair members
   coincident — the coherent worst case, prototype RMS 0.64)
   must meet the same bounds. At Output +6 dB endpoint:
   peak ≤ 2.0 (final clamp).
2. **Decay gate** (effects): sine burst at root, then silence.
   At Glow 8 s/root 36 and at default Glow 2.5 s/root 48:
   RMS of the last 0.5 s after ≥ 1.25×T60 of silence < 1e-3
   (−60 dBFS), and RMS of the 0.5 s window starting at 0.5×T60
   < 0.1 × RMS of the first 0.5 s after the burst.
3. **DC**: 0.5 DC step, Mix 100 %, 2 s: |mean of last 1 s| < 1e-3.
4. **Hostile input**: NaN/±Inf/±1e30 samples interleaved with
   programme: output finite, |out| ≤ 2.0, and the engine is alive
   with programme afterwards.
5. **Silence in → exact silence out** from a fresh prepare
   (no autonomous oscillation), all tunings.
6. **Block/rate audit** (realtime B1–B4): constant-parameter render
   is identical for block sizes 64/512/1023 (partition invariance,
   diff < 1e-6); finite, alive renders at 44.1/48/96/192 kHz and
   8 kHz (robustness only); zero-length blocks are no-ops.
7. **Mix 0 % null**: after settling, output == input exactly
   (float equality) at Input/Output 0 dB.
8. **State**: save → scramble → load restores every parameter
   value; render after `reset()` matches the pre-save render.
   Corrupt/wrong-tag state leaves parameters sane and audio alive.
9. **Transitions**: root/tuning jumps while ringing (automation
   fuzz) stay finite with peak ≤ 2.0. (Click audibility beyond
   the 30 ms frequency glide is a listening check, not claimed
   numerically.)

Residual risks: GUI/editor path is not covered by the headless
harness (pluginval in CI owns it); sustained levels at Output
+6 dB with crafted full-scale input are bounded by the final
±2.0 clamp but can be loud by user choice, like any gain stage;
downstream SPL is uncontrolled (§4).

## 6. Parameter record (parameter-rules §7)

All continuous parameters are smoothed inside the engine by a
per-sample one-pole (τ = 7 ms [DESIGN, anti-zipper], double state,
snapped exact at the target when within 1e-9) advanced once per
sample, not per channel. Root/Tuning are discrete targets applied
per block; resonator frequencies glide with a per-sample one-pole
(τ = 30 ms [DESIGN]) so retunes cannot click. dB↔linear and %↔unit
conversions happen once per block in the processor
(`juce::Decibels::decibelsToGain`, `/100`). XML root tag
`glasschoir`; parameter IDs below are frozen at release.

| ID | Name/unit | Type | Range + step | Default (basis) | Mapping | DSP meaning | Smoothing |
|---|---|---|---|---|---|---|---|
| `input` | Input, dB | Float | −24…+6 dB, 0.1 dB | 0 dB [DEF unity] | linear in dB | trim before exciter ceiling ±1.0 | engine τ 7 ms |
| `bow` | Bow, % | Float | 0…100 %, 0.1 % | 35 % [DESIGN: struck-led with bowed sustain] | linear %→0…1 | blend raw exciter ↔ sat(LP exciter) | engine τ 7 ms |
| `glow` | Glow, s | Float | 0.1…8.0 s, 0.01 s | 2.5 s [DESIGN: ≈1.25×T60 decay gate fits a 4 s listen; §5.2] | power skew, `setSkewForCentre(1.2)` (interior; fine resolution at short decays) | T60 → per-resonator Q and capture comp (see §2–3) | engine τ 7 ms |
| `root` | Root, note name | Int | MIDI 36…84, step 1 | 48 = C3 [DESIGN: fundamentals 65…1047 Hz keep partials < 0.45·fs at 44.1 kHz] | stepped; string shows e.g. `C3` | bank fundamental 440·2^((m−69)/12) Hz | discrete + 30 ms freq glide |
| `tuning` | Tuning | Choice | `Harmonic, Major, Minor, Major Pentatonic, Minor Pentatonic, Whole Tone, Chromatic` (order frozen) | index 3, Major Pentatonic [DESIGN: anything played fits] | discrete | 13 semitone offsets per §7 table | discrete + 30 ms freq glide |
| `spread` | Spread, % | Float | 0…100 %, 0.1 % | 35 % [DESIGN] | linear %→0…1 | pair split Hz = min(spread·5·√(f/440), 0.03f, 8 Hz); right channel +spread·8 cents | engine τ 7 ms |
| `colour` | Colour, dB | Float | −12…+12 dB, 0.1 dB | 0 dB [DEF neutral; tilt = 10^(0/20) = 1 exactly by branch] | linear in dB | partial tilt `tilt^p`, p = 0,1,2 (normalisation includes it) | engine τ 7 ms |
| `mix` | Mix, % | Float | 0…100 %, 0.1 % | 60 % [DESIGN: parallel-by-design exception to the 100 % insert default — resonator return is additive] | linear law (1−m)·dry + m·wet, ends exact by branch on snapped m | dry/wet crossfade | engine τ 7 ms |
| `output` | Output, dB | Float | −24…+6 dB, 0.1 dB | 0 dB [DEF unity] | linear in dB | post gain before final ±2 clamp | engine τ 7 ms |

Tuning offset tables (13 entries, semitones from root; frozen with
the Choice order above) [DESIGN, §1 sources for Harmonic]:

- Harmonic: 12·log2(1…13) — just harmonic series of the root.
- Major: 0,4,7 repeating +12 per triad (0,4,7,12,16,19,24,28,31,36,40,43,48).
- Minor: 0,3,7 repeating +12 (0,3,7,12,15,19,24,27,31,36,39,43,48).
- Major Pentatonic: 0,2,4,7,9 repeating +12 (…24,26,28).
- Minor Pentatonic: 0,3,5,7,10 repeating +12 (…24,27,29).
- Whole Tone: 0,2,…,24.
- Chromatic: 0,1,…,12.

Note weights `1/sqrt(1+0.45·i)` [DESIGN: gentle emphasis of low
bowls]; partial ratios 1 / 2.828 / 5.423 and weights 1 / 0.38 / 0.15
(§1). Bypass is the host's (no own bypass parameter); tail length
reported to the host is the current Glow T60.
